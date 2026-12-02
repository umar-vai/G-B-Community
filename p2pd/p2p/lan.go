package p2p

import (
	"context"
	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/rand"
	"crypto/sha256"
	"crypto/subtle"
	"crypto/tls"
	"crypto/x509"
	"crypto/x509/pkix"
	"encoding/hex"
	"encoding/pem"
	"errors"
	"math/big"
	"net"
	"net/http"
	"net/netip"
	"os"
	"path/filepath"
	"sort"
	"strconv"
	"time"
)

// The LAN path is what makes "same Wi-Fi" transfers run at disk/LAN speed
// (hundreds of MB/s) instead of through userspace WireGuard or a relay.
//
// Every node also listens on its LAN addresses with TLS. The certificate is
// self-signed and stable per node; its SHA-256 goes into each invite, and the
// receiver accepts only that exact certificate. So a LAN transfer is
// encrypted and nobody else on the Wi-Fi can impersonate the sender, without
// any certificate authority.

// DefaultLANPort is fixed so an installer can add a firewall rule for it.
const DefaultLANPort = 38492

const (
	lanCertFile = "lan-cert.pem"
	lanKeyFile  = "lan-key.pem"
)

// loadOrCreateLANCert returns this node's LAN certificate and its
// fingerprint (hex SHA-256 of the DER certificate).
func loadOrCreateLANCert(dir string) (tls.Certificate, string, error) {
	certPath, keyPath := filepath.Join(dir, lanCertFile), filepath.Join(dir, lanKeyFile)
	if cert, err := tls.LoadX509KeyPair(certPath, keyPath); err == nil && len(cert.Certificate) > 0 {
		if leaf, err := x509.ParseCertificate(cert.Certificate[0]); err == nil && time.Now().Before(leaf.NotAfter) {
			return cert, fingerprint(cert.Certificate[0]), nil
		}
	}
	key, err := ecdsa.GenerateKey(elliptic.P256(), rand.Reader)
	if err != nil {
		return tls.Certificate{}, "", err
	}
	serial, err := rand.Int(rand.Reader, new(big.Int).Lsh(big.NewInt(1), 120))
	if err != nil {
		return tls.Certificate{}, "", err
	}
	tmpl := &x509.Certificate{
		SerialNumber:          serial,
		Subject:               pkix.Name{CommonName: "GB p2pd"},
		NotBefore:             time.Now().Add(-time.Hour),
		NotAfter:              time.Now().AddDate(20, 0, 0),
		KeyUsage:              x509.KeyUsageDigitalSignature,
		ExtKeyUsage:           []x509.ExtKeyUsage{x509.ExtKeyUsageServerAuth},
		BasicConstraintsValid: true,
	}
	der, err := x509.CreateCertificate(rand.Reader, tmpl, tmpl, &key.PublicKey, key)
	if err != nil {
		return tls.Certificate{}, "", err
	}
	keyDER, err := x509.MarshalECPrivateKey(key)
	if err != nil {
		return tls.Certificate{}, "", err
	}
	certPEM := pem.EncodeToMemory(&pem.Block{Type: "CERTIFICATE", Bytes: der})
	keyPEM := pem.EncodeToMemory(&pem.Block{Type: "EC PRIVATE KEY", Bytes: keyDER})
	if err := os.WriteFile(keyPath, keyPEM, 0o600); err != nil {
		return tls.Certificate{}, "", err
	}
	if err := os.WriteFile(certPath, certPEM, 0o600); err != nil {
		return tls.Certificate{}, "", err
	}
	cert, err := tls.X509KeyPair(certPEM, keyPEM)
	if err != nil {
		return tls.Certificate{}, "", err
	}
	return cert, fingerprint(der), nil
}

func fingerprint(der []byte) string {
	sum := sha256.Sum256(der)
	return hex.EncodeToString(sum[:])
}

// newPinnedClient talks only to a peer whose certificate has fingerprint fp.
// HTTP/1.1 on purpose: one TCP connection per parallel stream is the fastest
// way to fill a LAN link, and trailers (the chunk hash) work over it.
func pinnedTLS(fp string) *tls.Config {
	return &tls.Config{
		MinVersion:         tls.VersionTLS13,
		InsecureSkipVerify: true, // replaced by the pin check below
		VerifyConnection: func(cs tls.ConnectionState) error {
			if len(cs.PeerCertificates) == 0 {
				return errors.New("LAN peer sent no certificate")
			}
			got := fingerprint(cs.PeerCertificates[0].Raw)
			if subtle.ConstantTimeCompare([]byte(got), []byte(fp)) != 1 {
				return errors.New("LAN peer is not the sender named in the invite")
			}
			return nil
		},
	}
}

