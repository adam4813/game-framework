// One game's one code: the Server's WebSocket and the Clients waiting on it. Both hibernate, so everything a
// socket needs to remember is in its attachment, and everything the code needs is in storage.
import { DurableObject } from 'cloudflare:workers';
import { gameList } from './env';
import type { Env } from './env';
import { limits } from './limits';
import { checkOpening, connectionDetails, errorMessage, parseMessage } from './protocol';
import type { ErrorCode, ErrorDetails, Message } from './protocol';
import { iceServers } from './relay';

interface Server {
	role: 'host';
	/** pending: no `host` yet. starting: `hosted` is being made. gone: closed, and already dealt with. */
	state: 'pending' | 'starting' | 'open' | 'gone';
	deadline?: number;
	/** The last message. Pings are answered without waking this object, so their time is asked for instead. */
	seenAt: number;
	/** When the Server was last given a Relay credential, 0 for never. */
	credentialAt: number;
	/** Who its Relay credentials are counted against. */
	address: string;
	/** Messages in the window ending at `windowEndsAt`. Pings answered without waking this object aren't seen. */
	messages: number;
	windowEndsAt: number;
}

interface Client {
	role: 'join';
	/** pending: no `join` yet. joining: `joined` is being made. waiting: the Server has not answered yet. */
	state: 'pending' | 'joining' | 'waiting' | 'answered' | 'gone';
	deadline?: number;
	peer: number;
	game: string;
	code: string;
	address: string;
	/** Messages in the life of the socket. */
	messages: number;
}

type Attachment = Server | Client;

const ping = '{"type":"ping"}';
const pong = '{"type":"pong"}';

export class Session extends DurableObject<Env> {
	constructor(ctx: DurableObjectState, env: Env) {
		super(ctx, env);
		ctx.setWebSocketAutoResponse(new WebSocketRequestResponsePair(ping, pong));
	}

	/** Takes this code for a new Server. False when it is in use. */
	async reserve(code: string): Promise<boolean> {
		if ((await this.ctx.storage.get('token')) !== undefined) {
			return false;
		}
		await this.ctx.storage.put({ code, token: crypto.randomUUID() });
		await this.ctx.storage.setAlarm(Date.now() + limits.firstMessageMs);
		return true;
	}

	/** True when a Server holding `token` may have this code back. */
	async canResume(token: string): Promise<boolean> {
		return (await this.ctx.storage.get('token')) === token && (await this.isOpen());
	}

	/** True while a Server holds this code, connected or not. */
	async isOpen(): Promise<boolean> {
		if (!(await this.ctx.storage.get('hosted'))) {
			return false;
		}
		await this.dropSilentServer();
		if (this.sockets('host', 'open').length > 0) {
			return true;
		}
		const leftAt = await this.ctx.storage.get<number>('leftAt');
		return leftAt !== undefined && Date.now() < leftAt + limits.resumeMs;
	}

	async fetch(request: Request): Promise<Response> {
		const header = (name: string) => request.headers.get(name) ?? '';
		const [client, socket] = Object.values(new WebSocketPair());
		const deadline = Date.now() + limits.firstMessageMs;
		const address = header('X-Address');
		const attachment: Attachment =
			header('X-Role') === 'host'
				? {
						role: 'host',
						state: 'pending',
						deadline,
						seenAt: Date.now(),
						credentialAt: 0,
						address,
						messages: 0,
						windowEndsAt: 0,
					}
				: {
						role: 'join',
						state: 'pending',
						deadline,
						peer: 0,
						game: header('X-Game'),
						code: header('X-Code'),
						address,
						messages: 0,
					};
		this.ctx.acceptWebSocket(socket, [attachment.role]);
		socket.serializeAttachment(attachment);
		await this.schedule();
		return new Response(null, { status: 101, webSocket: client });
	}

	async webSocketMessage(socket: WebSocket, data: string | ArrayBuffer): Promise<void> {
		const attachment = read(socket);
		if (attachment.state === 'gone') {
			return;
		}
		const refusal = countMessage(attachment);
		socket.serializeAttachment(attachment);
		const message = parseMessage(data);
		if (refusal) {
			await this.fail(socket, 'rate_limited', refusal);
		} else if (typeof message === 'string') {
			await this.fail(socket, message);
		} else if (message.type === 'ping') {
			send(socket, pong);
		} else if (attachment.role === 'host') {
			await this.fromServer(socket, attachment, message);
		} else {
			await this.fromClient(socket, attachment, message);
		}
		await this.schedule();
	}

	async webSocketClose(socket: WebSocket): Promise<void> {
		await this.retire(socket);
		await this.schedule();
	}

	async webSocketError(socket: WebSocket): Promise<void> {
		await this.webSocketClose(socket);
	}

