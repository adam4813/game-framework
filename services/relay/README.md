# Go Relay

A small TURN server on [`pion/turn`](https://github.com/pion/turn), for players whose networks block direct
connections. Run it when you can't use Cloudflare's relay. The
[Signaling Service](../signaling/README.md) gives players its address and short-lived credentials.

It needs a computer with a public IPv4 address, such as a small cloud VM, and [Go](https://go.dev/dl/) 1.25 or later
to build it. It relays UDP between players; players reach it over UDP, TCP or TLS.

## Set it up

1. Build it in this folder. Add `GOOS=linux GOARCH=amd64` to build for a Linux server from another computer:

   ```bash
   go build -o relay .
   ```

2. Make a shared secret and keep it private. Anyone who has it can use your Relay.

   ```bash
   (umask 077 && openssl rand -base64 32 > secret)
   ```

3. Open the [ports](#ports).
4. Get a [certificate](#certificate) for TLS.
5. Start it with the computer's public address:

   ```bash
   ./relay -public-ip 203.0.113.7 -secret-file secret -tls-cert fullchain.pem -tls-key privkey.pem
   ```

6. Tell the Signaling Service. In `services/signaling/wrangler.jsonc` set `RELAY` to `go`, and `RELAY_URLS` to your
   Relay's name or address:

   ```text
   stun:relay.example.com:3478,turn:relay.example.com:3478?transport=udp,turn:relay.example.com:3478?transport=tcp,turns:relay.example.com:5349?transport=tcp
   ```

   Without a certificate, leave out the `turns:` entry. Then store the same secret and deploy:

   ```bash
   npx wrangler secret put RELAY_SECRET < ../relay/secret
   npx wrangler deploy
   ```

## Ports

Allow these in, in the computer's firewall and your host's:

| Port | Protocol | For |
|---|---|---|
| 3478 | UDP and TCP | TURN and STUN |
| 5349 | TCP | TURN over TLS |
| 49152 to 65534 | UDP | Relayed traffic (`-min-port`, `-max-port`) |

Some networks allow only port 443 out. `-tls-port 443` reaches them, if nothing else on the computer uses it; change
the `turns:` entry to match.

## Shared secret

Give it in the `RELAY_SECRET` environment variable or in a file named by `-secret-file`. There is no flag for the
secret itself, because other users of a computer can read its command line.

Credentials follow the TURN REST scheme: the username is `<expiry>:<id>`, with the expiry in Unix seconds, and the
password is the base64 HMAC-SHA1 of the username under the secret. The Relay keeps no list of users. To change the
secret, restart the Relay with the new one and store it in the Signaling Service; players then need to join again.

## Certificate

TLS lets players through firewalls that allow only web-like traffic. It needs a DNS name for the Relay and a
certificate that browsers trust. [Let's Encrypt](https://letsencrypt.org/) gives one for free, for example with
[Certbot](https://certbot.eff.org/) (port 80 must be open while it runs):

```bash
sudo certbot certonly --standalone -d relay.example.com
```

Give `-tls-cert` its `fullchain.pem` and `-tls-key` its `privkey.pem`. The Relay reads them when it starts, so restart
it after a renewal (Certbot's `--deploy-hook` can do that).

## Keep it running

A systemd unit, as `/etc/systemd/system/relay.service`:

```ini
[Unit]
Description=Go Relay
After=network-online.target
Wants=network-online.target

[Service]
ExecStart=/opt/relay/relay
Environment=RELAY_PUBLIC_IP=203.0.113.7
Environment=RELAY_SECRET_FILE=%d/secret
Environment=RELAY_TLS_CERT=%d/cert
Environment=RELAY_TLS_KEY=%d/key
LoadCredential=secret:/opt/relay/secret
LoadCredential=cert:/etc/letsencrypt/live/relay.example.com/fullchain.pem
LoadCredential=key:/etc/letsencrypt/live/relay.example.com/privkey.pem
DynamicUser=yes
# For a port below 1024, such as -tls-port 443.
AmbientCapabilities=CAP_NET_BIND_SERVICE
Restart=always

[Install]
WantedBy=multi-user.target
```

Then `sudo systemctl enable --now relay`.

## Settings

Every flag can also be set in the environment: `-public-ip` is `RELAY_PUBLIC_IP`. A flag wins. `./relay -h` lists them
all.

| Flag | Default | What it does |
|---|---|---|
| `-public-ip` | required | The IPv4 address players reach |
| `-listen` | `0.0.0.0` | The address to bind. Behind a cloud NAT, leave it and set `-public-ip` to the outside one |
| `-port` | 3478 | UDP and TCP |
| `-tls-port`, `-tls-cert`, `-tls-key` | 5349, none, none | TLS. Off without a certificate |
| `-secret-file` | none | The shared secret, instead of `RELAY_SECRET` |
| `-min-port`, `-max-port` | 49152, 65534 | Relay ports. Both 0 lets the system pick |
| `-realm` | `game-framework` | The TURN realm |
| `-allow-private` | off | Relay to internal addresses (below) |

### Internal addresses

A credential reaches every player who joins, so the Relay limits where they can send. By default it refuses loopback,
private, link-local, multicast and other non-public addresses, and its own host's addresses. The one exception is
`-public-ip` on the ports of players who are relayed at that moment, so two of them can reach each other.

Use `-allow-private` on a LAN, where players have private addresses, or for a test on one computer. Never on a server
whose private network holds anything else.

### Fixed limits

One credential may hold 10 allocations at once, so it can't take every relay port. A TCP or TLS connection that sends
nothing for 10 minutes is closed.

### A slow link, for tests

`-rate` limits each player's traffic to that many bytes per second in each direction, with up to `-queue` bytes
(65536) waiting before it drops. `-loss 0.05` loses 5% of datagrams; `-seed` picks which. All are off by default.

## Test it

```bash
go vet ./...
go test ./...
```
