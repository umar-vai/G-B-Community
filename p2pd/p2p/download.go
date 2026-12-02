package p2p

import (
	"context"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"sync/atomic"
	"time"
)

// PartSuffix marks a file that is still being received.
const PartSuffix = ".gbpart"

type DownloadState string

const (
	StateQueued    DownloadState = "queued"
	StateRunning   DownloadState = "running"
	StateWaiting   DownloadState = "waiting" // peer unreachable; retried automatically
	StatePaused    DownloadState = "paused"
	StateCompleted DownloadState = "completed"
	StateFailed    DownloadState = "failed"
)

// Download is one incoming transfer. Done is a bitset of verified chunks,
// persisted so a transfer survives app restarts and reboots.
type Download struct {
	ID        string        `json:"id"`
	Invite    Invite        `json:"invite"`
	Dir       string        `json:"dir"`
	PartPath  string        `json:"part_path"`
	FinalPath string        `json:"final_path,omitempty"`
	Size      int64         `json:"size"`
	ChunkSize int64         `json:"chunk_size"`
	Chunks    int64         `json:"chunks"`
	Done      []byte        `json:"done"`
	State     DownloadState `json:"state"`
	Error     string        `json:"error,omitempty"`
	Created   time.Time     `json:"created"`
	Finished  *time.Time    `json:"finished,omitempty"`

	mu        sync.Mutex
	cancel    context.CancelFunc
	pausing   bool
	deleted   bool
	committed atomic.Int64    // bytes in verified chunks
	inflight  atomic.Int64    // bytes received for chunks not yet verified
	speed     float64         // bytes/s, smoothed
	route     string          // how the current attempt reaches the sender
	reverse   *reverseAttempt // in-memory ticket prepared after explicit acceptance
}

type DownloadView struct {
	ID              string        `json:"id"`
	Name            string        `json:"name"`
	State           DownloadState `json:"state"`
	Error           string        `json:"error,omitempty"`
	Size            int64         `json:"size"`
	Received        int64         `json:"received"`
	Progress        float64       `json:"progress"`
	Speed           float64       `json:"speed"`
	ETA             float64       `json:"eta_seconds"`
	Peer            string        `json:"peer"`
	Route           string        `json:"route,omitempty"` // lan, internet or direct while running
	InviteID        string        `json:"invite_id"`
	InviteTokenHash string        `json:"invite_token_hash"`
	Dir             string        `json:"dir"`
	FinalPath       string        `json:"final_path,omitempty"`
	Created         time.Time     `json:"created"`
}

func (d *Download) isDone(i int64) bool { return d.Done[i/8]&(1<<(i%8)) != 0 }
func (d *Download) setDone(i int64)     { d.Done[i/8] |= 1 << (i % 8) }

func (d *Download) chunkLen(i int64) int64 { return min(d.ChunkSize, d.Size-i*d.ChunkSize) }

func (d *Download) recount() {
	var c int64
	for i := int64(0); i < d.Chunks; i++ {
		if d.isDone(i) {
			c += d.chunkLen(i)
		}
	}
	d.committed.Store(c)
}

func (d *Download) view() DownloadView {
	d.mu.Lock()
	defer d.mu.Unlock()
	recv := min(d.committed.Load()+d.inflight.Load(), d.Size)
	if d.State == StateCompleted {
		recv = d.Size
	}
	tokenHash := sha256.Sum256([]byte(d.Invite.Token))
	v := DownloadView{InviteTokenHash: hex.EncodeToString(tokenHash[:]), ID: d.ID, Name: d.Invite.Name, State: d.State, Error: d.Error, Size: d.Size,
		Received: recv, Peer: peerLabel(d.Invite), Route: d.route, InviteID: d.Invite.ID, Dir: d.Dir, FinalPath: d.FinalPath, Created: d.Created}
	if d.Size > 0 {
		v.Progress = float64(recv) / float64(d.Size)
	} else if d.State == StateCompleted {
		v.Progress = 1
	}
	if d.State == StateRunning {
		v.Speed = d.speed
		if d.speed > 1 {
			v.ETA = float64(d.Size-recv) / d.speed
		}
	}
	return v
}

