import { type ClassValue, clsx } from 'clsx';
import { twMerge } from 'tailwind-merge';
import { browser } from '$app/environment';
import { pushState, replaceState } from '$app/navigation';
import { page } from '$app/state';
import { trip } from '@motis-project/motis-client';
import { selectTrip } from './preprocessItinerary';
import { language, t } from './i18n/translation';
import { tick } from 'svelte';
import { isSpecDefault } from './defaults';

export function cn(...inputs: ClassValue[]) {
	return twMerge(clsx(inputs));
}

const urlParams = browser ? new URLSearchParams(window.location.search) : undefined;

export const getUrlArray = (key: string, defaultValue?: string[]): string[] => {
	if (urlParams) {
		const value = urlParams.get(key);
		if (value != null) {
			return value.split(',').filter((m) => m.length);
		}
	}
	if (defaultValue) {
		return defaultValue;
	}
	return [];
};

export const preserveFromUrl = (
	// eslint-disable-next-line
	queryParams: Record<string, any>,
	field: string
) => {
	if (urlParams?.has(field)) {
		queryParams[field] = urlParams.get(field);
	}
};

export const pushStateWithQueryString = async (
	// eslint-disable-next-line
	queryParams: Record<string, any>,

	newState: App.PageState,
	replace: boolean = false
) => {
	preserveFromUrl(queryParams, 'debug');
	preserveFromUrl(queryParams, 'dark');
	preserveFromUrl(queryParams, 'light');
	preserveFromUrl(queryParams, 'motis');
	preserveFromUrl(queryParams, 'language');
	const params = new URLSearchParams(
		Object.entries(queryParams).filter(
			([key, value]) => value !== undefined && !isSpecDefault(key, value)
		)
	);
	const updateState = replace ? replaceState : pushState;
	try {
		updateState('?' + params.toString(), newState);
	} catch (e) {
		console.log(e);
		await tick();
		updateState('?' + params.toString(), newState);
	}
};

export const closeItinerary = () => {
	if (page.state.selectedStop) {
		onClickStop(
			page.state.selectedStop.name,
			page.state.selectedStop.stopId,
			page.state.selectedStop.time,
			page.state.stopArriveBy ?? false,
			true,
			page.state.exactRadius ?? false,
			page.state.selectedStop.stopCodes
		);
		return;
	}

	pushStateWithQueryString({}, {});
};

// Without a time the board shows departures from now on, and keeps doing so
// when it is opened again later from the history or the URL.
export const onClickStop = (
	name: string,
	stopId: string,
	time: Date | undefined,
	arriveBy: boolean = false,
	replace: boolean = false,
	// only show the events of this exact stop (no parent / child / equivalent stops)
	exactRadius: boolean = false,
	// the numbers of the poles a stop groups, if known
	stopCodes?: string[]
) => {
	pushStateWithQueryString(
		{
			stopArriveBy: arriveBy,
			stopId,
			...(time ? { time: time.toISOString() } : {}),
			exactRadius,
			// Separated by commas, as the journey fields' numbers are, so that a
			// reload still names the group by all its numbers.
			...(stopCodes?.length ? { stopCodes: stopCodes.join(',') } : {})
		},
		{
			stopArriveBy: arriveBy,
			exactRadius,
			// A copy, as the history can store only plain values.
			selectedStop: {
				name,
				stopId,
				time,
				...(stopCodes?.length ? { stopCodes: [...stopCodes] } : {})
			},
			selectedItinerary: replace ? undefined : page.state.selectedItinerary,
			tripId: replace ? undefined : page.state.tripId,
			activeTab: 'departures'
		},
		replace
	);
};

export const loadTrip = async (tripId: string, quiet = false) => {
	const { data: itinerary, error } = await trip({
		query: { tripId, joinInterlinedLegs: false, language: [language] }
	});
	if (error) {
		console.log(error);
		if (!quiet) alert(String((error as Record<string, unknown>).error?.toString() ?? error));
		return;
	}
	const selected = itinerary && selectTrip(itinerary, tripId);
	if (!selected && !quiet) alert(t.noItinerariesFound);
	return selected;
};

export const onClickTrip = async (tripId: string, replace: boolean = false) => {
	const itinerary = await loadTrip(tripId);
	if (!itinerary) return;
	pushStateWithQueryString(
		{ tripId },
		{
			selectedItinerary: itinerary,
			tripId: tripId,
			selectedStop: replace ? undefined : page.state.selectedStop,
			activeTab: 'connections'
		},
		replace
	);
};