	/** Deadlines of sockets, and the end of the time a dropped Server has to return. */
	async alarm(): Promise<void> {
		const now = Date.now();
		for (const socket of this.ctx.getWebSockets()) {
			const attachment = read(socket);
			if (attachment.state !== 'gone' && attachment.deadline !== undefined && attachment.deadline <= now) {
				const unanswered = attachment.state === 'waiting' || attachment.state === 'joining';
				await this.fail(socket, unanswered ? 'server_not_responding' : 'timed_out');
			}
		}
		if (this.sockets('host').length === 0) {
			const leftAt = await this.ctx.storage.get<number>('leftAt');
			const hosted = await this.ctx.storage.get('hosted');
			if (!hosted || (leftAt !== undefined && leftAt + limits.resumeMs <= now)) {
				await this.release();
			}
		}
		await this.schedule();
	}

	private async fromServer(socket: WebSocket, server: Server, message: Message): Promise<void> {
		server.seenAt = Date.now();
		socket.serializeAttachment(server);
		if (server.state === 'pending') {
			const refusal = checkOpening(message, 'host');
			if (refusal) {
				await this.fail(socket, refusal);
			} else {
				await this.open(socket, server);
			}
			return;
		}
		if (server.state !== 'open') {
			await this.fail(socket, 'bad_message');
			return;
		}
		if (message.type === 'close') {
			server.state = 'gone';
			socket.serializeAttachment(server);
			await this.failClients('code_not_found');
			await this.release();
			socket.close(1000, 'closed');
			return;
		}

		const details = connectionDetails(message);
		if (!details || typeof message.peer !== 'number') {
			await this.fail(socket, 'bad_message');
			return;
		}
		// A Client that has just left is no error: its `peer_left` may still be on the way.
		const target = this.sockets('join').find((other) => (read(other) as Client).peer === message.peer);
		if (!target) {
			return;
		}
		const client = read(target) as Client;
		if (client.state === 'waiting') {
			client.state = 'answered';
			client.deadline! += limits.clientMs - limits.serverResponseMs;
			target.serializeAttachment(client);
		}
		send(target, JSON.stringify(details));
	}

	private async open(socket: WebSocket, server: Server): Promise<void> {
		server.state = 'starting';
		socket.serializeAttachment(server);
		const ice = await iceServers(this.env, server.address);
		// Read again: pings may have been counted during the await.
		server = read(socket) as Server;
		if (server.state !== 'starting') {
			return;
		}

		// A Server that returns before its old socket is seen to be dead replaces it.
		for (const other of this.sockets('host', 'open')) {
			await this.failClients('server_not_responding');
			const old = read(other) as Server;
			other.serializeAttachment({ ...old, state: 'gone' });
			send(other, errorMessage('replaced'));
			other.close(1008, 'replaced');
		}
		server.state = 'open';
		server.deadline = undefined;
		server.credentialAt = ice.relay ? Date.now() : 0;
		socket.serializeAttachment(server);
		await this.ctx.storage.put('hosted', true);
		await this.ctx.storage.delete('leftAt');
		const code = await this.ctx.storage.get<string>('code');
		const token = await this.ctx.storage.get<string>('token');
		send(socket, JSON.stringify({ type: 'hosted', code, token, iceServers: ice.iceServers }));
	}

	private async fromClient(socket: WebSocket, client: Client, message: Message): Promise<void> {
		if (client.state === 'pending') {
			const refusal = checkOpening(message, 'join');
			if (refusal) {
				await this.fail(socket, refusal);
			} else {
				await this.join(socket, client);
			}
			return;
		}
		const details = connectionDetails(message);
		const server = this.sockets('host', 'open')[0];
		if (!details || client.state === 'joining' || !server) {
			await this.fail(socket, 'bad_message');
			return;
		}
		send(server, JSON.stringify({ ...details, peer: client.peer }));
	}

	private async join(socket: WebSocket, client: Client): Promise<void> {
		client.state = 'joining';
		client.deadline = Date.now() + limits.serverResponseMs;
		socket.serializeAttachment(client);

		const attempts = this.env.ADDRESS_LIMITS.getByName(client.address);
		const wait = await attempts.retryAfter('wrongCodes');
		if (wait > 0) {
			await this.fail(socket, 'rate_limited', { limit: 'wrongCodes', retryAfter: wait });
			return;
		}
		if (!(await this.isOpen())) {
			await attempts.take('wrongCodes');
			await this.fail(socket, (await this.isOtherGamesCode(client)) ? 'wrong_game' : 'code_not_found');
			return;
		}
		if (this.sockets('host', 'open').length === 0) {
			await this.fail(socket, 'server_not_responding');
			return;
		}

		const ice = await iceServers(this.env, client.address);
		// A Server open for hours gets a fresh credential before its old one expires.
		let renewed;
		const open = this.sockets('host', 'open')[0];
		if (open) {
			const { credentialAt, address } = read(open) as Server;
			if (Date.now() - credentialAt > (limits.credentialSeconds * 1000) / 2) {
				renewed = await iceServers(this.env, address);
			}
		}
		const peer = ((await this.ctx.storage.get<number>('lastPeer')) ?? 0) + 1;
		await this.ctx.storage.put('lastPeer', peer);

		// The Server or this Client may have left during the awaits above. Nothing is awaited from here on, so the
		// Server hears of the Client before anything the Client sends, and before it can be told the Client left.
		const current = read(socket) as Client;
		if (current.state !== 'joining') {
			return;
		}
		const server = this.sockets('host', 'open')[0];
		if (!server) {
			await this.fail(socket, 'server_not_responding');
			return;
		}
		current.peer = peer;
		current.state = 'waiting';
		socket.serializeAttachment(current);
		let fresh;
		if (renewed?.relay) {
			server.serializeAttachment({ ...(read(server) as Server), credentialAt: Date.now() });
			fresh = renewed.iceServers;
		}
		send(server, JSON.stringify({ type: 'peer', peer, iceServers: fresh }));
		send(socket, JSON.stringify({ type: 'joined', iceServers: ice.iceServers }));
	}

