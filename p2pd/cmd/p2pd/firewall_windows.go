//go:build windows

package main

import (
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strconv"
	"strings"
	"syscall"
	"unsafe"

	"golang.org/x/sys/windows"
	"golang.org/x/sys/windows/registry"

	"gb/p2pd/p2p"
)

// Windows Firewall rules for p2pd.exe.
//
// Without them a sender's LAN listener (TCP 38492) is unreachable for the
// receiver, and inbound UDP for hole punching (41642) is dropped. Windows'
// own "allow access" popup only covers the current network type, and
// pressing Cancel there creates Block rules that beat any Allow rule.
//
//	p2pd firewall check    exit 0 if the rules are in place, 3 if not (JSON on stdout)
//	p2pd firewall add      (re)create the rules; asks for admin rights (UAC) itself
//	p2pd firewall remove   delete them
//
// Rules are tied to this exe's path and the selected listener ports. They
// cover every network type (private, public, domain): Windows marks most
// home Wi-Fi networks as Public, where a Private-only rule does nothing.
// That is the same scope as Windows' popup rules and Tailscale's installer.

const (
	ruleTCP    = "GB p2pd - same Wi-Fi (TCP)"
	ruleUDP    = "GB p2pd - internet (UDP)"
	ruleDirect = "GB p2pd - direct internet (TCP)"
)

type fwCheck struct {
	Program    string   `json:"program"`
	TCPPort    int      `json:"tcp_port"`
	UDPPort    int      `json:"udp_port"`
	DirectOpen bool     `json:"direct_open"`
	TCPOpen    bool     `json:"tcp_open"`
	UDPOpen    bool     `json:"udp_open"`
	Blocked    []string `json:"blocked,omitempty"` // Block rules that name this program
	OK         bool     `json:"ok"`
	Admin      bool     `json:"admin"`
	Problems   []string `json:"problems,omitempty"`
}

func firewall(args []string) error {
	if len(args) < 1 {
		return errors.New("usage: p2pd firewall <check|add|remove> [-lan-port 38492] [-udp-port 41642]")
	}
	verb := args[0]
	fs := flag.NewFlagSet("firewall", flag.ExitOnError)
	lanPort := fs.Int("lan-port", p2p.DefaultLANPort, "same-network TCP port")
	udpPort := fs.Int("udp-port", 41642, "internet-path UDP port")
	desktop := fs.Bool("desktop", false, "configure TCP for the desktop, without legacy UDP")
	direct := fs.Bool("direct", false, "allow direct internet TCP on Private networks")
	fs.Parse(args[1:])
	if *lanPort < 1 || *lanPort > 65535 || *udpPort < 1 || *udpPort > 65535 {
		return errors.New("firewall ports must be between 1 and 65535")
	}
	exe, err := os.Executable()
	if err != nil {
		return err
	}
	exe, _ = filepath.Abs(exe)

	switch verb {
	case "check":
		c := fwInspect(exe, *lanPort, *udpPort, *desktop)
		b, _ := json.MarshalIndent(c, "", "  ")
		fmt.Println(string(b))
		if !c.OK {
			os.Exit(3)
		}
		return nil
	case "add", "remove":
		if !isAdmin() {
			// The elevated copy needs the subcommand name too; without it
			// it runs "p2pd add ..." and exits 2 from usage().
			code, err := runElevated(exe, append([]string{"firewall"}, args...))
			if err != nil {
				return err
			}
			if code != 0 {
				return fmt.Errorf("the elevated helper failed (exit code %d)", code)
			}
		} else if err := fwApply(verb, exe, *lanPort, *udpPort, *desktop, *direct); err != nil {
			return err
		}
		if verb == "add" {
			c := fwInspect(exe, *lanPort, *udpPort, *desktop)
			if !c.OK || (*direct && !c.DirectOpen) {
				return fmt.Errorf("rules were added but the check still fails: %s", strings.Join(c.Problems, "; "))
			}
			fmt.Println("Windows Firewall rules updated.")
		} else {
			fmt.Println("GB p2pd firewall rules removed.")
		}
		return nil
	}
	return fmt.Errorf("unknown firewall command %q", verb)
}

