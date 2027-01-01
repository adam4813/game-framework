// The two counts that outlive a code: attempts per address, and Relay credentials per day.
import { DurableObject } from 'cloudflare:workers';
import type { Env } from './env';
import { limits } from './limits';
import type { AddressLimit } from './limits';

interface Window {
	endsAt: number;
	count: number;
}

/** One per address. */
export class AddressLimits extends DurableObject<Env> {
	/** Seconds until `limit` allows another, 0 when it does now. Counts nothing. */
	async retryAfter(limit: AddressLimit): Promise<number> {
		const window = await this.current(limit);
		if (window.count < limits.perAddress[limit].max) {
			return 0;
		}
		return Math.ceil((window.endsAt - Date.now()) / 1000);
	}

	/** Counts one unless `limit` is used up, in which case it returns the seconds to wait. */
	async take(limit: AddressLimit): Promise<number> {
		const wait = await this.retryAfter(limit);
		if (wait > 0) {
			return wait;
		}
		const window = await this.current(limit);
		window.count += 1;
		await this.ctx.storage.put(limit, window);
		const alarm = await this.ctx.storage.getAlarm();
		if (alarm === null || alarm < window.endsAt) {
			await this.ctx.storage.setAlarm(window.endsAt);
		}
		return 0;
	}

	/** Every window is over: forget the address. */
	async alarm(): Promise<void> {
		await this.ctx.storage.deleteAll();
	}

	private async current(limit: AddressLimit): Promise<Window> {
		const now = Date.now();
		const stored = await this.ctx.storage.get<Window>(limit);
		return stored && stored.endsAt > now ? stored : { endsAt: now + limits.perAddress[limit].windowMs, count: 0 };
	}
}

/** One for the whole service. */
export class CredentialCount extends DurableObject<Env> {
	/** Counts one credential against today (UTC), unless `perDay` have been given out. */
	async take(perDay: number): Promise<boolean> {
		const today = new Date().toISOString().slice(0, 10);
		const stored = await this.ctx.storage.get<{ day: string; count: number }>('credentials');
		const count = stored?.day === today ? stored.count : 0;
		if (count >= perDay) {
			return false;
		}
		await this.ctx.storage.put('credentials', { day: today, count: count + 1 });
		return true;
	}
}
