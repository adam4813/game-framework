// Package main is the Go Relay: a TURN server over UDP, TCP and TLS that takes short-lived credentials made from a
// shared secret. README.md is its setup guide.
package main

import (
	"crypto/tls"
	"errors"
	"fmt"
	"net"
	"net/netip"
	"strconv"
	"sync"
	"time"

	"github.com/pion/turn/v5"
)

// Config says how a Relay listens and what it relays.
type Config struct {
	Listen   netip.Addr  // the IPv4 address to bind; 0.0.0.0 is every interface
	PublicIP netip.Addr  // the IPv4 address handed to clients
	Port     int         // UDP and TCP; 0 lets the OS pick each
	TLSPort  int         // 0 lets the OS pick
	TLS      *tls.Config // nil serves no TLS

	MinPort, MaxPort uint16 // the ports relayed traffic uses; both 0 lets the OS pick

	Realm        string
	Secret       string // shared with whoever issues the credentials
	AllowPrivate bool   // relay to loopback, private, link-local, multicast and this host's own addresses

	IdleTimeout time.Duration // how long a TCP or TLS connection may be silent; 0 is idleTimeout

	// A slow link, for tests. It applies to each allocation, each direction.
	Rate  int     // bytes per second; 0 is no limit
	Queue int     // bytes that may wait for the link before it drops
	Loss  float64 // the fraction of datagrams lost
	Seed  uint64  // picks which ones
}

// Relay is a running server and the addresses it listens on. TLS is nil without a certificate.
type Relay struct {
	UDP, TCP, TLS net.Addr

	server *turn.Server
}

// Start listens and serves until Close.
func Start(config Config) (*Relay, error) {
	if config.Secret == "" {
		return nil, errors.New("no shared secret")
	}
	if !config.Listen.Is4() || !config.PublicIP.Is4() || config.PublicIP.IsUnspecified() {
		return nil, errors.New("the listen and public addresses must be IPv4, and the public one not 0.0.0.0")
	}

	peers, err := newPeers(config.PublicIP, config.AllowPrivate)
	if err != nil {
		return nil, err
	}
	var inner turn.RelayAddressGenerator = &turn.RelayAddressGeneratorStatic{
		RelayAddress: config.PublicIP.AsSlice(), Address: config.Listen.String(),
	}
	if config.MinPort != 0 || config.MaxPort != 0 {
		if config.MinPort == 0 || config.MaxPort < config.MinPort || config.MaxPort == 65535 {
			return nil, errors.New("the relay ports must be a range within 1-65534")
		}
		inner = &turn.RelayAddressGeneratorPortRange{
			RelayAddress: config.PublicIP.AsSlice(), Address: config.Listen.String(),
			MinPort: config.MinPort, MaxPort: config.MaxPort,
		}
	}
	quota := &quota{live: map[string]int{}}
	addresses := &relayAddresses{inner, peers, quota, config}

	relay := &Relay{}
	var listeners []turn.ListenerConfig
	var socket net.PacketConn
	closeAll := func() {
		if socket != nil {
			_ = socket.Close()
		}
		for _, l := range listeners {
			_ = l.Listener.Close()
		}
	}
	listen := func(port int) string { return net.JoinHostPort(config.Listen.String(), strconv.Itoa(port)) }
	addListener := func(l net.Listener) {
		listeners = append(listeners, turn.ListenerConfig{
			Listener: l, RelayAddressGenerator: addresses, PermissionHandler: peers.permit,
		})
	}

	if socket, err = net.ListenPacket("udp4", listen(config.Port)); err != nil {
		return nil, fmt.Errorf("UDP: %w", err)
	}
	relay.UDP = socket.LocalAddr()

	tcp, err := net.Listen("tcp4", listen(config.Port))
	if err != nil {
		closeAll()
		return nil, fmt.Errorf("TCP: %w", err)
	}
	relay.TCP = tcp.Addr()
	idle := config.IdleTimeout
	if idle == 0 {
		idle = idleTimeout
	}
	addListener(idleListener{tcp, idle})

	if config.TLS != nil {
		secure, err := net.Listen("tcp4", listen(config.TLSPort))
		if err != nil {
			closeAll()
			return nil, fmt.Errorf("TLS: %w", err)
		}
		relay.TLS = secure.Addr()
		addListener(tls.NewListener(idleListener{secure, idle}, config.TLS))
	}

	relay.server, err = turn.NewServer(turn.ServerConfig{
		Realm: config.Realm,
		// The TURN REST scheme: the username is <expiry>:<id> and the password its HMAC-SHA1 under the secret.
		AuthHandler:  turn.LongTermTURNRESTAuthHandler(config.Secret, nil),
		QuotaHandler: quota.allows,
		PacketConnConfigs: []turn.PacketConnConfig{
			{PacketConn: socket, RelayAddressGenerator: addresses, PermissionHandler: peers.permit},
		},
		ListenerConfigs: listeners,
	})
	if err != nil {
		closeAll()
		return nil, err
	}
	return relay, nil
}

// Close stops listening and drops every allocation.
func (r *Relay) Close() error {
	return r.server.Close()
}

// relayAddresses makes the socket each allocation relays through. Only UDP is relayed: a TURN client can also ask for
// TCP connections to peers (RFC 6062), which no game transport here needs.
type relayAddresses struct {
	turn.RelayAddressGenerator

	peers  *peers
	quota  *quota
	config Config
}

var errNoTCP = errors.New("TCP allocations are not relayed")

func (r *relayAddresses) AllocatePacketConn(conf turn.AllocateListenerConfig) (net.PacketConn, net.Addr, error) {
	if conf.Network != "udp4" {
		return nil, nil, fmt.Errorf("%s allocations are not relayed", conf.Network)
	}
	if !r.quota.take(conf.UserID) {
		return nil, nil, errQuota
	}
	conn, addr, err := r.RelayAddressGenerator.AllocatePacketConn(conf)
	if err != nil {
		r.quota.release(conf.UserID)
		return nil, nil, err
	}
	conn = &counted{r.peers.guard(conn), sync.OnceFunc(func() { r.quota.release(conf.UserID) })}
	if r.config.Rate > 0 || r.config.Loss > 0 {
		conn = newSlowLink(conn, r.config)
	}
	return conn, addr, nil
}

func (r *relayAddresses) AllocateListener(turn.AllocateListenerConfig) (net.Listener, net.Addr, error) {
	return nil, nil, errNoTCP
}

func (r *relayAddresses) AllocateConn(turn.AllocateConnConfig) (net.Conn, error) {
	return nil, errNoTCP
}