func netsh(args ...string) error {
	cmd := exec.Command("netsh", append([]string{"advfirewall", "firewall"}, args...)...)
	cmd.SysProcAttr = &syscall.SysProcAttr{HideWindow: true}
	out, err := cmd.CombinedOutput()
	if err != nil {
		return fmt.Errorf("netsh %s: %v: %s", strings.Join(args, " "), err, strings.TrimSpace(string(out)))
	}
	return nil
}

// fwApply manages only the two rules owned by GB for this installation.
// Explicit blocks may come from an administrator and take precedence.
func fwApply(verb, exe string, lanPort, udpPort int, desktop, direct bool) error {
	_ = netsh("delete", "rule", "name="+ruleTCP, "program="+exe)
	_ = netsh("delete", "rule", "name="+ruleUDP, "program="+exe)
	if verb == "remove" || desktop {
		_ = netsh("delete", "rule", "name="+ruleDirect, "program="+exe)
	}
	if verb == "remove" {
		return nil
	}
	if err := netsh("add", "rule", "name="+ruleTCP, "dir=in", "action=allow", "program="+exe,
		"protocol=TCP", "localport="+strconv.Itoa(lanPort), "remoteip=LocalSubnet", "profile=any", "enable=yes",
		"description=GB transfers: receivers on the same Wi-Fi/LAN pull files from this PC (TLS, per-file token)."); err != nil {
		return err
	}
	if desktop {
		if !direct {
			return nil
		}
		return netsh("add", "rule", "name="+ruleDirect, "dir=in", "action=allow",
			"program="+exe, "protocol=TCP", "localport="+strconv.Itoa(lanPort),
			"profile=private", "enable=yes", "description=GB direct internet file transfers on trusted private networks.")
	}
	return netsh("add", "rule", "name="+ruleUDP, "dir=in", "action=allow", "program="+exe,
		"protocol=UDP", "localport="+strconv.Itoa(udpPort), "profile=any", "enable=yes",
		"description=GB transfers: WireGuard UDP for direct (hole-punched) internet paths.")
}

// fwInspect reads the local firewall rules from the registry, which works
// without admin rights and does not depend on the Windows display language.
// Group-policy rules are not read.
func fwInspect(exe string, lanPort, udpPort int, desktop bool) fwCheck {
	c := fwCheck{Program: exe, TCPPort: lanPort, UDPPort: udpPort, Admin: isAdmin()}
	k, err := registry.OpenKey(registry.LOCAL_MACHINE,
		`SYSTEM\CurrentControlSet\Services\SharedAccess\Parameters\FirewallPolicy\FirewallRules`, registry.QUERY_VALUE)
	if err != nil {
		c.Problems = append(c.Problems, "cannot read firewall rules: "+err.Error())
		return c
	}
	defer k.Close()
	names, _ := k.ReadValueNames(-1)
	type cover struct{ public, private bool }
	var tcp, udp cover
	for _, name := range names {
		v, _, err := k.GetStringValue(name)
		if err != nil {
			continue
		}
		f := parseRule(v)
		if !strings.EqualFold(f["Dir"], "In") || !strings.EqualFold(f["Active"], "TRUE") {
			continue
		}
		app := os.ExpandEnv(f["App"])
		if app == "" || !strings.EqualFold(filepath.Clean(app), filepath.Clean(exe)) {
			continue
		}
		if strings.EqualFold(f["Action"], "Block") {
			c.Blocked = append(c.Blocked, f["Name"])
			continue
		}
		if !strings.EqualFold(f["Action"], "Allow") {
			continue
		}
		prof := f["Profile"] // "" = all; several Profile= fields are joined with ","
		pub := prof == "" || strings.Contains(prof, "Public")
		priv := prof == "" || strings.Contains(prof, "Private")
		proto := f["Protocol"]
		if (proto == "" || proto == "6") && portCovered(f["LPort"], lanPort) {
			if f["Name"] == ruleDirect && priv {
				c.DirectOpen = true
			} else {
				tcp.public, tcp.private = tcp.public || pub, tcp.private || priv
			}
		}
		if (proto == "" || proto == "17") && portCovered(f["LPort"], udpPort) {
			udp.public, udp.private = udp.public || pub, udp.private || priv
		}
	}
	c.TCPOpen = tcp.public && tcp.private
	c.UDPOpen = udp.public && udp.private
	if !c.TCPOpen {
		c.Problems = append(c.Problems, fmt.Sprintf("no Allow rule for TCP %d on all network types", lanPort))
	}
	if !desktop && !c.UDPOpen {
		c.Problems = append(c.Problems, fmt.Sprintf("no Allow rule for UDP %d on all network types", udpPort))
	}
	if len(c.Blocked) > 0 {
		c.Problems = append(c.Problems, "Block rules for this program: "+strings.Join(c.Blocked, ", "))
	}
	c.OK = c.TCPOpen && (desktop || c.UDPOpen) && len(c.Blocked) == 0
	return c
}

