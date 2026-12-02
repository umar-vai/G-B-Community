package p2p

import (
	"context"
	"crypto/rand"
	"encoding/xml"
	"errors"
	"io"
	"net"
	"net/http"
	"net/netip"
	"net/url"
	"time"

	"github.com/huin/goupnp"
	igd1 "github.com/huin/goupnp/dcps/internetgateway1"
	igd2 "github.com/huin/goupnp/dcps/internetgateway2"
	"github.com/huin/goupnp/httpu"
	"github.com/huin/goupnp/ssdp"
	"tailscale.com/net/netmon"
)

const routerLease = 2 * time.Hour

type routerMapping struct {
	endpoint netip.AddrPort
	gateway  netip.Addr
	local    netip.Addr
	expires  time.Time
}

type portMapper interface {
	GetExternalIPAddressCtx(context.Context) (string, error)
	AddPortMappingCtx(context.Context, string, uint16, string, uint16, string, bool, string, uint32) error
}

func (n *Node) mappedEndpoint() netip.AddrPort {
	mapping := n.router.Load()
	if mapping == nil || time.Until(mapping.expires) < time.Minute {
		return netip.AddrPort{}
	}
	gateway, local, ok := netmon.LikelyHomeRouterIP()
	if !ok || gateway != mapping.gateway || local != mapping.local {
		return netip.AddrPort{}
	}
	return mapping.endpoint
}

func (n *Node) apiMapRouter(w http.ResponseWriter, r *http.Request) {
	if !n.routerSetup.TryLock() {
		writeJSON(w, http.StatusConflict, apiError{"router setup is already running"})
		return
	}
	defer n.routerSetup.Unlock()
	if n.lanLn == nil {
		writeJSON(w, http.StatusConflict, apiError{"the transfer listener is unavailable"})
		return
	}
	if n.mappedEndpoint().IsValid() {
		w.WriteHeader(http.StatusNoContent)
		return
	}
	ctx, cancel := context.WithTimeout(r.Context(), 12*time.Second)
	defer cancel()
	gateway, local, ok := netmon.LikelyHomeRouterIP()
	if !ok || !gateway.Is4() || !gateway.IsPrivate() || !local.Is4() || !local.IsPrivate() {
		writeJSON(w, http.StatusConflict, apiError{"no supported local IPv4 router was found"})
		return
	}
	listener, ok := n.lanLn.Addr().(*net.TCPAddr)
	if !ok || (!listener.IP.IsUnspecified() && !listener.IP.Equal(local.AsSlice())) {
		writeJSON(w, http.StatusConflict, apiError{"the transfer listener is not bound to the router's network"})
		return
	}
	mappers, err := routerMappers(ctx, gateway, local)
	if err != nil {
		writeJSON(w, http.StatusConflict, apiError{err.Error()})
		return
	}
	mapping, err := requestRouterMapping(ctx, mappers, gateway, local, uint16(n.lanPort))
	if err != nil {
		writeJSON(w, http.StatusConflict, apiError{err.Error()})
		return
	}
	n.router.Store(mapping)
	w.WriteHeader(http.StatusNoContent)
}

func requestRouterMapping(ctx context.Context, mappers []portMapper, gateway, local netip.Addr, listenerPort uint16) (*routerMapping, error) {
	nonPublic := false
	for _, mapper := range mappers {
		check, cancel := context.WithTimeout(ctx, 2*time.Second)
		wan, err := mapper.GetExternalIPAddressCtx(check)
		cancel()
		if err != nil {
			continue
		}
		ip, err := netip.ParseAddr(wan)
		if err != nil || !ip.Is4() || !publicEndpoint(ip) {
			nonPublic = true
			continue
		}
		// Use a randomly selected high port. A conflict is preserved
		// by the router. We do not ask for a permanent mapping.
		var entropy [1]byte
		if _, err = rand.Read(entropy[:]); err != nil {
			return nil, err
		}
		port := 49152 + uint16(entropy[0])*64
		check, cancel = context.WithTimeout(ctx, 3*time.Second)
		err = mapper.AddPortMappingCtx(check, "", port, "TCP", listenerPort, local.String(),
			true, "GB Direct Transfer "+randID(6), uint32(routerLease/time.Second))
		cancel()
		if err == nil {
			return &routerMapping{netip.AddrPortFrom(ip, port), gateway, local, time.Now().Add(routerLease)}, nil
		}
	}
	if nonPublic {
		return nil, errors.New("the router has no public IPv4 address (double NAT or ISP CGNAT may be in use)")
	}
	return nil, errors.New("the router did not grant a temporary TCP port through UPnP")
}

func routerMappers(ctx context.Context, gateway, local netip.Addr) ([]portMapper, error) {
	client, err := httpu.NewHTTPUClientAddr(local.String())
	if err != nil {
		return nil, errors.New("could not open local router discovery")
	}
	defer client.Close()
	discovery, cancel := context.WithTimeout(ctx, 2500*time.Millisecond)
	responses, err := ssdp.RawSearch(discovery, client, "upnp:rootdevice", 2)
	cancel()
	if err != nil {
		return nil, errors.New("UPnP router discovery failed")
	}
	httpClient := http.Client{
		Transport: &http.Transport{DialContext: (&net.Dialer{
			LocalAddr: &net.TCPAddr{IP: net.IP(local.AsSlice())}, Timeout: 2 * time.Second,
		}).DialContext, DisableKeepAlives: true},
		Timeout: 3 * time.Second, CheckRedirect: func(*http.Request, []*http.Request) error {
			return http.ErrUseLastResponse
		},
	}
	var mappers []portMapper
	for _, response := range responses {
		loc, err := response.Location()
		if err != nil || !localRouterURL(loc, gateway) {
			continue
		}
		req, err := http.NewRequestWithContext(ctx, http.MethodGet, loc.String(), nil)
		if err != nil {
			continue
		}
		reply, err := httpClient.Do(req)
		if err != nil {
			continue
		}
		var root goupnp.RootDevice
		if reply.StatusCode == http.StatusOK {
			err = xml.NewDecoder(io.LimitReader(reply.Body, 512<<10)).Decode(&root)
		} else {
			err = errors.New("router description rejected")
		}
		reply.Body.Close()
		if err != nil {
			continue
		}
		base := loc
		if parsed, err := url.Parse(root.URLBaseStr); err == nil && localRouterURL(parsed, gateway) {
			base = parsed
		}
		root.SetURLBase(base)
		add := func(service *goupnp.ServiceClient, mapper portMapper) {
			if localRouterURL(&service.SOAPClient.EndpointURL, gateway) {
				service.SOAPClient.HTTPClient = httpClient
				mappers = append(mappers, mapper)
			}
		}
		ip2, _ := igd2.NewWANIPConnection2ClientsFromRootDevice(&root, loc)
		for _, c := range ip2 {
			add(c.GetServiceClient(), c)
		}
		ip1, _ := igd1.NewWANIPConnection1ClientsFromRootDevice(&root, loc)
		for _, c := range ip1 {
			add(c.GetServiceClient(), c)
		}
		ppp, _ := igd1.NewWANPPPConnection1ClientsFromRootDevice(&root, loc)
		for _, c := range ppp {
			add(c.GetServiceClient(), c)
		}
		if len(mappers) > 0 {
			return mappers, nil
		}
	}
	return nil, errors.New("the local router did not advertise UPnP port mapping")
}

func localRouterURL(u *url.URL, gateway netip.Addr) bool {
	return u != nil && u.Scheme == "http" && u.User == nil && u.Hostname() == gateway.String()
}
