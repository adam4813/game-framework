package main

import (
	"errors"
	"net"
	"sync"
)

// allocationQuota is how many allocations one credential may hold at once. A player needs one for each transport it
// tries, and a few more while earlier ones are still expiring.
const allocationQuota = 10

var errQuota = errors.New("this credential has its number of allocations")

// quota counts the live allocations of each credential: without it one credential could take every relay port.
type quota struct {
	mu   sync.Mutex
	live map[string]int // by the credential's id
}

// allows is pion's QuotaHandler, which answers a client past the quota with "Allocation Quota Reached".
func (q *quota) allows(id, _ string, _ net.Addr) bool {
	q.mu.Lock()
	defer q.mu.Unlock()
	return q.live[id] < allocationQuota
}

// take counts an allocation being made, unless the quota is full. pion asks allows and makes the allocation in two
// steps, so requests that arrive together can all pass the first.
func (q *quota) take(id string) bool {
	q.mu.Lock()
	defer q.mu.Unlock()
	if q.live[id] >= allocationQuota {
		return false
	}
	q.live[id]++
	return true
}

func (q *quota) release(id string) {
	q.mu.Lock()
	defer q.mu.Unlock()
	if q.live[id]--; q.live[id] <= 0 {
		delete(q.live, id)
	}
}

// counted gives an allocation's place back when it ends, which is when pion closes its socket.
type counted struct {
	net.PacketConn

	release func()
}

func (c *counted) Close() error {
	c.release()
	return c.PacketConn.Close()
}
