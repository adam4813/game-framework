# Signaling protocol, version 1

The contract between the Signaling Service and the two ends of a Join Code. A Server opens a code, a Client enters it, and
the two pass each other the connection details WebRTC needs. No game traffic goes this way.

A [Dedicated Server's own URL](#a-dedicated-servers-own-url) speaks the Client half of it.

## Connecting

Every connection is a WebSocket, `wss://` on a deployed service.

| Who | URL |
|---|---|
| A Server wanting a code | `/host?game=<name>` |
| A Server keeping its code | `/host?game=<name>&code=<code>&token=<token>` |
| A Client | `/join?game=<name>&code=<code>` |

- `game` is one of the names the service is set to serve.
- `code` is six characters from `23456789ABCDEFGHJKLMNPQRSTUVWXYZ` (no `0`, `O`, `1` or `I`). Case, spaces and dashes are
  ignored. A game shows it as `ABC-234`.
- A refusal at this point arrives as an [`error`](#errors) on the opened socket, since a browser can't read an HTTP
  status from a WebSocket.

## Messages

Each is one JSON object in a text frame, told apart by `type`. Unknown fields are ignored and not passed on.

The first message on a connection names the protocol version, `1`. Send it within 10 seconds of connecting.

### Server

| Direction | Message |
|---|---|
| to service | `{"type":"host","version":1}` |
| from service | `{"type":"hosted","code":"ABC234","token":"…","iceServers":[…]}` |
| from service | `{"type":"peer","peer":1}` — a Client entered the code. May carry new `iceServers` |
| both | `{"type":"description","peer":1,"kind":"answer","sdp":"…"}` |
| both | `{"type":"candidate","peer":1,"candidate":"…","mid":"0"}` |
| from service | `{"type":"peer_left","peer":1}` — that Client's socket closed |
| to service | `{"type":"close"}` — stop taking joiners and give the code up |
| to service | `{"type":"ping"}`, every 30 seconds |
| from service | `{"type":"pong"}` |

- `peer` names one Client among those of this code. Numbers aren't reused while the code lasts.
- `peer_left` also follows a Client that connected and closed its signaling socket, so it says nothing about the
  connection between the two ends. A message for a peer that has left is dropped.
- When `peer` carries `iceServers`, use them from then on: the old Relay credential is nearing its end.
- Send `ping` exactly as written, with no spaces: it is then answered without waking the service. A Server unheard for
  90 seconds is taken to have dropped.

### Client

| Direction | Message |
|---|---|
| to service | `{"type":"join","version":1}` |
| from service | `{"type":"joined","iceServers":[…]}` |
| both | `{"type":"description","kind":"offer","sdp":"…"}` |
| both | `{"type":"candidate","candidate":"…","mid":"0"}` |

- The Client makes the offer and the Server answers. Send nothing between `join` and `joined`.
- Close the socket once connected. The service closes it 30 seconds after `join` in any case.

### Connection details

`kind` is `offer` or `answer`. `sdp`, `candidate` and `mid` are strings the service passes on without reading them.
Candidates trickle: send each as it is found. There is no end-of-candidates message.

### `iceServers`

The shape WebRTC's `RTCConfiguration` takes: a list of `{"urls":["…"],"username":"…","credential":"…"}`, where STUN
entries have no `username` or `credential`. The list may be empty.

A `turn:` or `turns:` entry is a Relay credential, valid for 12 hours. Without one (no Relay set up, or the day's number
used up), joins are direct only.

## Keeping a code

`hosted` gives a secret `token`. A Server that loses the service reconnects to `/host` with its `code` and `token` and
sends `host` again. Within 2 minutes of dropping, `hosted` returns the same code. Later, or with the wrong token, it
returns a new one, so a Server always reads the code from `hosted`.

Reconnecting while the service still holds the old socket replaces it: the old one gets `replaced`.

Clients that were waiting when the Server dropped get `server_not_responding`, as does anyone joining while it is away.
After `close` there is no grace: the code is gone at once.

## Errors

`{"type":"error","code":"…","message":"…"}`, after which the service closes the socket (close code 1008). `message` is
for logs. A game writes its own text from `code`.

| `code` | Meaning | Extra fields |
|---|---|---|
| `code_not_found` | No Server has that code | |
| `wrong_game` | The code is open, but for another game this service serves | |
| `unknown_game` | The service doesn't serve that game name | |
| `server_not_responding` | The code's Server is away, or didn't answer within 10 seconds | |
| `outdated_version` | The first message named another version | `version`: the service's |
| `rate_limited` | Too many attempts from this address, or messages on this connection | `limit`, `retryAfter` (seconds) |
| `bad_message` | Not JSON text, a missing or mistyped field, or a message not allowed now | |
| `message_too_large` | Over 16 KB | |
| `timed_out` | No first message in 10 seconds, a Client open past 30 seconds, or a silent Server | |
| `replaced` | The Server reconnected on another socket | |

For a joining game:

| What the player is told | `code` |
|---|---|
| Code not found | `code_not_found`, `wrong_game` |
| Server not responding | `server_not_responding` |
| Outdated game | `outdated_version` |
| Rate limited | `rate_limited` |
| Service unreachable | the socket fails or closes with no `error` |

`unknown_game` means the game's settings and the service's disagree.

## Limits

The numbers are in [`src/limits.ts`](src/limits.ts), explained in the [guide](README.md#limits).

| `limit` | Allows, per address |
|---|---|
| `connections` | 30 WebSockets a minute |
| `wrongCodes` | 10 joins a minute naming a code that isn't open. Past it, every join is refused |
| `newCodes` | 20 new codes an hour. Keeping a code isn't counted |

`limit` may also be `messages`, for a connection that sent too many. The service closes it like any other error:

| Connection | May send | `retryAfter` |
|---|---|---|
| Client | 200 messages in all | None. The cap lasts as long as the connection |
| Server | 1,000 messages a minute | Seconds until the minute is over. It can keep its code as after any drop |

A `ping` written exactly as above doesn't count.

Each address also gets 30 Relay credentials an hour. Past that, its `iceServers` hold STUN only and nothing is refused.

A message is at most 16 KB (16,384 bytes).

## A Dedicated Server's own URL

A Dedicated Server does its own signaling on a plain WebSocket with these messages, and no Join Code. A Client connects
to the URL as given, with nothing added, and the Server takes the place of both the service and the hosting end.

It speaks:

- receives `join`, sends `joined` (`iceServers` empty unless its owner set a Relay up);
- receives the offer and candidates, sends the answer and candidates, none with `peer`;
- sends `error` with `outdated_version`, `bad_message`, `message_too_large`, `timed_out` or `rate_limited`, then closes.

It has no use for `/host`, `/join`, `host`, `hosted`, `peer`, `peer_left`, `close`, `ping`, tokens, codes or games, and
never sends `code_not_found`, `wrong_game`, `unknown_game`, `server_not_responding` or `replaced`. Its own limits are the
networking module's, not the numbers above.
