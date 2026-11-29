package p2p

import (
	"context"
	"errors"
	"fmt"
	"net"
	"net/netip"
	"sort"
	"strconv"
	"strings"
	"time"

	"tailscale.com/ipn/ipnstate"
	"tailscale.com/tailcfg"
	"tailscale.com/tsnet"
)

// statusReporter is implemented by transports that can describe the network.
type statusReporter interface {
	Status(ctx context.Context) (any, error)
}

// Transport is how peers reach each other. TailnetTransport is the real one
// (NAT traversal through our Headscale control server, DERP relay fallback);
// DirectTransport is plain TCP for LAN use and tests.
type Transport interface {
	Listen(addr string) (net.Listener, error)
	DialContext(ctx context.Context, network, addr string) (net.Conn, error)
	// AdvertiseHost is the host other peers should dial.
	AdvertiseHost() (string, error)
	Close() error
}

// DirectTransport uses the OS network stack.
type DirectTransport struct {
	Host string // advertised host, e.g. a LAN IP or 127.0.0.1
	d    net.Dialer
}

func (t *DirectTransport) Listen(addr string) (net.Listener, error) { return net.Listen("tcp", addr) }
func (t *DirectTransport) DialContext(ctx context.Context, network, addr string) (net.Conn, error) {
	return t.d.DialContext(ctx, network, addr)
}
func (t *DirectTransport) AdvertiseHost() (string, error) {
	if t.Host == "" {
		return "127.0.0.1", nil
	}
	return t.Host, nil
}
func (t *DirectTransport) Close() error { return nil }

// TailnetTransport embeds a Tailscale node (userspace WireGuard via tsnet).
// It creates no system VPN adapter and needs no admin rights: only the
// listeners this process opens are reachable from other nodes.
type TailnetTransport struct {
	srv *tsnet.Server
}

type TailnetConfig struct {
	Dir string // node state (keys); keep it per user
	// Hostname is the node's name on the tailnet.
	Hostname string
	// ControlURL is our Headscale server. Empty means Tailscale's own
	// control server, which is only for testing with a personal account.
	ControlURL string
	// AuthKey is the pre-auth key issued by the GB backend. If empty, tsnet
	// prints a login link (through UserLogf) for interactive approval.
	AuthKey   string
	Ephemeral bool
	// Port is the fixed UDP port for WireGuard (0 = random). A fixed port
	// can be allowed in the firewall, which helps hole punching.
	Port     uint16
	Logf     func(format string, args ...any) // verbose network logs
	UserLogf func(format string, args ...any) // messages meant for the user (login link)
	// UpTimeout bounds the wait for the node to come online (including
	// the time a person needs to approve the login link).
	UpTimeout time.Duration
}

func NewTailnetTransport(ctx context.Context, cfg TailnetConfig) (*TailnetTransport, error) {
	discard := func(string, ...any) {}
	logf, userLogf := cfg.Logf, cfg.UserLogf
	if logf == nil {
		logf = discard
	}
	if userLogf == nil {
		userLogf = discard
	}
	if cfg.UpTimeout <= 0 {
		cfg.UpTimeout = 2 * time.Minute
	}
	s := &tsnet.Server{
		Dir:        cfg.Dir,
		Hostname:   cfg.Hostname,
		ControlURL: cfg.ControlURL,
		AuthKey:    cfg.AuthKey,
		Ephemeral:  cfg.Ephemeral,
		Port:       cfg.Port,
		Logf:       logf,
		UserLogf:   userLogf,
	}
	upCtx, cancel := context.WithTimeout(ctx, cfg.UpTimeout)
	defer cancel()
	if _, err := s.Up(upCtx); err != nil {
		s.Close()
		return nil, fmt.Errorf("joining the GB network: %w", err)
	}
	return &TailnetTransport{srv: s}, nil
}

func (t *TailnetTransport) Listen(addr string) (net.Listener, error) {
	// tsnet listens on the tailnet address only; strip any host part.
	_, port, err := net.SplitHostPort(addr)
	if err != nil {
		return nil, err
	}
	return t.srv.Listen("tcp", ":"+port)
}

// DialContext only dials peers that are actually on our tailnet. tsnet
// silently falls back to the OS network stack for an address that is not a
// known peer, which hangs and then fails with a confusing OS error; refuse
// that case with an explanation instead.
func (t *TailnetTransport) DialContext(ctx context.Context, network, addr string) (net.Conn, error) {
	host, _, err := net.SplitHostPort(addr)
	if err != nil {
		return nil, err
	}
	if ip, err := netip.ParseAddr(host); err == nil {
		st, err := t.status(ctx)
		if err != nil {
			return nil, err
		}
		known := false
		for _, p := range st.Peers {
			for _, pip := range p.IPs {
				if pip == ip.String() {
					known = true
				}
			}
		}
		if !known {
			return nil, fmt.Errorf("%s is not a peer on this node's network %q (sender on another account or tailnet, removed, or blocked by ACLs)", host, st.Network)
		}
	}
	return t.srv.Dial(ctx, network, addr)
}

