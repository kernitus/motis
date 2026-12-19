import type { VehiclePosition } from '@motis-project/motis-client';
import { readable } from 'svelte/store';
import { language, t } from '$lib/i18n/translation';

const minute = 60_000;
const hour = 60 * minute;
const day = 24 * hour;
export const vehiclePositionStaleAfter = 3 * minute;
// Operators report a position about every 20 to 30 seconds. Asking well
// inside that period shows each report soon after the server has it; asking
// at the same rate would show some a full period late and skip others. This
// suits a deployment whose server polls positions about as often as operators
// report them; a public instance with many clients or slower feeds may need a
// longer interval.
export const vehiclePositionRefreshInterval = 10_000;

let setVehicleClock: ((now: number) => void) | undefined;

export const vehicleClock = readable(0, (set) => {
	const update = () => set(Date.now());
	update();
	setVehicleClock = set;
	const timer = setInterval(update, 15_000);
	return () => {
		clearInterval(timer);
		setVehicleClock = undefined;
	};
});

/**
 * Moves the clock to now when new data arrives, so that a report made since the
 * last tick is not mistaken for one from the future.
 */
export function updateVehicleClock() {
	setVehicleClock?.(Date.now());
}

const relativeTime = new Intl.RelativeTimeFormat(language, { style: 'short' });
const justNow = new Intl.RelativeTimeFormat(language, { numeric: 'auto' }).format(0, 'second');

export function vehiclePositionAge(observedAt: string, now: number): string {
	const age = now - Date.parse(observedAt);
	if (age < minute) return justNow;
	if (age < hour) return relativeTime.format(-Math.floor(age / minute), 'minute');
	if (age < day) return relativeTime.format(-Math.floor(age / hour), 'hour');
	return relativeTime.format(-Math.floor(age / day), 'day');
}

/** Whether a report has gone stale by `now`, and how to say when it was made. */
export function describeObservation(
	position: VehiclePosition,
	now: number
): { stale: boolean; label: string } {
	const age = now - Date.parse(position.observedAt);
	const relativeAge = vehiclePositionAge(position.observedAt, now);
	if (age >= vehiclePositionStaleAfter) {
		return { stale: true, label: `${t.vehiclePosition.staleReport} · ${relativeAge}` };
	}
	return {
		stale: false,
		label: age < minute ? t.vehiclePosition.justSeen : t.vehiclePosition.lastSeen(relativeAge)
	};
}

export function hasValidCoordinates({ lat, lon }: { lat: number; lon: number }): boolean {
	return (
		Number.isFinite(lat) && Math.abs(lat) <= 90 && Number.isFinite(lon) && Math.abs(lon) <= 180
	);
}

export function isValidObservation(
	position: VehiclePosition | undefined,
	now: number
): position is VehiclePosition {
	return !!position && Date.parse(position.observedAt) <= now && hasValidCoordinates(position);
}