// ---- store ----

type downloadStore struct {
	mu     sync.Mutex
	saveMu sync.Mutex // one writer of downloads.json at a time
	path   string
	m      map[string]*Download
	order  []string
}

func loadDownloads(p string) (*downloadStore, error) {
	s := &downloadStore{path: p, m: map[string]*Download{}}
	var list []*Download
	if err := readJSON(p, &list); err != nil && !os.IsNotExist(err) {
		return nil, fmt.Errorf("reading downloads: %w", err)
	}
	for _, d := range list {
		if d.Chunks > 0 && int64(len(d.Done)) != (d.Chunks+7)/8 {
			d.Done = make([]byte, (d.Chunks+7)/8) // corrupt bitmap: start over safely
		}
		d.recount()
		s.m[d.ID] = d
		s.order = append(s.order, d.ID)
	}
	return s, nil
}

func (s *downloadStore) save() error {
	s.saveMu.Lock()
	defer s.saveMu.Unlock()
	s.mu.Lock()
	list := make([]*Download, 0, len(s.order))
	for _, id := range s.order {
		list = append(list, s.m[id])
	}
	s.mu.Unlock()
	// Snapshot each download under its own lock.
	snaps := make([]json.RawMessage, 0, len(list))
	for _, d := range list {
		d.mu.Lock()
		data, err := json.Marshal(d)
		d.mu.Unlock()
		if err != nil {
			return err
		}
		snaps = append(snaps, data)
	}
	return writeJSONAtomic(s.path, snaps)
}

func (s *downloadStore) add(d *Download) {
	s.mu.Lock()
	s.m[d.ID] = d
	s.order = append(s.order, d.ID)
	s.mu.Unlock()
}

func (s *downloadStore) get(id string) *Download {
	s.mu.Lock()
	defer s.mu.Unlock()
	return s.m[id]
}

func (s *downloadStore) remove(id string) {
	s.mu.Lock()
	defer s.mu.Unlock()
	delete(s.m, id)
	for i, x := range s.order {
		if x == id {
			s.order = append(s.order[:i], s.order[i+1:]...)
			break
		}
	}
}

func (s *downloadStore) all() []*Download {
	s.mu.Lock()
	defer s.mu.Unlock()
	out := make([]*Download, 0, len(s.order))
	for _, id := range s.order {
		out = append(out, s.m[id])
	}
	return out
}

// ---- control ----

// StartDownload accepts an invite. Accepting the same invite twice resumes
// the existing transfer instead of starting a second copy.
func (n *Node) StartDownload(invite, dir string) (*Download, error) {
	return n.startDownload(invite, dir, nil)
}

func (n *Node) startDownload(invite, dir string, prepare func(*Download)) (*Download, error) {
	inv, err := ParseInvite(invite)
	if err != nil {
		return nil, err
	}
	if dir == "" {
		dir = n.cfg.DownloadDir
	}
	dir, err = filepath.Abs(dir)
	if err != nil {
		return nil, err
	}
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return nil, err
	}
	n.downloadStartMu.Lock()
	defer n.downloadStartMu.Unlock()
	for _, d := range n.dl.all() {
		d.mu.Lock()
		matches := d.Invite.ID == inv.ID && d.Invite.Token == inv.Token && d.State != StateCompleted
		d.mu.Unlock()
		if !matches {
			continue
		}
		if strings.EqualFold(filepath.Clean(d.Dir), filepath.Clean(dir)) {
			if prepare != nil {
				prepare(d)
			}
			n.Resume(d.ID)
			return d, nil
		}
		// Same invite, different folder (e.g. the first disk was full).
		// Nothing verified yet: drop the old attempt and start over there.
		// Otherwise refuse, so verified data is never silently thrown away.
		if d.committed.Load() > 0 {
			return nil, fmt.Errorf("this file is already being received into %s (%d bytes so far); remove that download first (p2pd rm %s)", d.Dir, d.committed.Load(), d.ID)
		}
		n.Remove(d.ID, true)
	}
	d := &Download{
		ID:       randID(8),
		Invite:   inv,
		Dir:      dir,
		PartPath: uniquePath(dir, SanitizeName(inv.Name)) + PartSuffix,
		Size:     inv.Size,
		State:    StateQueued,
		Created:  time.Now().UTC(),
	}
	// Reserve the name right away so two downloads never share a part file.
	if f, err := os.OpenFile(d.PartPath, os.O_CREATE|os.O_EXCL|os.O_WRONLY, 0o644); err != nil {
		return nil, err
	} else {
		f.Close()
	}
	n.dl.add(d)
	n.dl.save()
	if prepare != nil {
		prepare(d)
	}
	n.launch(d)
	return d, nil
}

