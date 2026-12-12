// See https://kit.svelte.dev/docs/types#app

import type { Itinerary } from '@motis-project/motis-client';

// for information about these interfaces
declare global {
	namespace App {
		// interface Error {}
		// interface Locals {}
		// interface PageData {}
		interface PageState {
			selectedItinerary?: Itinerary;
			// Without a time the departures board follows the clock.
			// A stop grouping several poles carries their numbers, if the search
			// gave them.
			selectedStop?: { name: string; stopId: string; time?: Date; stopCodes?: string[] };
			stopArriveBy?: boolean;
			exactRadius?: boolean;
			tripId?: string;
			activeTab?: 'connections' | 'departures' | 'isochrones' | 'timetable';
			// The route open on the timetable tab. Until its service day and run
			// are known it opens on the next run from now.
			timetable?: {
				routeId: string;
				direction?: number;
				date?: string;
				tripId?: string;
				// Opened from the route search, which going back returns to.
				fromSearch?: boolean;
				// Opened from the list of the route's directions, which going back
				// returns to.
				fromChooser?: boolean;
			};
			scrollY?: number;
		}
		// interface Platform {}
	}
}

export {};