func newPinnedClient(fp string) *http.Client {
	return &http.Client{
		CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse },
		Transport: &http.Transport{
			TLSClientConfig:       pinnedTLS(fp),
			DialContext:           (&net.Dialer{Timeout: 3 * time.Second, KeepAlive: 30 * time.Second}).DialContext,
			TLSHandshakeTimeout:   5 * time.Second,
			MaxIdleConnsPerHost:   64,
			IdleConnTimeout:       90 * time.Second,
			ResponseHeaderTimeout: 30 * time.Second,
			DisableCompression:    true,
			WriteBufferSize:       256 << 10,
			ReadBufferSize:        256 << 10,
		}}
}

// LANHosts lists this machine's private IPv4 addresses (home/office LANs and
// Wi-Fi), the ones a receiver on the same network can dial directly.
func LANHosts() []string {
	ifaces, err := net.Interfaces()
	if err != nil {
		return nil
	}
	cgnat := netip.MustParsePrefix("100.64.0.0/10") // Tailscale and carrier NAT
	var out []string
	for _, ifc := range ifaces {
		if ifc.Flags&net.FlagUp == 0 || ifc.Flags&net.FlagLoopback != 0 || ifc.Flags&net.FlagPointToPoint != 0 {
			continue
		}
		addrs, err := ifc.Addrs()
		if err != nil {
			continue
		}
		for _, a := range addrs {
			ipn, ok := a.(*net.IPNet)
			if !ok {
				continue
			}
			ip, ok := netip.AddrFromSlice(ipn.IP)
			if !ok {
				continue
			}
			ip = ip.Unmap()
			if !ip.Is4() || !ip.IsPrivate() || cgnat.Contains(ip) {
				continue
			}
			out = append(out, ip.String())
		}
	}
	sort.Strings(out)
	// The address of the interface that carries the default route (the
	// real Wi-Fi/Ethernet, not a VM or VPN adapter) goes first, so it
	// survives the cut below and is the one shown to the user.
	if pref := preferredLANHost(); pref != "" {
		for i, h := range out {
			if h == pref {
				copy(out[1:i+1], out[:i])
				out[0] = pref
				break
			}
		}
	}
	if len(out) > 8 {
		out = out[:8]
	}
	return out
}

// preferredLANHost is the local IPv4 the OS would use to reach the
// internet. Connecting a UDP socket sends no packet.
func preferredLANHost() string {
	c, err := net.Dial("udp4", "192.0.2.1:9")
	if err != nil {
		return ""
	}
	defer c.Close()
	if a, ok := c.LocalAddr().(*net.UDPAddr); ok {
		return a.IP.String()
	}
	return ""
}

// startLAN opens the TLS listener for same-network transfers.
func (n *Node) startLAN() error {
	cert, fp, err := loadOrCreateLANCert(n.cfg.DataDir)
	if err != nil {
		return err
	}
	ln, err := net.Listen("tcp", n.cfg.LANListen)
	if err != nil {
		// Another program (or a second p2pd) has the fixed port. Same Wi-Fi
		// still works on a random port, but the firewall rule for the
		// fixed port no longer applies, so say so.
		host, _, _ := net.SplitHostPort(n.cfg.LANListen)
		var err2 error
		ln, err2 = net.Listen("tcp", net.JoinHostPort(host, "0"))
		if err2 != nil {
			return err
		}
		n.logf("LAN port %s is busy (%v); using %s instead (the firewall rule for the fixed port does not cover it)",
			n.cfg.LANListen, err, ln.Addr())
	}
	port, err := listenerPort(ln)
	if err != nil {
		ln.Close()
		return err
	}
	n.lanTLS = &tls.Config{
		MinVersion:   tls.VersionTLS13,
		Certificates: []tls.Certificate{cert},
	}
	n.lanLn = tls.NewListener(ln, n.lanTLS)
	n.lanPort = port
	n.lanFP = fp
	mux := http.NewServeMux()
	mux.HandleFunc("POST /v1/reverse/{nonce}", n.reverseIncoming)
	mux.Handle("/", n.peerHandler())
	n.lanSrv = &http.Server{Handler: mux, ReadHeaderTimeout: 30 * time.Second}
	go n.lanSrv.Serve(n.lanLn)
	return nil
}

