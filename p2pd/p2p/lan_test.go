package p2p

import (
	"context"
	"encoding/json"
	"net"
	"net/http"
	"net/http/httptest"
	"path/filepath"
	"reflect"
	"strconv"
	"strings"
	"testing"
	"time"
)

// newLANNode has a LAN listener on loopback and, if withWAN, also a
// "GB network" path (a DirectTransport standing in for the tailnet).
func newLANNode(t *testing.T, dataDir string, withWAN bool) *Node {
	t.Helper()
	cfg := Config{
		DataDir:     dataDir,
		DownloadDir: filepath.Join(dataDir, "dl"),
		APIAddr:     "127.0.0.1:0",
		PeerListen:  "127.0.0.1:0",
		LANListen:   "127.0.0.1:0",
		LANHosts:    []string{"127.0.0.1"},
		Parallel:    4,
		ChunkSize:   1 << 20,
		WaitRetry:   200 * time.Millisecond,
		Logf:        t.Logf,
	}
	if withWAN {
		cfg.Transport = &DirectTransport{}
	}
	n, err := NewNode(cfg)
	if err != nil {
		t.Fatal(err)
	}
	if err := n.Start(); err != nil {
		t.Fatal(err)
	}
	return n
}

func TestLANPathIsPreferred(t *testing.T) {
	base := t.TempDir()
	sender := newLANNode(t, filepath.Join(base, "a"), true)
	defer sender.Close()
	recv := newLANNode(t, filepath.Join(base, "b"), true)
	defer recv.Close()

	src, sum := randomFile(t, base, 20<<20+777)
	_, invite, err := sender.CreateOffer(src)
	if err != nil {
		t.Fatal(err)
	}
	inv, err := ParseInvite(invite)
	if err != nil || len(inv.LAN) != 1 || inv.Cert == "" || inv.Addr == "" {
		t.Fatalf("invite should carry LAN and network addresses: %+v %v", inv, err)
	}
	d, err := recv.StartDownload(invite, "")
	if err != nil {
		t.Fatal(err)
	}
	sawLAN := false
	deadline := time.Now().Add(30 * time.Second)
	for time.Now().Before(deadline) {
		v := d.view()
		if v.Route == RouteLAN {
			sawLAN = true
		}
		if v.State == StateCompleted {
			break
		}
		if v.State == StateFailed {
			t.Fatal(v.Error)
		}
		time.Sleep(5 * time.Millisecond)
	}
	v := waitState(t, d, StateCompleted, time.Second)
	if fileSum(t, v.FinalPath) != sum {
		t.Fatal("received file differs")
	}
	if !sawLAN {
		t.Fatal("transfer did not use the LAN path")
	}
}

func TestLANOnlyInvite(t *testing.T) {
	base := t.TempDir()
	sender := newLANNode(t, filepath.Join(base, "a"), false)
	defer sender.Close()
	recv := newLANNode(t, filepath.Join(base, "b"), false)
	defer recv.Close()
	src, sum := randomFile(t, base, 3<<20)
	_, invite, _ := sender.CreateOffer(src)
	if inv, err := ParseInvite(invite); err != nil || inv.Addr != "" || len(inv.WAN) != 0 {
		t.Fatal("no network attached: invite should be LAN only")
	}
	d, err := recv.StartDownload(invite, "")
	if err != nil {
		t.Fatal(err)
	}
	v := waitState(t, d, StateCompleted, 20*time.Second)
	if fileSum(t, v.FinalPath) != sum {
		t.Fatal("received file differs")
	}
}

func TestUnreachableLANOnlyOfferExplainsMissingInternetRoute(t *testing.T) {
	receiver := newLANNode(t, t.TempDir(), false)
	defer receiver.Close()
	invite := Invite{
		Cert: strings.Repeat("01", 32),
		LAN:  []string{"127.0.0.1:0"},
		ID:   "offer",
	}
	_, _, err := receiver.pickRoute(context.Background(), invite)
	if err == nil || !strings.HasPrefix(err.Error(), "LAN-only offer:") {
		t.Fatalf("expected LAN-only reachability error, got %v", err)
	}
}

func TestLANWrongCertificateFallsBack(t *testing.T) {
	base := t.TempDir()
	sender := newLANNode(t, filepath.Join(base, "a"), true)
	defer sender.Close()
	recv := newLANNode(t, filepath.Join(base, "b"), true)
	defer recv.Close()
	src, sum := randomFile(t, base, 2<<20)
	_, invite, _ := sender.CreateOffer(src)
	inv, _ := ParseInvite(invite)
	inv.Cert = strings.Repeat("ab", 32) // someone else's certificate
	d, err := recv.StartDownload(inv.Encode(), "")
	if err != nil {
		t.Fatal(err)
	}
	v := waitState(t, d, StateCompleted, 20*time.Second)
	if fileSum(t, v.FinalPath) != sum {
		t.Fatal("received file differs")
	}

	// Without a network path, an impostor certificate must not be accepted.
	inv.Addr = ""
	d2, err := recv.StartDownload(inv.Encode(), filepath.Join(base, "other"))
	if err != nil {
		t.Fatal(err)
	}
	v2 := waitState(t, d2, StateWaiting, 10*time.Second)
	if !strings.Contains(v2.Error, "peer is not the sender named in the invite") {
		t.Fatalf("unexpected error %q", v2.Error)
	}
}

