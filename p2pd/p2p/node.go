package p2p

import (
	"context"
	"crypto/tls"
	"errors"
	"fmt"
	"log"
	"net"
	"net/http"
	"os"
	"path/filepath"
	"strconv"
	"sync"
	"sync/atomic"
	"time"
)

type Config struct {
	DataDir     string // offers.json, downloads.json, api.json, LAN certificate live here
	DownloadDir string // default destination for received files
	APIAddr     string // local control API, must be loopback (e.g. 127.0.0.1:38490)
	PeerListen  string // peer server on Transport, e.g. ":38491" (tailnet) or "0.0.0.0:38491" (direct)
	// Transport reaches peers on other networks (TailnetTransport), or is a
	// DirectTransport for tests. It may be nil at start and attached later
	// with AttachTransport, e.g. once the tailnet login is approved.
	Transport Transport
	// LANListen enables the same-network TLS listener, e.g. "0.0.0.0:38492".
	// Empty disables it.
	LANListen string
	// LANHosts overrides the LAN addresses put into invites (tests). Nil
	// means the machine's private IPv4 addresses.
	LANHosts  []string
	Parallel  int           // parallel chunk streams per download
	ChunkSize int64         // for files this node offers
	WaitRetry time.Duration // how long to wait before retrying an unreachable peer
	Logf      func(format string, args ...any)
}

type Node struct {
	cfg             Config
	ctx             context.Context
	cancel          context.CancelFunc
	offers          *offerStore
	dl              *downloadStore
	downloadStartMu sync.Mutex
	router          atomic.Pointer[routerMapping]
	routerSetup     sync.Mutex

	wanMu          sync.RWMutex
	wan            Transport
	wanClient      *http.Client
	peerLn         net.Listener
	peerSrv        *http.Server
	peerAddr       string
	netState       string // "off", "connecting", "needs_login", "running", "failed"
	netDetail      string // login link or error
	lanLn          net.Listener
	lanTLS         *tls.Config
	reversePending sync.Map // nonce to a receiving connection attempt
	reverseSent    sync.Map // prevents replay of recent signals
	lanSrv         *http.Server
	lanPort        int
	lanFP          string
	lanClients     sync.Map // fingerprint -> *http.Client

	apiLn      net.Listener
	apiSrv     *http.Server
	apiKey     string
	closing    atomic.Bool
	wg         sync.WaitGroup
	chunkDelay atomic.Int64 // test-only delay, in nanoseconds
}

// APIInfo is written to DataDir/api.json so local clients (the GB desktop
// app, the CLI) can find and authenticate to the running daemon.
type APIInfo struct {
	Addr string `json:"addr"`
	Key  string `json:"key"`
	PID  int    `json:"pid"`
}

func NewNode(cfg Config) (*Node, error) {
	if cfg.Transport == nil && cfg.LANListen == "" {
		return nil, errors.New("no transport and no LAN listener")
	}
	if cfg.Parallel <= 0 {
		cfg.Parallel = 8
	}
	if cfg.ChunkSize <= 0 {
		cfg.ChunkSize = DefaultChunkSize
	}
	if cfg.WaitRetry <= 0 {
		cfg.WaitRetry = waitRetry
	}
	if cfg.Logf == nil {
		cfg.Logf = log.Printf
	}
	if cfg.DownloadDir == "" {
		home, _ := os.UserHomeDir()
		cfg.DownloadDir = filepath.Join(home, "Downloads", "GB")
	}
	if err := os.MkdirAll(cfg.DataDir, 0o700); err != nil {
		return nil, err
	}
	offers, err := loadOffers(filepath.Join(cfg.DataDir, "offers.json"))
	if err != nil {
		return nil, err
	}
	dl, err := loadDownloads(filepath.Join(cfg.DataDir, "downloads.json"))
	if err != nil {
		return nil, err
	}
	ctx, cancel := context.WithCancel(context.Background())
	return &Node{cfg: cfg, ctx: ctx, cancel: cancel, offers: offers, dl: dl,
		apiKey: randID(24), netState: "off"}, nil
}

func (n *Node) logf(format string, args ...any) { n.cfg.Logf(format, args...) }

// PeerAddr is the GB-network address embedded in invites ("" until a
// transport is attached).
func (n *Node) PeerAddr() string {
	n.wanMu.RLock()
	defer n.wanMu.RUnlock()
	return n.peerAddr
}

// APIAddr is the bound local API address.
func (n *Node) APIAddr() string { return n.apiLn.Addr().String() }

