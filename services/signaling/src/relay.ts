// The ICE servers each end is given: STUN always, and TURN credentials for the Relay while the numbers per address and
// per day last.
import type { Env } from './env';
import { limits } from './limits';

export interface IceServer {
	urls: string[];
	username?: string;
	credential?: string;
}

export interface Ice {
	iceServers: IceServer[];
	/** True when these hold a Relay credential. */
	relay: boolean;
}

const cloudflareStun = 'stun:stun.cloudflare.com:3478';

export async function iceServers(env: Env, address: string): Promise<Ice> {
	const urls = env.RELAY_URLS.split(',')
		.map((url) => url.trim())
		.filter((url) => url !== '');
	const go = env.RELAY === 'go';
	const stun = go ? urls.filter((url) => url.startsWith('stun')) : [cloudflareStun];
	const direct: Ice = { iceServers: stun.length > 0 ? [{ urls: stun }] : [], relay: false };

	const turn = urls.filter((url) => url.startsWith('turn'));
	const configured = go
		? env.RELAY_SECRET && turn.length > 0
		: env.RELAY === 'cloudflare' && env.TURN_KEY_ID && env.TURN_KEY_API_TOKEN;
	if (!configured) {
		console.warn(`No Relay: the settings for RELAY "${env.RELAY}" are incomplete.`);
		return direct;
	}

	// Before the day's number, so that an address past its own takes nothing from it.
	if ((await env.ADDRESS_LIMITS.getByName(address).take('credentials')) > 0) {
		console.warn('No Relay: an address has had its number of credentials for the hour.');
		return direct;
	}

	const perDay = Number(env.DAILY_CREDENTIALS) || 0;
	if (!(await env.CREDENTIAL_COUNT.getByName('all').take(perDay))) {
		console.warn(`No Relay: the daily number of credentials (${perDay}) is used up.`);
		return direct;
	}

	if (go) {
		const credential = await sharedSecretCredential(env.RELAY_SECRET!);
		return { iceServers: [...direct.iceServers, { urls: turn, ...credential }], relay: true };
	}
	try {
		return { iceServers: await cloudflareServers(env), relay: true };
	} catch (error) {
		console.error('No Relay: Cloudflare gave no credentials.', error);
		return direct;
	}
}

/** The TURN REST scheme: the username says when it expires, and the password signs the username. */
async function sharedSecretCredential(secret: string): Promise<{ username: string; credential: string }> {
	const expiry = Math.floor(Date.now() / 1000) + limits.credentialSeconds;
	const username = `${expiry}:${crypto.randomUUID()}`;
	const encoder = new TextEncoder();
	const key = await crypto.subtle.importKey('raw', encoder.encode(secret), { name: 'HMAC', hash: 'SHA-1' }, false, [
		'sign',
	]);
	const signature = await crypto.subtle.sign('HMAC', key, encoder.encode(username));
	return { username, credential: btoa(String.fromCharCode(...new Uint8Array(signature))) };
}

// https://developers.cloudflare.com/realtime/turn/generate-credentials/
async function cloudflareServers(env: Env): Promise<IceServer[]> {
	const response = await fetch(
		`https://rtc.live.cloudflare.com/v1/turn/keys/${env.TURN_KEY_ID}/credentials/generate-ice-servers`,
		{
			method: 'POST',
			headers: { Authorization: `Bearer ${env.TURN_KEY_API_TOKEN}`, 'Content-Type': 'application/json' },
			body: JSON.stringify({ ttl: limits.credentialSeconds }),
		},
	);
	if (!response.ok) {
		throw new Error(`HTTP ${response.status}`);
	}
	return ((await response.json()) as { iceServers: IceServer[] }).iceServers;
}
