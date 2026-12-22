import type { Leg } from '@motis-project/motis-client';
import { isTransitLeg } from './preprocessItinerary';
import { minuteOffset } from './timeOffset';

const minute = 60_000;

export const isVehicleLeg = (leg: Leg) => isTransitLeg(leg) || !!leg.tripId;

/**
 * By how many minutes a traveller changing from the previous vehicle misses the
 * vehicle of the leg at `index`, 0 if they catch it. The transfer counts in
 * whole minutes, as its duration is shown. A cancelled vehicle is no
 * connection to miss.
 */
export function getMissedMinutes(legs: Leg[], index: number): number {
	const next = legs[index];
	const previousIndex = legs.findLastIndex((leg, i) => i < index && isVehicleLeg(leg));
	const previous = legs[previousIndex];
	if (!previous || !isVehicleLeg(next) || previous.cancelled || next.cancelled) return 0;
	const transferSeconds = legs
		.slice(previousIndex + 1, index)
		.reduce((sum, leg) => sum + leg.duration, 0);
	const reached = Date.parse(previous.endTime) + Math.ceil(transferSeconds / 60) * minute;
	return Math.max(0, minuteOffset(reached, Date.parse(next.startTime)));
}
