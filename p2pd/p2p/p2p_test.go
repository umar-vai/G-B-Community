package p2p

import (
	"bytes"
	"crypto/rand"
	"crypto/sha256"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"reflect"
	"strings"
	"testing"
	"time"
)

func newTestNode(t *testing.T, dataDir string, chunk int64) *Node {
	t.Helper()
	n, err := NewNode(Config{
		DataDir:     dataDir,
		DownloadDir: filepath.Join(dataDir, "dl"),
		APIAddr:     "127.0.0.1:0",
		PeerListen:  "127.0.0.1:0",
		Transport:   &DirectTransport{},
		Parallel:    4,
		ChunkSize:   chunk,
		WaitRetry:   200 * time.Millisecond,
		Logf:        t.Logf,
	})
	if err != nil {
		t.Fatal(err)
	}
	if err := n.Start(); err != nil {
		t.Fatal(err)
	}
	return n
}

func randomFile(t *testing.T, dir string, size int64) (string, [32]byte) {
	t.Helper()
	p := filepath.Join(dir, "big video.mkv")
	f, err := os.Create(p)
	if err != nil {
		t.Fatal(err)
	}
	h := sha256.New()
	if _, err := io.CopyN(io.MultiWriter(f, h), rand.Reader, size); err != nil {
		t.Fatal(err)
	}
	f.Close()
	var sum [32]byte
	copy(sum[:], h.Sum(nil))
	return p, sum
}

func fileSum(t *testing.T, p string) [32]byte {
	t.Helper()
	f, err := os.Open(p)
	if err != nil {
		t.Fatal(err)
	}
	defer f.Close()
	h := sha256.New()
	io.Copy(h, f)
	var sum [32]byte
	copy(sum[:], h.Sum(nil))
	return sum
}

func waitState(t *testing.T, d *Download, want DownloadState, timeout time.Duration) DownloadView {
	t.Helper()
	deadline := time.Now().Add(timeout)
	for time.Now().Before(deadline) {
		v := d.view()
		if v.State == want {
			return v
		}
		if v.State == StateFailed && want != StateFailed {
			t.Fatalf("download failed: %s", v.Error)
		}
		time.Sleep(20 * time.Millisecond)
	}
	t.Fatalf("timed out waiting for %s, state %s (%s)", want, d.view().State, d.view().Error)
	return DownloadView{}
}

func TestTransferVerifiesAndCompletes(t *testing.T) {
	base := t.TempDir()
	sender := newTestNode(t, filepath.Join(base, "a"), 1<<20)
	defer sender.Close()
	recv := newTestNode(t, filepath.Join(base, "b"), 1<<20)
	defer recv.Close()

	src, sum := randomFile(t, base, 40<<20+12345) // not a multiple of the chunk size
	_, invite, err := sender.CreateOffer(src)
	if err != nil {
		t.Fatal(err)
	}
	d, err := recv.StartDownload(invite, "")
	if err != nil {
		t.Fatal(err)
	}
	v := waitState(t, d, StateCompleted, 30*time.Second)
	if fileSum(t, v.FinalPath) != sum {
		t.Fatal("received file differs from the original")
	}
	if filepath.Base(v.FinalPath) != "big video.mkv" {
		t.Fatalf("unexpected name %q", v.FinalPath)
	}
	if exists(v.FinalPath + PartSuffix) {
		t.Fatal("part file left behind")
	}
}

