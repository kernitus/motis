import type { VehiclePosition } from '@motis-project/motis-client';
import { readable } from 'svelte/store';
import { language } from '$lib/i18n/translation';

const minute = 60_000;
const hour = 60 * minute;
const day = 24 * hour;
export const vehiclePositionStaleAfter = 3 * minute;

export const vehicleClock = readable(0, (set) => {
	const update = () => set(Date.now());
	update();
	const timer = setInterval(update, 15_000);
	return () => clearInterval(timer);
});

const relativeTime = new Intl.RelativeTimeFormat(language, { style: 'short' });
const justNow = new Intl.RelativeTimeFormat(language, { numeric: 'auto' }).format(0, 'second');

export function vehiclePositionAge(observedAt: string, now: number): string {
	const age = now - Date.parse(observedAt);
	if (age < minute) return justNow;
	if (age < hour) return relativeTime.format(-Math.floor(age / minute), 'minute');
	if (age < day) return relativeTime.format(-Math.floor(age / hour), 'hour');
	return relativeTime.format(-Math.floor(age / day), 'day');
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
