package p2p

import (
	"context"
	"encoding/base64"
	"encoding/json"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func TestInternetReverseTransferWhenSenderIsUnreachable(t *testing.T) {
	base := t.TempDir()
	sender := newLANNode(t, filepath.Join(base, "sender"), false)
	defer sender.Close()
	receiver := newLANNode(t, filepath.Join(base, "receiver"), false)
	defer receiver.Close()

	file, wantHash := randomFile(t, base, 5<<20+7)
	offer, link, err := sender.CreateOffer(file)
	if err != nil {
		t.Fatal(err)
	}
	invite, err := ParseInvite(link)
	if err != nil || !invite.Reverse {
		t.Fatalf("expected a reverse-capable invite: %v", err)
	}
	invite.LAN = []string{"127.0.0.1:0"}

	// A local socket models the receiver's public address. The production
	// signaling handler separately enforces public-only destinations.
	var ticket reverseTicket
	download, err := receiver.startDownload(invite.Encode(), "", func(d *Download) {
		signal := receiver.prepareReverse(d, []string{receiver.lanLn.Addr().String()})
		raw, decodeErr := base64.RawURLEncoding.DecodeString(signal)
		var message reverseSignal
		if decodeErr != nil || json.Unmarshal(raw, &message) != nil {
			t.Fatal("the receiver did not issue a signed connection request")
		}
		ticket = message.Ticket
	})
	if err != nil {
		t.Fatal(err)
	}
	connErr := make(chan error, 1)
	go func() { connErr <- sender.sendReverse(context.Background(), ticket, offer.Token) }()

	view := waitState(t, download, StateCompleted, 15*time.Second)
	if view.Received != invite.Size || fileSum(t, view.FinalPath) != wantHash {
		t.Fatal("the reverse connection did not deliver the verified file")
	}
	select {
	case err := <-connErr:
		if err != nil {
			t.Fatal(err)
		}
	case <-time.After(5 * time.Second):
		t.Fatal("the direct socket stayed open after the download")
	}
	if _, exists := receiver.reversePending.Load(ticket.Nonce); exists {
		t.Fatal("the one-time ticket was not consumed")
	}
}

func TestReverseSignalRequiresOfferProofAndPublicAddress(t *testing.T) {
	node := newLANNode(t, t.TempDir(), false)
	defer node.Close()
	path, _ := randomFile(t, t.TempDir(), 128)
	offer, _, err := node.CreateOffer(path)
	if err != nil {
		t.Fatal(err)
	}
	ticket := reverseTicket{Offer: offer.ID, Nonce: randID(16), Pin: strings.Repeat("ab", 32),
		Hosts: []string{"[2001:4860::1]:38492"}, Until: time.Now().Add(time.Minute / 2).Unix()}
	check := func(token string) error {
		t.Helper()
		body, _ := json.Marshal(reverseSignal{Ticket: ticket, Proof: reverseProof(token, "signal", ticket)})
		_, err := node.checkReverseSignal(base64.RawURLEncoding.EncodeToString(body))
		return err
	}
	if err := check(offer.Token); err != nil {
		t.Fatal(err)
	}
	if err := check("unauthorized"); err == nil {
		t.Fatal("accepted an invalid proof")
	}
	ticket.Hosts = []string{"127.0.0.1:38492"}
	if err := check(offer.Token); err == nil {
		t.Fatal("accepted a loopback endpoint")
	}
	ticket.Hosts = []string{"[2001:4860::1]:38492"}
	ticket.Until = time.Now().Add(-time.Second).Unix()
	if err := check(offer.Token); err == nil {
		t.Fatal("accepted an expired request")
	}
}