func (n *Node) Pause(id string) error {
	d := n.dl.get(id)
	if d == nil {
		return errNotFound
	}
	d.mu.Lock()
	switch d.State {
	case StateRunning:
		d.pausing = true
		d.cancel()
	case StateQueued, StateWaiting, StateFailed:
		d.State = StatePaused
	}
	d.mu.Unlock()
	return n.dl.save()
}

func (n *Node) Resume(id string) error {
	d := n.dl.get(id)
	if d == nil {
		return errNotFound
	}
	d.mu.Lock()
	ok := d.State == StatePaused || d.State == StateFailed || d.State == StateWaiting || d.State == StateQueued
	if ok {
		d.State = StateQueued
		d.Error = ""
	}
	d.mu.Unlock()
	if ok {
		n.launch(d)
	}
	return nil
}

// Remove forgets a download. With deleteFile it also removes the partial or
// finished file from disk.
func (n *Node) Remove(id string, deleteFile bool) error {
	d := n.dl.get(id)
	if d == nil {
		return errNotFound
	}
	d.mu.Lock()
	d.deleted = true
	if d.cancel != nil {
		d.cancel()
	}
	d.mu.Unlock()
	n.waitIdle(d)
	n.dl.remove(id)
	if deleteFile {
		os.Remove(d.PartPath)
		if d.FinalPath != "" {
			os.Remove(d.FinalPath)
		}
	} else if d.State != StateCompleted {
		os.Remove(d.PartPath)
	}
	return n.dl.save()
}

func (n *Node) waitIdle(d *Download) {
	for i := 0; i < 600; i++ {
		d.mu.Lock()
		idle := d.cancel == nil
		d.mu.Unlock()
		if idle {
			return
		}
		time.Sleep(10 * time.Millisecond)
	}
}

var errNotFound = errors.New("not found")

// permanentError means retrying cannot help (wrong token, file changed...).
type permanentError struct{ error }

func (n *Node) launch(d *Download) {
	if n.closing.Load() {
		return
	}
	n.wg.Add(1)
	go func() {
		defer n.wg.Done()
		n.runDownload(d)
	}()
}

const waitRetry = 30 * time.Second

func (n *Node) runDownload(d *Download) {
	ctx, cancel := context.WithCancel(n.ctx)
	d.mu.Lock()
	if d.cancel != nil || d.deleted || d.State == StateCompleted || d.State == StatePaused {
		d.mu.Unlock()
		cancel()
		return
	}
	d.cancel = cancel
	d.State = StateRunning
	d.Error = ""
	d.pausing = false
	d.mu.Unlock()
	n.dl.save()

	err := n.fetch(ctx, d)
	cancel()

	d.mu.Lock()
	d.cancel = nil
	d.speed = 0
	d.route = ""
	d.inflight.Store(0)
	retry := false
	switch {
	case d.deleted:
	case err == nil:
		d.State = StateCompleted
		t := time.Now().UTC()
		d.Finished = &t
	case d.pausing:
		d.State = StatePaused
	case n.closing.Load():
		d.State = StateQueued // resumes on next start
	default:
		var pe permanentError
		if errors.As(err, &pe) {
			d.State = StateFailed
		} else {
			d.State = StateWaiting
			retry = true
		}
		d.Error = err.Error()
	}
	deleted := d.deleted
	d.mu.Unlock()
	if !deleted {
		n.dl.save()
	}
	if retry {
		n.logf("download %s waiting: %v", d.ID, err)
		time.AfterFunc(n.cfg.WaitRetry, func() {
			d.mu.Lock()
			again := d.State == StateWaiting && !d.deleted
			d.mu.Unlock()
			if again {
				n.launch(d)
			}
		})
	}
}

