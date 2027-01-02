package main

import (
	"fmt"
	"net"
	"net/netip"
	"slices"
	"sync"
)

// Ranges that are not the public internet, beyond what netip.Addr already tells.
var internalRanges = []netip.Prefix{
	netip.MustParsePrefix("0.0.0.0/8"),        // "this network": connecting to it reaches the host itself
	netip.MustParsePrefix("100.64.0.0/10"),    // carrier NAT, and overlay networks such as Tailscale
	netip.MustParsePrefix("192.0.0.0/24"),     // protocol assignments
	netip.MustParsePrefix("198.18.0.0/15"),    // benchmarking
	netip.MustParsePrefix("240.0.0.0/4"),      // reserved
	netip.MustParsePrefix("168.63.129.16/32"), // Azure's internal platform service
}

// peers decides where a Relay may send. Without it a client could reach the owner's internal network through the
// Relay, with a valid credential that anyone who joins a game holds.
type peers struct {
	public       netip.Addr
	host         []netip.Addr // this host's interface addresses
	allowPrivate bool

	mu    sync.Mutex
	ports map[uint16]bool // the live allocations' ports
}

func newPeers(public netip.Addr, allowPrivate bool) (*peers, error) {
	addresses, err := net.InterfaceAddrs()
	if err != nil {
		return nil, fmt.Errorf("listing this host's addresses: %w", err)
	}
	p := &peers{public: public, allowPrivate: allowPrivate, ports: map[uint16]bool{}}
	for _, address := range addresses {
		if prefix, err := netip.ParsePrefix(address.String()); err == nil {
			p.host = append(p.host, prefix.Addr().Unmap())
		}
	}
	return p, nil
}

// permit answers a client asking to exchange datagrams with an address.
func (p *peers) permit(_ net.Addr, ip net.IP) bool {
	address, ok := netip.AddrFromSlice(ip)
	if !ok {
		return false
	}
	address = address.Unmap()
	switch {
	case !address.Is4():
		return false
	case p.allowPrivate, address == p.public:
		// Two clients that both use the Relay send to each other's allocation, at the public address.
		return true
	default:
		return address.IsGlobalUnicast() && !address.IsPrivate() && !slices.Contains(p.host, address) &&
			!slices.ContainsFunc(internalRanges, func(r netip.Prefix) bool { return r.Contains(address) })
	}
}

// guard wraps an allocation's socket. A permission names only an IP, so this holds datagrams to the Relay's own public
// address to the ports of live allocations: this host's other services stay out of reach.
func (p *peers) guard(conn net.PacketConn) net.PacketConn {
	port := conn.LocalAddr().(*net.UDPAddr).AddrPort().Port()
	p.setPort(port, true)
	return &guarded{conn, p, port}
}

func (p *peers) setPort(port uint16, live bool) {
	p.mu.Lock()
	defer p.mu.Unlock()
	if live {
		p.ports[port] = true
	} else {
		delete(p.ports, port)
	}
}

func (p *peers) reaches(to net.Addr) bool {
	udp, ok := to.(*net.UDPAddr)
	if !ok {
		return false
	}
	address := udp.AddrPort()
	if p.allowPrivate || address.Addr().Unmap() != p.public {
		return true
	}
	p.mu.Lock()
	defer p.mu.Unlock()
	return p.ports[address.Port()]
}

type guarded struct {
	net.PacketConn

	peers *peers
	port  uint16
}

func (g *guarded) WriteTo(b []byte, to net.Addr) (int, error) {
	if !g.peers.reaches(to) {
		return len(b), nil // dropped, like any datagram nobody receives
	}
	return g.PacketConn.WriteTo(b, to)
}

func (g *guarded) Close() error {
	g.peers.setPort(g.port, false)
	return g.PacketConn.Close()
}