// lanAddrs are the host:port pairs put into invites.
func (n *Node) lanAddrs() []string {
	if n.lanLn == nil {
		return nil
	}
	hosts := n.cfg.LANHosts
	if hosts == nil {
		hosts = LANHosts()
	}
	out := make([]string, 0, len(hosts))
	for _, h := range hosts {
		out = append(out, net.JoinHostPort(h, strconv.Itoa(n.lanPort)))
	}
	return out
}

var sharedIPv4 = netip.MustParsePrefix("100.64.0.0/10")
var globalIPv6 = netip.MustParsePrefix("2000::/3")

func publicEndpoint(ip netip.Addr) bool {
	ip = ip.Unmap()
	if ip.Zone() != "" || !ip.IsGlobalUnicast() || ip.IsPrivate() {
		return false
	}
	if ip.Is4() {
		return !sharedIPv4.Contains(ip)
	}
	return globalIPv6.Contains(ip)
}

func (n *Node) publicAddrs() []string {
	if n.lanLn == nil {
		return nil
	}
	listener, ok := n.lanLn.Addr().(*net.TCPAddr)
	if !ok {
		return nil
	}
	var out []string
	addrs, _ := net.InterfaceAddrs()
	for _, addr := range addrs {
		netAddr, ok := addr.(*net.IPNet)
		if !ok {
			continue
		}
		ip, ok := netip.AddrFromSlice(netAddr.IP)
		if !ok || !publicEndpoint(ip) {
			continue
		}
		ip = ip.Unmap()
		if (!listener.IP.IsUnspecified() && !listener.IP.Equal(net.IP(ip.AsSlice()))) ||
			(listener.IP.To4() != nil && ip.Is6()) {
			continue
		}
		out = append(out, net.JoinHostPort(ip.String(), strconv.Itoa(n.lanPort)))
	}
	sort.Strings(out)
	if mapped := n.mappedEndpoint(); mapped.IsValid() {
		out = append([]string{mapped.String()}, out...)
	}
	return out[:min(len(out), 8)]
}

func (n *Node) pinnedClient(fp string) *http.Client {
	if c, ok := n.lanClients.Load(fp); ok {
		return c.(*http.Client)
	}
	c, _ := n.lanClients.LoadOrStore(fp, newPinnedClient(fp))
	return c.(*http.Client)
}

// Route kinds shown to the user.
const (
	RouteLAN      = "lan"      // same Wi-Fi / LAN, direct TLS
	RouteInternet = "internet" // direct TLS, or an explicitly configured legacy CLI transport
	RouteDirect   = "direct"   // plain TCP to the invite address (tests, legacy)
)

type route struct {
	kind   string
	base   string
	client *http.Client
}

// probeLAN tries every LAN address of the invite at once and returns the
// first one that answers the manifest request as the pinned sender.
func (n *Node) probeLAN(ctx context.Context, inv Invite) (route, *Manifest, error) {
	return n.probeTLS(ctx, inv, inv.LAN, RouteLAN, 2500*time.Millisecond)
}

func (n *Node) probeTLS(ctx context.Context, inv Invite, addresses []string, kind string, timeout time.Duration) (route, *Manifest, error) {
	if len(addresses) == 0 || inv.Cert == "" {
		return route{}, nil, errors.New("invite has no address for this route")
	}
	ctx, cancel := context.WithTimeout(ctx, timeout)
	defer cancel()
	type result struct {
		r   route
		m   *Manifest
		err error
	}
	client := n.pinnedClient(inv.Cert)
	ch := make(chan result, len(addresses))
	for _, addr := range addresses {
		go func() {
			r := route{kind: kind, base: "https://" + addr, client: client}
			m, err := n.getManifest(ctx, r, inv)
			ch <- result{r, m, err}
		}()
	}
	var firstErr error
	for range addresses {
		res := <-ch
		if res.err == nil {
			return res.r, res.m, nil
		}
		var pe permanentError
		if errors.As(res.err, &pe) {
			// The pinned sender itself refused: that answer is final.
			return route{}, nil, res.err
		}
		if firstErr == nil {
			firstErr = res.err
		}
	}
	return route{}, nil, firstErr
}