// parseRule splits "v2.30|Action=Allow|Dir=In|...|". Repeated keys (Profile)
// are joined with commas.
func parseRule(v string) map[string]string {
	out := map[string]string{}
	for _, part := range strings.Split(v, "|") {
		key, val, ok := strings.Cut(part, "=")
		if !ok {
			continue
		}
		if old, dup := out[key]; dup {
			val = old + "," + val
		}
		out[key] = val
	}
	return out
}

// portCovered: "" or "*" means any port; otherwise a comma list of ports
// and ranges ("38492", "1000-2000").
func portCovered(spec string, port int) bool {
	if spec == "" || spec == "*" {
		return true
	}
	for _, p := range strings.Split(spec, ",") {
		lo, hi, isRange := strings.Cut(p, "-")
		a, err := strconv.Atoi(strings.TrimSpace(lo))
		if err != nil {
			continue
		}
		b := a
		if isRange {
			if b, err = strconv.Atoi(strings.TrimSpace(hi)); err != nil {
				continue
			}
		}
		if port >= a && port <= b {
			return true
		}
	}
	return false
}

func isAdmin() bool {
	var sid *windows.SID
	if err := windows.AllocateAndInitializeSid(&windows.SECURITY_NT_AUTHORITY, 2,
		windows.SECURITY_BUILTIN_DOMAIN_RID, windows.DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &sid); err != nil {
		return false
	}
	defer windows.FreeSid(sid)
	ok, err := windows.Token(0).IsMember(sid)
	return err == nil && ok
}

type shellExecuteInfo struct {
	cbSize       uint32
	fMask        uint32
	hwnd         uintptr
	lpVerb       *uint16
	lpFile       *uint16
	lpParameters *uint16
	lpDirectory  *uint16
	nShow        int32
	hInstApp     uintptr
	lpIDList     uintptr
	lpClass      *uint16
	hkeyClass    uintptr
	dwHotKey     uint32
	hIcon        uintptr
	hProcess     windows.Handle
}

// runElevated starts this exe again with "runas" (the UAC prompt) and waits.
func runElevated(exe string, args []string) (uint32, error) {
	const seeMaskNoCloseProcess = 0x40
	params := make([]string, len(args))
	for i, a := range args {
		params[i] = syscall.EscapeArg(a)
	}
	verb, _ := windows.UTF16PtrFromString("runas")
	file, _ := windows.UTF16PtrFromString(exe)
	par, _ := windows.UTF16PtrFromString(strings.Join(params, " "))
	info := shellExecuteInfo{fMask: seeMaskNoCloseProcess, lpVerb: verb, lpFile: file, lpParameters: par, nShow: windows.SW_HIDE}
	info.cbSize = uint32(unsafe.Sizeof(info))
	proc := windows.NewLazySystemDLL("shell32.dll").NewProc("ShellExecuteExW")
	if r, _, err := proc.Call(uintptr(unsafe.Pointer(&info))); r == 0 {
		if errors.Is(err, windows.ERROR_CANCELLED) {
			return 0, errors.New("administrator permission was not given")
		}
		return 0, fmt.Errorf("could not ask for administrator rights: %v", err)
	}
	if info.hProcess == 0 {
		return 0, errors.New("the elevated helper did not start")
	}
	defer windows.CloseHandle(info.hProcess)
	windows.WaitForSingleObject(info.hProcess, windows.INFINITE)
	var code uint32
	if err := windows.GetExitCodeProcess(info.hProcess, &code); err != nil {
		return 0, err
	}
	return code, nil
}
