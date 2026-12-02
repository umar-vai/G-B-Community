package p2p

import (
	"context"
	"net/netip"
	"net/url"
	"strings"
	"testing"
	"time"
)

type testRouter struct {
	publicIP string
	opened   bool
	protocol string
	internal uint16
	local    string
	lease    uint32
}

func (r *testRouter) GetExternalIPAddressCtx(context.Context) (string, error) {
	return r.publicIP, nil
}

func (r *testRouter) AddPortMappingCtx(_ context.Context, _ string, _ uint16, protocol string, internal uint16, local string, enabled bool, _ string, lease uint32) error {
	r.opened, r.protocol, r.internal, r.local, r.lease = enabled, protocol, internal, local, lease
	return nil
}

func TestRouterMappingUsesOnlyTemporaryTransferPort(t *testing.T) {
	router := &testRouter{publicIP: "1.1.1.1"}
	gateway := netip.MustParseAddr("192.168.1.1")
	local := netip.MustParseAddr("192.168.1.10")
	mapping, err := requestRouterMapping(context.Background(), []portMapper{router}, gateway, local, 38492)
	if err != nil {
		t.Fatal(err)
	}
	if !router.opened || router.protocol != "TCP" || router.internal != 38492 ||
		router.local != local.String() || router.lease != uint32(routerLease/time.Second) {
		t.Fatalf("unexpected mapping request: %+v", router)
	}
	if mapping.gateway != gateway || mapping.local != local ||
		mapping.endpoint.Addr().String() != router.publicIP || mapping.endpoint.Port() < 49152 ||
		time.Until(mapping.expires) > routerLease {
		t.Fatalf("unexpected public endpoint: %+v", mapping)
	}
}

func TestRouterMappingRejectsNonPublicWAN(t *testing.T) {
	for _, address := range []string{"100.64.12.34", "10.1.2.3", "192.168.1.2", "0.0.0.0"} {
		router := &testRouter{publicIP: address}
		_, err := requestRouterMapping(context.Background(), []portMapper{router},
			netip.MustParseAddr("192.168.1.1"), netip.MustParseAddr("192.168.1.10"), 38492)
		if err == nil || !strings.Contains(err.Error(), "no public IPv4") || router.opened {
			t.Fatalf("%s: changed the router or omitted the no-public-address error: %v", address, err)
		}
	}
}

func TestRouterDiscoveryRejectsNonGatewayURLs(t *testing.T) {
	gateway := netip.MustParseAddr("192.168.1.1")
	for _, raw := range []string{
		"http://192.168.1.1:4000/igd.xml",
		"http://192.168.1.2/control",
		"http://169.254.169.254/control",
		"http://192.168.1.1@example.com/control",
		"http://example.com/control",
	} {
		u, err := url.Parse(raw)
		if err != nil {
			t.Fatal(err)
		}
		if got := localRouterURL(u, gateway); got != (raw == "http://192.168.1.1:4000/igd.xml") {
			t.Fatalf("unexpected router URL validation for %q: %v", raw, got)
		}
	}
}
