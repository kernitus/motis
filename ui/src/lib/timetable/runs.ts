import type { RouteRun, RouteTimetable } from './api';

/** How many service days a search for the next or previous run looks through. */
export const serviceSearchDays = 8;

/** When the run leaves its first stop. */
export const runDeparture = (run: RouteRun): number => {
	const first = run.stopTimes[0];
	return Date.parse(first?.departure ?? first?.arrival ?? '');
};

/** The first run leaving at or after `now`, as an index into `runs`. */
export const nextRunIndex = (runs: RouteRun[], now: number): number | undefined => {
	const i = runs.findIndex((run) => runDeparture(run) >= now);
	return i === -1 ? undefined : i;
};

/** The run leaving closest to `instant`; the earlier one on a tie. */
export const nearestRunIndex = (runs: RouteRun[], instant: number): number | undefined => {
	let best: number | undefined = undefined;
	let bestDistance = Infinity;
	runs.forEach((run, i) => {
		const distance = Math.abs(runDeparture(run) - instant);
		if (distance < bestDistance) {
			best = i;
			bestDistance = distance;
		}
	});
	return best;
};

/** The service day `days` after `date`, both as `YYYY-MM-DD`. */
export const addDays = (date: string, days: number): string => {
	const d = new Date(`${date}T00:00:00Z`);
	d.setUTCDate(d.getUTCDate() + days);
	return d.toISOString().slice(0, 10);
};

/**
 * Whether a date from the date field is one to ask for: a well-formed day
 * within a year of `now`.
 */
export const isSaneServiceDate = (date: string, now: number): boolean => {
	if (!/^\d{4}-\d{2}-\d{2}$/.test(date) || isNaN(Date.parse(`${date}T00:00:00Z`))) return false;
	return Math.abs(daysBetween(new Date(now).toISOString().slice(0, 10), date)) <= 366;
};

/** Whole days from `from` to `to`, both as `YYYY-MM-DD`. */
export const daysBetween = (from: string, to: string): number =>
	Math.round((Date.parse(`${to}T00:00:00Z`) - Date.parse(`${from}T00:00:00Z`)) / 86_400_000);

export const runsOf = (timetable: RouteTimetable, direction: number): RouteRun[] =>
	timetable.directions[direction]?.runs ?? [];

export type LoadDay = (date?: string) => Promise<RouteTimetable>;

/** A run of the route: its service day, and its index among that day's runs in the direction. */
export type RunAt = { timetable: RouteTimetable; run: number };

/**
 * The first service day after (`step` 1) or before (`step` -1) `date` with a
 * run in the direction, looking through at most `serviceSearchDays` days.
 */
export const findServiceDay = async (
	load: LoadDay,
	date: string,
	direction: number,
	step: 1 | -1
): Promise<RouteTimetable | undefined> => {
	for (let i = 1; i <= serviceSearchDays; i++) {
		const day = await load(addDays(date, i * step));
		if (runsOf(day, direction).length) return day;
	}
	return undefined;
};

/**
 * Whether yesterday's service day may hold the next run in the direction. A
 * run belongs to the service day it started on, so one leaving after midnight
 * can still be part of yesterday's timetable, which matters as long as
 * today's first run has not left yet or today has none left.
 */
export const needsYesterday = (today: RouteTimetable, direction: number, now: number): boolean => {
	const todays = nextRunIndex(runsOf(today, direction), now);
	return todays === undefined || todays === 0;
};

/**
 * The next run in the direction leaving from `now` on, among today's runs and,
 * if given, yesterday's: whichever leaves first.
 */
export const nextRunAround = (
	today: RouteTimetable,
	yesterday: RouteTimetable | undefined,
	direction: number,
	now: number
): RunAt | undefined => {
	const todays = nextRunIndex(runsOf(today, direction), now);
	const late = yesterday ? nextRunIndex(runsOf(yesterday, direction), now) : undefined;
	if (
		yesterday &&
		late !== undefined &&
		(todays === undefined ||
			runDeparture(runsOf(yesterday, direction)[late]) <
				runDeparture(runsOf(today, direction)[todays]))
	) {
		return { timetable: yesterday, run: late };
	}
	return todays === undefined ? undefined : { timetable: today, run: todays };
};

/**
 * The next run in the direction leaving from `now` on, which may be one of
 * yesterday's leaving after midnight. Returns the day searched from, without a
 * run, if no service is found.
 */
export const findNextRun = async (
	load: LoadDay,
	direction: number,
	now: number
): Promise<{ timetable: RouteTimetable; run?: number }> => {
	const today = await load();
	const yesterday = needsYesterday(today, direction, now)
		? await load(addDays(today.date, -1))
		: undefined;
	const next = nextRunAround(today, yesterday, direction, now);
	if (next) return next;
	const later = await findServiceDay(load, today.date, direction, 1);
	return later ? { timetable: later, run: 0 } : { timetable: today };
};

/**
 * The run after (`step` 1) or before (`step` -1) the given one, which may be
 * on another service day. Without a run the day has none in the direction,
 * and the first run of a later day or the last of an earlier one is next.
 */
export const stepRun = async (
	load: LoadDay,
	from: { timetable: RouteTimetable; run?: number },
	direction: number,
	step: 1 | -1
): Promise<RunAt | undefined> => {
	const runs = runsOf(from.timetable, direction);
	if (from.run !== undefined) {
		const i = from.run + step;
		if (i >= 0 && i < runs.length) return { timetable: from.timetable, run: i };
	}
	const day = await findServiceDay(load, from.timetable.date, direction, step);
	if (!day) return undefined;
	return { timetable: day, run: step === 1 ? 0 : runsOf(day, direction).length - 1 };
};
