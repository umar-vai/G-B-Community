package p2p

import (
	"bufio"
	"context"
	"crypto/hmac"
	"crypto/sha256"
	"crypto/tls"
	"encoding/base64"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/netip"
	"strings"
	"time"

	"golang.org/x/net/http2"
)

const reverseLifetime = 45 * time.Second

type reverseTicket struct {
	Offer string   `json:"offer"`
	Nonce string   `json:"nonce"`
	Hosts []string `json:"hosts"`
	Pin   string   `json:"pin"`
	Until int64    `json:"until"`
}

type reverseSignal struct {
	Ticket reverseTicket `json:"ticket"`
	Proof  string        `json:"proof"`
}

type reverseAttempt struct {
	ticket reverseTicket
	proof  string
	conns  chan net.Conn // handed off only when the download is waiting
}

func reverseProof(token, purpose string, ticket reverseTicket) string {
	body, _ := json.Marshal(ticket)
	mac := hmac.New(sha256.New, []byte(token))
	mac.Write([]byte("GB direct reverse v1:" + purpose + "\x00"))
	mac.Write(body)
	return hex.EncodeToString(mac.Sum(nil))
}

func (n *Node) prepareReverse(d *Download, hosts []string) string {
	if !d.Invite.Reverse || d.Invite.Cert == "" || len(hosts) == 0 {
		return ""
	}
	ticket := reverseTicket{
		Offer: d.Invite.ID, Nonce: randID(16), Hosts: hosts, Pin: n.lanFP,
		Until: time.Now().Add(reverseLifetime).Unix(),
	}
	attempt := &reverseAttempt{ticket: ticket, proof: reverseProof(d.Invite.Token, "connect", ticket), conns: make(chan net.Conn)}
	d.mu.Lock()
	if old := d.reverse; old != nil {
		n.reversePending.Delete(old.ticket.Nonce)
	}
	d.reverse = attempt
	d.mu.Unlock()
	n.reversePending.Store(ticket.Nonce, attempt)
	time.AfterFunc(reverseLifetime, func() { n.reversePending.Delete(ticket.Nonce) })
	body, _ := json.Marshal(reverseSignal{Ticket: ticket, Proof: reverseProof(d.Invite.Token, "signal", ticket)})
	return base64.RawURLEncoding.EncodeToString(body)
}

// This handler runs only on the pinned TLS listener. Once the connection is
// detached, the receiver becomes the TLS and HTTP/2 client on the same socket.
func (n *Node) reverseIncoming(w http.ResponseWriter, r *http.Request) {
	value, ok := n.reversePending.Load(r.PathValue("nonce"))
	if !ok {
		http.NotFound(w, r)
		return
	}
	attempt := value.(*reverseAttempt)
	if time.Now().Unix() >= attempt.ticket.Until ||
		!hmac.Equal([]byte(attempt.proof), []byte(r.Header.Get("X-GB-Reverse"))) {
		http.NotFound(w, r)
		return
	}
	if !n.reversePending.CompareAndDelete(attempt.ticket.Nonce, attempt) {
		http.NotFound(w, r)
		return
	}
	conn, buf, err := http.NewResponseController(w).Hijack()
	if err != nil {
		return
	}
	conn.SetDeadline(time.Now().Add(reverseLifetime))
	if _, err = buf.WriteString("HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n"); err == nil {
		err = buf.Flush()
	}
	if err != nil {
		conn.Close()
		return
	}
	timer := time.NewTimer(time.Until(time.Unix(attempt.ticket.Until, 0)))
	defer timer.Stop()
	select {
	case attempt.conns <- &bufferedConn{Conn: conn, reader: buf.Reader}:
	case <-timer.C:
		conn.Close()
	case <-n.ctx.Done():
		conn.Close()
	}
}

type bufferedConn struct {
	net.Conn
	reader *bufio.Reader
}

func (c *bufferedConn) Read(p []byte) (int, error) { return c.reader.Read(p) }

func (n *Node) receiveReverse(ctx context.Context, d *Download) (route, *Manifest, func(), error) {
	d.mu.Lock()
	attempt := d.reverse
	d.mu.Unlock()
	if attempt == nil {
		return route{}, nil, nil, errors.New("no reverse connection was requested")
	}
	defer n.reversePending.Delete(attempt.ticket.Nonce)
	timer := time.NewTimer(time.Until(time.Unix(attempt.ticket.Until, 0)))
	defer timer.Stop()
	var raw net.Conn
	select {
	case <-timer.C:
		return route{}, nil, nil, errors.New("the receiver's internet address could not be reached")
	case <-ctx.Done():
		return route{}, nil, nil, ctx.Err()
	case raw = <-attempt.conns:
	}
	stop := context.AfterFunc(ctx, func() { raw.Close() })
	closeConn := func() {
		stop()
		raw.Close()
	}
	inner := tls.Client(raw, pinnedTLS(d.Invite.Cert))
	if err := inner.HandshakeContext(ctx); err != nil {
		closeConn()
		return route{}, nil, nil, err
	}
	raw.SetDeadline(time.Time{})
	clientConn, err := (&http2.Transport{}).NewClientConn(inner)
	if err != nil {
		closeConn()
		return route{}, nil, nil, err
	}
	rt := route{kind: RouteInternet, base: "https://gb-peer.invalid", client: &http.Client{
		Transport:     clientConn,
		CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse },
	}}
	m, err := n.getManifest(ctx, rt, d.Invite)
	if err != nil {
		closeConn()
		return route{}, nil, nil, err
	}
	return rt, m, closeConn, nil
}