// NetworkStatus describes this node and the peers it can see.
type NetworkStatus struct {
	Mode    string       `json:"mode"`
	Network string       `json:"network,omitempty"`
	UDPPort int          `json:"udp_port,omitempty"` // WireGuard UDP port actually bound
	Self    PeerStatus   `json:"self"`
	Peers   []PeerStatus `json:"peers"`
	NAT     *NATReport   `json:"nat,omitempty"`
	Health  []string     `json:"health,omitempty"`
}

// PeerStatus is one node. Path is the summary to look at:
//
//	direct      hole-punched UDP straight to the peer (fast)
//	peer-relay  through another node of the network
//	relay       through a DERP relay server (slow, rate-limited)
//	idle        no traffic yet (run "p2pd ping NAME" to wake the path)
type PeerStatus struct {
	Name          string     `json:"name"`
	IPs           []string   `json:"ips"`
	Online        bool       `json:"online"`
	Path          string     `json:"path,omitempty"`
	Direct        string     `json:"direct,omitempty"`     // endpoint when the path is direct (hole-punched)
	Relay         string     `json:"relay,omitempty"`      // DERP region in use / home region
	PeerRelay     string     `json:"peer_relay,omitempty"` // relay node ip:port:vni
	Endpoints     []string   `json:"endpoints,omitempty"`  // ip:port candidates this node knows for the peer (or itself)
	LastHandshake *time.Time `json:"last_handshake,omitempty"`
	RxBytes       int64      `json:"rx_bytes,omitempty"`
	TxBytes       int64      `json:"tx_bytes,omitempty"`
}

// NATReport is this node's last netcheck: what hole punching has to work with.
type NATReport struct {
	UDP bool `json:"udp"` // UDP to the internet works at all
	// PublicV4 is how the internet sees this node's UDP port.
	PublicV4 string `json:"public_v4,omitempty"`
	// HardNAT means the router picks a different public port per
	// destination (MappingVariesByDestIP): direct paths are much harder,
	// unless the router offers UPnP/NAT-PMP/PCP port mapping.
	HardNAT       *bool          `json:"hard_nat,omitempty"`
	UPnP          *bool          `json:"upnp,omitempty"`
	PMP           *bool          `json:"nat_pmp,omitempty"`
	PCP           *bool          `json:"pcp,omitempty"`
	PreferredDERP string         `json:"preferred_relay,omitempty"`
	RelayLatency  map[string]int `json:"relay_latency_ms,omitempty"` // nearest relays
}

func (t *TailnetTransport) Status(ctx context.Context) (any, error) { return t.status(ctx) }

func optBool(get func() (bool, bool)) *bool {
	v, ok := get()
	if !ok {
		return nil
	}
	return &v
}

