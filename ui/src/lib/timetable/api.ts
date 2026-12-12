import {
	routeSearch,
	routeTimetable,
	type RouteDirection,
	type RouteMatch,
	type RouteRun,
	type RouteTimetable
} from '@motis-project/motis-client';
import type { Mode } from '@motis-project/motis-client';
import { SvelteMap } from 'svelte/reactivity';
import { language } from '$lib/i18n/translation';
import type { LegLike } from '$lib/modeStyle';

// The timetable endpoints are experimental, so everything that calls them or
// names their types is kept here.
export type { RouteMatch, RouteDirection, RouteRun, RouteTimetable };

/** The route's badge, as the other views draw it from a leg. */
export const routeBadge = (route: {
	mode: Mode;
	color?: string;
	textColor?: string;
	shortName?: string;
}): LegLike => ({
	mode: route.mode,
	routeColor: route.color,
	// Without a text colour GTFS draws the name in black.
	routeTextColor: route.color ? (route.textColor ?? '000000') : undefined,
	displayName: route.shortName
});

/** A failed request, with the HTTP status if the server answered. */
export class TimetableError extends Error {
	constructor(
		message: string,
		readonly status: number | undefined
	) {
		super(message);
	}
}

export const searchRoutes = async (
	text: string,
	place: string | undefined,
	signal?: AbortSignal
): Promise<RouteMatch[]> => {
	const { data, error, response } = await routeSearch({
		query: { text, place, language: [language] },
		signal
	});
	if (error || !data) {
		throw new TimetableError(String(error?.error ?? 'route search failed'), response?.status);
	}
	return data.routes;
};

/** What the route header shows. */
export type RouteHeader = Pick<
	RouteTimetable,
	'mode' | 'shortName' | 'longName' | 'color' | 'textColor' | 'agencyName'
>;

// Routes chosen from the search, so that the route's header shows at once,
// before its timetable has loaded.
const chosen = new Map<string, RouteHeader>();
export const rememberRoute = (route: RouteMatch) =>
	chosen.set(route.routeId, {
		mode: route.mode,
		shortName: route.transitRoute.shortName,
		longName: route.transitRoute.longName,
		color: route.transitRoute.color,
		textColor: route.transitRoute.textColor,
		agencyName: route.agencyName
	});
export const chosenRoute = (routeId: string): RouteHeader | undefined => chosen.get(routeId);

// A busy route's day can be over a megabyte, so only the days used most
// recently are kept.
const maxCachedDays = 30;
const loaded = new SvelteMap<string, RouteTimetable>();
const pending = new Map<string, Promise<RouteTimetable>>();
const key = (routeId: string, date: string) => `${date}|${routeId}`;

/**
 * The day already loaded for the route, if any. Reactive, so that a view
 * reading it updates once the day arrives.
 */
export const cachedTimetable = (routeId: string, date: string): RouteTimetable | undefined =>
	loaded.get(key(routeId, date));

/**
 * The route's runs on the service day `date`, or on today in the route's time
 * zone without one. Each day is asked for once per session.
 */
export const loadTimetable = (routeId: string, date?: string): Promise<RouteTimetable> => {
	if (date) {
		const known = loaded.get(key(routeId, date));
		if (known) return Promise.resolve(known);
	}
	const requestKey = key(routeId, date ?? '');
	const inFlight = pending.get(requestKey);
	if (inFlight) return inFlight;
	const request = routeTimetable({ query: { routeId, date, language: [language] } })
		.then(({ data, error, response }) => {
			if (error || !data) {
				throw new TimetableError(String(error?.error ?? 'timetable failed'), response?.status);
			}
			loaded.delete(key(routeId, data.date));
			loaded.set(key(routeId, data.date), data);
			if (loaded.size > maxCachedDays) loaded.delete(loaded.keys().next().value!);
			return data;
		})
		.finally(() => pending.delete(requestKey));
	pending.set(requestKey, request);
	return request;
};
