// Command p2pd is GB's peer-to-peer transfer engine.
//
//	p2pd serve                      run the daemon (direct/LAN mode)
//	p2pd serve -control-url URL -authkey KEY   join the GB network (Headscale)
//	p2pd send <file>                offer a file, print the invite link
//	p2pd get <invite> [-dir D]      receive a file, show progress
//	p2pd ls | pause ID | resume ID | rm ID [-delete-file] | status
//	p2pd ping <peer> [-c 10]       test the internet path to a peer (direct or relay)
//	p2pd firewall <check|add|remove>   Windows Firewall rules for p2pd.exe
package main

import (
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"io"
	"log"
	"net/http"
	"os"
	"os/signal"
	"path/filepath"
	"regexp"
	"strings"
	"text/tabwriter"
	"time"

	"gb/p2pd/p2p"
)

func defaultDataDir() string {
	base, err := os.UserCacheDir() // %LocalAppData% on Windows
	if err != nil {
		base = "."
	}
	return filepath.Join(base, "GB", "p2pd")
}

func main() {
	log.SetFlags(log.Ltime)
	if len(os.Args) < 2 {
		usage()
	}
	cmd, args := os.Args[1], os.Args[2:]
	var err error
	switch cmd {
	case "serve":
		err = serve(args)
	case "send":
		err = send(args)
	case "get":
		err = get(args)
	case "ls":
		err = ls(args)
	case "status":
		err = status(args)
	case "ping":
		err = ping(args)
	case "firewall":
		err = firewall(args)
	case "pause", "resume":
		err = action(args, cmd)
	case "rm":
		err = rm(args)
	default:
		usage()
	}
	if err != nil {
		fmt.Fprintln(os.Stderr, "error:", err)
		os.Exit(1)
	}
}

func usage() {
	fmt.Fprintln(os.Stderr, `usage: p2pd <serve|send|get|ls|status|pause|resume|rm> [flags]
  serve  [-data DIR] [-api 127.0.0.1:38490] [-lan 0.0.0.0:38492] [-download-dir DIR]
         [-control-url URL -authkey KEY | -tailscale] [-hostname NAME] [-udp-port 41642]
  send   <file>
  get    <gb://transfer/...> [-dir DIR] [-detach]
  ls | status [-json] | pause <id> | resume <id> | rm <id> [-delete-file]
  ping   <peer name or IP> [-c 10]
  firewall <check|add|remove> [-lan-port 38492] [-udp-port 41642]
  serve -v logs the internet path in detail (endpoints, disco pings, direct/relay changes)`)
	os.Exit(2)
}

func serve(args []string) error {
	fs := flag.NewFlagSet("serve", flag.ExitOnError)
	data := fs.String("data", defaultDataDir(), "state directory")
	api := fs.String("api", "127.0.0.1:38490", "local control API address (loopback)")
	listen := fs.String("listen", "0.0.0.0:38491", "peer listen address on the GB network (or direct mode)")
	lan := fs.String("lan", fmt.Sprintf("0.0.0.0:%d", p2p.DefaultLANPort), "same-network TLS listener; empty disables it")
	advertise := fs.String("advertise", "", "legacy direct mode: plain TCP on -listen, host others dial")
	dlDir := fs.String("download-dir", "", "where received files go (default ~/Downloads/GB)")
	parallel := fs.Int("parallel", 8, "parallel streams per download")
	chunkMB := fs.Int("chunk-mb", 16, "chunk size in MiB for offered files")
	controlURL := fs.String("control-url", "", "GB control server (Headscale); enables the internet path")
	useTailscale := fs.Bool("tailscale", false, "TESTING: join Tailscale's own control server with a personal account (prints a login link)")
	authKey := fs.String("authkey", "", "pre-auth key for the control server (default: $TS_AUTHKEY, else a login link)")
	hostname := fs.String("hostname", "", "tailnet node name")
	udpPort := fs.Int("udp-port", 41642, "fixed UDP port for the internet path (0 = random); a fixed port can be allowed in the firewall")
	verbose := fs.Bool("v", false, "verbose network logs")
	fs.Parse(args)

	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt)
	defer stop()

	var direct p2p.Transport
	if *advertise != "" {
		direct = &p2p.DirectTransport{Host: *advertise}
	}
	node, err := p2p.NewNode(p2p.Config{
		DataDir: *data, DownloadDir: *dlDir, APIAddr: *api, PeerListen: *listen, LANListen: *lan,
		Transport: direct, Parallel: *parallel, ChunkSize: int64(*chunkMB) << 20,
	})
	if err != nil {
		return err
	}
	if err := node.Start(); err != nil {
		return err
	}

	// The internet path joins in the background: same-network transfers
	// work right away, and the app can show the login link meanwhile.
	var tailnet *p2p.TailnetTransport
	joined := make(chan struct{})
	if *controlURL != "" || *useTailscale {
		h := *hostname
		if h == "" {
			h, _ = os.Hostname()
			h = "gb-" + strings.ToLower(h)
		}
		logf := func(string, ...any) {}
		if *verbose {
			logf = log.Printf
		}
		where := *controlURL
		if where == "" {
			where = "Tailscale (test mode)"
		}
		log.Printf("joining network at %s as %s ...", where, h)
		node.SetNetworkState("connecting", "")
		loginRe := regexp.MustCompile(`https://\S+`)
		userLogf := func(format string, args ...any) {
			msg := fmt.Sprintf(format, args...)
			log.Print(msg)
			if u := loginRe.FindString(msg); u != "" {
				node.SetNetworkState("needs_login", u)
			}
		}
		go func() {
			defer close(joined)
			t, err := p2p.NewTailnetTransport(ctx, p2p.TailnetConfig{
				Dir: filepath.Join(*data, "tailnet"), Hostname: h, ControlURL: *controlURL, AuthKey: *authKey,
				Port: uint16(*udpPort), Logf: logf, UserLogf: userLogf, UpTimeout: 24 * time.Hour,
			})
			if err != nil {
				log.Printf("network: %v", err)
				node.SetNetworkState("failed", err.Error())
				return
			}
			if err := node.AttachTransport(t); err != nil {
				log.Printf("network: %v", err)
				node.SetNetworkState("failed", err.Error())
				t.Close()
				return
			}
			tailnet = t
		}()
	} else {
		close(joined)
	}

	<-ctx.Done()
	log.Printf("shutting down (transfers resume on next start)")
	err = node.Close()
	<-joined
	if tailnet != nil {
		tailnet.Close()
	}
	return err
}

