package main

import (
	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/hmac"
	"crypto/rand"
	"crypto/sha1"
	"crypto/tls"
	"crypto/x509"
	"encoding/base64"
	"errors"
	"io"
	"math/big"
	"net"
	"net/netip"
	"slices"
	"strconv"
	"testing"
	"time"

	"github.com/pion/stun/v4"
	"github.com/pion/turn/v5"
)

const secret = "test secret"

var loopback = netip.MustParseAddr("127.0.0.1")

// credential is what the Signaling Service issues (services/signaling/src/relay.ts): a new id each time.
func credential(key string, lifetime time.Duration) (string, string) {
	username := strconv.FormatInt(time.Now().Add(lifetime).Unix(), 10) + ":" + rand.Text()
	mac := hmac.New(sha1.New, []byte(key))
	mac.Write([]byte(username))
	return username, base64.StdEncoding.EncodeToString(mac.Sum(nil))
}

// startRelay runs a Relay on loopback, on ports the OS picks, with a certificate of its own that clients trust.
func startRelay(t *testing.T, change func(*Config)) (*Relay, *x509.CertPool) {
	t.Helper()
	key, err := ecdsa.GenerateKey(elliptic.P256(), rand.Reader)
	check(t, err)
	template := &x509.Certificate{
		SerialNumber: big.NewInt(1), NotBefore: time.Now().Add(-time.Hour), NotAfter: time.Now().Add(time.Hour),
		IPAddresses: []net.IP{loopback.AsSlice()},
	}
	der, err := x509.CreateCertificate(rand.Reader, template, template, &key.PublicKey, key)
	check(t, err)
	certificate, err := x509.ParseCertificate(der)
	check(t, err)
	trusted := x509.NewCertPool()
	trusted.AddCert(certificate)

	config := Config{
		Listen: loopback, PublicIP: loopback, Realm: "test", Secret: secret,
		TLS: &tls.Config{Certificates: []tls.Certificate{{Certificate: [][]byte{der}, PrivateKey: key}}},
	}
	change(&config)
	relay, err := Start(config)
	check(t, err)
	t.Cleanup(func() { _ = relay.Close() })
	return relay, trusted
}

// allocate connects a TURN client over a transport and asks for a relayed address.
func allocate(t *testing.T, relay *Relay, trusted *x509.CertPool, transport, username, password string) (
	net.PacketConn, error,
) {
	t.Helper()
	var conn net.PacketConn
	var server net.Addr
	switch transport {
	case "udp":
		socket, err := net.ListenPacket("udp4", "127.0.0.1:0")
		check(t, err)
		conn, server = socket, relay.UDP
	case "tcp":
		stream, err := net.Dial("tcp4", relay.TCP.String())
		check(t, err)
		conn, server = turn.NewSTUNConn(stream), relay.TCP
	case "tls":
		stream, err := tls.Dial("tcp4", relay.TLS.String(), &tls.Config{RootCAs: trusted})
		check(t, err)
		conn, server = turn.NewSTUNConn(stream), relay.TLS
	}
	t.Cleanup(func() { _ = conn.Close() })

	client, err := turn.NewClient(&turn.ClientConfig{
		TURNServerAddr: server.String(), Conn: conn, Username: username, Password: password,
	})
	check(t, err)
	t.Cleanup(client.Close)
	check(t, client.Listen())
	relayed, err := client.Allocate()
	if err == nil {
		t.Cleanup(func() { _ = relayed.Close() })
	}
	return relayed, err
}

func mustAllocate(t *testing.T, relay *Relay, trusted *x509.CertPool, transport string) net.PacketConn {
	t.Helper()
	username, password := credential(secret, time.Hour)
	relayed, err := allocate(t, relay, trusted, transport, username, password)
	check(t, err)
	return relayed
}

// peer is a plain UDP socket the Relay is asked to reach.
func peer(t *testing.T) net.PacketConn {
	t.Helper()
	socket, err := net.ListenPacket("udp4", "127.0.0.1:0")
	check(t, err)
	t.Cleanup(func() { _ = socket.Close() })
	return socket
}

// receive returns the next datagram, or false if none arrives in time.
func receive(t *testing.T, conn net.PacketConn, wait time.Duration) (string, net.Addr, bool) {
	t.Helper()
	check(t, conn.SetReadDeadline(time.Now().Add(wait)))
	buffer := make([]byte, 2048)
	n, from, err := conn.ReadFrom(buffer)
	if err != nil {
		return "", nil, false
	}
	return string(buffer[:n]), from, true
}

func send(t *testing.T, from net.PacketConn, to net.Addr, data string) {
	t.Helper()
	_, err := from.WriteTo([]byte(data), to)
	check(t, err)
}

func check(t *testing.T, err error) {
	t.Helper()
	if err != nil {
		t.Fatal(err)
	}
}

