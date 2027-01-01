# Reliable traffic is paced per Client, above the Transport

A Full Sync is megabytes. Handed to a Transport all at once, it fills the queue of the slowest link, and every update
behind it waits seconds. So the Server holds each Client's reliable frames itself and hands over only as many bytes as a
window allows. The Client reports the reliable bytes it has received, and the window follows the delay those reports
show (`pacing.hpp`). One rule serves every Transport: no adapter sets limits of its own.

## Considered options

- **A fixed 64 KB window**: rejected; on a 100 Mbit/s link with a 200 ms round trip, 4 MB took 17 s.
- **Each Transport's congestion control alone**: rejected. GameNetworkingSockets has none: it sends at the rate it is
  given. WebRTC's SCTP finds the link's speed, but queues without bound behind it.
- **Pacing inside each adapter**: rejected; the problem is the same for all, and the in-memory Transport with the
  Network Conditioner tests it once.
- **Measuring the delivery rate (as BBR does)**: not chosen; delay is simpler, and it is what updates suffer.

## Measured

A 4 MB Full Sync (400 entities of 10 KB) through each adapter and a UDP proxy on one Windows machine that limits the
speed, delays each way and drops what overflows its queue. "Delay" is how old the Server's newest update was on the
Client, at worst, during the sync; idle it was 52 ms on the slow link and 136 ms on the long one.

| Link | Transport | Paced: sync, worst delay | All at once: sync, worst delay |
|---|---|---|---|
| 8 Mbit/s, 20 ms each way, 256 KB queue | GNS | 4.5 s, 135 ms | 6.2 to 7.8 s, 420 ms |
| | WebRTC | 4.7 s, 135 ms | 4.7 s, 3.7 s |
| 100 Mbit/s, 100 ms each way, 4 MB queue | GNS | 2.8 s, 330 ms | 0.6 s, 350 ms |
| | WebRTC | 6.2 s, 500 ms | 2.3 s, 2.0 s |

## Consequences

- Delay can't tell a queue from jitter or from a lost Message being sent again, so on a noisy link the window sits at
  its floor, 32 KB. In the test, 4 MB over 8 Mbit/s with 35 ms of jitter and 5% loss took 19 s, against 13 s for a
  fixed 64 KB window (and 47 s with a floor of 16 KB). A higher floor would cost more delay on slower links.
- Pacing costs time on a long fast link, as the window has to grow into it. It costs most over WebRTC, whose own
  congestion control is warming up at the same moment.
- GameNetworkingSockets keeps its fixed 32 MiB/s send rate. Left unset it sends at 256 KB/s, which made the same syncs
  take 18 s and 25 s.
- A game's Message keeps its order with spawns and changes, so one sent during a sync waits behind it: 4 s behind 4 MB
  at 8 Mbit/s. Keep-alives and goodbyes pass the queue.
- The window trusts the Client's report only so far: one of more bytes than were handed over ends the Session. A Client
  that reports early still empties the queue into the Transport, where `ITransport::Unacknowledged` counts it.
- The queue is not bounded here. `SendQueue::QueuedBytes` and `ITransport::Unacknowledged` are what a limit on a Client
  that can't keep up acts on.