// ---- client side ----

type client struct {
	info p2p.APIInfo
	hc   *http.Client
}

func newClient(dataDir string) (*client, error) {
	var info p2p.APIInfo
	data, err := os.ReadFile(filepath.Join(dataDir, "api.json"))
	if err != nil {
		return nil, errors.New("p2pd is not running (start it with: p2pd serve)")
	}
	if err := json.Unmarshal(data, &info); err != nil {
		return nil, err
	}
	return &client{info: info, hc: &http.Client{Timeout: 30 * time.Second}}, nil
}

func (c *client) do(method, path string, body any, out any) error {
	var rd io.Reader
	if body != nil {
		b, _ := json.Marshal(body)
		rd = bytes.NewReader(b)
	}
	req, err := http.NewRequest(method, "http://"+c.info.Addr+path, rd)
	if err != nil {
		return err
	}
	req.Header.Set("X-GB-Key", c.info.Key)
	req.Header.Set("Content-Type", "application/json")
	resp, err := c.hc.Do(req)
	if err != nil {
		return fmt.Errorf("p2pd is not reachable: %w", err)
	}
	defer resp.Body.Close()
	if resp.StatusCode >= 300 {
		var e struct{ Error string }
		json.NewDecoder(resp.Body).Decode(&e)
		if e.Error == "" {
			e.Error = resp.Status
		}
		return errors.New(e.Error)
	}
	if out != nil && resp.StatusCode != http.StatusNoContent {
		return json.NewDecoder(resp.Body).Decode(out)
	}
	return nil
}

func clientFlags(name string, args []string) (*flag.FlagSet, *string) {
	fs := flag.NewFlagSet(name, flag.ExitOnError)
	data := fs.String("data", defaultDataDir(), "state directory of the running p2pd")
	return fs, data
}

// parseInterleaved lets flags appear after positional arguments.
func parseInterleaved(fs *flag.FlagSet, args []string) []string {
	var pos []string
	for {
		fs.Parse(args)
		args = fs.Args()
		if len(args) == 0 {
			return pos
		}
		pos = append(pos, args[0])
		args = args[1:]
	}
}

func send(args []string) error {
	fs, data := clientFlags("send", args)
	pos := parseInterleaved(fs, args)
	if len(pos) != 1 {
		return errors.New("usage: p2pd send <file>")
	}
	c, err := newClient(*data)
	if err != nil {
		return err
	}
	abs, _ := filepath.Abs(pos[0])
	var o p2p.OfferView
	if err := c.do("POST", "/api/offers", map[string]string{"path": abs}, &o); err != nil {
		return err
	}
	fmt.Printf("Offering %s (%s). Send this link to the receiver:\n\n%s\n", o.Name, human(o.Size), o.Invite)
	return nil
}

