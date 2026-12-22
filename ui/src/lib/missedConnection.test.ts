import { describe, expect, it } from 'vitest';
import type { Leg } from '@motis-project/motis-client';
import { getMissedMinutes } from './missedConnection';

const at = (time: string) => (time.includes('T') ? time : `2026-12-10T${time}:00Z`);
const place = { name: 'Quay', lat: 53.3, lon: -6.2 };
const leg = (mode: Leg['mode'], start: string, end: string, rest: Partial<Leg> = {}): Leg => ({
	mode,
	from: place,
	to: place,
	startTime: at(start),
	endTime: at(end),
	scheduledStartTime: at(start),
	scheduledEndTime: at(end),
	duration: (Date.parse(at(end)) - Date.parse(at(start))) / 1000,
	realTime: true,
	scheduled: true,
	legGeometry: { length: 0, points: '', precision: 6 },
	...rest
});
const tram = (end: string, rest?: Partial<Leg>) =>
	leg('TRAM', '14:40', end, { displayName: 'T1', tripId: 'test_t1', ...rest });
const bus = (start: string, rest?: Partial<Leg>) =>
	leg('BUS', start, '2026-12-11T12:00:00Z', { displayName: 'B2', tripId: 'test_b2', ...rest });
// The server leaves a transfer that no longer fits at the times it was planned for.
const walk = (seconds: number, rest?: Partial<Leg>) =>
	leg('WALK', '15:02', '15:08', { duration: seconds, ...rest });

const missed = (...legs: Leg[]) => getMissedMinutes(legs, legs.length - 1);

describe('missed connection', () => {
	it('is missed when the walk ends after the departure', () => {
		expect(missed(tram('15:05'), walk(360, { cancelled: true }), bus('15:08'))).toBe(3);
		expect(missed(tram('15:05'), walk(360), bus('15:10'))).toBe(1);
	});

	it('is not missed when it fits exactly or with time to spare', () => {
		expect(missed(tram('15:05'), walk(360), bus('15:11'))).toBe(0);
		expect(missed(tram('15:05'), walk(360), bus('15:30'))).toBe(0);
	});

	it('counts the walk in the whole minutes that are shown for it', () => {
		expect(missed(tram('15:05'), walk(330), bus('15:10'))).toBe(1);
		expect(missed(tram('15:05'), walk(330), bus('15:11'))).toBe(0);
	});

	it('compares the arrival with the departure when there is no walk between them', () => {
		expect(missed(tram('15:05'), bus('15:04'))).toBe(1);
		expect(missed(tram('15:05'), bus('15:05'))).toBe(0);
		expect(missed(tram('15:05'), walk(0), bus('15:04'))).toBe(1);
	});

	it('compares across midnight', () => {
		expect(missed(tram('23:58'), walk(360), bus('23:59'))).toBe(5);
		expect(missed(tram('23:58'), walk(360), bus('2026-12-11T00:04:00Z'))).toBe(0);
	});

	it('compares instants given in different time zones', () => {
		expect(missed(tram('15:05'), walk(360), bus('2026-12-10T16:11:00+01:00'))).toBe(0);
		expect(missed(tram('15:05'), walk(360), bus('2026-12-10T16:10:00+01:00'))).toBe(1);
	});

	it('is not claimed when a vehicle on either side is cancelled', () => {
		expect(missed(tram('15:05', { cancelled: true }), walk(360), bus('15:08'))).toBe(0);
		expect(missed(tram('15:05'), walk(360), bus('15:08', { cancelled: true }))).toBe(0);
	});

	it('is only looked for between two vehicles', () => {
		const legs = [walk(900), bus('15:08'), walk(360)];
		expect(legs.map((_, i) => getMissedMinutes(legs, i))).toEqual([0, 0, 0]);
	});
});
