package p2p

import (
	"context"
	"crypto/subtle"
	"encoding/json"
	"errors"
	"io"
	"net"
	"net/http"
	"sort"
	"time"
)

// Local control API used by the GB desktop client and the CLI.
//
// Security: loopback only; every request needs the X-GB-Key header (random
// per run, stored in api.json readable only by this user). A custom header
// forces a CORS preflight we never answer, so web pages cannot call it, and
// the Host check blocks DNS-rebinding.
func (n *Node) apiHandler() http.Handler {
	mux := http.NewServeMux()
	mux.HandleFunc("GET /api/status", n.apiStatus)
	mux.HandleFunc("POST /api/ping", n.apiPing)
	mux.HandleFunc("GET /api/offers", n.apiListOffers)
	mux.HandleFunc("POST /api/offers", n.apiCreateOffer)
	mux.HandleFunc("DELETE /api/offers/{id}", n.apiDeleteOffer)
	mux.HandleFunc("GET /api/downloads", n.apiListDownloads)
	mux.HandleFunc("POST /api/downloads", n.apiStartDownload)
	mux.HandleFunc("POST /api/reverse/connect", n.apiReverseConnect)
	mux.HandleFunc("POST /api/direct/router", n.apiMapRouter)
	mux.HandleFunc("GET /api/downloads/{id}", n.apiGetDownload)
	mux.HandleFunc("POST /api/downloads/{id}/pause", n.apiPause)
	mux.HandleFunc("POST /api/downloads/{id}/resume", n.apiResume)
	mux.HandleFunc("DELETE /api/downloads/{id}", n.apiDeleteDownload)
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		host, _, err := net.SplitHostPort(r.Host)
		if err != nil {
			host = r.Host
		}
		if host != "127.0.0.1" && host != "localhost" && host != "::1" {
			http.Error(w, "forbidden host", http.StatusForbidden)
			return
		}
		if subtle.ConstantTimeCompare([]byte(r.Header.Get("X-GB-Key")), []byte(n.apiKey)) != 1 {
			writeJSON(w, http.StatusUnauthorized, apiError{"missing or wrong X-GB-Key"})
			return
		}
		r.Body = http.MaxBytesReader(w, r.Body, 1<<20)
		mux.ServeHTTP(w, r)
	})
}

type apiError struct {
	Error string `json:"error"`
}

func writeJSON(w http.ResponseWriter, code int, v any) {
	w.Header().Set("Content-Type", "application/json; charset=utf-8")
	w.WriteHeader(code)
	json.NewEncoder(w).Encode(v)
}

func decode(r *http.Request, v any) error {
	if err := json.NewDecoder(r.Body).Decode(v); err != nil && !errors.Is(err, io.EOF) {
		return err
	}
	return nil
}

func (n *Node) apiStatus(w http.ResponseWriter, r *http.Request) {
	n.wanMu.RLock()
	wan, state, detail := n.wan, n.netState, n.netDetail
	n.wanMu.RUnlock()
	network := map[string]any{"state": state}
	if detail != "" {
		if state == "needs_login" {
			network["login_url"] = detail
		} else {
			network["error"] = detail
		}
	}
	if sr, ok := wan.(statusReporter); ok {
		if st, err := sr.Status(r.Context()); err == nil {
			network["tailnet"] = st
		} else {
			network["error"] = err.Error()
		}
	} else if _, ok := wan.(*DirectTransport); ok {
		network["mode"] = "direct"
	}
	out := map[string]any{
		"direct_internet": len(n.publicAddrs()) > 0,
		"router_mapped":   n.mappedEndpoint().IsValid(),
		"peer_addr":       n.PeerAddr(),
		"lan":             map[string]any{"enabled": n.lanLn != nil, "addrs": n.lanAddrs(), "port": n.lanPort},
		"network":         network,
		"download_dir":    n.cfg.DownloadDir,
		"offers":          len(n.offers.list()),
		"downloads":       len(n.dl.all()),
		"version":         Version,
	}
	writeJSON(w, http.StatusOK, out)
}