func get(args []string) error {
	fs, data := clientFlags("get", args)
	dir := fs.String("dir", "", "destination folder")
	detach := fs.Bool("detach", false, "start and return immediately")
	pos := parseInterleaved(fs, args)
	if len(pos) != 1 {
		return errors.New("usage: p2pd get <gb://transfer/...>")
	}
	c, err := newClient(*data)
	if err != nil {
		return err
	}
	d := *dir
	if d != "" {
		d, _ = filepath.Abs(d)
	}
	var v p2p.DownloadView
	if err := c.do("POST", "/api/downloads", map[string]string{"invite": pos[0], "dir": d}, &v); err != nil {
		return err
	}
	fmt.Printf("Receiving %s (%s) from %s  [id %s]\n", v.Name, human(v.Size), v.Peer, v.ID)
	if *detach {
		return nil
	}
	return watch(c, v.ID)
}

func watch(c *client, id string) error {
	for {
		var v p2p.DownloadView
		if err := c.do("GET", "/api/downloads/"+id, nil, &v); err != nil {
			return err
		}
		line := fmt.Sprintf("\r%-9s %5.1f%%  %s / %s  %s/s  ETA %s  %s", v.State, v.Progress*100,
			human(v.Received), human(v.Size), human(int64(v.Speed)), eta(v.ETA), v.Route)
		if v.Error != "" {
			line += "  (" + v.Error + ")"
		}
		fmt.Printf("%-110s", line)
		switch v.State {
		case p2p.StateCompleted:
			fmt.Printf("\nSaved to %s\n", v.FinalPath)
			return nil
		case p2p.StateFailed:
			fmt.Println()
			return errors.New(v.Error)
		case p2p.StatePaused:
			fmt.Println()
			return nil
		}
		time.Sleep(time.Second)
	}
}

func ls(args []string) error {
	fs, data := clientFlags("ls", args)
	fs.Parse(args)
	c, err := newClient(*data)
	if err != nil {
		return err
	}
	var offers []p2p.OfferView
	var dls []p2p.DownloadView
	if err := c.do("GET", "/api/offers", nil, &offers); err != nil {
		return err
	}
	if err := c.do("GET", "/api/downloads", nil, &dls); err != nil {
		return err
	}
	tw := tabwriter.NewWriter(os.Stdout, 0, 4, 2, ' ', 0)
	fmt.Fprintln(tw, "SENDING\tID\tNAME\tSIZE\tSERVED")
	for _, o := range offers {
		fmt.Fprintf(tw, "\t%s\t%s\t%s\t%s\n", o.ID, o.Name, human(o.Size), human(o.BytesServed))
	}
	fmt.Fprintln(tw, "RECEIVING\tID\tNAME\tSIZE\tSTATE")
	for _, d := range dls {
		fmt.Fprintf(tw, "\t%s\t%s\t%s\t%s %.1f%%\n", d.ID, d.Name, human(d.Size), d.State, d.Progress*100)
	}
	return tw.Flush()
}

func status(args []string) error {
	fs, data := clientFlags("status", args)
	jsonOnly := fs.Bool("json", false, "print only the raw JSON")
	fs.Parse(args)
	c, err := newClient(*data)
	if err != nil {
		return err
	}
	var raw json.RawMessage
	if err := c.do("GET", "/api/status", nil, &raw); err != nil {
		return err
	}
	var out map[string]any
	json.Unmarshal(raw, &out)
	b, _ := json.MarshalIndent(out, "", "  ")
	fmt.Println(string(b))
	if *jsonOnly {
		return nil
	}
	var st struct {
		LAN struct {
			Addrs []string `json:"addrs"`
		} `json:"lan"`
		Network struct {
			State    string             `json:"state"`
			LoginURL string             `json:"login_url"`
			Error    string             `json:"error"`
			Tailnet  *p2p.NetworkStatus `json:"tailnet"`
		} `json:"network"`
	}
	json.Unmarshal(raw, &st)
	fmt.Println("\n---- summary ----")
	fmt.Printf("same Wi-Fi: %s\n", strings.Join(st.LAN.Addrs, ", "))
	nw := st.Network
	switch nw.State {
	case "needs_login":
		fmt.Printf("internet:   sign-in needed: %s\n", nw.LoginURL)
	case "running":
		fmt.Printf("internet:   connected")
	default:
		fmt.Printf("internet:   %s %s\n", nw.State, nw.Error)
	}
	if t := nw.Tailnet; t != nil {
		fmt.Printf(" to %q as %s %v, UDP port %d\n", t.Network, t.Self.Name, t.Self.IPs, t.UDPPort)
		if n := t.NAT; n != nil {
			yn := func(b *bool) string {
				if b == nil {
					return "?"
				}
				if *b {
					return "yes"
				}
				return "no"
			}
			fmt.Printf("this PC:    public %s, UDP %v, hard NAT %s, UPnP %s, NAT-PMP %s, PCP %s, nearest relay %s\n",
				n.PublicV4, n.UDP, yn(n.HardNAT), yn(n.UPnP), yn(n.PMP), yn(n.PCP), n.PreferredDERP)
		}
		if len(t.Self.Endpoints) > 0 {
			fmt.Printf("endpoints:  %s\n", strings.Join(t.Self.Endpoints, " "))
		}
		for _, p := range t.Peers {
			state := "offline"
			if p.Online {
				state = "online"
			}
			path := strings.ToUpper(p.Path)
			switch p.Path {
			case "direct":
				path += " " + p.Direct
			case "relay":
				path += " via " + p.Relay + " (slow)"
			case "peer-relay":
				path += " " + p.PeerRelay
			case "idle":
				path += " (run: p2pd ping " + p.Name + ")"
			}
			fmt.Printf("peer %-14s %-7s %s\n", p.Name, state, path)
		}
		for _, h := range t.Health {
			fmt.Printf("warning:    %s\n", h)
		}
	}
	return nil
}

