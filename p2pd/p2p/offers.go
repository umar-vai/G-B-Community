package p2p

import (
	"crypto/sha256"
	"crypto/subtle"
	"encoding/hex"
	"errors"
	"fmt"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"sync/atomic"
	"time"
)

// Offer is a local file this node agreed to serve to whoever holds Token.
type Offer struct {
	ID        string    `json:"id"`
	Token     string    `json:"token"`
	Path      string    `json:"path"`
	Name      string    `json:"name"`
	Size      int64     `json:"size"`
	ModTime   int64     `json:"mod_time"`
	ChunkSize int64     `json:"chunk_size"`
	Created   time.Time `json:"created"`

	served atomic.Int64
}

// Manifest is what the receiver learns before pulling chunks.
type Manifest struct {
	V         int    `json:"v"`
	ID        string `json:"id"`
	Name      string `json:"name"`
	Size      int64  `json:"size"`
	ChunkSize int64  `json:"chunk_size"`
	Chunks    int64  `json:"chunks"`
	ModTime   int64  `json:"mod_time"`
}

type OfferView struct {
	ID          string    `json:"id"`
	Name        string    `json:"name"`
	Path        string    `json:"path"`
	Size        int64     `json:"size"`
	BytesServed int64     `json:"bytes_served"`
	Created     time.Time `json:"created"`
	Invite      string    `json:"invite"`
}

type offerStore struct {
	mu   sync.RWMutex
	path string
	m    map[string]*Offer
}

func loadOffers(p string) (*offerStore, error) {
	s := &offerStore{path: p, m: map[string]*Offer{}}
	var list []*Offer
	if err := readJSON(p, &list); err != nil && !os.IsNotExist(err) {
		return nil, fmt.Errorf("reading offers: %w", err)
	}
	for _, o := range list {
		s.m[o.ID] = o
	}
	return s, nil
}

func (s *offerStore) saveLocked() error {
	list := make([]*Offer, 0, len(s.m))
	for _, o := range s.m {
		list = append(list, o)
	}
	return writeJSONAtomic(s.path, list)
}

func (s *offerStore) add(o *Offer) error {
	s.mu.Lock()
	defer s.mu.Unlock()
	s.m[o.ID] = o
	return s.saveLocked()
}

func (s *offerStore) get(id string) *Offer {
	s.mu.RLock()
	defer s.mu.RUnlock()
	return s.m[id]
}

func (s *offerStore) remove(id string) bool {
	s.mu.Lock()
	defer s.mu.Unlock()
	if _, ok := s.m[id]; !ok {
		return false
	}
	delete(s.m, id)
	s.saveLocked()
	return true
}

func (s *offerStore) list() []*Offer {
	s.mu.RLock()
	defer s.mu.RUnlock()
	out := make([]*Offer, 0, len(s.m))
	for _, o := range s.m {
		out = append(out, o)
	}
	return out
}

// CreateOffer starts serving a file and returns the invite to send to the
// receiver (normally inside a Telegram message).
func (n *Node) CreateOffer(path string) (*Offer, string, error) {
	abs, err := filepath.Abs(path)
	if err != nil {
		return nil, "", err
	}
	st, err := os.Stat(abs)
	if err != nil {
		return nil, "", err
	}
	if !st.Mode().IsRegular() {
		return nil, "", errors.New("only regular files can be sent")
	}
	o := &Offer{
		ID:        randID(8),
		Token:     randID(24),
		Path:      abs,
		Name:      filepath.Base(abs),
		Size:      st.Size(),
		ModTime:   st.ModTime().UnixNano(),
		ChunkSize: n.cfg.ChunkSize,
		Created:   time.Now().UTC(),
	}
	if err := n.offers.add(o); err != nil {
		return nil, "", err
	}
	return o, n.inviteFor(o), nil
}

func (n *Node) inviteFor(o *Offer) string {
	inv := Invite{V: 2, Addr: n.PeerAddr(), ID: o.ID, Token: o.Token, Name: o.Name, Size: o.Size}
	inv.LAN, inv.WAN = n.lanAddrs(), n.publicAddrs()
	if len(inv.LAN)+len(inv.WAN) > 0 {
		inv.Cert = n.lanFP
		inv.Reverse = true
	}
	return inv.Encode()
}

func (n *Node) offerView(o *Offer) OfferView {
	return OfferView{ID: o.ID, Name: o.Name, Path: o.Path, Size: o.Size,
		BytesServed: o.served.Load(), Created: o.Created, Invite: n.inviteFor(o)}
}

// ---- peer-facing HTTP server (reachable over the tailnet) ----

const chunkHashTrailer = "X-Chunk-Sha256"

var bufPool = sync.Pool{New: func() any { b := make([]byte, 1<<20); return &b }}