func TestPauseRestartResume(t *testing.T) {
	base := t.TempDir()
	sender := newTestNode(t, filepath.Join(base, "a"), 256<<10)
	defer sender.Close()
	sender.chunkDelay.Store(int64(5 * time.Millisecond))
	recvDir := filepath.Join(base, "b")
	recv := newTestNode(t, recvDir, 256<<10)

	src, sum := randomFile(t, base, 24<<20)
	_, invite, _ := sender.CreateOffer(src)
	d, err := recv.StartDownload(invite, "")
	if err != nil {
		t.Fatal(err)
	}
	for d.view().Progress < 0.3 {
		time.Sleep(10 * time.Millisecond)
	}
	if err := recv.Pause(d.ID); err != nil {
		t.Fatal(err)
	}
	v := waitState(t, d, StatePaused, 5*time.Second)
	if v.Progress >= 1 {
		t.Fatal("finished before pause; test is not exercising resume")
	}
	recv.Close() // simulate app exit / reboot

	recv2 := newTestNode(t, recvDir, 256<<10)
	defer recv2.Close()
	d2 := recv2.dl.get(d.ID)
	if d2 == nil || d2.view().State != StatePaused {
		t.Fatal("paused download not restored after restart")
	}
	before := d2.committed.Load()
	if before == 0 {
		t.Fatal("verified progress was not persisted")
	}
	sender.chunkDelay.Store(0)
	served := sender.offers.list()[0].served.Load()
	recv2.Resume(d.ID)
	v = waitState(t, d2, StateCompleted, 30*time.Second)
	if fileSum(t, v.FinalPath) != sum {
		t.Fatal("resumed file differs from the original")
	}
	// Only the missing chunks should have been sent again.
	resent := sender.offers.list()[0].served.Load() - served
	if resent > 24<<20-before+(4*256<<10) {
		t.Fatalf("resume re-sent too much: %d bytes, %d were already verified", resent, before)
	}
}

func TestWrongTokenIsRejected(t *testing.T) {
	base := t.TempDir()
	sender := newTestNode(t, filepath.Join(base, "a"), 1<<20)
	defer sender.Close()
	recv := newTestNode(t, filepath.Join(base, "b"), 1<<20)
	defer recv.Close()
	src, _ := randomFile(t, base, 3<<20)
	o, _, _ := sender.CreateOffer(src)
	forged := Invite{V: 1, Addr: sender.PeerAddr(), ID: o.ID, Token: randID(24), Name: o.Name, Size: o.Size}.Encode()
	d, err := recv.StartDownload(forged, "")
	if err != nil {
		t.Fatal(err)
	}
	v := waitState(t, d, StateFailed, 10*time.Second)
	if !strings.Contains(v.Error, "404") {
		t.Fatalf("unexpected error %q", v.Error)
	}
}

func TestSenderFileChanged(t *testing.T) {
	base := t.TempDir()
	sender := newTestNode(t, filepath.Join(base, "a"), 1<<20)
	defer sender.Close()
	recv := newTestNode(t, filepath.Join(base, "b"), 1<<20)
	defer recv.Close()
	src, _ := randomFile(t, base, 3<<20)
	_, invite, _ := sender.CreateOffer(src)
	os.WriteFile(src, []byte("different"), 0o644)
	d, _ := recv.StartDownload(invite, "")
	v := waitState(t, d, StateFailed, 10*time.Second)
	if !strings.Contains(v.Error, "changed") && !strings.Contains(v.Error, "409") {
		t.Fatalf("unexpected error %q", v.Error)
	}
}

func TestPeerOfflineThenBack(t *testing.T) {
	base := t.TempDir()
	recv := newTestNode(t, filepath.Join(base, "b"), 1<<20)
	defer recv.Close()
	// Invite pointing at a port nobody listens on yet.
	inv := Invite{V: 1, Addr: "127.0.0.1:1", ID: "x", Token: "y", Name: "a.bin", Size: 10}.Encode()
	d, _ := recv.StartDownload(inv, "")
	v := waitState(t, d, StateWaiting, 10*time.Second)
	if v.Error == "" {
		t.Fatal("waiting state should explain why")
	}
	recv.Pause(d.ID)
	waitState(t, d, StatePaused, 5*time.Second)
}