func ping(args []string) error {
	fs, data := clientFlags("ping", args)
	count := fs.Int("c", 10, "number of pings (stops early once the path is direct)")
	pos := parseInterleaved(fs, args)
	if len(pos) != 1 {
		return errors.New("usage: p2pd ping <peer name or IP> [-c 10]")
	}
	c, err := newClient(*data)
	if err != nil {
		return err
	}
	last := ""
	for i := 0; i < *count; i++ {
		var r p2p.PingResult
		if err := c.do("POST", "/api/ping", map[string]string{"peer": pos[0]}, &r); err != nil {
			return err
		}
		switch r.Path {
		case "direct":
			fmt.Printf("pong from %s (%s) via DIRECT %s in %.0f ms\n", r.Peer, r.IP, r.Endpoint, r.LatencyMS)
			return nil
		case "peer-relay":
			fmt.Printf("pong from %s (%s) via peer relay %s in %.0f ms\n", r.Peer, r.IP, r.Endpoint, r.LatencyMS)
		case "relay":
			fmt.Printf("pong from %s (%s) via RELAY %s in %.0f ms\n", r.Peer, r.IP, r.Relay, r.LatencyMS)
		default:
			fmt.Printf("no answer from %s: %s\n", pos[0], r.Error)
		}
		last = r.Path
		time.Sleep(time.Second)
	}
	if last == "relay" {
		return errors.New("still relayed: no direct path found (see docs: firewall, hard NAT, \"p2pd status\" endpoints)")
	}
	return errors.New("no direct path")
}

func action(args []string, verb string) error {
	fs, data := clientFlags(verb, args)
	pos := parseInterleaved(fs, args)
	if len(pos) != 1 {
		return fmt.Errorf("usage: p2pd %s <id>", verb)
	}
	c, err := newClient(*data)
	if err != nil {
		return err
	}
	var v p2p.DownloadView
	if err := c.do("POST", "/api/downloads/"+pos[0]+"/"+verb, nil, &v); err != nil {
		return err
	}
	fmt.Printf("%s: %s\n", v.Name, v.State)
	return nil
}

func rm(args []string) error {
	fs, data := clientFlags("rm", args)
	del := fs.Bool("delete-file", false, "also delete the received file")
	pos := parseInterleaved(fs, args)
	if len(pos) != 1 {
		return errors.New("usage: p2pd rm <id>")
	}
	c, err := newClient(*data)
	if err != nil {
		return err
	}
	path := "/api/downloads/" + pos[0]
	if *del {
		path += "?delete_file=1"
	}
	if err := c.do("DELETE", path, nil, nil); err != nil {
		// Maybe it is an offer id.
		if err2 := c.do("DELETE", "/api/offers/"+pos[0], nil, nil); err2 != nil {
			return err
		}
	}
	fmt.Println("removed", pos[0])
	return nil
}

func human(b int64) string {
	const unit = 1024
	if b < unit {
		return fmt.Sprintf("%d B", b)
	}
	div, exp := int64(unit), 0
	for n := b / unit; n >= unit; n /= unit {
		div *= unit
		exp++
	}
	return fmt.Sprintf("%.1f %ciB", float64(b)/float64(div), "KMGTPE"[exp])
}

func eta(sec float64) string {
	if sec <= 0 {
		return "--"
	}
	return (time.Duration(sec) * time.Second).Round(time.Second).String()
}