func (n *Node) peerRequest(ctx context.Context, rt route, inv Invite, path string) (*http.Response, error) {
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, rt.base+path, nil)
	if err != nil {
		return nil, err
	}
	req.Header.Set("Authorization", "Bearer "+inv.Token)
	resp, err := rt.client.Do(req)
	if err != nil {
		return nil, err
	}
	if resp.StatusCode != http.StatusOK {
		msg, _ := io.ReadAll(io.LimitReader(resp.Body, 512))
		resp.Body.Close()
		e := fmt.Errorf("sender answered %d: %s", resp.StatusCode, bytesTrim(msg))
		switch resp.StatusCode {
		case http.StatusNotFound, http.StatusGone, http.StatusConflict, http.StatusBadRequest, http.StatusUnauthorized, http.StatusForbidden:
			return nil, permanentError{e}
		}
		return nil, e
	}
	return resp, nil
}

func (n *Node) getManifest(ctx context.Context, rt route, inv Invite) (*Manifest, error) {
	resp, err := n.peerRequest(ctx, rt, inv, "/v1/t/"+inv.ID+"/manifest")
	if err != nil {
		return nil, err
	}
	defer resp.Body.Close()
	var m Manifest
	if err := json.NewDecoder(io.LimitReader(resp.Body, 1<<16)).Decode(&m); err != nil {
		return nil, fmt.Errorf("reading manifest: %w", err)
	}
	if m.V != 1 || m.ChunkSize <= 0 || m.Size != inv.Size || m.Chunks != numChunks(m.Size, m.ChunkSize) {
		return nil, permanentError{errors.New("sender sent an invalid manifest")}
	}
	return &m, nil
}

// pickRoute prefers the LAN, then tries a direct internet endpoint.
func (n *Node) pickRoute(ctx context.Context, inv Invite) (route, *Manifest, error) {
	rt, m, lanErr := n.probeLAN(ctx, inv)
	if lanErr == nil {
		return rt, m, nil
	}
	var pe permanentError
	if errors.As(lanErr, &pe) {
		return route{}, nil, lanErr
	}
	if len(inv.WAN) > 0 {
		rt, m, err := n.probeTLS(ctx, inv, inv.WAN, RouteInternet, 5*time.Second)
		if err == nil || errors.As(err, &pe) {
			return rt, m, err
		}
		return route{}, nil, fmt.Errorf("the sender is not directly reachable over the internet; the firewall or router may be blocking the connection: %w", err)
	}
	if inv.Addr == "" {
		if inv.Reverse {
			return route{}, nil, fmt.Errorf("sender has no reachable internet address. Retry in the chat from a PC that can receive a direct internet connection: %w", lanErr)
		}
		return route{}, nil, fmt.Errorf("LAN-only offer: the sender has no direct internet endpoint. Use the same Wi-Fi/LAN and ask for a fresh offer if the sender changed networks: %w", lanErr)
	}
	rt, err := n.wanRoute(inv)
	if err != nil {
		return route{}, nil, err
	}
	m, err = n.getManifest(ctx, rt, inv)
	if err != nil {
		return route{}, nil, err
	}
	return rt, m, nil
}

func peerLabel(inv Invite) string {
	if inv.Addr != "" {
		return inv.Addr
	}
	if len(inv.LAN) > 0 {
		return inv.LAN[0]
	}
	return ""
}

func bytesTrim(b []byte) string {
	s := string(b)
	for len(s) > 0 && (s[len(s)-1] == '\n' || s[len(s)-1] == '\r') {
		s = s[:len(s)-1]
	}
	return s
}

