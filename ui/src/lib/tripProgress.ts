import type { Leg, Place, TimestampReason, VehiclePosition } from '@motis-project/motis-client';
import { LngLat } from 'maplibre-gl';
import { hasValidCoordinates, isValidObservation, vehiclePositionStaleAfter } from './vehicleClock';

type ObservedProgress = {
	kind: 'observed';
	position: VehiclePosition;
	stop?: Place;
	stopIndex?: number;
	estimate?: EstimatedProgress;
};

type EstimatedProgress = {
	kind: 'estimated';
	stop: Place;
	stopIndex: number;
	atStop: boolean;
};

export type TripProgress = ObservedProgress | EstimatedProgress;

const nearbyMetres = 150;
const ambiguousMetres = 25;

const stopTime = (time?: string, scheduled?: string, reason?: TimestampReason) => {
	const estimated = Date.parse(time ?? '');
	const fallback = Date.parse(scheduled ?? '');
	if (reason === 'INCONSISTENT_RT' || (reason === 'NO_RT_DATA' && Number.isFinite(fallback))) {
		return Number.isFinite(fallback) ? fallback : undefined;
	}
	if (Number.isFinite(estimated)) return estimated;
	return Number.isFinite(fallback) ? fallback : undefined;
};

export function getTripOperatingPeriod(leg: Leg) {
	const start = stopTime(leg.startTime, leg.scheduledStartTime, leg.from.departureTimestampReason);
	const end = stopTime(leg.endTime, leg.scheduledEndTime, leg.to.arrivalTimestampReason);
	return start !== undefined && end !== undefined && end > start ? { start, end } : undefined;
}

const tripCalls = (leg: Leg) => {
	const stops = [leg.from, ...(leg.intermediateStops ?? []), leg.to];
	return stops.map((stop, index) => {
		const first = index === 0;
		const last = index === stops.length - 1;
		const arrival = first
			? undefined
			: stopTime(
					last ? leg.endTime : stop.arrival,
					last ? leg.scheduledEndTime : stop.scheduledArrival,
					stop.arrivalTimestampReason
				);
		const departure = last
			? undefined
			: stopTime(
					first ? leg.startTime : stop.departure,
					first ? leg.scheduledStartTime : stop.scheduledDeparture,
					stop.departureTimestampReason
				);
		return {
			stop,
			index,
			arrival: arrival ?? departure,
			departure: departure ?? arrival
		};
	});
};

type Call = ReturnType<typeof tripCalls>[number];

const timeGap = (call: Call, time: number) =>
	call.arrival === undefined || call.departure === undefined || call.departure < call.arrival
		? undefined
		: Math.max(call.arrival - time, time - call.departure, 0);

function findNearbyCall(calls: Call[], position: VehiclePosition): Call | undefined {
	const gps = new LngLat(position.lon, position.lat);
	const candidates = calls.flatMap((call) => {
		if (call.stop.cancelled || !hasValidCoordinates(call.stop)) {
			return [];
		}
		const { lat, lon } = call.stop;
		const distance = gps.distanceTo(new LngLat(lon, lat));
		return distance <= nearbyMetres ? [{ call, distance }] : [];
	});
	candidates.sort((a, b) => a.distance - b.distance);
	const closest = candidates[0];
	if (!closest) return undefined;
	const ambiguous = candidates.filter(
		({ distance }) => distance - closest.distance <= ambiguousMetres
	);
	if (ambiguous.length === 1) return closest.call;

	// Several visits can share a platform. Only place the marker in the stop order
	// when the observation is close to one timed call and the others are well apart.
	const observedAt = Date.parse(position.observedAt);
	const byTime = ambiguous.flatMap(({ call }) => {
		const gap = timeGap(call, observedAt);
		return gap === undefined ? [] : [{ call, gap }];
	});
	if (byTime.length !== ambiguous.length) return undefined;
	byTime.sort((a, b) => a.gap - b.gap);
	const [best, alternative] = byTime;
	return best.gap <= 60_000 && alternative.gap - best.gap >= 4 * 60_000 ? best.call : undefined;
}

function estimateProgress(calls: Call[], now: number): EstimatedProgress | undefined {
	const firstDeparture = calls[0].departure;
	const lastArrival = calls.at(-1)?.arrival;
	if (
		firstDeparture === undefined ||
		lastArrival === undefined ||
		now < firstDeparture ||
		now >= lastArrival
	) {
		return undefined;
	}
	let next: EstimatedProgress | undefined;
	let previous = firstDeparture;
	for (const { stop, index, arrival, departure } of calls.slice(1)) {
		if (stop.cancelled) continue;
		if (
			arrival === undefined ||
			departure === undefined ||
			arrival < previous ||
			departure < arrival
		) {
			return undefined;
		}
		previous = departure;
		if (!next && now < departure) {
			next = { kind: 'estimated', stop, stopIndex: index, atStop: now >= arrival };
		}
	}
	return next;
}

/** Stop indexes include the departure at zero and the arrival after the intermediate stops. */
export function getTripProgress(leg: Leg, now: number): TripProgress | undefined {
	if (!leg.tripId || leg.cancelled || !Number.isFinite(now)) return undefined;
	const calls = tripCalls(leg);
	if (leg.vehiclePosition && isValidObservation(leg.vehiclePosition, now)) {
		const position = leg.vehiclePosition;
		const nearby = findNearbyCall(calls, position);
		const stale = now - Date.parse(position.observedAt) >= vehiclePositionStaleAfter;
		return {
			kind: 'observed',
			position,
			stop: nearby?.stop,
			stopIndex: nearby?.index,
			estimate: stale ? estimateProgress(calls, now) : undefined
		};
	}
	return estimateProgress(calls, now);
}
