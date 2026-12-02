package p2p

import (
	"encoding/base64"
	"encoding/json"
	"errors"
	"net/netip"
	"strings"
)

// InvitePrefix starts every invite link. The GB client renders messages that
// contain one as a transfer card; other Telegram clients just show the link.
const InvitePrefix = "gb://transfer/"

// Invite is everything a receiver needs to pull one offered file.
//
// v1 had a single address. v2 adds the sender's LAN addresses and its LAN
// certificate fingerprint: the receiver tries those first (same Wi-Fi, full
// LAN speed) and falls back to Addr over the GB network.
type Invite struct {
	V       int      `json:"v"`
	Addr    string   `json:"a,omitempty"` // sender's peer server over the GB network (tailnet IP); empty = LAN only
	Reverse bool     `json:"r,omitempty"` // sender supports initiating a reverse connection
	WAN     []string `json:"w,omitempty"` // publicly reachable TLS endpoint candidates
	LAN     []string `json:"l,omitempty"` // sender's LAN host:port list (TLS)
	Cert    string   `json:"f,omitempty"` // hex SHA-256 of the sender's LAN certificate
	ID      string   `json:"i"`
	Token   string   `json:"t"`
	Name    string   `json:"n"`
	Size    int64    `json:"s"`
}

func (inv Invite) Encode() string {
	data, _ := json.Marshal(inv)
	return InvitePrefix + base64.RawURLEncoding.EncodeToString(data)
}

func ParseInvite(s string) (Invite, error) {
	s = strings.TrimSpace(s)
	if i := strings.Index(s, InvitePrefix); i > 0 {
		s = s[i:] // tolerate text around the link (a pasted message)
	}
	if !strings.HasPrefix(s, InvitePrefix) {
		return Invite{}, errors.New("not a gb:// transfer invite")
	}
	s = strings.TrimPrefix(s, InvitePrefix)
	if end := strings.IndexAny(s, " \t\r\n"); end >= 0 {
		s = s[:end]
	}
	data, err := base64.RawURLEncoding.DecodeString(s)
	if err != nil {
		return Invite{}, errors.New("invite is damaged")
	}
	var inv Invite
	if err := json.Unmarshal(data, &inv); err != nil {
		return Invite{}, errors.New("invite is damaged")
	}
	if inv.V < 1 || inv.V > 2 || inv.ID == "" || inv.Token == "" || inv.Size < 0 {
		return Invite{}, errors.New("unsupported or incomplete invite")
	}
	if inv.Addr == "" && (len(inv.LAN)+len(inv.WAN) == 0 || inv.Cert == "") {
		return Invite{}, errors.New("invite has no address to reach the sender")
	}
	if len(inv.LAN)+len(inv.WAN) > 0 && len(inv.Cert) != 64 {
		return Invite{}, errors.New("invite has a damaged LAN fingerprint")
	}
	if len(inv.LAN) > 16 {
		inv.LAN = inv.LAN[:16]
	}
	if len(inv.WAN) > 8 {
		return Invite{}, errors.New("too many internet endpoints")
	}
	for _, raw := range inv.WAN {
		addr, err := netip.ParseAddrPort(raw)
		if err != nil || addr.Port() == 0 || !publicEndpoint(addr.Addr()) {
			return Invite{}, errors.New("invalid internet endpoint")
		}
	}
	return inv, nil
}