func (n *Node) fetch(ctx context.Context, d *Download) error {
	rt, mp, err := n.pickRoute(ctx, d.Invite)
	if err != nil {
		var pe permanentError
		if errors.As(err, &pe) || ctx.Err() != nil {
			return err
		}
		d.mu.Lock()
		pending := d.reverse
		d.mu.Unlock()
		if pending == nil || time.Now().Unix() >= pending.ticket.Until {
			return err
		}
		var closeRoute func()
		rt, mp, closeRoute, err = n.receiveReverse(ctx, d)
		if err != nil {
			return err
		}
		defer closeRoute()
	}
	m := *mp
	d.mu.Lock()
	d.route = rt.kind
	d.mu.Unlock()
	n.logf("download %s: receiving over %s (%s)", d.ID, rt.kind, rt.base)

	d.mu.Lock()
	if d.Done == nil {
		d.ChunkSize, d.Chunks = m.ChunkSize, m.Chunks
		d.Done = make([]byte, (m.Chunks+7)/8)
	} else if d.ChunkSize != m.ChunkSize || d.Chunks != m.Chunks {
		d.mu.Unlock()
		return permanentError{errors.New("the offered file changed; ask the sender for a new invite")}
	}
	var todo []int64
	for i := int64(0); i < d.Chunks; i++ {
		if !d.isDone(i) {
			todo = append(todo, i)
		}
	}
	d.mu.Unlock()

	f, err := os.OpenFile(d.PartPath, os.O_RDWR|os.O_CREATE, 0o644)
	if err != nil {
		return permanentError{err}
	}
	closed := false
	defer func() {
		if !closed {
			f.Close()
		}
	}()
	if st, err := f.Stat(); err != nil {
		return permanentError{err}
	} else if st.Size() != d.Size {
		if err := f.Truncate(d.Size); err != nil {
			return permanentError{fmt.Errorf("could not reserve %d bytes in %s (is the disk full? choose another folder): %w", d.Size, d.Dir, err)}
		}
	}

	if len(todo) > 0 {
		if err := n.pullChunks(ctx, rt, d, f, todo); err != nil {
			return err
		}
	}

	if err := f.Sync(); err != nil {
		return permanentError{err}
	}
	f.Close()
	closed = true
	final := uniquePathExcept(d.Dir, SanitizeName(d.Invite.Name), d.PartPath)
	if err := os.Rename(d.PartPath, final); err != nil {
		return permanentError{err}
	}
	d.mu.Lock()
	d.FinalPath = final
	d.mu.Unlock()
	return nil
}

// uniquePathExcept is uniquePath, but our own part file does not count as taken.
func uniquePathExcept(dir, name, ownPart string) string {
	p := filepath.Join(dir, name)
	if !exists(p) && (p+PartSuffix == ownPart || !exists(p+PartSuffix)) {
		return p
	}
	return uniquePath(dir, name)
}

func (n *Node) pullChunks(parent context.Context, rt route, d *Download, f *os.File, todo []int64) error {
	ctx, cancel := context.WithCancelCause(parent)
	defer cancel(nil)

	jobs := make(chan int64)
	go func() {
		defer close(jobs)
		for _, i := range todo {
			select {
			case jobs <- i:
			case <-ctx.Done():
				return
			}
		}
	}()

	// Progress + periodic checkpoint of the verified-chunk bitmap.
	tickDone := make(chan struct{})
	go func() {
		defer close(tickDone)
		t := time.NewTicker(time.Second)
		defer t.Stop()
		last, lastT := d.committed.Load()+d.inflight.Load(), time.Now()
		ticks := 0
		for {
			select {
			case <-ctx.Done():
				return
			case now := <-t.C:
				cur := d.committed.Load() + d.inflight.Load()
				inst := float64(cur-last) / now.Sub(lastT).Seconds()
				last, lastT = cur, now
				d.mu.Lock()
				if d.speed == 0 {
					d.speed = inst
				} else {
					d.speed = 0.7*d.speed + 0.3*inst
				}
				d.mu.Unlock()
				if ticks++; ticks%5 == 0 {
					f.Sync() // data first, then the bitmap that claims it
					n.dl.save()
				}
			}
		}
	}()

	var wg sync.WaitGroup
	workers := min(n.cfg.Parallel, len(todo))
	for w := 0; w < workers; w++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			for i := range jobs {
				if err := n.chunkWithRetry(ctx, rt, d, f, i); err != nil {
					cancel(err)
					return
				}
			}
		}()
	}
	wg.Wait()
	cause := context.Cause(ctx) // read before we cancel it ourselves
	cancel(nil)
	<-tickDone
	if err := parent.Err(); err != nil {
		return err // pause / shutdown
	}
	if cause != nil && !errors.Is(cause, context.Canceled) {
		return cause
	}
	d.mu.Lock()
	defer d.mu.Unlock()
	for _, i := range todo {
		if !d.isDone(i) {
			return fmt.Errorf("chunk %d still missing", i)
		}
	}
	return nil
}

