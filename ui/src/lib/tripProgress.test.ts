import { describe, expect, it } from 'vitest';
import type { Leg, Place } from '@motis-project/motis-client';
import { getTripProgress } from './tripProgress';

const time = (hhmm: string) => `2026-12-${hhmm.startsWith('23:') ? '09' : '10'}T${hhmm}:00Z`;

const place = (name: string, lat: number, arrival?: string, departure?: string): Place => ({
	name,
	stopId: name.toLowerCase(),
	lat,
	lon: -6.25,
	arrival: arrival && time(arrival),
	departure: departure && time(departure)
});

const origin = place('Harbour', 53.35);
const square = place('Square', 53.355, '00:01', '00:03');
const library = place('Library', 53.36, '00:06', '00:06');
const terminal = place('Terminus', 53.37);
const rail: Leg = {
	mode: 'RAIL',
	tripId: 'trip_example',
	from: origin,
	to: terminal,
	startTime: time('23:55'),
	endTime: time('00:10'),
	scheduledStartTime: time('23:55'),
	scheduledEndTime: time('00:10'),
	intermediateStops: [square, library],
	duration: 900,
	realTime: false,
	scheduled: true,
	legGeometry: { length: 0, points: '', precision: 6 }
};

const at = (hhmm: string, leg = rail) => getTripProgress(leg, Date.parse(time(hhmm)));

describe('trip progress', () => {
	it('uses the next rail stop across midnight and accounts for time spent at a stop', () => {
		expect(at('23:54')).toBeUndefined();
		expect(at('23:55')).toMatchObject({ kind: 'estimated', stop: square, atStop: false });
		expect(at('23:59')).toMatchObject({
			kind: 'estimated',
			stop: square,
			stopIndex: 1,
			atStop: false
		});
		expect(at('00:02')).toMatchObject({
			kind: 'estimated',
			stop: square,
			stopIndex: 1,
			atStop: true
		});
		expect(at('00:03')).toMatchObject({ kind: 'estimated', stop: library, stopIndex: 2 });
		expect(at('00:10')).toBeUndefined();
	});

	it('leaves a skipped stop out of the estimate and falls back from an inconsistent prediction', () => {
		const skipped = { ...square, cancelled: true };
		const updated: Place = {
			...library,
			arrival: time('23:40'),
			departure: time('23:40'),
			scheduledArrival: library.arrival,
			scheduledDeparture: library.departure,
			arrivalTimestampReason: 'INCONSISTENT_RT',
			departureTimestampReason: 'INCONSISTENT_RT'
		};
		expect(at('23:59', { ...rail, intermediateStops: [skipped, updated] })).toMatchObject({
			kind: 'estimated',
			stop: updated,
			stopIndex: 2,
			atStop: false
		});
		expect(
			at('23:59', { ...rail, intermediateStops: [{ ...square, arrival: time('23:40') }] })
		).toBeUndefined();
		expect(
			at('23:59', {
				...rail,
				intermediateStops: [
					{
						...square,
						arrivalTimestampReason: 'NO_RT_DATA',
						departureTimestampReason: 'NO_RT_DATA'
					}
				]
			})
		).toMatchObject({ kind: 'estimated', stopIndex: 1 });
	});

	it('locates the observation by tram stop geography even when the report targets a different stop', () => {
		const tram: Leg = {
			...rail,
			mode: 'TRAM',
			vehiclePosition: {
				lat: square.lat,
				lon: square.lon,
				observedAt: time('00:02'),
				stopId: library.stopId,
				status: 'IN_TRANSIT_TO'
			}
		};
		expect(at('00:04', tram)).toMatchObject({
			kind: 'observed',
			position: tram.vehiclePosition,
			stop: square,
			stopIndex: 1,
			estimate: undefined
		});
		expect(at('00:01', tram)).toMatchObject({
			kind: 'estimated',
			stop: square,
			stopIndex: 1,
			atStop: true
		});
		expect(at('00:05', { ...tram, cancelled: true })).toBeUndefined();
		expect(at('00:05', { ...tram, tripId: undefined })).toBeUndefined();
	});

	it('adds a stop-time estimate to a stale observation only during the trip', () => {
		const observedRail: Leg = {
			...rail,
			vehiclePosition: { lat: square.lat, lon: square.lon, observedAt: time('00:02') }
		};
		expect(at('00:05', observedRail)).toMatchObject({
			kind: 'observed',
			stopIndex: 1,
			estimate: { kind: 'estimated', stop: library, stopIndex: 2, atStop: false }
		});
		expect(at('00:10', observedRail)).toMatchObject({
			kind: 'observed',
			stopIndex: 1,
			estimate: undefined
		});
		expect(
			at('00:05', {
				...observedRail,
				intermediateStops: [square, { ...library, arrival: undefined, departure: undefined }]
			})
		).toMatchObject({ kind: 'observed', stopIndex: 1, estimate: undefined });
	});

	it('keeps distant GPS reports without giving them a place in the stop order', () => {
		const tram: Leg = {
			...rail,
			mode: 'TRAM',
			vehiclePosition: {
				lat: 53.8,
				lon: -6.1,
				observedAt: time('00:02'),
				stopId: square.stopId,
				status: 'STOPPED_AT'
			}
		};
		expect(at('00:04', tram)).toMatchObject({
			kind: 'observed',
			position: tram.vehiclePosition,
			stopIndex: undefined
		});
	});

	it('places repeated tram stops only when the observation can be attributed to one call', () => {
		const returnToSquare = place('Square', square.lat, '00:07', '00:08');
		const loop: Leg = {
			...rail,
			mode: 'TRAM',
			intermediateStops: [square, library, returnToSquare],
			vehiclePosition: { lat: square.lat, lon: square.lon, observedAt: time('00:07') }
		};
		expect(at('00:08', loop)).toMatchObject({
			kind: 'observed',
			stop: returnToSquare,
			stopIndex: 3
		});
		const ambiguous = { ...loop.vehiclePosition!, observedAt: time('00:05') };
		expect(at('00:08', { ...loop, vehiclePosition: ambiguous })).toMatchObject({
			kind: 'observed',
			position: ambiguous,
			stopIndex: undefined
		});
	});

	it('shows projected progress for a direct rail leg with no intermediate calls', () => {
		expect(at('00:00', { ...rail, intermediateStops: undefined })).toMatchObject({
			kind: 'estimated',
			stop: terminal,
			stopIndex: 1,
			atStop: false
		});
	});
});
