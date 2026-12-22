import { browser } from '$app/environment';
import bg from './bg';
import en from './en';
import de from './de';
import fr from './fr';
import pl from './pl';
import cs from './cs';

export type Translations = {
	ticket: string;
	ticketOptions: string;
	includedInTicket: string;
	fareUnavailable: string;
	journeyDetails: string;
	refreshItinerary: string;
	changedJourneyNotUpdated: string;
	// Read out before a timetable time that a live time has replaced.
	scheduledTime: string;
	// Read out with a leg's real-time offset where it is boarded, such as
	// "22 minutes late at Museum". The minutes come with their unit.
	lateAt: (minutes: string, stop: string) => string;
	earlyAt: (minutes: string, stop: string) => string;
	// Between two vehicles of a journey, when the second leaves before it can be
	// reached: "Connection missed by 4 min". The minutes come with their unit.
	missedConnection: (minutes: string) => string;
	// Returns a time field to following the clock.
	useCurrentTime: string;
	// Beside a time field that follows the clock: searches again from now.
	searchAgain: string;
	// Beside results whose refreshing has failed for a while.
	notUpdatedSince: (time: string) => string;
	// In the same place, when a search the user asked for has failed.
	searchFailed: (time: string) => string;
	// The number on a stop's pole, read out beside its name.
	stopNumber: (code: string) => string;
	// The numbers of a stop that groups several poles, read out as a list.
	stopNumbers: (codes: string) => string;
	transfers: string;
	walk: string;
	bike: string;
	cargoBike: string;
	scooterStanding: string;
	scooterSeated: string;
	car: string;
	taxi: string;
	moped: string;
	unknownVehicleType: string;
	electricAssist: string;
	electric: string;
	combustion: string;
	combustionDiesel: string;
	hybrid: string;
	plugInHybrid: string;
	hydrogenFuelCell: string;
	from: string;
	to: string;
	viaStop: string;
	viaStops: string;
	addViaStop: string;
	removeViaStop: string;
	viaStayDuration: string;
	position: string;
	vehiclePosition: {
		label: string;
		staleReport: string;
		justSeen: string;
		lastSeen: (age: string) => string;
		near: (stop: string) => string;
	};
	tripProgress: {
		nextStop: (stop: string) => string;
		estimatedNext: (stop: string) => string;
		estimatedAt: (stop: string) => string;
		basedOnTimes: string;
		expectedStart: (time: string) => string;
		pastEnd: string;
	};
	arrival: string;
	departure: string;
	myLocation: string;
	reverseDirections: string;
	duration: string;
	later: string;
	earlier: string;
	onDate: (date: string) => string;
	arrivals: string;
	arrivalsAt: (stop: string) => string;
	departures: string;
	departuresAt: (stop: string) => string;
	connections: string;
	switchToArrivals: string;
	switchToDepartures: string;
	arrivalOnTrack: string;
	track: string;
	platform: string;
	trackAbr: string;
	platformAbr: string;
	tripIntermediateStops: (n: number) => string;
	sharingProvider: string;
	sharingProviders: string;
	none: string;
	returnOnlyAtStations: string;
	roundtripStationReturnConstraint: string;
	rentalStation: string;
	rentalGeofencingZone: string;
	noItinerariesFound: string;
	advancedSearchOptions: string;
	selectTransitModes: string;
	defaultSelectedModes: string;
	defaultSelectedProviders: string;
	operators: {
		label: string;
		all: string;
		search: string;
		selectAll: string;
		deselectAll: string;
		removeFilter: string;
		noSelection: string;
		emptyDraft: string;
		choose: string;
		nearby: string;
		showNearby: string;
		worldwide: string;
		searchWorldwide: string;
		typeToSearch: string;
		refine: string;
		selectedOutside: string;
		loading: string;
		error: string;
		retry: string;
		noMatches: string;
		noneNearby: string;
	};
	selectElevationCosts: string;
	hgvRoutingOptions: string;
	vehicleHeight: string;
	vehicleWidth: string;
	vehicleLength: string;
	vehicleWeight: string;
	vehicleTopSpeed: string;
	vehicleAxleCount: string;
	vehicleAxleLoad: string;
	vehicleHazmat: string;
	vehicleHazmatWater: string;
	vehicleTrailer: string;
	vehicleLezAccess: string;
	wheelchair: string;
	useRoutedTransfers: string;
	bikeRental: string;
	requireBikeTransport: string;
	requireCarTransport: string;
	noCompulsoryReservation: string;
	considerRentalReturnConstraints: string;
	default: string;
	timetableSources: string;
	tripCancelled: string;
	stopCancelled: string;
	addStop: string;
	inOutDisallowed: string;
	inDisallowed: string;
	outDisallowed: string;
	unscheduledTrip: string;
	alertsAvailable: string;
	dataExpiredSince: string;
	FLEX: string;
	WALK: string;
	BIKE: string;
	RENTAL: string;
	CAR: string;
	HGV: string;
	CAR_DROPOFF: string;
	CAR_PARKING: string;
	TRANSIT: string;
	TRAM: string;
	SUBWAY: string;
	FERRY: string;
	AIRPLANE: string;
	SUBURBAN: string;
	BUS: string;
	COACH: string;
	RAIL: string;
	HIGHSPEED_RAIL: string;
	LONG_DISTANCE: string;
	NIGHT_RAIL: string;
	REGIONAL_FAST_RAIL: string;
	ODM: string;
	RIDE_SHARING: string;
	REGIONAL_RAIL: string;
	OTHER: string;
	routingSegments: {
		maxTransfers: string;
		maxTravelTime: string;
		firstMile: string;
		lastMile: string;
		direct: string;
		maxPreTransitTime: string;
		maxPostTransitTime: string;
		maxDirectTime: string;
		additionalTransferTime: string;
		pedestrianSpeed: string;
		cyclingSpeed: string;
		transferTimeFactor: string;
	};
	elevationCosts: {
		NONE: string;
		LOW: string;
		HIGH: string;
	};
	isochronesOpacity: string;
	isochrones: {
		title: string;
		styling: string;
		noData: string;
		requestFailed: string;
	};
	// The tab that shows one route's runs, one run at a time.
	timetable: {
		title: string;
		search: string;
		searchHint: string;
		searching: string;
		searchFailed: string;
		noRoutes: string;
		retry: string;
		loading: string;
		loadFailed: string;
		routeNotFound: string;
		backToSearch: string;
		reverse: string;
		chooseDirection: string;
		// A direction's next departure from now, beside it in the list of directions.
		nextDeparture: (time: string) => string;
		oneDirection: string;
		scheduledTimes: string;
		runPosition: (n: number, total: number) => string;
		// Opens the run in the trip view, which shows its live times.
		liveTrip: string;
		firstRun: string;
		previousRun: string;
		nextRun: string;
		lastRun: string;
		serviceDate: string;
		noServiceOnDate: (date: string) => string;
		noServiceAhead: (days: number) => string;
		noLaterService: (days: number) => string;
		noEarlierService: (days: number) => string;
		dayLoadFailed: string;
	};
	alerts: {
		validFrom: string;
		until: string;
		information: string;
		more: string;
	};
	RENTAL_BICYCLE: string;
	RENTAL_CARGO_BICYCLE: string;
	RENTAL_CAR: string;
	RENTAL_MOPED: string;
	RENTAL_SCOOTER_STANDING: string;
	RENTAL_SCOOTER_SEATED: string;
	RENTAL_OTHER: string;
	incline: string;
	CABLE_CAR: string;
	FUNICULAR: string;
	AERIAL_LIFT: string;
	toll: string;
	bikesAllowed: string;
	wheelchairAccessible: string;
	compulsoryReservation: string;
	accessRestriction: string;
	continuesAs: string;
	earlierAlternatives: string;
	laterAlternatives: string;
	differentStops: string;
	DEBUG_BUS_ROUTE: string;
	DEBUG_RAILWAY_ROUTE: string;
	DEBUG_FERRY_ROUTE: string;
	rent: string;
	copyToClipboard: string;
	rideThroughAllowed: string;
	rideThroughNotAllowed: string;
	rideEndAllowed: string;
	rideEndNotAllowed: string;
	colorMode: {
		none: string;
		stops: string;
		rt: string;
		route: string;
		mode: string;
	};
	resetToNorth: string;
	showMyLocation: string;
	toggleHillshades: string;
	routes: (n: number) => string;
	pageTitle: {
		default: string;
		fromTo: (from: string, to: string) => string;
		isochronesFrom: (place: string) => string;
		timetable: (route: string) => string;
	};
	tickets: string;
	routeInformation: string;
	history: string;
	clearHistory: string;
};

const translations: Map<string, Translations> = new Map(
	Object.entries({
		bg,
		pl,
		en,
		de,
		fr,
		cs
	})
);

const urlLanguage = browser
	? new URLSearchParams(window.location.search).get('language')
	: undefined;

const translationsKey = (
	urlLanguage && translations.get(urlLanguage ?? '')
		? urlLanguage
		: browser
			? (navigator.languages.find((l) => translations.has(l.slice(0, 2))) ?? 'en')
			: 'en'
)?.slice(0, 2);

export const language = urlLanguage ?? translationsKey;
export const t = translationsKey ? translations.get(translationsKey)! : en;
