# Two network transports: WebRTC and GameNetworkingSockets

Browsers must be able to join and host, and WebRTC data channels are the only way one browser can accept connections
from others. GameNetworkingSockets (GNS) can't talk to browsers, but it has shipped on consoles, keeps its reliable and
unreliable Lanes independent, and suits a Server with a public address. The Framework carries both behind one seam,
`ITransport`. The address picks one: a Join Code uses WebRTC, and a plain host and port uses GNS.

## Considered options

- **WebRTC only**: covers every pairing with one adapter. Rejected because consoles and large public Servers are
  candidate uses, and a second real adapter keeps the seam honest.
- **GNS only**: rejected, since browsers couldn't join or host.
- **GNS for every desktop pair, Join Codes included**: rejected, since signaling, router crossing and the Relay would
  have to work for two Transports.

## Consequences

- Each adapter is a separate CMake library, off by default, so a game ships only what it links.
- Message limits differ per Transport, so code above the seam asks the Transport and never assumes one.
- A Server open to browsers and to plain addresses runs both at once.
