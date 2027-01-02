package main

// The test options: an allocation's traffic crosses a link with a rate limit and loss, both ways.

import (
	"math/rand/v2"
	"net"
	"slices"
	"sync"
	"time"
)

type datagram struct {
	data []byte
	from net.Addr
}

type slowLink struct {
	net.PacketConn

	up, down *pipe
	received chan datagram
	closed   chan struct{}
	readErr  error // set before closed is
}

func newSlowLink(conn net.PacketConn, config Config) *slowLink {
	closed := make(chan struct{})
	l := &slowLink{
		PacketConn: conn,
		up:         newPipe(config, 0, closed),
		down:       newPipe(config, 1, closed),
		received:   make(chan datagram),
		closed:     closed,
	}
	go l.read()
	return l
}

func (l *slowLink) read() {
	buffer := make([]byte, 65536)
	for {
		n, from, err := l.PacketConn.ReadFrom(buffer)
		if err != nil {
			l.readErr = err
			close(l.closed)
			return
		}
		l.down.pass(buffer[:n], func(data []byte) {
			select {
			case l.received <- datagram{data, from}:
			case <-l.closed:
			}
		})
	}
}

func (l *slowLink) ReadFrom(b []byte) (int, net.Addr, error) {
	select {
	case d := <-l.received:
		return copy(b, d.data), d.from, nil
	case <-l.closed:
		return 0, nil, l.readErr
	}
}

func (l *slowLink) WriteTo(b []byte, to net.Addr) (int, error) {
	l.up.pass(b, func(data []byte) { _, _ = l.PacketConn.WriteTo(data, to) })
	return len(b), nil
}

// pipe is one direction: it loses datagrams, then sends them in order at the rate, dropping what the queue can't hold.
type pipe struct {
	rate, queue int
	loss        float64

	mu     sync.Mutex
	random *rand.Rand
	free   time.Time // when the link has sent all it holds
	due    chan func()
}

func newPipe(config Config, direction uint64, closed <-chan struct{}) *pipe {
	p := &pipe{
		rate: config.Rate, queue: config.Queue, loss: config.Loss,
		random: rand.New(rand.NewPCG(config.Seed, direction)),
	}
	if p.rate > 0 {
		p.due = make(chan func(), 4096)
		go func() {
			for {
				select {
				case deliver := <-p.due:
					deliver()
				case <-closed:
					return
				}
			}
		}()
	}
	return p
}

// pass delivers a copy of data, later or never.
func (p *pipe) pass(data []byte, deliver func([]byte)) {
	p.mu.Lock()
	defer p.mu.Unlock()
	if p.loss > 0 && p.random.Float64() < p.loss {
		return
	}
	data = slices.Clone(data)
	if p.rate <= 0 {
		deliver(data)
		return
	}
	now := time.Now()
	if p.free.Before(now) {
		p.free = now
	}
	if p.free.Sub(now).Seconds()*float64(p.rate)+float64(len(data)) > float64(p.queue) {
		return
	}
	at := p.free.Add(time.Duration(float64(len(data)) / float64(p.rate) * float64(time.Second)))
	select {
	case p.due <- func() { time.Sleep(time.Until(at)); deliver(data) }:
		p.free = at
	default:
	}
}