func TestInviteV2RoundTrip(t *testing.T) {
	in := Invite{V: 2, LAN: []string{"192.168.1.5:38492"}, Cert: strings.Repeat("0f", 32),
		ID: "abc", Token: "tok", Name: "a.mkv", Size: 5 << 30}
	out, err := ParseInvite("Get it: " + in.Encode() + " (GB)")
	if err != nil || !reflect.DeepEqual(out, in) {
		t.Fatalf("round trip: %v %+v", err, out)
	}
	in.LAN, in.Cert = nil, ""
	if _, err := ParseInvite(in.Encode()); err == nil {
		t.Fatal("accepted an invite with no address")
	}
}

// The desktop firewall helper reads the bound port from the local status API.
// Links must carry that same port when the configured port is already in use.
func TestLANInviteUsesBoundFallbackPort(t *testing.T) {
	busy, err := net.Listen("tcp4", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer busy.Close()
	base := t.TempDir()
	sender, err := NewNode(Config{
		DataDir:     filepath.Join(base, "sender"),
		DownloadDir: filepath.Join(base, "sender", "downloads"),
		APIAddr:     "127.0.0.1:0",
		LANListen:   busy.Addr().String(),
		LANHosts:    []string{"127.0.0.1"},
		Logf:        t.Logf,
	})
	if err != nil {
		t.Fatal(err)
	}
	if err := sender.Start(); err != nil {
		t.Fatal(err)
	}
	defer sender.Close()
	receiver := newLANNode(t, filepath.Join(base, "receiver"), false)
	defer receiver.Close()
	file, sum := randomFile(t, base, 96<<10)
	_, link, err := sender.CreateOffer(file)
	if err != nil {
		t.Fatal(err)
	}
	invite, err := ParseInvite(link)
	if err != nil {
		t.Fatal(err)
	}
	status := httptest.NewRecorder()
	sender.apiStatus(status, httptest.NewRequest(http.MethodGet, "/api/status", nil))
	var got struct {
		LAN struct {
			Port  int      `json:"port"`
			Addrs []string `json:"addrs"`
		} `json:"lan"`
	}
	if err := json.Unmarshal(status.Body.Bytes(), &got); err != nil {
		t.Fatal(err)
	}
	addr := net.JoinHostPort("127.0.0.1", strconv.Itoa(got.LAN.Port))
	if got.LAN.Port == 0 || addr == busy.Addr().String() ||
		!reflect.DeepEqual(got.LAN.Addrs, []string{addr}) ||
		!reflect.DeepEqual(invite.LAN, got.LAN.Addrs) {
		t.Fatalf("status and invite must agree on the bound fallback port: %+v, %v", got.LAN, invite.LAN)
	}
	download, err := receiver.StartDownload(link, "")
	if err != nil {
		t.Fatal(err)
	}
	view := waitState(t, download, StateCompleted, 10*time.Second)
	if fileSum(t, view.FinalPath) != sum {
		t.Fatal("received file differs")
	}
}

func TestDirectInternetUsesPinnedTLSAfterLAN(t *testing.T) {
	base := t.TempDir()
	sender := newLANNode(t, filepath.Join(base, "sender"), false)
	defer sender.Close()
	receiver := newLANNode(t, filepath.Join(base, "receiver"), false)
	defer receiver.Close()
	path, _ := randomFile(t, base, 8192)
	_, token, err := sender.CreateOffer(path)
	if err != nil {
		t.Fatal(err)
	}
	invite, err := ParseInvite(token)
	if err != nil {
		t.Fatal(err)
	}
	// Test the routing logic over loopback. The production parser only
	// accepts public addresses as internet candidates.
	invite.WAN = invite.LAN
	chosen, _, err := receiver.pickRoute(context.Background(), invite)
	if err != nil || chosen.kind != RouteLAN {
		t.Fatalf("preferred LAN route: %v, %v", chosen.kind, err)
	}
	invite.LAN = nil
	chosen, manifest, err := receiver.pickRoute(context.Background(), invite)
	if err != nil || chosen.kind != RouteInternet || manifest.Size != 8192 {
		t.Fatalf("direct internet fallback: %v, %v, %v", chosen.kind, manifest, err)
	}
	invite.Cert = strings.Repeat("00", 32)
	if _, _, err := receiver.pickRoute(context.Background(), invite); err == nil {
		t.Fatal("wrong TLS fingerprint accepted on internet path")
	}
}

func TestInternetInviteRejectsPrivateEndpoints(t *testing.T) {
	invite := Invite{V: 2, Cert: strings.Repeat("ab", 32), ID: "offer", Token: "token", Size: 1}
	for _, bad := range []string{"127.0.0.1:38492", "192.168.0.5:38492", "100.64.0.8:38492", "[::1]:38492", "example.org:38492"} {
		invite.WAN = []string{bad}
		if _, err := ParseInvite(invite.Encode()); err == nil {
			t.Errorf("accepted %q as an internet endpoint", bad)
		}
	}
	invite.WAN = []string{"[2001:4860::1]:38492"}
	if _, err := ParseInvite(invite.Encode()); err != nil {
		t.Fatal(err)
	}
}
