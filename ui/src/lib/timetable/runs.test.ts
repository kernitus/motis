import { describe, expect, it } from 'vitest';
import type { RouteRun, RouteTimetable } from './api';
import {
	addDays,
	daysBetween,
	isSaneServiceDate,
	findNextRun,
	nearestRunIndex,
	needsYesterday,
	nextRunAround,
	nextRunIndex,
	stepRun,
	type LoadDay
} from './runs';

const run = (id: string, departure: string): RouteRun => ({
	tripId: id,
	pattern: 0,
	stopTimes: [{ departure }, { arrival: departure }]
});

// A day's timetable with outbound runs leaving at the given UTC times; times
// from 24:00 on are on the following calendar day.
const day = (date: string, times: string[], inbound: string[] = []): RouteTimetable => {
	const at = (hhmm: string) => {
		const [h, m] = hhmm.split(':').map(Number);
		return new Date(Date.parse(`${date}T00:00:00Z`) + (h * 60 + m) * 60_000).toISOString();
	};
	return {
		routeId: 'test_41',
		mode: 'BUS',
		shortName: '41',
		longName: 'Harbour to Hill',
		date,
		tz: 'Europe/Dublin',
		patterns: [{ stops: [] }],
		directions: [
			{ from: 'Harbour', to: 'Hill', runs: times.map((t) => run(`${date} ${t}`, at(t))) },
			{ from: 'Hill', to: 'Harbour', runs: inbound.map((t) => run(`${date} in ${t}`, at(t))) }
		]
	};
};

// Loads days from a fixed set, today being the first, and records the dates
// asked for.
const loader = (days: RouteTimetable[]) => {
	const asked: (string | undefined)[] = [];
	const load: LoadDay = async (date) => {
		asked.push(date);
		const date_ = date ?? days[0].date;
		return days.find((d) => d.date === date_) ?? day(date_, []);
	};
	return { load, asked };
};

const instant = (iso: string) => Date.parse(iso);

describe('choosing runs', () => {
	const runs = day('2026-12-10', ['08:00', '09:00', '10:00']).directions[0].runs;

	it('takes the first run leaving at or after now', () => {
		expect(nextRunIndex(runs, instant('2026-12-10T08:30:00Z'))).toBe(1);
		expect(nextRunIndex(runs, instant('2026-12-10T09:00:00Z'))).toBe(1);
		expect(nextRunIndex(runs, instant('2026-12-10T10:01:00Z'))).toBeUndefined();
	});

	it('takes the run leaving nearest a time, the earlier on a tie', () => {
		expect(nearestRunIndex(runs, instant('2026-12-10T09:20:00Z'))).toBe(1);
		expect(nearestRunIndex(runs, instant('2026-12-10T09:40:00Z'))).toBe(2);
		expect(nearestRunIndex(runs, instant('2026-12-10T08:30:00Z'))).toBe(0);
		expect(nearestRunIndex([], instant('2026-12-10T08:30:00Z'))).toBeUndefined();
	});
});

describe('service days', () => {
	it('steps across months and years', () => {
		expect(addDays('2026-12-31', 1)).toBe('2027-01-01');
		expect(addDays('2026-03-01', -1)).toBe('2026-02-28');
		expect(daysBetween('2026-12-30', '2027-01-02')).toBe(3);
	});

	it('takes a date from the date field only within a year of today', () => {
		const today = instant('2026-12-10T09:50:00Z');
		expect(isSaneServiceDate('2026-12-12', today)).toBe(true);
		expect(isSaneServiceDate('2027-12-10', today)).toBe(true);
		expect(isSaneServiceDate('0202-12-12', today)).toBe(false);
		expect(isSaneServiceDate('2028-01-01', today)).toBe(false);
		expect(isSaneServiceDate('2026-13-01', today)).toBe(false);
		expect(isSaneServiceDate('', today)).toBe(false);
	});
});