	private async isOtherGamesCode(client: Client): Promise<boolean> {
		for (const game of gameList(this.env)) {
			if (game !== client.game && (await this.env.SESSIONS.getByName(`${game}/${client.code}`).isOpen())) {
				return true;
			}
		}
		return false;
	}

	private async fail(socket: WebSocket, code: ErrorCode, details?: ErrorDetails): Promise<void> {
		// An await may have let something else close this socket first.
		if (read(socket).state === 'gone') {
			return;
		}
		send(socket, errorMessage(code, details));
		await this.retire(socket);
		socket.close(1008, code);
	}

	/** What a socket's end means for the others. Safe to call again. */
	private async retire(socket: WebSocket): Promise<void> {
		const attachment = read(socket);
		const { state } = attachment;
		if (state === 'gone') {
			return;
		}
		attachment.state = 'gone';
		attachment.deadline = undefined;
		socket.serializeAttachment(attachment);

		if (attachment.role === 'join') {
			if (state === 'waiting' || state === 'answered') {
				const server = this.sockets('host', 'open')[0];
				if (server) {
					send(server, JSON.stringify({ type: 'peer_left', peer: attachment.peer }));
				}
			}
		} else if (state === 'open') {
			await this.ctx.storage.put('leftAt', Date.now());
			await this.failClients('server_not_responding');
		} else if (!(await this.ctx.storage.get('hosted'))) {
			await this.release();
		}
	}

	private async failClients(code: ErrorCode): Promise<void> {
		for (const socket of this.sockets('join')) {
			await this.fail(socket, code);
		}
	}

	private async dropSilentServer(): Promise<void> {
		for (const socket of this.sockets('host', 'open')) {
			const server = read(socket) as Server;
			const pingedAt = this.ctx.getWebSocketAutoResponseTimestamp(socket)?.getTime() ?? 0;
			const seenAt = Math.max(server.seenAt, pingedAt);
			if (Date.now() - seenAt > limits.serverSilentMs) {
				await this.fail(socket, 'timed_out');
				// It left when it was last heard, not now.
				await this.ctx.storage.put('leftAt', seenAt);
				await this.schedule();
			}
		}
	}

	/** Forgets the code, so it can be given out again. */
	private async release(): Promise<void> {
		await this.ctx.storage.deleteAlarm();
		await this.ctx.storage.deleteAll();
	}

	private async schedule(): Promise<void> {
		const times = this.ctx
			.getWebSockets()
			.map(read)
			.flatMap((attachment) => (attachment.state !== 'gone' && attachment.deadline ? [attachment.deadline] : []));
		const leftAt = await this.ctx.storage.get<number>('leftAt');
		// A returning Server's own deadline covers the time it takes to say `host`.
		if (leftAt !== undefined && this.sockets('host').length === 0) {
			times.push(leftAt + limits.resumeMs);
		}
		if (times.length > 0) {
			const next = Math.min(...times);
			// Setting an alarm is billed as a row written, and this runs after every message.
			if ((await this.ctx.storage.getAlarm()) !== next) {
				await this.ctx.storage.setAlarm(next);
			}
		}
	}

	/** The sockets of one role that are still in use, in one state when given. */
	private sockets(role: Attachment['role'], state?: Attachment['state']): WebSocket[] {
		return this.ctx.getWebSockets(role).filter((socket) => {
			const attachment = read(socket);
			return attachment.state !== 'gone' && (state === undefined || attachment.state === state);
		});
	}
}

/** Counts a message against its socket's cap, and returns the details of the refusal when it is past it. */
function countMessage(attachment: Attachment): ErrorDetails | undefined {
	if (attachment.role === 'join') {
		attachment.messages += 1;
		return attachment.messages > limits.clientMessages ? { limit: 'messages' } : undefined;
	}
	const now = Date.now();
	if (now >= attachment.windowEndsAt) {
		attachment.windowEndsAt = now + limits.serverMessages.windowMs;
		attachment.messages = 0;
	}
	attachment.messages += 1;
	if (attachment.messages <= limits.serverMessages.max) {
		return undefined;
	}
	return { limit: 'messages', retryAfter: Math.ceil((attachment.windowEndsAt - now) / 1000) };
}

/** The runtime answers a Close frame by itself, so a socket can be closed before its close is handled. */
function send(socket: WebSocket, text: string): void {
	if (socket.readyState === WebSocket.READY_STATE_OPEN) {
		socket.send(text);
	}
}

function read(socket: WebSocket): Attachment {
	return socket.deserializeAttachment() as Attachment;
}