func TestRelaysBothWaysOverEachTransport(t *testing.T) {
	// The port range is the binary's default.
	relay, trusted := startRelay(t, func(c *Config) { c.AllowPrivate, c.MinPort, c.MaxPort = true, 49152, 65534 })
	for _, transport := range []string{"udp", "tcp", "tls"} {
		t.Run(transport, func(t *testing.T) {
			relayed, other := mustAllocate(t, relay, trusted, transport), peer(t)

			// Over TCP and TLS, pion reads no channel frame of 4 bytes or less until more follows. Game datagrams are larger.
			send(t, relayed, other.LocalAddr(), "ping from the client")
			data, from, ok := receive(t, other, 5*time.Second)
			if !ok || data != "ping from the client" || from.String() != relayed.LocalAddr().String() {
				t.Fatalf("peer got %q from %v, want the ping from the relayed address", data, from)
			}

			send(t, other, from, "pong from the peer")
			if data, _, ok := receive(t, relayed, 5*time.Second); !ok || data != "pong from the peer" {
				t.Fatalf("client got %q, want the pong", data)
			}
		})
	}
}

func TestRefusesExpiredAndWrongCredentials(t *testing.T) {
	relay, trusted := startRelay(t, func(*Config) {})
	expiredUser, expiredPassword := credential(secret, -time.Minute)
	wrongUser, wrongPassword := credential("another secret", time.Hour)
	for _, transport := range []string{"udp", "tcp", "tls"} {
		if _, err := allocate(t, relay, trusted, transport, expiredUser, expiredPassword); err == nil {
			t.Errorf("%s: an expired credential got an allocation", transport)
		}
		if _, err := allocate(t, relay, trusted, transport, wrongUser, wrongPassword); err == nil {
			t.Errorf("%s: a wrong credential got an allocation", transport)
		}
	}
}

// Without an allocation, which only a valid credential gets, the requests that carry data forward nothing.
func TestForwardsNothingWithoutAnAllocation(t *testing.T) {
	relay, _ := startRelay(t, func(c *Config) { c.AllowPrivate = true })
	target, client := peer(t), peer(t)
	address := target.LocalAddr().(*net.UDPAddr)

	message, err := stun.Build(stun.TransactionID, stun.NewType(stun.MethodSend, stun.ClassIndication))
	check(t, err)
	check(t, stun.XORMappedAddress{IP: address.IP, Port: address.Port}.AddToAs(message, stun.AttrXORPeerAddress))
	message.Add(stun.AttrData, []byte("open relay?"))
	send(t, client, relay.UDP, string(message.Raw))
	send(t, client, relay.UDP, "\x40\x00\x00\x04data") // ChannelData for channel 0x4000
	send(t, client, relay.UDP, "raw datagram")

	if data, _, ok := receive(t, target, 500*time.Millisecond); ok {
		t.Fatalf("the Relay forwarded %q", data)
	}
}

func TestRefusesInternalPeersByDefault(t *testing.T) {
	relay, trusted := startRelay(t, func(*Config) {})
	first, second := mustAllocate(t, relay, trusted, "udp"), mustAllocate(t, relay, trusted, "tcp")

	for _, address := range []string{
		"127.0.0.2", "10.1.2.3", "172.16.0.1", "192.168.1.1", "100.100.0.1", "169.254.169.254", "224.0.0.1",
		"255.255.255.255", "0.0.0.0",
	} {
		to := &net.UDPAddr{IP: net.ParseIP(address), Port: 9}
		if _, err := first.WriteTo([]byte("inside"), to); err == nil {
			t.Errorf("%s was permitted", address)
		}
	}

	// Here the public address is loopback, so this stands for another service on the Relay's own host.
	service := peer(t)
	send(t, first, service.LocalAddr(), "inside")
	if _, _, ok := receive(t, service, 500*time.Millisecond); ok {
		t.Error("a service at the public address was reached")
	}

	// Two clients that both use the Relay still reach each other. The permission for the way back comes with the
	// first send from that side.
	send(t, second, first.LocalAddr(), "hello")
	send(t, first, second.LocalAddr(), "hello")
	if data, _, ok := receive(t, second, 5*time.Second); !ok || data != "hello" {
		t.Fatalf("one allocation got %q from the other, want hello", data)
	}
}