describe('the next run from now', () => {
	it('is on today when one is left', async () => {
		const { load } = loader([day('2026-12-10', ['08:00', '09:00'])]);
		const found = await findNextRun(load, 0, instant('2026-12-10T08:30:00Z'));
		expect(found.timetable.date).toBe('2026-12-10');
		expect(found.run).toBe(1);
	});

	it('is the first run of the next day with service once today has none left', async () => {
		const { load, asked } = loader([
			day('2026-12-10', ['08:00']),
			day('2026-12-12', ['07:00', '08:00'])
		]);
		const found = await findNextRun(load, 0, instant('2026-12-10T22:00:00Z'));
		expect(found.timetable.date).toBe('2026-12-12');
		expect(found.run).toBe(0);
		expect(asked).toEqual([undefined, '2026-12-09', '2026-12-11', '2026-12-12']);
	});

	it("is a run of yesterday's service day still to leave after midnight", async () => {
		const { load } = loader([day('2026-12-10', ['06:00']), day('2026-12-09', ['23:00', '24:40'])]);
		const found = await findNextRun(load, 0, instant('2026-12-10T00:20:00Z'));
		expect(found.timetable.date).toBe('2026-12-09');
		expect(found.run).toBe(1);
	});

	it('needs yesterday only while today has no run left or its first is still to leave', () => {
		const today = day('2026-12-10', ['06:00', '07:00']);
		expect(needsYesterday(today, 0, instant('2026-12-10T00:20:00Z'))).toBe(true);
		expect(needsYesterday(today, 0, instant('2026-12-10T06:30:00Z'))).toBe(false);
		expect(needsYesterday(today, 0, instant('2026-12-10T08:00:00Z'))).toBe(true);
	});

	it("is yesterday's run after midnight when it leaves before today's first", () => {
		const today = day('2026-12-10', ['05:30', '06:30']);
		const yesterday = day('2026-12-09', ['22:00', '24:45']);
		const next = nextRunAround(today, yesterday, 0, instant('2026-12-10T00:30:00Z'));
		expect(next?.timetable.date).toBe('2026-12-09');
		expect(next?.run).toBe(1);
	});

	it("is today's run once yesterday's have all left, or without yesterday", () => {
		const today = day('2026-12-10', ['05:30', '06:30']);
		const yesterday = day('2026-12-09', ['22:00', '24:45']);
		const later = nextRunAround(today, yesterday, 0, instant('2026-12-10T01:00:00Z'));
		expect(later?.timetable.date).toBe('2026-12-10');
		expect(later?.run).toBe(0);
		const alone = nextRunAround(today, undefined, 0, instant('2026-12-10T00:30:00Z'));
		expect(alone?.timetable.date).toBe('2026-12-10');
		expect(alone?.run).toBe(0);
		expect(nextRunAround(today, yesterday, 0, instant('2026-12-10T07:00:00Z'))).toBeUndefined();
	});

	it('gives up after a bounded number of days without service', async () => {
		const { load, asked } = loader([day('2026-12-10', [])]);
		const found = await findNextRun(load, 0, instant('2026-12-10T08:00:00Z'));
		expect(found.timetable.date).toBe('2026-12-10');
		expect(found.run).toBeUndefined();
		expect(asked.at(-1)).toBe('2026-12-18');
	});
});

describe('stepping between runs', () => {
	const today = day('2026-12-10', ['08:00', '09:00']);

	it('stays on the day while it has runs', async () => {
		const { load, asked } = loader([today]);
		expect(await stepRun(load, { timetable: today, run: 0 }, 0, 1)).toEqual({
			timetable: today,
			run: 1
		});
		expect(await stepRun(load, { timetable: today, run: 1 }, 0, -1)).toEqual({
			timetable: today,
			run: 0
		});
		expect(asked).toEqual([]);
	});

	it('continues on the next day with service, skipping days without', async () => {
		const later = day('2026-12-12', ['06:30', '07:30']);
		const { load } = loader([today, later]);
		const next = await stepRun(load, { timetable: today, run: 1 }, 0, 1);
		expect(next?.timetable.date).toBe('2026-12-12');
		expect(next?.run).toBe(0);
	});

	it('continues with the last run of the previous day with service', async () => {
		const earlier = day('2026-12-08', ['06:30', '07:30']);
		const { load } = loader([today, earlier]);
		const previous = await stepRun(load, { timetable: today, run: 0 }, 0, -1);
		expect(previous?.timetable.date).toBe('2026-12-08');
		expect(previous?.run).toBe(1);
	});

	it('leaves a day without service in the direction for an adjacent one', async () => {
		const empty = day('2026-12-11', [], ['09:00']);
		const { load } = loader([today]);
		const previous = await stepRun(load, { timetable: empty }, 0, -1);
		expect(previous?.timetable.date).toBe('2026-12-10');
		expect(previous?.run).toBe(1);
	});

	it('finds nothing when no service follows within the bound', async () => {
		const { load } = loader([today]);
		expect(await stepRun(load, { timetable: today, run: 1 }, 0, 1)).toBeUndefined();
	});
});