func TestSameInviteNewFolderStartsOver(t *testing.T) {
	base := t.TempDir()
	recv := newTestNode(t, filepath.Join(base, "b"), 1<<20)
	defer recv.Close()
	// Peer unreachable: the first attempt sits in "waiting" with nothing received.
	inv := Invite{V: 1, Addr: "127.0.0.1:1", ID: "x", Token: "y", Name: "a.bin", Size: 10}.Encode()
	full, other := filepath.Join(base, "full-disk"), filepath.Join(base, "other-disk")
	d1, err := recv.StartDownload(inv, full)
	if err != nil {
		t.Fatal(err)
	}
	waitState(t, d1, StateWaiting, 10*time.Second)
	d2, err := recv.StartDownload(inv, other)
	if err != nil {
		t.Fatal(err)
	}
	if d2.ID == d1.ID || !strings.HasPrefix(d2.PartPath, other) {
		t.Fatalf("expected a new download in %s, got %s", other, d2.PartPath)
	}
	if recv.dl.get(d1.ID) != nil || exists(d1.PartPath) {
		t.Fatal("old attempt in the first folder was not cleaned up")
	}
	// Same folder again resumes instead of duplicating.
	d3, _ := recv.StartDownload(inv, other)
	if d3.ID != d2.ID {
		t.Fatal("same invite and folder should resume the existing download")
	}
}

func TestEmptyFile(t *testing.T) {
	base := t.TempDir()
	sender := newTestNode(t, filepath.Join(base, "a"), 1<<20)
	defer sender.Close()
	recv := newTestNode(t, filepath.Join(base, "b"), 1<<20)
	defer recv.Close()
	src := filepath.Join(base, "empty.txt")
	os.WriteFile(src, nil, 0o644)
	_, invite, _ := sender.CreateOffer(src)
	d, _ := recv.StartDownload(invite, "")
	v := waitState(t, d, StateCompleted, 10*time.Second)
	if st, err := os.Stat(v.FinalPath); err != nil || st.Size() != 0 {
		t.Fatal("empty file not delivered")
	}
}

func TestSanitizeName(t *testing.T) {
	cases := map[string]string{
		"../../Windows/System32/evil.dll": "evil.dll",
		`..\..\boot.ini`:                  "boot.ini",
		"CON.txt":                         "_CON.txt",
		"a<b>c:d.mp4":                     "a_b_c_d.mp4",
		"..":                              "file",
		"  name.  ":                       "name",
		"ছবি.mp4":                         "ছবি.mp4",
	}
	for in, want := range cases {
		if got := SanitizeName(in); got != want {
			t.Errorf("SanitizeName(%q) = %q, want %q", in, got, want)
		}
	}
}

func TestLocalAPIAuth(t *testing.T) {
	n := newTestNode(t, t.TempDir(), 1<<20)
	defer n.Close()
	url := "http://" + n.APIAddr() + "/api/status"
	resp, err := http.Get(url)
	if err != nil {
		t.Fatal(err)
	}
	resp.Body.Close()
	if resp.StatusCode != http.StatusUnauthorized {
		t.Fatalf("no key: got %d", resp.StatusCode)
	}
	req, _ := http.NewRequest("GET", url, nil)
	req.Header.Set("X-GB-Key", n.APIKey())
	resp, err = http.DefaultClient.Do(req)
	if err != nil {
		t.Fatal(err)
	}
	body, _ := io.ReadAll(resp.Body)
	resp.Body.Close()
	if resp.StatusCode != 200 || !bytes.Contains(body, []byte("peer_addr")) {
		t.Fatalf("with key: %d %s", resp.StatusCode, body)
	}
	// DNS-rebinding style Host header is refused even with the key.
	req, _ = http.NewRequest("GET", url, nil)
	req.Host = "evil.example"
	req.Header.Set("X-GB-Key", n.APIKey())
	resp, _ = http.DefaultClient.Do(req)
	resp.Body.Close()
	if resp.StatusCode != http.StatusForbidden {
		t.Fatalf("foreign host: got %d", resp.StatusCode)
	}
}

func TestInviteRoundTrip(t *testing.T) {
	in := Invite{V: 1, Addr: "100.64.0.7:38491", ID: "abc", Token: "tok", Name: "movie.mkv", Size: 300 << 30}
	out, err := ParseInvite(in.Encode())
	if err != nil || !reflect.DeepEqual(out, in) {
		t.Fatalf("round trip: %v %+v", err, out)
	}
	if _, err := ParseInvite("https://example.com"); err == nil {
		t.Fatal("accepted a non-invite")
	}
}