func (n *Node) checkReverseSignal(encoded string) (reverseSignal, error) {
	var msg reverseSignal
	if len(encoded) == 0 || len(encoded) > 2048 {
		return msg, errors.New("invalid connection request")
	}
	body, err := base64.RawURLEncoding.DecodeString(encoded)
	if err != nil || json.Unmarshal(body, &msg) != nil {
		return msg, errors.New("invalid connection request")
	}
	t := msg.Ticket
	nonce, nonceErr := hex.DecodeString(t.Nonce)
	pin, pinErr := hex.DecodeString(t.Pin)
	now := time.Now()
	if nonceErr != nil || len(nonce) != 16 || pinErr != nil || len(pin) != 32 ||
		t.Until <= now.Unix() || t.Until > now.Add(reverseLifetime+10*time.Second).Unix() ||
		len(t.Hosts) == 0 || len(t.Hosts) > 8 {
		return msg, errors.New("invalid or expired connection request")
	}
	for _, host := range t.Hosts {
		address, err := netip.ParseAddrPort(host)
		if err != nil || address.Port() == 0 || !publicEndpoint(address.Addr()) {
			return msg, errors.New("connection request must use a public address")
		}
	}
	o := n.offers.get(t.Offer)
	if o == nil || !hmac.Equal([]byte(msg.Proof), []byte(reverseProof(o.Token, "signal", t))) {
		return msg, errors.New("unknown transfer")
	}
	return msg, nil
}

func (n *Node) sendReverse(ctx context.Context, ticket reverseTicket, token string) error {
	ctx, cancel := context.WithDeadline(ctx, time.Unix(ticket.Until, 0))
	defer cancel()
	results := make(chan net.Conn)
	proof := reverseProof(token, "connect", ticket)
	for _, address := range ticket.Hosts {
		go func() {
			raw, err := dialReverse(ctx, ticket, address, proof)
			if err != nil {
				select {
				case results <- nil:
				case <-ctx.Done():
				}
				return
			}
			select {
			case results <- raw:
			case <-ctx.Done():
				raw.Close()
			}
		}()
	}
	for range ticket.Hosts {
		select {
		case <-ctx.Done():
			return ctx.Err()
		case raw := <-results:
			if raw == nil {
				continue
			}
			cancel() // stop the other addresses
			defer raw.Close()
			stop := context.AfterFunc(n.ctx, func() { raw.Close() })
			defer stop()
			raw.SetDeadline(time.Now().Add(10 * time.Second))
			inner := tls.Server(raw, n.lanTLS)
			if err := inner.HandshakeContext(n.ctx); err != nil {
				return err
			}
			raw.SetDeadline(time.Time{})
			server := http2.Server{IdleTimeout: 30 * time.Second}
			peer := n.peerHandler()
			scope := "/v1/t/" + ticket.Offer + "/"
			handler := http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
				if !strings.HasPrefix(r.URL.Path, scope) {
					http.NotFound(w, r)
					return
				}
				peer.ServeHTTP(w, r)
			})
			server.ServeConn(inner, &http2.ServeConnOpts{Context: n.ctx, Handler: handler})
			return nil
		}
	}
	return errors.New("could not reach the receiver's public address")
}

func dialReverse(ctx context.Context, t reverseTicket, address, proof string) (net.Conn, error) {
	dialer := tls.Dialer{NetDialer: &net.Dialer{Timeout: 5 * time.Second}, Config: pinnedTLS(t.Pin)}
	conn, err := dialer.DialContext(ctx, "tcp", address)
	if err != nil {
		return nil, err
	}
	conn.SetDeadline(time.Now().Add(10 * time.Second))
	stop := context.AfterFunc(ctx, func() { conn.Close() })
	defer stop()
	request, err := http.NewRequest(http.MethodPost, "https://"+address+"/v1/reverse/"+t.Nonce, nil)
	if err != nil {
		conn.Close()
		return nil, err
	}
	request.Header.Set("X-GB-Reverse", proof)
	err = request.Write(conn)
	reader := bufio.NewReader(conn)
	if err == nil {
		var response string
		response, err = reader.ReadString('\n')
		if err == nil && response != "HTTP/1.1 200 OK\r\n" {
			err = errors.New("receiver declined the connection")
		}
	}
	if err == nil {
		_, err = io.ReadFull(reader, make([]byte, len("Content-Length: 0\r\n\r\n")))
	}
	if err != nil {
		conn.Close()
		return nil, fmt.Errorf("reverse handshake: %w", err)
	}
	return &bufferedConn{Conn: conn, reader: reader}, nil
}

func (n *Node) apiReverseConnect(w http.ResponseWriter, r *http.Request) {
	var req struct {
		Signal string `json:"signal"`
	}
	if err := decode(r, &req); err != nil || n.lanTLS == nil {
		writeJSON(w, http.StatusBadRequest, apiError{"invalid connection request"})
		return
	}
	msg, err := n.checkReverseSignal(strings.TrimSpace(req.Signal))
	if err != nil {
		writeJSON(w, http.StatusBadRequest, apiError{err.Error()})
		return
	}
	ticket := msg.Ticket
	o := n.offers.get(ticket.Offer)
	if o == nil {
		writeJSON(w, http.StatusNotFound, apiError{"unknown transfer"})
		return
	}
	if _, duplicate := n.reverseSent.LoadOrStore(ticket.Nonce, struct{}{}); !duplicate {
		time.AfterFunc(reverseLifetime+10*time.Second, func() { n.reverseSent.Delete(ticket.Nonce) })
		go func() {
			if err := n.sendReverse(n.ctx, ticket, o.Token); err != nil {
				n.logf("reverse connection for offer %s failed: %v", o.ID, err)
			}
		}()
	}
	w.WriteHeader(http.StatusAccepted)
}
