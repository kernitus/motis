import type { Leg, Place, TimestampReason, VehiclePosition } from '@motis-project/motis-client';
import { LngLat } from 'maplibre-gl';
import { hasValidCoordinates, isValidObservation, vehiclePositionStaleAfter } from './vehicleClock';

type ObservedProgress = {
	kind: 'observed';
	position: VehiclePosition;
	stale: boolean;
	/** The stop the report was made at, when it is close to one. */
	stop?: Place;
	stopIndex?: number;
	/** The end of the stretch between two stops that a fresh report lies on. */
	nextStop?: Place;
	nextStopIndex?: number;
	/** The progress expected from the stop times, for a stale report or one that cannot be placed. */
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
const onRouteMetres = 250;
const ambiguousMetres = 25;
// How far a report can stray from where the vehicle really is.
const gpsNoiseMetres = 40;
const earthRadiusMetres = 6_371_008.8;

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

/**
 * Whether the vehicle has reached the end of the leg by `now`: its arrival,
 * live where that is known, has come. A cancelled leg is never finished.
 */
export function hasFinishedLeg(leg: Leg, now: number) {
	const period = leg.tripId && !leg.cancelled ? getTripOperatingPeriod(leg) : undefined;
	return period !== undefined && now >= period.end;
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

// Returns the closest candidate first, followed by any that could equally be
// the right one: those nearly as close, and those on another pass of a route
// that loops or doubles back that are not clearly farther away. A candidate is
// on another pass when it lies outside the unbroken run, in stop order, of
// in-range candidates around the closest one.
function closestAndRivals<T extends { order: number; distance: number }>(candidates: T[]): T[] {
	const closest = candidates.reduce((best, c) => (c.distance < best.distance ? c : best));
	const orders = new Set(candidates.map(({ order }) => order));
	let first = closest.order;
	let last = closest.order;
	while (orders.has(first - 1)) first--;
	while (orders.has(last + 1)) last++;
	const rivals = candidates.filter(
		(c) =>
			c !== closest &&
			(c.distance - closest.distance <= ambiguousMetres ||
				((c.order < first || c.order > last) &&
					c.distance - closest.distance <= 2 * gpsNoiseMetres))
	);
	return [closest, ...rivals];
}

function findNearbyCall(located: Call[], position: VehiclePosition) {
	const gps = new LngLat(position.lon, position.lat);
	const candidates = located.flatMap((call, order) => {
		const distance = gps.distanceTo(new LngLat(call.stop.lon, call.stop.lat));
		return distance <= nearbyMetres ? [{ call, order, distance }] : [];
	});
	if (!candidates.length) return undefined;
	const ambiguous = closestAndRivals(candidates);
	if (ambiguous.length === 1) return ambiguous[0];

	// Several visits can share a platform. Only place the marker in the stop order
	// when the observation is close to one timed call and the others are well apart.
	const observedAt = Date.parse(position.observedAt);
	const byTime = ambiguous.flatMap((candidate) => {
		const gap = timeGap(candidate.call, observedAt);
		return gap === undefined ? [] : [{ candidate, gap }];
	});
	if (byTime.length !== ambiguous.length) return undefined;
	byTime.sort((a, b) => a.gap - b.gap);
	const [best, alternative] = byTime;
	return best.gap <= 60_000 && alternative.gap - best.gap >= 4 * 60_000
		? best.candidate
		: undefined;
}

// A call is the next stop when now falls between its departure and the
// previous timed departure. Faults elsewhere on the route still leave exactly
// one such call; several mean that now fits in more than one place.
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
	const candidates: EstimatedProgress[] = [];
	let previous: number | undefined = firstDeparture;
	let steppedBack = false;
	for (const { stop, index, arrival, departure } of calls.slice(1)) {
		if (stop.cancelled) continue;
		// After an untimed call it is unknown whether the vehicle has passed it.
		if (previous !== undefined && departure !== undefined && previous <= now && now < departure) {
			// Times that go backwards at this call or just before it contradict the
			// stop order right where the vehicle is.
			if (steppedBack || arrival === undefined || arrival < previous) return undefined;
			candidates.push({ kind: 'estimated', stop, stopIndex: index, atStop: now >= arrival });
		}
		steppedBack = previous !== undefined && departure !== undefined && departure < previous;
		previous = departure;
	}
	return candidates.length === 1 ? candidates[0] : undefined;
}

// Distance from the report to the straight line between two stops, in a local
// flat projection that is accurate enough at the scale of a few kilometres, and
// where along that line the report lies: below 0 before the first stop, above 1
// beyond the second.
function segmentDistance(position: VehiclePosition, a: Place, b: Place) {
	const radians = Math.PI / 180;
	const lonScale = Math.cos(position.lat * radians) * radians * earthRadiusMetres;
	const project = ({ lat, lon }: Place) => [
		(lon - position.lon) * lonScale,
		(lat - position.lat) * radians * earthRadiusMetres
	];
	const [ax, ay] = project(a);
	const [bx, by] = project(b);
	const [dx, dy] = [bx - ax, by - ay];
	const lengthSquared = dx * dx + dy * dy;
	const along = lengthSquared === 0 ? 0 : -(ax * dx + ay * dy) / lengthSquared;
	const clamped = Math.min(1, Math.max(0, along));
	return { distance: Math.hypot(ax + clamped * dx, ay + clamped * dy), along };
}

// The stretch between two consecutive stops that the report lies on. When the
// calls are only part of the trip, the vehicle can also be on the way to the
// first of them or beyond the last, so a report off either end is on no stretch.
function findStretch(calls: Call[], located: Call[], position: VehiclePosition, part: boolean) {
	const candidates = located.slice(1).flatMap((next, order) => {
		const from = located[order];
		const { distance, along } = segmentDistance(position, from.stop, next.stop);
		const offEnd = (order === 0 && along < 0) || (order === located.length - 2 && along > 1);
		return distance <= onRouteMetres && !(part && offEnd) ? [{ from, next, order, distance }] : [];
	});
	if (!candidates.length) return undefined;
	const ambiguous = closestAndRivals(candidates);
	if (ambiguous.length === 1) return ambiguous[0];

	// Only the stretch that the stop times expect at the report's time can settle it.
	const expected = estimateProgress(calls, Date.parse(position.observedAt));
	return ambiguous.find(({ next }) => next.index === expected?.stopIndex);
}

/**
 * Stop indexes include the departure at zero and the arrival after the intermediate stops.
 * A leg of a journey is usually only part of its trip: then a fresh report that lies on
 * none of the leg's stops or stretches is taken to be outside the leg, and the stop
 * times are not used to place the vehicle on it.
 */
export function getTripProgress(
	leg: Leg,
	now: number,
	{ partOfTrip = false }: { partOfTrip?: boolean } = {}
): TripProgress | undefined {
	if (!leg.tripId || leg.cancelled || !Number.isFinite(now)) return undefined;
	const calls = tripCalls(leg);
	if (leg.vehiclePosition && isValidObservation(leg.vehiclePosition, now)) {
		const position = leg.vehiclePosition;
		const located = calls.filter(({ stop }) => !stop.cancelled && hasValidCoordinates(stop));
		const observedAt = Date.parse(position.observedAt);
		const stale = now - observedAt >= vehiclePositionStaleAfter;
		// Before a call's departure the vehicle has not left it, wherever it waits.
		const waitingAt = (call: Call) => call.departure !== undefined && observedAt < call.departure;
		const notStarted = waitingAt(calls[0]);
		const stretch =
			stale || notStarted ? undefined : findStretch(calls, located, position, partOfTrip);
		const closeBy = findNearbyCall(located, position);
		// With city stop spacing nearly every point is near some stop, so a report
		// clearly past the stop just left counts as heading for the next one.
		const leaving =
			closeBy &&
			stretch?.from === closeBy.call &&
			closeBy.distance > gpsNoiseMetres &&
			!waitingAt(closeBy.call);
		const nearby = leaving ? undefined : closeBy?.call;
		return {
			kind: 'observed',
			position,
			stale,
			stop: nearby?.stop,
			stopIndex: nearby?.index,
			nextStop: stretch?.next.stop,
			nextStopIndex: stretch?.next.index,
			estimate:
				stale || (!nearby && !stretch && !notStarted && !partOfTrip)
					? estimateProgress(calls, now)
					: undefined
		};
	}
	return estimateProgress(calls, now);
}

/**
 * The index of the stop the vehicle is at or heading to; every earlier stop has
 * been passed. A stale report relies on the stop times instead.
 */
export function upcomingStopIndex(progress: TripProgress | undefined): number | undefined {
	if (progress?.kind !== 'observed') return progress?.stopIndex;
	if (progress.stale) return progress.estimate?.stopIndex;
	return progress.stopIndex ?? progress.nextStopIndex ?? progress.estimate?.stopIndex;
}
