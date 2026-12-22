import { describe, expect, it } from 'vitest';
import type { Leg, Place } from '@motis-project/motis-client';
import { getTripProgress, hasFinishedLeg, upcomingStopIndex } from './tripProgress';
import { joinInterlinedLegs } from './preprocessItinerary';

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

	it('does not finish a leg that the server moved later itself at its timetable time', () => {
		const moved: Leg = {
			...rail,
			endTime: time('00:20'),
			to: { ...terminal, arrivalTimestampReason: 'INCONSISTENT_RT' }
		};
		expect(hasFinishedLeg(moved, Date.parse(time('00:15')))).toBe(false);
		expect(hasFinishedLeg(moved, Date.parse(time('00:20')))).toBe(true);
	});

	it('leaves a skipped stop out of the estimate and follows a time that the server moved itself', () => {
		const skipped = { ...square, cancelled: true };
		const updated: Place = {
			...library,
			arrival: time('00:08'),
			departure: time('00:08'),
			scheduledArrival: library.arrival,
			scheduledDeparture: library.departure,
			arrivalTimestampReason: 'INCONSISTENT_RT',
			departureTimestampReason: 'INCONSISTENT_RT'
		};
		expect(at('00:07', { ...rail, intermediateStops: [skipped, updated] })).toMatchObject({
			kind: 'estimated',
			stop: updated,
			stopIndex: 2,
			atStop: false
		});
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
		expect(
			at('23:59', { ...rail, intermediateStops: [{ ...square, arrival: time('23:40') }] })
		).toBeUndefined();
	});

	it('keeps the estimate when stop times go backwards behind the vehicle or dip ahead of it', () => {
		const museum = place('Museum', 53.365, '00:06', '00:06');
		const behind: Leg = {
			...rail,
			intermediateStops: [
				square,
				{ ...library, arrival: time('23:58'), departure: time('23:58') },
				museum
			]
		};
		expect(at('00:08', behind)).toMatchObject({
			kind: 'estimated',
			stop: terminal,
			stopIndex: 4,
			atStop: false
		});
		const dipAhead: Leg = {
			...rail,
			intermediateStops: [square, { ...library, arrival: time('00:02'), departure: time('00:02') }]
		};
		expect(at('23:59', dipAhead)).toMatchObject({
			kind: 'estimated',
			stop: square,
			stopIndex: 1,
			atStop: false
		});
	});

	it('gives no estimate when times step backwards right where the vehicle is', () => {
		const late: Leg = {
			...rail,
			startTime: time('10:00'),
			scheduledStartTime: time('10:00'),
			endTime: time('10:19'),
			scheduledEndTime: time('10:19'),
			intermediateStops: [
				place('Square', square.lat, '10:14', '10:15'),
				place('Library', library.lat, '10:07', '10:07')
			]
		};
		expect(at('10:16', late)).toBeUndefined();
		expect(at('10:05', late)).toMatchObject({ kind: 'estimated', stopIndex: 1, atStop: false });
	});

	it('gives no estimate when the current time fits between more than one pair of stops', () => {
		const twoPlaces: Leg = {
			...rail,
			intermediateStops: [square, { ...library, arrival: time('23:57'), departure: time('23:57') }]
		};
		expect(at('23:59', twoPlaces)).toBeUndefined();
	});

	it('places a fresh GPS report between the two stops whose route it lies on', () => {
		const between = (lat: number, lon = -6.25): Leg => ({
			...rail,
			vehiclePosition: { lat, lon, observedAt: time('00:04') }
		});
		expect(at('00:05', between(53.3575))).toMatchObject({
			kind: 'observed',
			stale: false,
			stopIndex: undefined,
			nextStop: library,
			nextStopIndex: 2,
			estimate: undefined
		});
		// About 200 m beside the line between Square and Library.
		expect(at('00:05', between(53.3575, -6.247))).toMatchObject({ nextStopIndex: 2 });
		// About 330 m beside it, so the vehicle is off its route and the stop times stand in.
		expect(at('00:05', between(53.3575, -6.245))).toMatchObject({
			kind: 'observed',
			stale: false,
			stopIndex: undefined,
			nextStopIndex: undefined,
			estimate: { kind: 'estimated', stop: library, stopIndex: 2 }
		});
		// A skipped stop is left out of the stretches.
		expect(
			at('00:05', {
				...between(53.3575),
				intermediateStops: [square, { ...library, cancelled: true }]
			})
		).toMatchObject({ nextStop: terminal, nextStopIndex: 3 });
		// A stale report relies on the stop times instead.
		expect(at('00:07', between(53.3575))).toMatchObject({
			stale: true,
			nextStopIndex: undefined,
			estimate: { stopIndex: 3 }
		});
	});

	it('settles a report on a route that doubles back by the stop times at the time of the report', () => {
		const outward = place('Square', square.lat, '00:05', '00:05');
		const turn = place('Library', library.lat, '00:10', '00:12');
		const returnToSquare = place('Square', square.lat, '00:17', '00:17');
		const outAndBack: Leg = {
			...rail,
			from: origin,
			to: { ...origin, stopId: 'harbour_return' },
			startTime: time('00:00'),
			scheduledStartTime: time('00:00'),
			endTime: time('00:22'),
			scheduledEndTime: time('00:22'),
			intermediateStops: [outward, turn, returnToSquare]
		};
		const reportAt = (hhmm: string): Leg => ({
			...outAndBack,
			vehiclePosition: { lat: 53.3575, lon: -6.25, observedAt: time(hhmm) }
		});
		expect(at('00:08', reportAt('00:07'))).toMatchObject({ nextStop: turn, nextStopIndex: 2 });
		expect(at('00:15', reportAt('00:14'))).toMatchObject({
			nextStop: returnToSquare,
			nextStopIndex: 3
		});
		expect(at('00:04', reportAt('00:02'))).toMatchObject({
			kind: 'observed',
			stopIndex: undefined,
			nextStopIndex: undefined,
			estimate: { stopIndex: 1 }
		});
	});

	it('keeps a report on a spur to the pass that the stop times expect', () => {
		// Positions in metres along the spur and across it, near the rail fixture.
		const spot = (
			name: string,
			along: number,
			across: number,
			arrival: string,
			departure = arrival
		) => ({
			...place(name, 53.35 + along / 111_195, arrival, departure),
			lon: -6.25 + across / 66_380
		});
		const outward = [spot('Quay', 300, 0, '10:02'), spot('Mill', 600, 0, '10:04')];
		const tip = spot('Point', 900, 0, '10:06', '10:08');
		const back = [spot('Mill', 680, 15, '10:10'), spot('Quay', 380, 15, '10:12')];
		const spur: Leg = {
			...rail,
			from: spot('Harbour', 0, 0, '10:00'),
			to: spot('Harbour', 80, 15, '10:14'),
			startTime: time('10:00'),
			scheduledStartTime: time('10:00'),
			endTime: time('10:14'),
			scheduledEndTime: time('10:14'),
			intermediateStops: [...outward, tip, ...back]
		};
		const report = (across: number, observedAt: string): Leg => ({
			...spur,
			vehiclePosition: {
				lat: 53.35 + 370 / 111_195,
				lon: -6.25 + across / 66_380,
				observedAt: time(observedAt)
			}
		});
		// Outward, 70 m past Quay and 18 m from the return Quay: heading for Mill.
		expect(at('10:03', report(0, '10:02'))).toMatchObject({
			kind: 'observed',
			stopIndex: undefined,
			nextStop: outward[1],
			nextStopIndex: 2,
			estimate: undefined
		});
		// On the way back, 10 m past the return Quay.
		expect(at('10:13', report(15, '10:12'))).toMatchObject({
			stop: back[1],
			stopIndex: 5,
			nextStopIndex: 6
		});
		// While the stop times put the vehicle at the end of the spur, neither pass fits.
		expect(at('10:07', report(0, '10:07'))).toMatchObject({
			kind: 'observed',
			stopIndex: undefined,
			nextStopIndex: undefined,
			estimate: { stop: tip, stopIndex: 3, atStop: true }
		});
	});

	it('keeps a vehicle at its stop until the departure time, wherever it waits', () => {
		const report = (lat: number, lon: number, observedAt: string): Leg => ({
			...rail,
			vehiclePosition: { lat, lon, observedAt: time(observedAt) }
		});
		// On layover 60 m up the line from the first stop.
		const layover = at('23:52', report(origin.lat + 60 / 111_195, origin.lon, '23:51'));
		expect(layover).toMatchObject({
			kind: 'observed',
			stop: origin,
			stopIndex: 0,
			nextStopIndex: undefined,
			estimate: undefined
		});
		expect(upcomingStopIndex(layover)).toBe(0);
		// On layover well away from the route: nothing is passed yet.
		const depot = at('23:52', report(origin.lat, -6.2, '23:51'));
		expect(depot).toMatchObject({ stopIndex: undefined, nextStopIndex: undefined });
		expect(upcomingStopIndex(depot)).toBeUndefined();
		// Dwelling 60 m beyond Square before its departure, then leaving it.
		const beyondSquare = square.lat + 60 / 111_195;
		expect(at('00:02', report(beyondSquare, square.lon, '00:02'))).toMatchObject({
			stop: square,
			stopIndex: 1
		});
		expect(at('00:03', report(beyondSquare, square.lon, '00:03'))).toMatchObject({
			stopIndex: undefined,
			nextStop: library,
			nextStopIndex: 2
		});
	});

	it('keeps a report on its own pass when the other pass of a loop is clearly farther away', () => {
		const spot = (name: string, along: number, across: number, arrival: string) => ({
			...place(name, 53.35 + along / 111_195, arrival, arrival),
			lon: -6.25 + across / 66_380
		});
		const outward = spot('Quay', 300, 0, '10:02');
		const loop: Leg = {
			...rail,
			from: spot('Harbour', 0, 0, '10:00'),
			to: spot('Harbour', 0, 200, '10:10'),
			startTime: time('10:00'),
			scheduledStartTime: time('10:00'),
			endTime: time('10:10'),
			scheduledEndTime: time('10:10'),
			intermediateStops: [
				outward,
				spot('Mill', 600, 0, '10:04'),
				spot('Point', 600, 200, '10:06'),
				spot('Quay', 300, 200, '10:08')
			]
		};
		// Exactly on the outward stretch, 200 m from the parallel return.
		const report = (observedAt: string): Leg => ({
			...loop,
			vehiclePosition: {
				lat: 53.35 + 120 / 111_195,
				lon: -6.25,
				observedAt: time(observedAt)
			}
		});
		for (const [observedAt, now] of [
			['10:01', '10:02'],
			['10:03', '10:04'],
			['10:09', '10:10']
		]) {
			expect(at(now, report(observedAt))).toMatchObject({
				stopIndex: undefined,
				nextStop: outward,
				nextStopIndex: 1
			});
		}
	});

	it('moves on from a stop once the report is clearly past it towards the next one', () => {
		const past = (metres: number): Leg => ({
			...rail,
			vehiclePosition: {
				lat: square.lat + metres / 111_195,
				lon: square.lon,
				observedAt: time('00:04')
			}
		});
		expect(at('00:05', past(30))).toMatchObject({ stop: square, stopIndex: 1 });
		expect(at('00:05', past(100))).toMatchObject({
			stop: undefined,
			stopIndex: undefined,
			nextStop: library,
			nextStopIndex: 2
		});
	});

	it('reports the first stop not yet passed for each kind of progress', () => {
		expect(upcomingStopIndex(undefined)).toBeUndefined();
		expect(upcomingStopIndex(at('00:02'))).toBe(1);
		expect(upcomingStopIndex(at('00:04'))).toBe(2);
		const report = (lat: number, observedAt: string): Leg => ({
			...rail,
			vehiclePosition: { lat, lon: -6.25, observedAt: time(observedAt) }
		});
		expect(upcomingStopIndex(at('00:04', report(square.lat, '00:03')))).toBe(1);
		expect(upcomingStopIndex(at('00:04', report(53.3575, '00:03')))).toBe(2);
		expect(upcomingStopIndex(at('00:07', report(square.lat, '00:02')))).toBe(3);
		expect(upcomingStopIndex(at('00:12', report(square.lat, '00:02')))).toBeUndefined();
		expect(upcomingStopIndex(at('00:04', report(53.8, '00:03')))).toBe(2);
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

describe('progress on a leg of a journey', () => {
	const partAt = (hhmm: string, leg: Leg) =>
		getTripProgress(leg, Date.parse(time(hhmm)), { partOfTrip: true });
	const report = (lat: number, observedAt: string): Leg => ({
		...rail,
		vehiclePosition: { lat, lon: -6.25, observedAt: time(observedAt) }
	});

	it('does not put a late vehicle still short of the boarding stop on the leg', () => {
		// About 200 m before the first stop, after the timetabled departure.
		const short = report(53.3482, '23:57');
		expect(at('23:58', short)).toMatchObject({ nextStop: square, nextStopIndex: 1 });
		const progress = partAt('23:58', short);
		expect(progress).toMatchObject({ kind: 'observed', stop: undefined, nextStop: undefined });
		expect(progress).toMatchObject({ estimate: undefined });
		expect(upcomingStopIndex(progress)).toBeUndefined();
	});

	it('does not put a vehicle beyond the alighting stop back on the leg', () => {
		const beyond = report(53.372, '00:09');
		expect(at('00:09', beyond)).toMatchObject({ nextStop: terminal, nextStopIndex: 3 });
		expect(upcomingStopIndex(partAt('00:09', beyond))).toBeUndefined();
	});

	it('finishes a leg once its live arrival has come, unless it is cancelled', () => {
		const late = { ...rail, endTime: time('00:14') };
		const finished = (hhmm: string, leg: Leg) => hasFinishedLeg(leg, Date.parse(time(hhmm)));
		expect(finished('00:09', rail)).toBe(false);
		expect(finished('00:10', rail)).toBe(true);
		expect(finished('00:12', late)).toBe(false);
		expect(finished('00:14', late)).toBe(true);
		expect(finished('00:14', { ...late, cancelled: true })).toBe(false);
	});

	it('does not estimate a place on the leg for a fresh report off it', () => {
		const away = report(53.8, '00:03');
		expect(upcomingStopIndex(at('00:04', away))).toBe(2);
		expect(partAt('00:04', away)).toMatchObject({ kind: 'observed', estimate: undefined });
		expect(upcomingStopIndex(partAt('00:04', away))).toBeUndefined();
	});

	it('places reports on the leg and stale ones by the stop times as for a whole trip', () => {
		for (const [hhmm, leg] of [
			['00:04', report(53.3575, '00:03')],
			['00:04', report(square.lat, '00:03')],
			['00:04', report(square.lat, '00:00')],
			['00:04', rail]
		] as const) {
			expect(partAt(hhmm, leg)).toEqual(at(hhmm, leg));
		}
	});

	it('keeps the stop indexes and the newest report across interlined trips', () => {
		const first = (vehiclePosition?: Leg['vehiclePosition']): Leg => ({
			...rail,
			to: { ...square },
			endTime: time('00:01'),
			scheduledEndTime: time('00:01'),
			intermediateStops: [],
			vehiclePosition
		});
		const second = (vehiclePosition?: Leg['vehiclePosition']): Leg => ({
			...rail,
			tripId: 'trip_continued',
			from: { ...square },
			startTime: time('00:03'),
			scheduledStartTime: time('00:03'),
			intermediateStops: [library],
			interlineWithPreviousLeg: true,
			vehiclePosition
		});
		const atLibrary = { lat: library.lat, lon: -6.25, observedAt: time('00:06') };
		const atSquare = { lat: square.lat, lon: -6.25, observedAt: time('00:02') };

		const [joined] = joinInterlinedLegs([first(atSquare), second(atLibrary)]);
		expect(joined.intermediateStops?.map((s) => s.name)).toEqual(['Square', 'Library']);
		expect(joined.vehiclePosition).toEqual(atLibrary);
		expect(partAt('00:07', joined)).toMatchObject({ stop: library, stopIndex: 2 });

		const [older] = joinInterlinedLegs([first(atLibrary), second(atSquare)]);
		expect(older.vehiclePosition).toEqual(atLibrary);
		const [none] = joinInterlinedLegs([first(atSquare), second()]);
		expect(none.vehiclePosition).toEqual(atSquare);
	});
});
