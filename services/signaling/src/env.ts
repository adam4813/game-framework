import type { AddressLimits, CredentialCount } from './counters';
import type { Session } from './session';

export interface Env {
	SESSIONS: DurableObjectNamespace<Session>;
	ADDRESS_LIMITS: DurableObjectNamespace<AddressLimits>;
	CREDENTIAL_COUNT: DurableObjectNamespace<CredentialCount>;

	GAMES: string;
	RELAY: string;
	RELAY_URLS: string;
	DAILY_CREDENTIALS: string;

	TURN_KEY_ID?: string;
	TURN_KEY_API_TOKEN?: string;
	RELAY_SECRET?: string;
}

export function gameList(env: Env): string[] {
	return env.GAMES.split(',')
		.map((name) => name.trim())
		.filter((name) => name !== '');
}