func (n *Node) chunkWithRetry(ctx context.Context, rt route, d *Download, f *os.File, i int64) error {
	var err error
	backoff := 500 * time.Millisecond
	for attempt := 0; attempt < 5; attempt++ {
		if err = n.fetchChunk(ctx, rt, d, f, i); err == nil || ctx.Err() != nil {
			return err
		}
		var pe permanentError
		if errors.As(err, &pe) {
			return err
		}
		select {
		case <-time.After(backoff):
		case <-ctx.Done():
			return ctx.Err()
		}
		backoff *= 2
	}
	return fmt.Errorf("chunk %d: %w", i, err)
}

type progressWriter struct{ d *Download }

func (p progressWriter) Write(b []byte) (int, error) {
	p.d.inflight.Add(int64(len(b)))
	return len(b), nil
}

func (n *Node) fetchChunk(ctx context.Context, rt route, d *Download, f *os.File, i int64) error {
	resp, err := n.peerRequest(ctx, rt, d.Invite, "/v1/t/"+d.Invite.ID+"/chunk/"+strconv.FormatInt(i, 10))
	if err != nil {
		return err
	}
	defer resp.Body.Close()
	length := d.chunkLen(i)
	h := sha256.New()
	buf := bufPool.Get().(*[]byte)
	defer bufPool.Put(buf)
	w := io.MultiWriter(io.NewOffsetWriter(f, i*d.ChunkSize), h, progressWriter{d})
	got, err := io.CopyBuffer(w, io.LimitReader(resp.Body, length), *buf)
	defer d.inflight.Add(-got)
	if err != nil {
		var pe *os.PathError
		if errors.As(err, &pe) {
			return permanentError{fmt.Errorf("writing to disk: %w", err)}
		}
		return err
	}
	if got != length {
		return fmt.Errorf("chunk %d cut short (%d of %d bytes)", i, got, length)
	}
	// Reading to EOF makes the trailer available.
	if extra, _ := io.Copy(io.Discard, io.LimitReader(resp.Body, 1)); extra != 0 {
		return permanentError{fmt.Errorf("chunk %d longer than announced", i)}
	}
	want := resp.Trailer.Get(chunkHashTrailer)
	if want == "" {
		return fmt.Errorf("chunk %d arrived without its checksum", i)
	}
	if want != hex.EncodeToString(h.Sum(nil)) {
		return fmt.Errorf("chunk %d failed verification", i)
	}
	d.mu.Lock()
	d.setDone(i)
	d.mu.Unlock()
	d.committed.Add(length)
	return nil
}

func newPeerClient(tr Transport) *http.Client {
	return &http.Client{Transport: &http.Transport{
		DialContext: func(ctx context.Context, network, addr string) (net.Conn, error) {
			return tr.DialContext(ctx, network, addr)
		},
		MaxIdleConnsPerHost:   64,
		IdleConnTimeout:       90 * time.Second,
		ResponseHeaderTimeout: 60 * time.Second,
		DisableCompression:    true,
		WriteBufferSize:       256 << 10,
		ReadBufferSize:        256 << 10,
	}}
}