func (n *Node) apiPing(w http.ResponseWriter, r *http.Request) {
	var req struct {
		Peer string `json:"peer"`
	}
	if err := decode(r, &req); err != nil || req.Peer == "" {
		writeJSON(w, http.StatusBadRequest, apiError{"body must be {\"peer\": \"name or IP\"}"})
		return
	}
	n.wanMu.RLock()
	wan := n.wan
	n.wanMu.RUnlock()
	p, ok := wan.(pinger)
	if !ok {
		writeJSON(w, http.StatusConflict, apiError{"the internet path is not connected (start with -tailscale or -control-url and sign in)"})
		return
	}
	ctx, cancel := context.WithTimeout(r.Context(), 5*time.Second)
	defer cancel()
	res, err := p.Ping(ctx, req.Peer)
	if err != nil {
		writeJSON(w, http.StatusBadRequest, apiError{err.Error()})
		return
	}
	writeJSON(w, http.StatusOK, res)
}

func (n *Node) apiListOffers(w http.ResponseWriter, r *http.Request) {
	list := n.offers.list()
	sort.Slice(list, func(i, j int) bool { return list[i].Created.After(list[j].Created) })
	out := make([]OfferView, 0, len(list))
	for _, o := range list {
		out = append(out, n.offerView(o))
	}
	writeJSON(w, http.StatusOK, out)
}

func (n *Node) apiCreateOffer(w http.ResponseWriter, r *http.Request) {
	var req struct {
		Path string `json:"path"`
	}
	if err := decode(r, &req); err != nil || req.Path == "" {
		writeJSON(w, http.StatusBadRequest, apiError{"body must be {\"path\": \"...\"}"})
		return
	}
	o, _, err := n.CreateOffer(req.Path)
	if err != nil {
		writeJSON(w, http.StatusBadRequest, apiError{err.Error()})
		return
	}
	writeJSON(w, http.StatusCreated, n.offerView(o))
}

func (n *Node) apiDeleteOffer(w http.ResponseWriter, r *http.Request) {
	if !n.offers.remove(r.PathValue("id")) {
		writeJSON(w, http.StatusNotFound, apiError{"no such offer"})
		return
	}
	w.WriteHeader(http.StatusNoContent)
}

func (n *Node) apiListDownloads(w http.ResponseWriter, r *http.Request) {
	all := n.dl.all()
	out := make([]DownloadView, 0, len(all))
	for i := len(all) - 1; i >= 0; i-- {
		out = append(out, all[i].view())
	}
	writeJSON(w, http.StatusOK, out)
}

func (n *Node) apiStartDownload(w http.ResponseWriter, r *http.Request) {
	var req struct {
		Invite  string `json:"invite"`
		Dir     string `json:"dir"`
		Reverse bool   `json:"reverse"`
	}
	if err := decode(r, &req); err != nil || req.Invite == "" {
		writeJSON(w, http.StatusBadRequest, apiError{"body must be {\"invite\": \"gb://transfer/...\", \"dir\": optional}"})
		return
	}
	var signal string
	var prepare func(*Download)
	if req.Reverse {
		prepare = func(d *Download) { signal = n.prepareReverse(d, n.publicAddrs()) }
	}
	d, err := n.startDownload(req.Invite, req.Dir, prepare)
	if err != nil {
		writeJSON(w, http.StatusBadRequest, apiError{err.Error()})
		return
	}
	writeJSON(w, http.StatusCreated, struct {
		DownloadView
		ReverseSignal string `json:"reverse_signal,omitempty"`
	}{d.view(), signal})
}

func (n *Node) apiGetDownload(w http.ResponseWriter, r *http.Request) {
	d := n.dl.get(r.PathValue("id"))
	if d == nil {
		writeJSON(w, http.StatusNotFound, apiError{"no such download"})
		return
	}
	writeJSON(w, http.StatusOK, d.view())
}

func (n *Node) apiAction(w http.ResponseWriter, r *http.Request, fn func(string) error) {
	id := r.PathValue("id")
	if err := fn(id); err != nil {
		code := http.StatusInternalServerError
		if errors.Is(err, errNotFound) {
			code = http.StatusNotFound
		}
		writeJSON(w, code, apiError{err.Error()})
		return
	}
	if d := n.dl.get(id); d != nil {
		writeJSON(w, http.StatusOK, d.view())
		return
	}
	w.WriteHeader(http.StatusNoContent)
}

func (n *Node) apiPause(w http.ResponseWriter, r *http.Request)  { n.apiAction(w, r, n.Pause) }
func (n *Node) apiResume(w http.ResponseWriter, r *http.Request) { n.apiAction(w, r, n.Resume) }
func (n *Node) apiDeleteDownload(w http.ResponseWriter, r *http.Request) {
	deleteFile := r.URL.Query().Get("delete_file") == "1"
	n.apiAction(w, r, func(id string) error { return n.Remove(id, deleteFile) })
}

const Version = "0.3.0"