func (n *Node) APIKey() string { return n.apiKey }

// SetNetworkState records how joining the GB network is going, for the app.
func (n *Node) SetNetworkState(state, detail string) {
	n.wanMu.Lock()
	n.netState, n.netDetail = state, detail
	n.wanMu.Unlock()
}

// AttachTransport starts serving peers over tr (e.g. the tailnet, once it is
// up). Invites created after this include its address.
func (n *Node) AttachTransport(tr Transport) error {
	ln, err := tr.Listen(n.cfg.PeerListen)
	if err != nil {
		return fmt.Errorf("peer listener: %w", err)
	}
	port, err := listenerPort(ln)
	if err != nil {
		ln.Close()
		return err
	}
	host, err := tr.AdvertiseHost()
	if err != nil {
		ln.Close()
		return err
	}
	srv := &http.Server{Handler: n.peerHandler(), ReadHeaderTimeout: 30 * time.Second}
	n.wanMu.Lock()
	n.wan, n.wanClient = tr, newPeerClient(tr)
	n.peerLn, n.peerSrv = ln, srv
	n.peerAddr = net.JoinHostPort(host, strconv.Itoa(port))
	n.netState, n.netDetail = "running", ""
	n.wanMu.Unlock()
	go srv.Serve(ln)
	n.logf("serving peers on %s", n.PeerAddr())
	// Transfers waiting for an unreachable sender may now get through.
	for _, d := range n.dl.all() {
		d.mu.Lock()
		waiting := d.State == StateWaiting && d.cancel == nil
		d.mu.Unlock()
		if waiting {
			n.launch(d)
		}
	}
	return nil
}

func (n *Node) wanRoute(inv Invite) (route, error) {
	n.wanMu.RLock()
	defer n.wanMu.RUnlock()
	if n.wanClient == nil {
		return route{}, errors.New("the sender is not on this network, and this PC is not connected to the GB network yet")
	}
	kind := RouteInternet
	if _, ok := n.wan.(*DirectTransport); ok {
		kind = RouteDirect
	}
	return route{kind: kind, base: "http://" + inv.Addr, client: n.wanClient}, nil
}

func (n *Node) Start() error {
	if n.cfg.LANListen != "" {
		if err := n.startLAN(); err != nil {
			return fmt.Errorf("LAN listener: %w", err)
		}
	}
	if n.cfg.Transport != nil {
		if err := n.AttachTransport(n.cfg.Transport); err != nil {
			n.Close()
			return err
		}
	}

	apiAddr := n.cfg.APIAddr
	if apiAddr == "" {
		apiAddr = "127.0.0.1:0"
	}
	if h, _, err := net.SplitHostPort(apiAddr); err != nil || !net.ParseIP(h).IsLoopback() {
		n.Close()
		return errors.New("the local API must listen on a loopback address")
	}
	aln, err := net.Listen("tcp", apiAddr)
	if err != nil {
		n.Close()
		return fmt.Errorf("local API listener: %w", err)
	}
	n.apiLn = aln
	n.apiSrv = &http.Server{Handler: n.apiHandler(), ReadHeaderTimeout: 10 * time.Second}
	go n.apiSrv.Serve(aln)
	if err := writeJSONAtomic(filepath.Join(n.cfg.DataDir, "api.json"),
		APIInfo{Addr: aln.Addr().String(), Key: n.apiKey, PID: os.Getpid()}); err != nil {
		n.Close()
		return err
	}

	for _, d := range n.dl.all() {
		switch d.State {
		case StateQueued, StateRunning, StateWaiting:
			d.State = StateQueued
			n.launch(d)
		}
	}
	n.logf("p2pd ready: lan %v, peer %q, api %s", n.lanAddrs(), n.PeerAddr(), aln.Addr())
	return nil
}

func (n *Node) Close() error {
	n.closing.Store(true)
	n.cancel()
	n.wg.Wait()
	n.dl.save()
	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	if n.apiSrv != nil {
		n.apiSrv.Shutdown(ctx)
	}
	n.wanMu.Lock()
	peerSrv, peerLn := n.peerSrv, n.peerLn
	n.wanMu.Unlock()
	if peerSrv != nil {
		peerSrv.Shutdown(ctx)
	} else if peerLn != nil {
		peerLn.Close()
	}
	if n.lanSrv != nil {
		n.lanSrv.Shutdown(ctx)
	}
	os.Remove(filepath.Join(n.cfg.DataDir, "api.json"))
	return nil
}