func (t *TailnetTransport) status(ctx context.Context) (NetworkStatus, error) {
	lc, err := t.srv.LocalClient()
	if err != nil {
		return NetworkStatus{}, err
	}
	st, err := lc.Status(ctx)
	if err != nil {
		return NetworkStatus{}, err
	}
	out := NetworkStatus{Mode: "tailnet", Health: st.Health}
	if st.CurrentTailnet != nil {
		out.Network = st.CurrentTailnet.Name
	}
	conv := func(p *ipnstate.PeerStatus) PeerStatus {
		ps := PeerStatus{Name: p.HostName, Online: p.Online, Direct: p.CurAddr, Relay: p.Relay,
			PeerRelay: p.PeerRelay, Endpoints: p.Addrs, RxBytes: p.RxBytes, TxBytes: p.TxBytes}
		for _, ip := range p.TailscaleIPs {
			ps.IPs = append(ps.IPs, ip.String())
		}
		if !p.LastHandshake.IsZero() {
			h := p.LastHandshake
			ps.LastHandshake = &h
		}
		switch {
		case p.CurAddr != "":
			ps.Path = "direct"
		case p.PeerRelay != "":
			ps.Path = "peer-relay"
		case p.LastHandshake.IsZero() && p.RxBytes == 0:
			ps.Path = "idle"
		case p.Relay != "":
			ps.Path = "relay"
		}
		return ps
	}
	if st.Self != nil {
		out.Self = conv(st.Self)
		out.Self.Path = ""
	}
	for _, p := range st.Peer {
		out.Peers = append(out.Peers, conv(p))
	}
	sort.Slice(out.Peers, func(i, j int) bool { return out.Peers[i].Name < out.Peers[j].Name })
	if ms, ok := t.srv.Sys().MagicSock.GetOK(); ok {
		out.UDPPort = int(ms.LocalPort())
		if r := ms.GetLastNetcheckReport(ctx); r != nil {
			nat := &NATReport{UDP: r.UDP, HardNAT: optBool(r.MappingVariesByDestIP.Get),
				UPnP: optBool(r.UPnP.Get), PMP: optBool(r.PMP.Get), PCP: optBool(r.PCP.Get)}
			if r.GlobalV4.IsValid() {
				nat.PublicV4 = r.GlobalV4.String()
			}
			codes := map[int]string{}
			if dm, err := lc.CurrentDERPMap(ctx); err == nil && dm != nil {
				for id, reg := range dm.Regions {
					codes[int(id)] = reg.RegionCode
				}
			}
			code := func(id int) string {
				if c := codes[id]; c != "" {
					return c
				}
				return strconv.Itoa(id)
			}
			if r.PreferredDERP != 0 {
				nat.PreferredDERP = code(int(r.PreferredDERP))
			}
			type lat struct {
				id int
				d  time.Duration
			}
			var lats []lat
			for id, d := range r.RegionLatency {
				lats = append(lats, lat{int(id), d})
			}
			sort.Slice(lats, func(i, j int) bool { return lats[i].d < lats[j].d })
			if len(lats) > 0 {
				nat.RelayLatency = map[string]int{}
			}
			for i, l := range lats {
				if i == 4 {
					break
				}
				nat.RelayLatency[code(l.id)] = int(l.d.Milliseconds())
			}
			out.NAT = nat
		}
	}
	return out, nil
}

// PingResult is one disco ping: how a packet got to the peer and back.
type PingResult struct {
	Peer      string  `json:"peer"`
	IP        string  `json:"ip"`
	Path      string  `json:"path"` // direct, peer-relay, relay or error
	Endpoint  string  `json:"endpoint,omitempty"`
	Relay     string  `json:"relay,omitempty"`
	LatencyMS float64 `json:"latency_ms,omitempty"`
	Error     string  `json:"error,omitempty"`
}

// pinger is implemented by transports that can test the path to a peer.
type pinger interface {
	Ping(ctx context.Context, peer string) (PingResult, error)
}

// Ping sends one disco ping to peer (a node name or tailnet IP). Like
// "tailscale ping", repeated pings also make magicsock try harder to find a
// direct path.
func (t *TailnetTransport) Ping(ctx context.Context, peer string) (PingResult, error) {
	st, err := t.status(ctx)
	if err != nil {
		return PingResult{}, err
	}
	var ip netip.Addr
	name := peer
	for _, p := range st.Peers {
		match := strings.EqualFold(p.Name, peer)
		for _, s := range p.IPs {
			if s == peer {
				match = true
			}
		}
		if match && len(p.IPs) > 0 {
			ip, _ = netip.ParseAddr(p.IPs[0])
			name = p.Name
			break
		}
	}
	if !ip.IsValid() {
		return PingResult{}, fmt.Errorf("no peer %q on network %q (both PCs must be signed in to the same account)", peer, st.Network)
	}
	lc, err := t.srv.LocalClient()
	if err != nil {
		return PingResult{}, err
	}
	res := PingResult{Peer: name, IP: ip.String()}
	r, err := lc.Ping(ctx, ip, tailcfg.PingDisco)
	switch {
	case err != nil:
		res.Path, res.Error = "error", err.Error()
	case r.Err != "":
		res.Path, res.Error = "error", r.Err
	case r.Endpoint != "":
		res.Path, res.Endpoint = "direct", r.Endpoint
	case r.PeerRelay != "":
		res.Path, res.Endpoint = "peer-relay", r.PeerRelay
	default:
		res.Path, res.Relay = "relay", r.DERPRegionCode
	}
	if r != nil {
		res.LatencyMS = r.LatencySeconds * 1000
	}
	return res, nil
}

func (t *TailnetTransport) AdvertiseHost() (string, error) {
	ip4, ip6 := t.srv.TailscaleIPs()
	if ip4.IsValid() {
		return ip4.String(), nil
	}
	if ip6.IsValid() {
		return ip6.String(), nil
	}
	return "", errors.New("node has no tailnet address yet")
}

func (t *TailnetTransport) Close() error { return t.srv.Close() }

func listenerPort(ln net.Listener) (int, error) {
	_, p, err := net.SplitHostPort(ln.Addr().String())
	if err != nil {
		return 0, err
	}
	return strconv.Atoi(p)
}