func TestCapsLiveAllocationsPerCredential(t *testing.T) {
	relay, trusted := startRelay(t, func(*Config) {})
	username, password := credential(secret, time.Hour)
	var held []net.PacketConn
	for i := range allocationQuota {
		relayed, err := allocate(t, relay, trusted, []string{"udp", "tcp", "tls"}[i%3], username, password)
		check(t, err)
		held = append(held, relayed)
	}
	if _, err := allocate(t, relay, trusted, "udp", username, password); err == nil {
		t.Fatalf("one credential got more than %d allocations", allocationQuota)
	}
	mustAllocate(t, relay, trusted, "udp") // another credential is not held back

	// The Relay frees the place when the client's request to end the allocation arrives.
	check(t, held[0].Close())
	deadline := time.Now().Add(5 * time.Second)
	for {
		_, err := allocate(t, relay, trusted, "udp", username, password)
		if err == nil {
			break
		}
		if time.Now().After(deadline) {
			t.Fatalf("an ended allocation's place was not freed: %v", err)
		}
		time.Sleep(50 * time.Millisecond)
	}
}

func TestClosesSilentConnections(t *testing.T) {
	const idle = time.Second
	relay, trusted := startRelay(t, func(c *Config) { c.IdleTimeout = idle })
	dial := func(address net.Addr) net.Conn {
		conn, err := net.Dial("tcp4", address.String())
		check(t, err)
		t.Cleanup(func() { _ = conn.Close() })
		check(t, conn.SetDeadline(time.Now().Add(10*time.Second)))
		return conn
	}
	secure := func() net.Conn {
		conn := tls.Client(dial(relay.TLS), &tls.Config{RootCAs: trusted, ServerName: loopback.String()})
		check(t, conn.Handshake())
		return conn
	}

	// One that keeps sending stays open well past the timeout.
	busy := secure()
	request, err := stun.Build(stun.TransactionID, stun.BindingRequest)
	check(t, err)
	for range 8 {
		time.Sleep(idle / 4)
		_, err := busy.Write(request.Raw)
		check(t, err)
		_, err = busy.Read(make([]byte, 1500))
		check(t, err)
	}

	garbage := dial(relay.TLS)
	_, err = garbage.Write([]byte("not a TLS handshake"))
	check(t, err)

	for name, conn := range map[string]net.Conn{
		"TCP": dial(relay.TCP), "TLS before its handshake": dial(relay.TLS), "TLS": secure(),
		"a failed TLS handshake": garbage,
	} {
		// Reads to the end: a TLS alert may come before it.
		var timeout net.Error
		if _, err := io.Copy(io.Discard, conn); errors.As(err, &timeout) && timeout.Timeout() {
			t.Errorf("%s: the connection was left open", name)
		}
	}
}

func TestRateLimitPacesAndDrops(t *testing.T) {
	const rate, queue, size, sent = 100_000, 10_000, 1000, 100
	relay, trusted := startRelay(t, func(c *Config) { c.AllowPrivate, c.Rate, c.Queue = true, rate, queue })
	relayed, sink := mustAllocate(t, relay, trusted, "udp"), peer(t)

	// Read while sending: a datagram left waiting in the socket would be timed late, and the rest would look too fast.
	done := make(chan []time.Time)
	check(t, sink.SetReadDeadline(time.Now().Add(2*time.Second)))
	go func() {
		var arrived []time.Time
		buffer := make([]byte, 2048)
		for {
			if _, _, err := sink.ReadFrom(buffer); err != nil {
				done <- arrived
				return
			}
			arrived = append(arrived, time.Now())
		}
	}()
	for range sent {
		send(t, relayed, sink.LocalAddr(), string(make([]byte, size)))
	}
	arrived := <-done

	// The queue holds 10 of the burst, and a few more fit while it is being sent.
	if len(arrived) < 5 || len(arrived) > sent/2 {
		t.Fatalf("%d of %d arrived, want about %d", len(arrived), sent, queue/size)
	}
	took, atRate := arrived[len(arrived)-1].Sub(arrived[0]), time.Duration(len(arrived)-1)*time.Second*size/rate
	if took < atRate*8/10 {
		t.Errorf("%d datagrams took %v, faster than the limit allows (%v)", len(arrived), took, atRate)
	}
}

func TestLossFollowsTheSeed(t *testing.T) {
	const sent = 40
	survivors := func(seed uint64) []string {
		relay, trusted := startRelay(t, func(c *Config) { c.AllowPrivate, c.Loss, c.Seed = true, 0.5, seed })
		relayed, sink := mustAllocate(t, relay, trusted, "udp"), peer(t)
		for i := range sent {
			send(t, relayed, sink.LocalAddr(), strconv.Itoa(i))
			time.Sleep(time.Millisecond)
		}
		var got []string
		for {
			data, _, ok := receive(t, sink, 500*time.Millisecond)
			if !ok {
				return got
			}
			got = append(got, data)
		}
	}

	first := survivors(7)
	if len(first) == 0 || len(first) == sent {
		t.Fatalf("%d of %d survived a loss of one half", len(first), sent)
	}
	if again := survivors(7); !slices.Equal(first, again) {
		t.Errorf("the same seed lost different datagrams:\n%v\n%v", first, again)
	}
}
