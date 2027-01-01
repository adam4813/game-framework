# Signaling Service

A Cloudflare Worker that gives out Join Codes: a player hosts, reads out `ABC-234`, and a friend types it. It introduces
the two and hands out Relay credentials. Game traffic never goes through it. [PROTOCOL.md](PROTOCOL.md) says what it
speaks.

Each owner deploys their own. The Framework has no public one.

## Run it on your own computer

No Cloudflare account needed. With Node 22.19 or later, in this folder:

```bash
npm ci
npx wrangler dev
```

It listens on `http://localhost:8787`, and `ws://localhost:8787/host?game=my-game` opens a code. Override a setting with
`--var NAME:value`, and put secrets in `.dev.vars` (copy `.dev.vars.example`). It asks for no login; don't run
`wrangler login` or `wrangler deploy` just to try it.

`npm run check` typechecks the source.

## Deploy it

1. Sign up at [dash.cloudflare.com](https://dash.cloudflare.com/sign-up). The free plan is enough and needs no domain.
2. Install [Node](https://nodejs.org/) 22.19 or later, then in this folder run `npm ci` and `npx wrangler login`, which
   opens a browser to approve.
3. In [`wrangler.jsonc`](wrangler.jsonc):
   - set `GAMES` to your games' names, comma-separated (letters, digits, `-` and `_`). Every other name is refused;
   - change `name` if you like: it is the first part of the address.
4. Run `npx wrangler deploy`. The first time, it asks you to pick your `workers.dev` subdomain. It prints the address,
   such as `https://signaling-service.<subdomain>.workers.dev`.
5. Open that address in a browser. It answers `Signaling Service, protocol 1`.
6. Set up a [Relay](#the-relay). Until then joins are direct only, which fails on networks that block direct connections.
7. Put the address and the game's name in the game's `config/networking.json`.

To change a setting or update the service, run `npx wrangler deploy` again. `npx wrangler tail` shows its logs, including
why a join got no Relay.

## The Relay

`RELAY` in `wrangler.jsonc` picks one. Switching needs no game update.

### Cloudflare's (`"cloudflare"`)

1. In the dashboard, open **Realtime**, then **TURN Server**, and create a TURN key. It shows a key ID and an API token.
2. Store both. Each command asks for the value:

   ```bash
   npx wrangler secret put TURN_KEY_ID
   npx wrangler secret put TURN_KEY_API_TOKEN
   ```

3. Deploy.

Cloudflare bills Relay traffic past its free amount; check
[its price page](https://developers.cloudflare.com/realtime/turn/faq/). Its terms permit the product "to enable video
call functionality" and don't mention games, so ask Cloudflare before a public release that uses it. Without a yes, use
the Go Relay.

### The Go Relay (`"go"`)

Set up the Go Relay with [its own guide](../relay/README.md), then:

1. Set `RELAY_URLS` to its addresses, comma-separated. The `stun:` entry lets players behind home routers connect
   directly, so keep it:

   ```text
   stun:relay.example.com:3478,turn:relay.example.com:3478?transport=udp,turn:relay.example.com:3478?transport=tcp,turns:relay.example.com:5349?transport=tcp
   ```

2. Store the secret the Relay was started with: `npx wrangler secret put RELAY_SECRET`.
3. Deploy.

The credentials follow the TURN REST scheme: the username is `<expiry>:<id>`, with the expiry in Unix seconds, and the
password is the base64 HMAC-SHA1 of the username under the shared secret.

## Limits

`DAILY_CREDENTIALS` in `wrangler.jsonc` caps the Relay credentials issued in a day. Each Server that gets a code and
each Client that joins takes one, so 200 is about 20 sessions of 8 Clients. After that, joins are direct only until
midnight UTC. `0` turns the Relay off.

It does not cap what a day can cost you: each credential can relay any amount of traffic for 12 hours. Watch the bill on
Cloudflare's usage page in the dashboard, or set up a billing alert there. With the Go Relay, watch your host's traffic.

The rest are in [`src/limits.ts`](src/limits.ts), sized for games among friends:

| Limit | Value | Why |
|---|---|---|
| Wrong codes per address | 10 a minute | A few typos pass; guessing among a billion codes doesn't. Past it, every join waits |
| New codes per address | 20 an hour | A Server takes one and keeps it across reconnects |
| Connections per address | 30 a minute | A household joining and retrying stays well under |
| Relay credentials per address | 30 an hour | One address can't use up the day's number. Past it, STUN only; joins work |
| A Client's messages | 200 in all | An offer and its candidates are a few dozen |
| A Server's messages | 1,000 a minute | Answering 8 Clients at once takes a few hundred |
| Message size | 16 KB | A connection description is about 2 KB |
| First message | 10 s | An idle socket is closed |
| Server's answer | 10 s | Then the joiner hears "Server not responding", inside a game's 20 s join |
| A Client's connection | 30 s | Nothing needs it longer |
| Code kept for a dropped Server | 2 min | Rides out a short outage |
| Silent Server | 90 s | Three missed pings |
| Relay credential | 12 h | A relayed session drops when it expires |

Players on one network share an address, as does an IPv6 `/64`. Raise a number if yours run into it.

Cloudflare's free plan has [daily limits of its own](https://developers.cloudflare.com/durable-objects/platform/pricing/),
including 100,000 requests and 100,000 stored rows written.