func (n *Node) peerHandler() http.Handler {
	mux := http.NewServeMux()
	mux.HandleFunc("GET /v1/t/{id}/manifest", n.handleManifest)
	mux.HandleFunc("GET /v1/t/{id}/chunk/{n}", n.handleChunk)
	// Log every manifest request and every refused request, so "nothing is
	// happening" can be told apart from "the peer was turned away". Successful
	// chunk requests are not logged (there are hundreds per transfer).
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		sw := &statusWriter{ResponseWriter: w, code: http.StatusOK}
		mux.ServeHTTP(sw, r)
		if sw.code != http.StatusOK || strings.HasSuffix(r.URL.Path, "/manifest") {
			n.logf("peer %s %s %s -> %d", r.RemoteAddr, r.Method, r.URL.Path, sw.code)
		}
	})
}

type statusWriter struct {
	http.ResponseWriter
	code int
}

func (s *statusWriter) WriteHeader(code int) {
	s.code = code
	s.ResponseWriter.WriteHeader(code)
}

// Flush keeps streaming responses streaming through the wrapper.
func (s *statusWriter) Flush() {
	if f, ok := s.ResponseWriter.(http.Flusher); ok {
		f.Flush()
	}
}

func (n *Node) authOffer(w http.ResponseWriter, r *http.Request) *Offer {
	o := n.offers.get(r.PathValue("id"))
	tok, _ := strings.CutPrefix(r.Header.Get("Authorization"), "Bearer ")
	if o == nil || subtle.ConstantTimeCompare([]byte(tok), []byte(o.Token)) != 1 {
		// Same answer for "no such offer" and "wrong token".
		http.Error(w, "unknown transfer", http.StatusNotFound)
		return nil
	}
	return o
}

// openUnchanged opens the offered file and refuses if it was modified after
// the offer, because chunks from two versions must never be mixed.
func openUnchanged(o *Offer) (*os.File, int, error) {
	f, err := os.Open(o.Path)
	if err != nil {
		return nil, http.StatusGone, errors.New("sender no longer has this file")
	}
	st, err := f.Stat()
	if err != nil || st.Size() != o.Size || st.ModTime().UnixNano() != o.ModTime {
		f.Close()
		return nil, http.StatusConflict, errors.New("file changed on the sender after it was offered")
	}
	return f, 0, nil
}

func (n *Node) handleManifest(w http.ResponseWriter, r *http.Request) {
	o := n.authOffer(w, r)
	if o == nil {
		return
	}
	f, code, err := openUnchanged(o)
	if err != nil {
		http.Error(w, err.Error(), code)
		return
	}
	f.Close()
	writeJSON(w, http.StatusOK, Manifest{V: 1, ID: o.ID, Name: o.Name, Size: o.Size,
		ChunkSize: o.ChunkSize, Chunks: numChunks(o.Size, o.ChunkSize), ModTime: o.ModTime})
}

func (n *Node) handleChunk(w http.ResponseWriter, r *http.Request) {
	o := n.authOffer(w, r)
	if o == nil {
		return
	}
	idx, err := strconv.ParseInt(r.PathValue("n"), 10, 64)
	if err != nil || idx < 0 || idx >= numChunks(o.Size, o.ChunkSize) {
		http.Error(w, "bad chunk index", http.StatusBadRequest)
		return
	}
	f, code, err := openUnchanged(o)
	if err != nil {
		http.Error(w, err.Error(), code)
		return
	}
	defer f.Close()
	if delay := time.Duration(n.chunkDelay.Load()); delay > 0 {
		time.Sleep(delay)
	}
	off := idx * o.ChunkSize
	length := min(o.ChunkSize, o.Size-off)

	// The hash goes in a trailer so the chunk streams without buffering.
	w.Header().Set("Trailer", chunkHashTrailer)
	w.Header().Set("Content-Type", "application/octet-stream")
	w.Header().Set("X-Chunk-Length", strconv.FormatInt(length, 10))
	h := sha256.New()
	buf := bufPool.Get().(*[]byte)
	defer bufPool.Put(buf)
	// Count bytes as they leave, so the sender sees live progress even when
	// a 16 MiB chunk takes minutes over a slow relay. (Retried chunks are
	// counted again: this is "bytes sent", not "bytes delivered".)
	out := io.MultiWriter(w, servedCounter{o})
	written, err := io.CopyBuffer(out, io.TeeReader(io.NewSectionReader(f, off, length), h), *buf)
	if err != nil || written != length {
		return // no trailer: the receiver treats the chunk as failed and retries
	}
	w.Header().Set(chunkHashTrailer, hex.EncodeToString(h.Sum(nil)))
}

type servedCounter struct{ o *Offer }

func (c servedCounter) Write(b []byte) (int, error) {
	c.o.served.Add(int64(len(b)))
	return len(b), nil
}
