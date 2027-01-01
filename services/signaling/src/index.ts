// The front door: checks an upgrade against the per-address limits and hands it to the Session of its game and code.
import { gameList } from './env';
import type { Env } from './env';
import type { AddressLimit } from './limits';
import { errorMessage, parseCode, protocolVersion, randomCode } from './protocol';
import type { ErrorCode, ErrorDetails } from './protocol';

export { AddressLimits, CredentialCount } from './counters';
export { Session } from './session';

export default {
	async fetch(request: Request, env: Env): Promise<Response> {
		const url = new URL(request.url);
		if (url.pathname === '/') {
			return new Response(`Signaling Service, protocol ${protocolVersion}\n`);
		}
		if (url.pathname !== '/host' && url.pathname !== '/join') {
			return new Response('Not found\n', { status: 404 });
		}
		if (request.headers.get('Upgrade')?.toLowerCase() !== 'websocket') {
			return new Response('Expected a WebSocket\n', { status: 426 });
		}

		const address = addressKey(request.headers.get('CF-Connecting-IP') ?? 'unknown');
		const limits = env.ADDRESS_LIMITS.getByName(address);
		const busy = await limits.take('connections');
		if (busy > 0) {
			return rateLimited('connections', busy);
		}
		const game = url.searchParams.get('game') ?? '';
		if (!gameList(env).includes(game)) {
			return refuse('unknown_game');
		}

		let code = parseCode(url.searchParams.get('code') ?? '');
		const role = url.pathname === '/host' ? 'host' : 'join';
		if (role === 'host') {
			const token = url.searchParams.get('token');
			const resumes = code !== null && token !== null && (await session(env, game, code).canResume(token));
			if (!resumes) {
				const wait = await limits.take('newCodes');
				if (wait > 0) {
					return rateLimited('newCodes', wait);
				}
				do {
					code = randomCode();
				} while (!(await session(env, game, code).reserve(code)));
			}
		} else if (code === null) {
			const wait = await limits.take('wrongCodes');
			return wait > 0 ? rateLimited('wrongCodes', wait) : refuse('code_not_found');
		}

		const headers = { Upgrade: 'websocket', 'X-Role': role, 'X-Game': game, 'X-Code': code!, 'X-Address': address };
		return session(env, game, code!).fetch(new Request(request.url, { headers }));
	},
} satisfies ExportedHandler<Env>;

function session(env: Env, game: string, code: string) {
	return env.SESSIONS.getByName(`${game}/${code}`);
}

/** An IPv6 user usually holds a whole /64, so that is what gets limited. */
function addressKey(address: string): string {
	if (!address.includes(':') || address.includes('.')) {
		return address;
	}
	const [head, tail] = address.split('::');
	const groups = head ? head.split(':') : [];
	if (tail !== undefined) {
		const end = tail ? tail.split(':') : [];
		groups.push(...Array<string>(8 - groups.length - end.length).fill('0'), ...end);
	}
	return `${groups.slice(0, 4).join(':')}::/64`;
}

/** A browser can't read an HTTP error from a WebSocket, so a refusal is a message on an accepted one. */
function refuse(code: ErrorCode, details?: ErrorDetails): Response {
	const [client, server] = Object.values(new WebSocketPair());
	server.accept();
	server.send(errorMessage(code, details));
	server.close(1008, code);
	return new Response(null, { status: 101, webSocket: client });
}

function rateLimited(limit: AddressLimit, retryAfter: number): Response {
	return refuse('rate_limited', { limit, retryAfter });
}
