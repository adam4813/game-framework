// The wire format of PROTOCOL.md.
import { limits } from './limits';
import type { AddressLimit } from './limits';

export const protocolVersion = 1;

/** 32 letters and digits with no 0/O or 1/I. */
const codeAlphabet = '23456789ABCDEFGHJKLMNPQRSTUVWXYZ';
const codeLength = 6;
const codePattern = new RegExp(`^[${codeAlphabet}]{${codeLength}}$`);

export function randomCode(): string {
	// 256 is a multiple of 32, so the remainder is unbiased.
	const bytes = crypto.getRandomValues(new Uint8Array(codeLength));
	return Array.from(bytes, (byte) => codeAlphabet[byte % codeAlphabet.length]).join('');
}

/** The code as stored, or null when the text isn't shaped like one. Case, spaces and dashes don't matter. */
export function parseCode(text: string): string | null {
	const code = text.replace(/[\s-]/g, '').toUpperCase();
	return codePattern.test(code) ? code : null;
}

export type ErrorCode =
	| 'bad_message'
	| 'message_too_large'
	| 'outdated_version'
	| 'unknown_game'
	| 'wrong_game'
	| 'code_not_found'
	| 'server_not_responding'
	| 'rate_limited'
	| 'timed_out'
	| 'replaced';

const errorTexts: Record<ErrorCode, string> = {
	bad_message: 'The message is not one the protocol allows here.',
	message_too_large: `A message may be at most ${limits.messageBytes} bytes.`,
	outdated_version: `This service speaks protocol version ${protocolVersion}.`,
	unknown_game: 'This service does not serve that game.',
	wrong_game: 'That code belongs to another game.',
	code_not_found: 'No Server has that code.',
	server_not_responding: 'The Server of that code is not answering.',
	rate_limited: 'Too many attempts from this address, or messages on this connection.',
	timed_out: 'The connection took too long.',
	replaced: 'The Server reconnected on another socket.',
};

export interface ErrorDetails {
	/** With rate_limited: which limit, and the seconds until it lifts. A Client's message cap never does. */
	limit?: AddressLimit | 'messages';
	retryAfter?: number;
}

export function errorMessage(code: ErrorCode, details: ErrorDetails = {}): string {
	const version = code === 'outdated_version' ? protocolVersion : undefined;
	return JSON.stringify({ type: 'error', code, message: errorTexts[code], version, ...details });
}

export type Message = { type: string } & Record<string, unknown>;

/** The message, or the error that refuses it. */
export function parseMessage(data: string | ArrayBuffer): Message | ErrorCode {
	if (typeof data !== 'string') {
		return 'bad_message';
	}
	// A character is at least one byte, so the length check alone refuses huge input without encoding it.
	if (data.length > limits.messageBytes || new TextEncoder().encode(data).length > limits.messageBytes) {
		return 'message_too_large';
	}
	try {
		const value: unknown = JSON.parse(data);
		if (typeof value === 'object' && value !== null && typeof (value as Message).type === 'string') {
			return value as Message;
		}
	} catch {
		// Not JSON: refused below.
	}
	return 'bad_message';
}

/** Checks the `host` or `join` a connection opens with. */
export function checkOpening(message: Message, type: 'host' | 'join'): ErrorCode | null {
	if (message.type !== type || typeof message.version !== 'number') {
		return 'bad_message';
	}
	return message.version === protocolVersion ? null : 'outdated_version';
}

/**
 * The connection details to pass to the other end, with only their own fields, or null when the message isn't
 * `description` or `candidate`. Their strings are never read.
 */
export function connectionDetails(message: Message): Message | null {
	const { type, kind, sdp, candidate, mid } = message;
	if (type === 'description' && (kind === 'offer' || kind === 'answer') && typeof sdp === 'string') {
		return { type, kind, sdp };
	}
	if (type === 'candidate' && typeof candidate === 'string' && typeof mid === 'string') {
		return { type, candidate, mid };
	}
	return null;
}
