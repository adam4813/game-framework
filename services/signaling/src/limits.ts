// Every limit the Signaling Service applies, sized for games among friends. README.md explains each one.

const second = 1000;
const minute = 60 * second;

export const limits = {
	/** Largest message either end may send. An SDP description is about 2 KB. */
	messageBytes: 16 * 1024,

	/** Per address: at most `max` in each window of `windowMs`. */
	perAddress: {
		/** WebSockets opened, by Servers and Clients together. */
		connections: { max: 30, windowMs: minute },
		/** Joins naming a code that isn't open. Past this, every join from the address is refused. */
		wrongCodes: { max: 10, windowMs: minute },
		/** Codes given to Servers. Keeping a code on reconnect isn't counted. */
		newCodes: { max: 20, windowMs: 60 * minute },
		/** Relay credentials. Past this the address gets STUN only, and its joins still work. */
		credentials: { max: 30, windowMs: 60 * minute },
	},

	/** Messages a Client may send on its connection. An offer and its candidates are a few dozen. */
	clientMessages: 200,
	/** Messages a Server may send in each window. Answering 8 Clients at once takes a few hundred. */
	serverMessages: { max: 1000, windowMs: minute },

	/** A connection must send its `host` or `join` within this. */
	firstMessageMs: 10 * second,
	/** A Server must answer a joining Client within this. */
	serverResponseMs: 10 * second,
	/** A Client's connection is closed this long after its `join`. A game gives up joining after 20 seconds. */
	clientMs: 30 * second,

	/** How long a code is kept for a Server that dropped. */
	resumeMs: 2 * minute,
	/** A Server silent this long is taken to have dropped, even with its socket still open. It pings every 30 s. */
	serverSilentMs: 90 * second,

	/** How long a Relay credential is valid. */
	credentialSeconds: 12 * 60 * 60,
} as const;

export type AddressLimit = keyof typeof limits.perAddress;
