package main

import (
	"net"
	"time"
)

// idleTimeout is how long a TCP or TLS connection may send nothing before it is closed. A TURN client that holds an
// allocation refreshes it, or its permissions, sooner than this: both expire after 10 minutes or less by default.
const idleTimeout = 10 * time.Minute

// idleListener closes connections that fall silent, which would otherwise stay open for good. It goes under TLS, so
// that an unfinished handshake is closed too. A timer closes them, not a read deadline: pion stops reading a connection
// whose TLS handshake failed, and leaves it open.
type idleListener struct {
	net.Listener

	timeout time.Duration
}

func (l idleListener) Accept() (net.Conn, error) {
	conn, err := l.Listener.Accept()
	if err != nil {
		return nil, err
	}
	return &idleConn{conn, l.timeout, time.AfterFunc(l.timeout, func() { _ = conn.Close() })}, nil
}

type idleConn struct {
	net.Conn

	timeout time.Duration
	timer   *time.Timer
}

func (c *idleConn) Read(b []byte) (int, error) {
	n, err := c.Conn.Read(b)
	if n > 0 {
		c.timer.Reset(c.timeout)
	}
	return n, err
}

func (c *idleConn) Close() error {
	c.timer.Stop()
	return c.Conn.Close()
}
