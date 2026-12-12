import { pushStateWithQueryString } from '$lib/utils';

export type TimetableView = NonNullable<App.PageState['timetable']>;

const isDate = (s: string | null): s is string => !!s && /^\d{4}-\d{2}-\d{2}$/.test(s);

/**
 * Shows a route on the timetable tab. The URL names the route, direction,
 * service day and run, so that a reload or a shared link shows the same run.
 */
export const showRoute = (view: TimetableView, replace: boolean) => {
	const query: Record<string, string> = { route: view.routeId };
	if (view.direction !== undefined) query.direction = String(view.direction);
	if (view.date) query.date = view.date;
	if (view.tripId) query.run = view.tripId;
	return pushStateWithQueryString(query, { activeTab: 'timetable', timetable: view }, replace);
};

/** The route a URL written by showRoute names, if any. */
export const routeFromUrl = (params: URLSearchParams): TimetableView | undefined => {
	const routeId = params.get('route');
	if (!routeId) return undefined;
	const direction = parseInt(params.get('direction') ?? '');
	const date = params.get('date');
	return {
		routeId,
		direction: direction >= 0 ? direction : undefined,
		// A run belongs to its service day, so it is only kept with one.
		...(isDate(date) ? { date, tripId: params.get('run') ?? undefined } : {})
	};
};
