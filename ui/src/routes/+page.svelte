<script lang="ts">
	import {
		X,
		Palette,
		Rss,
		Ban,
		LocateFixed,
		MapPin,
		TrainFront,
		Waypoints,
		MountainSnow,
		Compass,
		RefreshCw
	} from '@lucide/svelte';
	import { MediaQuery } from 'svelte/reactivity';
	import { getStyle } from '$lib/map/style';
	import Map from '$lib/map/Map.svelte';
	import Control from '$lib/map/Control.svelte';
	import SearchMask from '$lib/SearchMask.svelte';
	import {
		parseLocation,
		posToLocation,
		toCodeString,
		toPlaceString,
		type Location
	} from '$lib/Location';
	import { Card } from '$lib/components/ui/card';
	import {
		initial,
		oneToAll,
		plan,
		type ElevationCosts,
		type PlanResponse,
		type Itinerary,
		type Mode,
		type PedestrianProfile,
		type Place,
		type PlanData,
		type ReachablePlace,
		type RentalFormFactor,
		type ServerConfig,
		type CyclingSpeed,
		type PedestrianSpeed,
		refreshItinerary,
		type Match
	} from '@motis-project/motis-client';
	import ItineraryList from '$lib/ItineraryList.svelte';
	import ConnectionDetail from '$lib/ConnectionDetail.svelte';
	import { Button } from '$lib/components/ui/button';
	import ItineraryGeoJson from '$lib/map/itineraries/ItineraryGeoJSON.svelte';
	import TripPositionMarker from '$lib/map/itineraries/TripPositionMarker.svelte';
	import {
		isValidObservation,
		updateVehicleClock,
		vehiclePositionRefreshInterval
	} from '$lib/vehicleClock';
	import * as maplibregl from 'maplibre-gl';
	import { browser } from '$app/environment';
	import {
		getUrlArray,
		loadTrip,
		onClickStop,
		onClickTrip,
		pushStateWithQueryString
	} from '$lib/utils';
	import Debug from '$lib/Debug.svelte';
	import Marker from '$lib/map/Marker.svelte';
	import Popup from '$lib/map/Popup.svelte';
	import LevelSelect from '$lib/LevelSelect.svelte';
	import { lngLatToStr } from '$lib/lngLatToStr';
	import Drawer from '$lib/map/Drawer.svelte';
	import { client } from '@motis-project/motis-client';
	import StopTimes from '$lib/StopTimes.svelte';
	import { onMount, tick, untrack } from 'svelte';
	import { language, t } from '$lib/i18n/translation';
	import { replaceState } from '$app/navigation';
	import { page } from '$app/state';
	import { isTransitLeg, preprocessItinerary, updateItinerary } from '$lib/preprocessItinerary';
	import * as Tabs from '$lib/components/ui/tabs';
	import * as Select from '$lib/components/ui/select';
	import DeparturesMask from '$lib/DeparturesMask.svelte';
	import Isochrones from '$lib/map/Isochrones.svelte';
	import IsochronesInfo from '$lib/IsochronesInfo.svelte';
	import type { IsochronesOptions, IsochronesPos } from '$lib/map/IsochronesShared';
	import IsochronesMask from '$lib/IsochronesMask.svelte';
	import Rentals from '$lib/map/rentals/Rentals.svelte';
	import Routes from '$lib/map/routes/Routes.svelte';
	import {
		getFormFactors,
		getPrePostDirectModes,
		possibleTransitModes,
		prePostModesToModes,
		type PrePostDirectMode
	} from '$lib/Modes';
	import { defaultQuery } from '$lib/defaults';
	import { LEVEL_MIN_ZOOM } from '$lib/constants';
	import StopGeoJSON from '$lib/map/stops/StopsGeoJSON.svelte';
	import RailViz from '$lib/RailViz.svelte';
	import StopsView from '$lib/map/stops/StopsView.svelte';
	import { formatDate } from '$lib/toDateTime';
	import { getPageTitle } from '$lib/pageTitle';
	import { currentMinute } from '$lib/minuteClock';
	import StaleNote from '$lib/StaleNote.svelte';
	import StopCode from '$lib/StopCode.svelte';
	import { journeySearchTimeout, timeoutSignal } from '$lib/timeoutSignal';
	import RouteSearch from '$lib/timetable/RouteSearch.svelte';
	import RouteTimetable from '$lib/timetable/RouteTimetable.svelte';
	import { routeFromUrl, showRoute, type TimetableView } from '$lib/timetable/navigation';

	const urlParams = browser ? new URLSearchParams(window.location.search) : undefined;

	const hasDebug: boolean = Boolean(urlParams?.has('debug'));
	const hasDark: boolean = Boolean(urlParams?.has('dark'));
	const hasLight: boolean = Boolean(urlParams?.has('light'));
	const isSmallScreen = new MediaQuery('(max-width: 768px)');
	const tabFromUrl = urlParams?.get('tab');
	const emptyTab =
		tabFromUrl === 'departures' || tabFromUrl === 'timetable' ? tabFromUrl : 'connections';
	let activeTab = $derived<'connections' | 'departures' | 'isochrones' | 'timetable'>(
		page.state.activeTab ??
			(urlParams?.has('route') ? 'timetable' : urlParams?.has('stopId') ? 'departures' : emptyTab)
	);
	let departuresMask = $state<ReturnType<typeof DeparturesMask>>();
	const setActiveTab = (tab: typeof activeTab) => {
		activeTab = tab;
		// A board still in the page state, such as one a trip was opened from.
		const { selectedStop, stopArriveBy, exactRadius } = page.state;
		// The tab gets an entry of its own, so that closing a board shown on
		// entering it returns to the tab. Its URL leaves out the route or board of
		// the tab left and restores the journey search or names the new tab.
		// A board or route shown on entering the tab adds its own entry.
		pushStateWithQueryString(tab === 'connections' ? (journeySearchQuery ?? {}) : { tab }, {
			activeTab: tab
		});
		// Entering the departures tab shows that board again at its time, or the
		// board for the stop in the field.
		if (tab === 'departures') {
			departuresMask?.reopen(selectedStop && { selectedStop, stopArriveBy, exactRadius });
		}
		// Entering the timetable tab shows the route it was left on again, above
		// the search, which going back returns to.
		if (tab === 'timetable' && lastTimetable) {
			showRoute({ ...lastTimetable, fromSearch: true, fromChooser: false }, false);
		}
	};
	// The route open when the timetable tab was last shown.
	let lastTimetable: TimetableView | undefined = undefined;
	$effect(() => {
		if (activeTab === 'timetable') lastTimetable = page.state.timetable;
	});
	let timetableRouteName = $state<string>();
	const closeTimetable = () => {
		const shown = page.state.timetable;
		if (shown?.fromSearch) {
			// The search is below the route's list of directions, if it was shown.
			history.go(shown.fromChooser ? -2 : -1);
		} else {
			// Opened from a link, the route has no search entry to go back to.
			pushStateWithQueryString({ tab: 'timetable' }, { activeTab: 'timetable' }, true);
		}
	};
	let dataAttributionLink: string | undefined = $state(undefined);
	type ColorMode = 'none' | 'stops' | 'rt' | 'route' | 'mode';
	let colorMode = $state<ColorMode>('stops');
	const colorModeOptions: { value: ColorMode; label: string; icon: typeof Ban }[] = [
		{ value: 'none', label: t.colorMode.none, icon: Ban },
		{ value: 'stops', label: t.colorMode.stops, icon: MapPin },
		{ value: 'route', label: t.colorMode.route, icon: Palette },
		{ value: 'mode', label: t.colorMode.mode, icon: TrainFront },
		{ value: 'rt', label: t.colorMode.rt, icon: Rss }
	];
	let showMap = $state(!isSmallScreen.current);
	let showRoutes = $state(false);
	let lastOneToAllQuery: Parameters<typeof oneToAll>[0] | undefined = undefined;
	let lastPlanQuery: PlanData | undefined = undefined;
	// Whether the last search used a time the user chose.
	let lastPlanManual = false;
	let serverConfig: ServerConfig | undefined = $state();
	let dataLoaded: boolean = $state(false);
	$effect(() => {
		if (!isSmallScreen.current) {
			showMap = true;
		}
	});
	$effect(() => {
		if (activeTab == 'isochrones') {
			colorMode = 'none';
		}
	});

	let theme: 'light' | 'dark' = $derived.by(() => {
		if (hasDark) return 'dark';
		if (hasLight) return 'light';
		return new MediaQuery('(prefers-color-scheme: dark)').current ? 'dark' : 'light';
	});
	$effect(() => {
		if (theme === 'dark') {
			document.documentElement.classList.add('dark');
		} else {
			document.documentElement.classList.remove('dark');
		}
	});

	let withHillshades = $state(false);
	let center = $state.raw<[number, number]>([2.258882912876089, 48.72559118651327]);
	let level = $state(0);
	let zoom = $state(15);
	let bounds = $state<maplibregl.LngLatBoundsLike>();
	let bearing = $state(0);
	let map = $state<maplibregl.Map>();
	let style = $derived(
		browser
			? getStyle(
					theme,
					level,
					window.location.origin + window.location.pathname,
					client.getConfig().baseUrl
						? client.getConfig().baseUrl + '/'
						: window.location.origin + window.location.pathname,
					withHillshades
				)
			: undefined
	);

	const geolocate = new maplibregl.GeolocateControl({
		positionOptions: {
			enableHighAccuracy: true
		},
		showAccuracyCircle: false,
		trackUserLocation: true
	});

	const getLocation = () => {
		geolocate.trigger();
	};

	onMount(async () => {
		initial().then((d) => {
			if (d.response.headers.has('Link')) {
				dataAttributionLink = d.response.headers
					.get('Link')!
					.replace(/^<(.*)>; rel="license"$/, '$1');
			}
			const r = d.data;
			if (r) {
				center = [r.lon, r.lat];
				zoom = r.zoom;
				serverConfig = r.serverConfig;
			}
			dataLoaded = true;
		});
		await tick();
		applyPageStateFromURL();
	});

	// Navigate to the connection detail of an itinerary. Reflects the itinerary ID
	// and all parameters used to reconstruct (refresh) it in the URL query string
	// so that the view can be restored / shared via the URL.
	const onSelectItinerary = (itinerary: Itinerary, replace: boolean = false) => {
		pushStateWithQueryString(
			itinerary.id
				? {
						itineraryId: itinerary.id,
						fromName: from.label || undefined,
						toName: to.label || undefined,
						fromPos: toPosString(from),
						toPos: toPosString(to),
						fromCode: toCodeString(from),
						toCode: toCodeString(to),
						joinInterlinedLegs: false,
						detailedLegs: true,
						detailedTransfers: true,
						withFares: true,
						numLegAlternatives: 3,
						language: [language],
						...refreshLegAlternativeParams
					}
				: {},
			{
				selectedItinerary: itinerary,
				scrollY: undefined,
				selectedStop: replace ? undefined : page.state.selectedStop,
				activeTab: 'connections'
			},
			replace
		);
	};

	// Reconstruct an itinerary from an itinerary ID using the refresh parameters
	// found in the current URL, then show it in the connection detail view.
	const onShowItineraryId = async (itineraryId: string, replace: boolean = false) => {
		const boolParam = (key: string): boolean | undefined => {
			const v = urlParams?.get(key);
			return v == null ? undefined : v === 'true'; // absent = undefined
		};
		const arrParam = (key: string): string[] | undefined => {
			const a = getUrlArray(key);
			return a.length ? a : undefined; // absent = undefined
		};
		const transitModesUrl = getUrlArray('transitModes');
		const query = {
			itineraryId,
			requireDisplayNameMatch: boolParam('requireDisplayNameMatch'),
			joinInterlinedLegs: boolParam('joinInterlinedLegs'),
			detailedTransfers: boolParam('detailedTransfers'),
			detailedLegs: boolParam('detailedLegs'),
			withFares: boolParam('withFares'),
			withScheduledSkippedStops: boolParam('withScheduledSkippedStops'),
			numLegAlternatives: parseIntOr(urlParams?.get('numLegAlternatives'), undefined),
			language: getUrlArray('language', [language]),
			transitModes: transitModesUrl.length ? (transitModesUrl as Mode[]) : undefined,
			allowedAgencies: arrParam('allowedAgencies'),
			pedestrianProfile: (urlParams?.get('pedestrianProfile') ?? undefined) as
				| PedestrianProfile
				| undefined,
			useRoutedTransfers: boolParam('useRoutedTransfers'),
			requireBikeTransport: boolParam('requireBikeTransport'),
			requireCarTransport: boolParam('requireCarTransport'),
			noCompulsoryReservation: boolParam('noCompulsoryReservation'),
			preTransitModes: arrParam('preTransitModes') as Mode[] | undefined,
			postTransitModes: arrParam('postTransitModes') as Mode[] | undefined,
			preTransitRentalFormFactors: arrParam('preTransitRentalFormFactors') as
				| RentalFormFactor[]
				| undefined,
			postTransitRentalFormFactors: arrParam('postTransitRentalFormFactors') as
				| RentalFormFactor[]
				| undefined,
			preTransitRentalProviderGroups: arrParam('preTransitRentalProviderGroups'),
			postTransitRentalProviderGroups: arrParam('postTransitRentalProviderGroups'),
			ignorePreTransitRentalReturnConstraints: boolParam('ignorePreTransitRentalReturnConstraints'),
			ignorePostTransitRentalReturnConstraints: boolParam(
				'ignorePostTransitRentalReturnConstraints'
			),
			elevationCosts: (urlParams?.get('elevationCosts') ?? undefined) as ElevationCosts | undefined,
			cyclingSpeed: parseFloatOr(urlParams?.get('cyclingSpeed'), undefined),
			pedestrianSpeed: parseFloatOr(urlParams?.get('pedestrianSpeed'), undefined),
			maxMatchingDistance: parseIntOr(urlParams?.get('maxMatchingDistance'), undefined),
			maxPreTransitTime: parseIntOr(urlParams?.get('maxPreTransitTime'), undefined),
			maxPostTransitTime: parseIntOr(urlParams?.get('maxPostTransitTime'), undefined),
			maxDirectTime: parseIntOr(urlParams?.get('maxDirectTime'), undefined)
		};

		const { data: itinerary, error } = await refreshItinerary({ query });
		if (error) {
			console.log(error);
			alert(String((error as Record<string, unknown>).error?.toString() ?? error));
			return;
		}
		updateItinerary(itinerary!, from, to);

		// Populate the search mask (from / to / time) from the reconstructed
		// connection so that editing it (e.g. changing the time) triggers a new
		// plan search via baseQuery, just like a regular search would.
		const legs = itinerary!.legs;
		if (legs.length > 0) {
			const placeToLocation = (p: Place): Location => ({
				label: p.name,
				match: {
					lat: p.lat,
					lon: p.lon,
					level: p.level ?? 0,
					id: p.stopId ?? '',
					stopCode: p.stopCode,
					areas: [],
					type: p.stopId ? 'STOP' : 'PLACE',
					name: p.name,
					tokens: [],
					score: 0
				}
			});
			from = placeToLocation(legs[0].from);
			to = placeToLocation(legs[legs.length - 1].to);
			manualTime = wholeMinute(new Date(arriveBy ? itinerary!.endTime : itinerary!.startTime));

			// Suppress the initial auto-search.
			lastPlanQuery = baseQuery;
			lastPlanManual = true;
		}

		pushStateWithQueryString(
			{
				...query,
				fromName: from.label || undefined,
				toName: to.label || undefined,
				fromPos: toPosString(from),
				toPos: toPosString(to),
				fromCode: toCodeString(from),
				toCode: toCodeString(to)
			},
			{
				selectedItinerary: itinerary,
				selectedStop: replace ? undefined : page.state.selectedStop,
				activeTab: 'connections'
			},
			replace
		);
	};

	const applyPageStateFromURL = () => {
		if (browser && urlParams) {
			const tripId = urlParams.get('tripId');
			if (tripId !== null) {
				onClickTrip(tripId, true);
			}

			const stopId = urlParams.get('stopId');
			if (stopId !== null) {
				// A time in the URL was chosen; without one the board follows the clock.
				const time = urlParams.get('time') ? new Date(urlParams.get('time')!) : undefined;
				onClickStop(
					'',
					stopId,
					time,
					urlParams.get('stopArriveBy') == 'true',
					true,
					urlParams.get('exactRadius') == 'true',
					urlParams
						.get('stopCodes')
						?.split(',')
						.filter((c) => c.length)
				);
			}

			const timetableRoute = routeFromUrl(urlParams);
			if (timetableRoute) {
				showRoute(timetableRoute, true);
			}

			const itineraryId = urlParams.get('itineraryId');
			if (itineraryId !== null) {
				onShowItineraryId(itineraryId, true);
			}
		}
	};

	function parseIntOr<T>(s: string | null | undefined, d: T): T | number {
		if (s) {
			const v = parseInt(s);
			return isNaN(v) ? d : v;
		} else {
			return d;
		}
	}

	function parseFloatOr<T>(s: string | null | undefined, d: T): T | number {
		if (s) {
			const v = parseFloat(s);
			return isNaN(v) ? d : v;
		} else {
			return d;
		}
	}

	const wholeMinute = (d: Date) => new Date(Math.floor(d.getTime() / 60000) * 60000);

	let advancedOptionsOpen = $state<boolean>(false);
	let isochronesAdvancedOptionsOpen = $state<boolean>(false);
	let fromMarker = $state<maplibregl.Marker>();
	let toMarker = $state<maplibregl.Marker>();
	let oneMarker = $state<maplibregl.Marker>();
	let stopMarker = $state<maplibregl.Marker>();
	let from = $state<Location>(
		parseLocation(
			urlParams?.get('fromPlace'),
			urlParams?.get('fromName'),
			urlParams?.get('fromPos'),
			urlParams?.get('fromCode')
		)
	);
	let to = $state<Location>(
		parseLocation(
			urlParams?.get('toPlace'),
			urlParams?.get('toName'),
			urlParams?.get('toPos'),
			urlParams?.get('toCode')
		)
	);
	let one = $state<Location>(
		parseLocation(urlParams?.get('one'), urlParams?.get('oneName'), urlParams?.get('onePos'))
	);
	let stop = $state<Location>();
	let viaParam = getUrlArray('via');
	let viaLabels = $state(
		urlParams?.has('viaLabel0')
			? Array.from({ length: viaParam.length }).reduce<Record<string, string>>((acc, _, i) => {
					acc[`viaLabel${i}`] = urlParams?.get(`viaLabel${i}`) ?? '';
					return acc;
				}, {})
			: {}
	);
	let via = $state(
		urlParams?.has('via')
			? viaParam.map((str, i) =>
					parseLocation(str, viaLabels[`viaLabel${i}`], undefined, urlParams?.get(`viaCode${i}`))
				)
			: undefined
	);
	let viaMinimumStay = $state(
		urlParams?.has('via') ? getUrlArray('viaMinimumStay').map((s) => parseIntOr(s, 0)) : undefined
	);
	// The time the user chose, or the one in the URL the app was opened with.
	// Without one, searches follow the clock and the URL carries no time, so
	// that reopening the app searches from the current time again.
	let manualTime = $state<Date | undefined>(
		urlParams?.get('time') ? wholeMinute(new Date(urlParams.get('time')!)) : undefined
	);
	// The minute that searches following the clock use.
	let followedMinute = $state($currentMinute);
	let time = $derived(manualTime ?? new Date(followedMinute));
	const setTime = (v: Date) => {
		manualTime = v;
	};
	let timetableView = $state(urlParams?.get('timetableView') != 'false');
	let searchWindow = $state(
		urlParams?.get('searchWindow')
			? parseInt(urlParams.get('searchWindow')!)
			: defaultQuery.searchWindow
	);
	let numItineraries = $state(
		urlParams?.get('numItineraries')
			? parseIntOr(urlParams.get('numItineraries'), defaultQuery.numItineraries)
			: defaultQuery.numItineraries
	);
	let maxItineraries = $state(
		urlParams?.get('maxItineraries')
			? parseIntOr(urlParams.get('maxItineraries'), undefined)
			: undefined
	);
	let arriveBy = $state<boolean>(urlParams?.get('arriveBy') == 'true');
	let algorithm = $state<PlanData['query']['algorithm']>(
		(urlParams?.get('algorithm') ?? 'PONG') as PlanData['query']['algorithm']
	);
	let useRoutedTransfers = $state(
		urlParams?.get('useRoutedTransfers') == 'true' || defaultQuery.useRoutedTransfers
	);
	let pedestrianProfile = $state<PedestrianProfile>(
		(urlParams?.has('pedestrianProfile')
			? urlParams.get('pedestrianProfile')
			: defaultQuery.pedestrianProfile) as PedestrianProfile
	);
	let pedestrianSpeed = $state(
		parseFloatOr(urlParams?.get('pedestrianSpeed'), defaultQuery.pedestrianSpeed)
	) as PedestrianSpeed;
	// The server's own speed depends on the profile and is slower for a wheelchair,
	// so requests name a speed only when the user has chosen another one.
	let requestedPedestrianSpeed = $derived(
		pedestrianSpeed == defaultQuery.pedestrianSpeed ? undefined : pedestrianSpeed
	);
	let cyclingSpeed = $state(
		parseFloatOr(urlParams?.get('cyclingSpeed'), defaultQuery.cyclingSpeed)
	) as CyclingSpeed;
	let requireBikeTransport = $state(urlParams?.get('requireBikeTransport') == 'true');
	let requireCarTransport = $state(urlParams?.get('requireCarTransport') == 'true');
	let noCompulsoryReservation = $state(urlParams?.get('noCompulsoryReservation') == 'true');
	let transitModes = $state<Mode[]>(
		getUrlArray('transitModes', defaultQuery.transitModes) as Mode[]
	);
	let allowedAgencies = $state<string[]>([...new Set(getUrlArray('allowedAgencies'))]);
	let preTransitModes = $state<PrePostDirectMode[]>(
		getPrePostDirectModes(
			getUrlArray('preTransitModes', defaultQuery.preTransitModes) as Mode[],
			getUrlArray('preTransitRentalFormFactors') as RentalFormFactor[]
		)
	);
	let postTransitModes = $state<PrePostDirectMode[]>(
		getPrePostDirectModes(
			getUrlArray('postTransitModes', defaultQuery.postTransitModes) as Mode[],
			getUrlArray('postTransitRentalFormFactors') as RentalFormFactor[]
		)
	);
	let directModes = $state<PrePostDirectMode[]>(
		getPrePostDirectModes(
			getUrlArray('directModes', defaultQuery.directModes) as Mode[],
			getUrlArray('directRentalFormFactors') as RentalFormFactor[]
		)
	);
	let preTransitProviderGroups = $state<string[]>(getUrlArray('preTransitRentalProviderGroups'));
	let postTransitProviderGroups = $state<string[]>(getUrlArray('postTransitRentalProviderGroups'));
	let directProviderGroups = $state<string[]>(getUrlArray('directRentalProviderGroups'));
	let elevationCosts = $state<ElevationCosts>(
		(urlParams?.get('elevationCosts') ?? 'NONE') as ElevationCosts
	);
	let maxTransfers = $state<number>(
		parseIntOr(urlParams?.get('maxTransfers'), defaultQuery.maxTransfers)
	);
	let maxTravelTime = $derived<number>(
		parseIntOr(
			urlParams?.get('maxTravelTime'),
			Math.min(
				defaultQuery.maxTravelTime,
				60 * (serverConfig?.maxOneToAllTravelTimeLimit ?? Infinity)
			)
		)
	);
	let maxPreTransitTime = $derived<number>(
		parseIntOr(
			urlParams?.get('maxPreTransitTime'),
			Math.min(defaultQuery.maxPreTransitTime, serverConfig?.maxPrePostTransitTimeLimit ?? Infinity)
		)
	);
	let maxPostTransitTime = $derived<number>(
		parseIntOr(
			urlParams?.get('maxPostTransitTime'),
			Math.min(
				defaultQuery.maxPostTransitTime,
				serverConfig?.maxPrePostTransitTimeLimit ?? Infinity
			)
		)
	);
	let maxDirectTime = $derived<number>(
		parseIntOr(
			urlParams?.get('maxDirectTime'),
			Math.min(defaultQuery.maxDirectTime, serverConfig?.maxDirectTimeLimit ?? Infinity)
		)
	);
	let transferTimeFactor = $state(
		parseFloatOr(urlParams?.get('transferTimeFactor'), defaultQuery.transferTimeFactor)
	);
	let additionalTransferTime = $state(
		parseIntOr(urlParams?.get('additionalTransferTime'), defaultQuery.additionalTransferTime)
	);
	let ignorePreTransitRentalReturnConstraints = $state(
		urlParams?.get('ignorePreTransitRentalReturnConstraints') == 'true'
	);
	let ignorePostTransitRentalReturnConstraints = $state(
		urlParams?.get('ignorePostTransitRentalReturnConstraints') == 'true'
	);
	let ignoreDirectRentalReturnConstraints = $state(
		urlParams?.get('ignoreDirectRentalReturnConstraints') == 'true'
	);
	let vehicleHeight = $state<number>(
		parseFloatOr(urlParams?.get('vehicleHeight'), defaultQuery.vehicleHeight)
	);
	let vehicleWidth = $state<number>(
		parseFloatOr(urlParams?.get('vehicleWidth'), defaultQuery.vehicleWidth)
	);
	let vehicleLength = $state<number>(
		parseFloatOr(urlParams?.get('vehicleLength'), defaultQuery.vehicleLength)
	);
	let vehicleWeight = $state<number>(
		parseFloatOr(urlParams?.get('vehicleWeight'), defaultQuery.vehicleWeight)
	);
	let vehicleHazmat = $state(urlParams?.get('vehicleHazmat') == 'true');
	let vehicleHazmatWater = $state(urlParams?.get('vehicleHazmatWater') == 'true');
	let vehicleAxleCount = $state<number>(
		parseIntOr(urlParams?.get('vehicleAxleCount'), defaultQuery.vehicleAxleCount)
	);
	let vehicleAxleLoad = $state<number>(
		parseFloatOr(urlParams?.get('vehicleAxleLoad'), defaultQuery.vehicleAxleLoad)
	);
	let vehicleTrailer = $state(
		urlParams?.get('vehicleTrailer') === null
			? defaultQuery.vehicleTrailer
			: urlParams?.get('vehicleTrailer') == 'true'
	);
	let vehicleTopSpeed = $state<number>(
		parseIntOr(urlParams?.get('vehicleTopSpeed'), defaultQuery.vehicleTopSpeed)
	);
	let vehicleLezAccess = $state(
		urlParams?.get('vehicleLezAccess') === null
			? defaultQuery.vehicleLezAccess
			: urlParams?.get('vehicleLezAccess') == 'true'
	);
	let slowDirect = $state(urlParams?.get('slowDirect') == 'true');

	let stopsTransitModes = $state<Mode[]>(possibleTransitModes);

	let isochronesData = $state<IsochronesPos[]>([]);
	let isochronesOptions = $state<IsochronesOptions>({
		opacity: parseIntOr(urlParams?.get('isochronesOpacity'), defaultQuery.isochronesOpacity),
		status: 'DONE',
		errorMessage: undefined,
		errorCode: undefined
	});

	// Stops go into the query as a plain ID, so the URL alone would not say where
	// they are and the marker could not be restored after a reload.
	const toPosString = (l: Location | undefined) =>
		l?.match?.type === 'STOP' && (l.match.lat != 0 || l.match.lon != 0)
			? lngLatToStr(l.match)
			: undefined;

	const providerGroupsForQuery = (modes: PrePostDirectMode[], groups: string[]): string[] => {
		if (!modes.some((mode) => mode.startsWith('RENTAL_'))) {
			return [];
		}
		return Array.from(new Set(groups));
	};

	const includeHgvOptions = (...modeGroups: Array<PrePostDirectMode[] | undefined>) =>
		modeGroups.some((modes) => modes?.includes('HGV'));

	let queryTransitModes = $derived(
		(transitModes.length == possibleTransitModes.length
			? defaultQuery.transitModes
			: transitModes) as Mode[]
	);

	let baseQuery = $derived(
		from.match && to.match && !advancedOptionsOpen
			? ({
					query: {
						time: time.toISOString(),
						fromPlace: toPlaceString(from.match),
						toPlace: toPlaceString(to.match),
						arriveBy,
						timetableView,
						searchWindow,
						numItineraries,
						maxItineraries,
						withFares: true,
						numLegAlternatives: 3,
						slowDirect,
						fastestDirectFactor: 10,
						pedestrianProfile,
						joinInterlinedLegs: false,
						// As the trip and refresh requests do, so that names and notices keep
						// one language when an open journey refreshes.
						language: [language],
						transitModes: queryTransitModes,
						// The server rejects an empty selection, so all operators means none named.
						allowedAgencies: allowedAgencies.length ? allowedAgencies : undefined,
						preTransitModes: prePostModesToModes(preTransitModes),
						postTransitModes: prePostModesToModes(postTransitModes),
						directModes: prePostModesToModes(directModes),
						preTransitRentalFormFactors: getFormFactors(preTransitModes),
						postTransitRentalFormFactors: getFormFactors(postTransitModes),
						directRentalFormFactors: getFormFactors(directModes),
						preTransitRentalProviderGroups: providerGroupsForQuery(
							preTransitModes,
							preTransitProviderGroups
						),
						postTransitRentalProviderGroups: providerGroupsForQuery(
							postTransitModes,
							postTransitProviderGroups
						),
						directRentalProviderGroups: providerGroupsForQuery(directModes, directProviderGroups),
						requireBikeTransport,
						requireCarTransport,
						noCompulsoryReservation,
						elevationCosts,
						useRoutedTransfers,
						maxTransfers: maxTransfers,
						additionalTransferTime,
						cyclingSpeed,
						pedestrianSpeed: requestedPedestrianSpeed,
						transferTimeFactor,
						maxMatchingDistance: pedestrianProfile == 'WHEELCHAIR' ? 8 : 250,
						maxPreTransitTime,
						maxPostTransitTime,
						maxDirectTime,
						ignorePreTransitRentalReturnConstraints,
						ignorePostTransitRentalReturnConstraints,
						ignoreDirectRentalReturnConstraints,
						...(includeHgvOptions(preTransitModes, postTransitModes, directModes)
							? {
									vehicleHeight,
									vehicleWidth,
									vehicleLength,
									vehicleWeight,
									vehicleHazmat,
									vehicleHazmatWater,
									vehicleAxleCount,
									vehicleAxleLoad,
									vehicleTrailer,
									vehicleTopSpeed,
									vehicleLezAccess
								}
							: {}),
						algorithm,
						via: via ? via.map((v) => v.match?.id) : undefined,
						viaMinimumStay
					} as PlanData['query']
				} as PlanData)
			: undefined
	);

	let refreshLegAlternativeParams = $derived({
		transitModes: queryTransitModes,
		allowedAgencies: allowedAgencies.length ? allowedAgencies : undefined,
		pedestrianProfile,
		useRoutedTransfers,
		requireBikeTransport,
		requireCarTransport,
		noCompulsoryReservation,
		preTransitModes: prePostModesToModes(preTransitModes),
		postTransitModes: prePostModesToModes(postTransitModes),
		preTransitRentalFormFactors: getFormFactors(preTransitModes),
		postTransitRentalFormFactors: getFormFactors(postTransitModes),
		preTransitRentalProviderGroups: providerGroupsForQuery(
			preTransitModes,
			preTransitProviderGroups
		),
		postTransitRentalProviderGroups: providerGroupsForQuery(
			postTransitModes,
			postTransitProviderGroups
		),
		ignorePreTransitRentalReturnConstraints,
		ignorePostTransitRentalReturnConstraints,
		elevationCosts,
		cyclingSpeed,
		pedestrianSpeed: requestedPedestrianSpeed,
		maxMatchingDistance: pedestrianProfile == 'WHEELCHAIR' ? 8 : 250,
		maxPreTransitTime,
		maxPostTransitTime
	});

	let isochronesQuery = $derived(
		one?.match && !isochronesAdvancedOptionsOpen
			? ({
					query: {
						one: toPlaceString(one.match),
						maxTravelTime: Math.ceil(maxTravelTime / 60),
						time: time.toISOString(),
						transitModes: queryTransitModes,
						maxTransfers,
						arriveBy,
						cyclingSpeed,
						pedestrianSpeed: requestedPedestrianSpeed,
						transferTimeFactor,
						additionalTransferTime,
						useRoutedTransfers,
						pedestrianProfile,
						requireBikeTransport,
						requireCarTransport,
						noCompulsoryReservation,
						preTransitModes: prePostModesToModes(preTransitModes),
						postTransitModes: prePostModesToModes(postTransitModes),
						maxPreTransitTime,
						maxPostTransitTime,
						elevationCosts,
						maxMatchingDistance: pedestrianProfile == 'WHEELCHAIR' ? 8 : 250,
						ignorePreTransitRentalReturnConstraints,
						ignorePostTransitRentalReturnConstraints,
						...(includeHgvOptions(preTransitModes, postTransitModes)
							? {
									vehicleHeight,
									vehicleWidth,
									vehicleLength,
									vehicleWeight,
									vehicleHazmat,
									vehicleHazmatWater,
									vehicleAxleCount,
									vehicleAxleLoad,
									vehicleTrailer,
									vehicleTopSpeed,
									vehicleLezAccess
								}
							: {})
					}
				} satisfies Parameters<typeof oneToAll>[0])
			: undefined
	);

	// Set while a search for a changed time waits for the user to stop typing.
	let searchDebounceTimer: ReturnType<typeof setTimeout> | undefined;
	const searchDebounceMs = 400;
	// Results still loading are promises. Results of a search that follows the
	// clock are put in once they have arrived, so that the list keeps showing the
	// previous ones meanwhile instead of its loading state. Raw state keeps them
	// plain objects, which the history can store when a journey is opened.
	let baseResponse = $state.raw<PlanResponse | Promise<PlanResponse>>();
	let routingResponses = $state.raw<Array<PlanResponse | Promise<PlanResponse>>>([]);
	let journeySearchQuery: Record<string, unknown> | undefined;
	let stopNameFromResponse = $state<string>('');
	let stopCodeFromResponse = $state<{ stopId: string; exact: boolean; code?: string }>();
	// Until the board for another stop, or the exact board of a group's pole or
	// the other way round, has answered, the number it holds is that of the
	// previous board, which is not shown.
	const boardStopCode = $derived(
		stopCodeFromResponse?.stopId === page.state.selectedStop?.stopId &&
			stopCodeFromResponse?.exact === (page.state.exactRadius ?? false)
			? stopCodeFromResponse?.code
			: undefined
	);
	let refreshingItinerary = $state(false);
	const openTripId = $derived(activeTab === 'connections' ? page.state.tripId : undefined);
	const openTripLeg = $derived(
		openTripId
			? page.state.selectedItinerary?.legs.find((leg) => leg.tripId === openTripId)
			: undefined
	);
	let pageTitle = $derived(
		getPageTitle(
			{
				activeTab,
				from,
				to,
				one,
				timetableRoute: page.state.timetable ? timetableRouteName : undefined,
				selectedStop: page.state.selectedStop,
				stopArriveBy: page.state.stopArriveBy,
				stopName: stopNameFromResponse || page.state.selectedStop?.name,
				selectedItinerary: page.state.selectedItinerary
			},
			t
		)
	);

	// Planned journeys with a transit leg always carry an id, so one without an id
	// had a leg swapped for an alternative here and cannot be refreshed.
	const changedJourney = $derived(
		!page.state.tripId &&
			!page.state.selectedItinerary?.id &&
			!!page.state.selectedItinerary?.legs.some(isTransitLeg)
	);

	const refreshSelectedItinerary = async (quiet = false) => {
		const tripId = page.state.tripId;
		const itineraryId = page.state.selectedItinerary?.id;
		if (refreshingItinerary) {
			return;
		}

		refreshingItinerary = true;
		try {
			if (tripId) {
				const refreshed = await loadTrip(tripId, quiet);
				if (refreshed && openTripId === tripId && page.state.selectedItinerary) {
					updateVehicleClock();
					replaceState(location.href, { ...page.state, selectedItinerary: refreshed });
				}
				return;
			}
			if (!itineraryId) return;
			const { data: refreshed, error } = await refreshItinerary({
				query: {
					itineraryId,
					joinInterlinedLegs: false,
					detailedLegs: true,
					detailedTransfers: true,
					withFares: true,
					numLegAlternatives: 3,
					language: [language],
					...refreshLegAlternativeParams
				}
			});

			if (error) {
				console.log(error);
				if (!quiet) alert(String((error as Record<string, unknown>).error?.toString() ?? error));
				return;
			}
			if (refreshed && !page.state.tripId && page.state.selectedItinerary?.id === itineraryId) {
				updateItinerary(refreshed, from, to);
				updateVehicleClock();
				replaceState(location.href, {
					...page.state,
					selectedItinerary: refreshed
				});
			}
		} catch (e) {
			console.log(e);
			if (!quiet) alert(String(e));
		} finally {
			refreshingItinerary = false;
		}
	};

	$effect(() => {
		if (!openTripId && !(activeTab === 'connections' && page.state.selectedItinerary?.id)) return;
		const refresh = () => {
			if (!document.hidden) void refreshSelectedItinerary(true);
		};
		const timer = window.setInterval(refresh, vehiclePositionRefreshInterval);
		document.addEventListener('visibilitychange', refresh);
		return () => {
			window.clearInterval(timer);
			document.removeEventListener('visibilitychange', refresh);
		};
	});

	// The isochrones use this time too and are costly to compute again, so on
	// their tab the minute keeps still. Once it has passed, the time field
	// offers to bring it up to date.
	$effect(() => {
		const minute = $currentMinute;
		if (activeTab === 'isochrones') return;
		followedMinute = minute;
	});

	// The first page of the journeys last searched for. A page in front of it
	// means the user has gone back to earlier journeys.
	let searchedPage = $state.raw<PlanResponse | Promise<PlanResponse>>();
	const earlierLoaded = $derived(
		routingResponses.length > 0 && routingResponses[0] !== searchedPage
	);
	// The results of a search that followed the clock, which are no reason to
	// move the map.
	let keepCamera: unknown = undefined;
	// How many journeys searches following the clock ask for, once "later" has
	// added to the list, so that they stay shown. A new search starts afresh.
	let followedCount: number | undefined = undefined;
	let searchGeneration = 0;
	// When journeys last arrived. Once searches following the clock have failed
	// for two minutes the list says how old its journeys are.
	const staleResultsAfter = 2 * 60_000;
	let lastResults: number | undefined = undefined;
	let resultsStaleSince = $state<number>();
	// Whether the note above answers a search the user asked for.
	let pressedSearchFailed = $state(false);
	// Whether a search the user asked for with "Search again" is pending.
	let searchingAgain = $state(false);
	// Searches whose error the list shows. Svelte's {#await} keeps that error in
	// the place where results would go, so results that follow it need a list of
	// their own.
	const failedSearches = new WeakSet<Promise<PlanResponse>>();
	let resultLists = $state(0);
	const baseSearch = (baseQuery: PlanData) => {
		const base = plan(baseQuery).then(preprocessItinerary(from, to));
		// Any search under way answers an older query.
		searchGeneration++;
		followedCount = undefined;
		resultsStaleSince = undefined;
		// A new search replaces any that answers a press, and the list shows its loading.
		searchingAgain = false;
		// The list shows no journeys until these arrive, whichever search answers next.
		lastResults = undefined;
		base.then(
			() => {
				if (baseResponse === base) lastResults = Date.now();
			},
			() => failedSearches.add(base)
		);
		const q = baseQuery.query;
		baseResponse = base;
		routingResponses = [base];
		searchedPage = base;
		journeySearchQuery = {
			...q,
			time: manualTime ? q.time : undefined,
			...(q.fromPlace == from.label ? {} : { fromName: from.label }),
			...(q.toPlace == to.label ? {} : { toName: to.label }),
			fromPos: toPosString(from),
			toPos: toPosString(to),
			fromCode: toCodeString(from),
			toCode: toCodeString(to),
			...viaLabels,
			...Object.fromEntries((via ?? []).map((v, i) => [`viaCode${i}`, toCodeString(v)]))
		};
		pushStateWithQueryString(journeySearchQuery, { activeTab: 'connections' }, true);
	};

	// Only the time has changed, and the URL carries none, so the history entry
	// stays as it is. The list keeps showing its journeys until the new ones are
	// there; should the search fail, they stay and the next minute tries again.
	// Asked for by the user, the search also replaces earlier journeys and the
	// list beneath an open journey. A search for a new minute that begins while
	// one asked for is pending takes over that request.
	const searchFollowingClock = async (baseQuery: PlanData, requested = searchingAgain) => {
		const generation = ++searchGeneration;
		const basis = routingResponses;
		// Earlier journeys in front of the searched page are left out.
		const fromSearched = searchedPage
			? basis.slice(Math.max(basis.indexOf(searchedPage), 0))
			: basis;
		let count = followedCount;
		if (fromSearched.length > 1) {
			// Journeys loaded with "later" are added to the count. The first page
			// counts by its rows only the first time; after that by the count it was
			// asked for, as the planner may return more than asked and the count
			// would otherwise creep up every minute.
			const [first, ...later] = await Promise.allSettled(fromSearched);
			const rows = (p: PromiseSettledResult<PlanResponse>) =>
				p.status === 'fulfilled' ? p.value.itineraries.length : 0;
			const asked = baseQuery.query.numItineraries ?? defaultQuery.numItineraries;
			count = (count ?? Math.max(rows(first), asked)) + later.reduce((n, p) => n + rows(p), 0);
		}
		const q =
			count === undefined
				? baseQuery
				: { ...baseQuery, query: { ...baseQuery.query, numItineraries: count } };
		try {
			const r = await plan({ ...q, signal: timeoutSignal(journeySearchTimeout) }).then(
				preprocessItinerary(from, to)
			);
			const stillShown =
				generation === searchGeneration &&
				// A search the user asked for replaces pages loaded while it was pending.
				(requested || routingResponses === basis) &&
				activeTab === 'connections' &&
				(requested || !page.state.selectedItinerary);
			if (!stillShown) return;
			if (baseResponse instanceof Promise && failedSearches.has(baseResponse)) resultLists++;
			baseResponse = r;
			routingResponses = [r];
			searchedPage = r;
			keepCamera = r;
			followedCount = count;
			lastResults = Date.now();
			resultsStaleSince = undefined;
		} catch (e) {
			console.log(e);
			// A search the user asked for says at once that it has failed.
			if (
				generation === searchGeneration &&
				lastResults !== undefined &&
				(requested || Date.now() - lastResults >= staleResultsAfter)
			) {
				resultsStaleSince = lastResults;
				pressedSearchFailed = requested;
			}
		} finally {
			// A search that has taken over the request ends it once it settles.
			if (requested && generation === searchGeneration) searchingAgain = false;
		}
	};

	// Searches again from the current minute while the time follows the clock,
	// even when the minute is the one last searched for. Without a start and a
	// destination there is nothing to search, and the control is disabled.
	// Options withholds the query while its dialog is open, so that the search
	// runs once it closes; the dialog covers the control meanwhile.
	const cannotSearchAgain = $derived(!from.match || !to.match);
	const searchAgain = () => {
		if (searchingAgain || manualTime || cannotSearchAgain || !baseQuery) return;
		followedMinute = wholeMinute(new Date()).getTime();
		const q = baseQuery;
		if (!q) return;
		// The search below is the one for this query, so the effect that follows
		// the clock does not start another.
		lastPlanQuery = q;
		lastPlanManual = false;
		if (searchDebounceTimer !== undefined) {
			// Going back to the clock still waits for the search that takes the
			// chosen time out of the URL, so that search runs now instead.
			clearTimeout(searchDebounceTimer);
			searchDebounceTimer = undefined;
			baseSearch(q);
			return;
		}
		searchingAgain = true;
		void searchFollowingClock(q);
	};

	const sameQuery = (a: { query: unknown } | undefined, b: { query: unknown } | undefined) =>
		JSON.stringify(a?.query) === JSON.stringify(b?.query);
	const withoutTime = (q: PlanData | undefined) => ({ query: { ...q?.query, time: undefined } });

	$effect(() => {
		if (
			!baseQuery ||
			activeTab != 'connections' ||
			// Choosing a time or going back to the clock changes the URL even when
			// the minute stays the same.
			(sameQuery(baseQuery, lastPlanQuery) && !!manualTime === lastPlanManual)
		) {
			return;
		}
		const q = baseQuery;
		const timeChanged = lastPlanQuery != undefined && lastPlanQuery.query.time != q.query.time;
		const followingClock =
			timeChanged &&
			!manualTime &&
			!lastPlanManual &&
			sameQuery(withoutTime(q), withoutTime(lastPlanQuery));
		// A new minute waits while a journey or trip is open, or while earlier
		// journeys are shown, and is searched for once neither applies. While a
		// search the user asked for is pending, the new minute's search takes it over.
		if (followingClock && !searchingAgain && (page.state.selectedItinerary || earlierLoaded)) {
			return;
		}
		lastPlanQuery = q;
		lastPlanManual = !!manualTime;
		clearTimeout(searchDebounceTimer);
		searchDebounceTimer = undefined;
		if (followingClock) {
			void searchFollowingClock(q);
		} else if (timeChanged) {
			searchDebounceTimer = setTimeout(() => {
				searchDebounceTimer = undefined;
				baseSearch(q);
			}, searchDebounceMs);
		} else {
			baseSearch(q);
		}
	});
	let isochronesQueryTimeout: ReturnType<typeof setTimeout>;
	$effect(() => {
		if (isochronesQuery && activeTab == 'isochrones') {
			const isochronesOpacity = isochronesOptions.opacity;
			if (!sameQuery(isochronesQuery, lastOneToAllQuery)) {
				lastOneToAllQuery = isochronesQuery;
				clearTimeout(isochronesQueryTimeout);
				isochronesOptions.status = 'WORKING';
				isochronesOptions.errorMessage = undefined;
				isochronesQueryTimeout = setTimeout(async () => {
					try {
						const { data, error, response } = await oneToAll(isochronesQuery);
						if (error) {
							isochronesOptions.status = 'FAILED';
							isochronesOptions.errorCode = response.status;
							isochronesOptions.errorMessage = error.error;
							return;
						}
						const all = data!.all!.map((p: ReachablePlace) => {
							return {
								lat: p.place?.lat,
								lng: p.place?.lon,
								seconds: maxTravelTime - 60 * (p.duration ?? 0),
								name: p.place?.name
							} as IsochronesPos;
						});

						isochronesData = [...all];
						isochronesOptions.status = isochronesData.length == 0 ? 'EMPTY' : 'DONE';
					} catch (e) {
						isochronesOptions.status = 'FAILED';
						isochronesOptions.errorMessage = String(e);
						isochronesOptions.errorCode = 404;
					}
				}, searchDebounceMs);
			}
			untrack(() => {
				const q = isochronesQuery.query;
				pushStateWithQueryString(
					{
						...q,
						time: manualTime ? q.time : undefined,
						...(q.one == one.label ? {} : { oneName: one.label }),
						onePos: toPosString(one),
						maxTravelTime: q.maxTravelTime * 60,
						isochronesOpacity
					},
					{ activeTab: 'isochrones' },
					true
				);
			});
		}
	});

	if (browser) {
		addEventListener('paste', (event: ClipboardEvent) => {
			const paste = event.clipboardData!.getData('text');
			const json = JSON.parse(paste);
			console.log('paste: ', json);
			const response = new Promise<PlanResponse>((resolve, _) => {
				resolve(json as PlanResponse);
			});
			baseResponse = response;
			routingResponses = [response];
			searchedPage = response;
		});
	}

	const isInView = (box: maplibregl.LngLatBounds, map: maplibregl.Map) =>
		map.getBounds().intersects(box);

	const flyToItineraries = (
		itineraries: Itinerary[],
		map: maplibregl.Map,
		observed?: maplibregl.LngLatLike
	) => {
		const start = maplibregl.LngLat.convert(itineraries[0].legs[0].from);
		const box = new maplibregl.LngLatBounds(start, start);
		itineraries.forEach((i) => {
			i.legs.forEach((l) => {
				box.extend(l.from);
				box.extend(l.to);
				l.intermediateStops?.forEach((x) => {
					box.extend(x);
				});
			});
		});
		if (observed) box.extend(observed);
		// Unlike an isochrone, a journey is framed even when it is already
		// in view: at a regional zoom it would otherwise stay a few pixels wide.
		map.flyTo({
			...map.cameraForBounds(box, {
				padding: {
					top: 96,
					right: 96,
					bottom: isSmallScreen.current ? window.innerHeight * 0.3 : 96,
					left: isSmallScreen.current ? 96 : 640
				}
			})
		});
	};

	let lastFlownTo: Match | undefined = undefined;
	const flyToLocation = (location: Location, zoom: number = 18) => {
		if (!map || !location.match || location.match == lastFlownTo) {
			return;
		}
		lastFlownTo = location.match;
		// A stop is zoomed to even when it is already in view: the map opens on the
		// whole timetable area, where every stop counts as in view.
		map.flyTo({ center: maplibregl.LngLat.convert(location.match), zoom });
	};

	// Show the whole reachable area instead of zooming onto the start position.
	// A few long distance stops can reach much further than everything else, so
	// the outermost places are trimmed away before fitting.
	const ISOCHRONES_FIT_TRIM = 0.02;
	const isochronesBounds = (data: IsochronesPos[]) => {
		const lngs = data.map((p) => p.lng).sort((a, b) => a - b);
		const lats = data.map((p) => p.lat).sort((a, b) => a - b);
		const lo = Math.floor(lngs.length * ISOCHRONES_FIT_TRIM);
		const hi = lngs.length - 1 - lo;
		return lo < hi
			? new maplibregl.LngLatBounds([lngs[lo], lats[lo]], [lngs[hi], lats[hi]])
			: new maplibregl.LngLatBounds(
					[lngs[0], lats[0]],
					[lngs[lngs.length - 1], lats[lats.length - 1]]
				);
	};

	let lastFittedIsochrones: IsochronesPos[] | undefined = undefined;
	const flyToIsochrones = (data: IsochronesPos[], map: maplibregl.Map) => {
		if (data === lastFittedIsochrones) {
			return;
		}
		lastFittedIsochrones = data;
		const box = isochronesBounds(data);
		if (isInView(box, map)) {
			return;
		}
		const camera = map.cameraForBounds(box, {
			maxZoom: 15, // keeps a single reachable place from zooming to street level
			padding: {
				top: 96,
				right: 96,
				bottom: isSmallScreen.current ? window.innerHeight * 0.3 : 96,
				left: isSmallScreen.current ? 96 : 640
			}
		});
		if (camera) {
			map.flyTo(camera);
		}
	};

	const flyToSelectedItinerary = () => {
		if (page.state.selectedItinerary && map) {
			const position = openTripLeg?.vehiclePosition;
			flyToItineraries(
				[page.state.selectedItinerary],
				map,
				isValidObservation(position, Date.now()) ? position : undefined
			);
		}
	};
	// A refresh stores a new itinerary object for the same journey; keying on its
	// id keeps the camera where the user moved it.
	const cameraSelection = $derived(
		openTripId ?? (page.state.selectedItinerary?.id || page.state.selectedItinerary)
	);

	$effect(() => {
		if (map) {
			map.addControl(geolocate);
		}
	});

	$effect(() => {
		if (map) {
			if (cameraSelection && activeTab == 'connections') {
				untrack(flyToSelectedItinerary);
			} else if (activeTab == 'departures' && stop && stop.match) {
				flyToLocation(stop);
			} else if (activeTab == 'isochrones' && one && one.match) {
				if (isochronesData.length != 0) {
					flyToIsochrones(isochronesData, map);
				} else if (isochronesOptions.status == 'EMPTY' || isochronesOptions.status == 'FAILED') {
					// Nothing to fit: at least show the surroundings of the start.
					flyToLocation(one, 13);
				}
			}
		}
	});

	// Following the clock changes the query every minute, which on its own is no
	// reason to move the map.
	const hasPlanQuery = $derived(!!baseQuery);
	$effect(() => {
		// Every condition is read before returning, so that each change to one
		// runs this again.
		const shown = routingResponses;
		const mapShown = map;
		const onConnections = activeTab == 'connections';
		const planned = hasPlanQuery;
		const journeyOpen = !!page.state.selectedItinerary;
		const keep = shown[0] === keepCamera;
		keepCamera = undefined;
		if (keep || !mapShown || !onConnections || !planned || journeyOpen) {
			return;
		}
		Promise.all(shown).then((responses) => {
			if (map && activeTab === 'connections' && !page.state.selectedItinerary) {
				let it = responses.flatMap((response) => response.itineraries);
				if (it.length !== 0) {
					flyToItineraries(it, map);
				}
			}
		});
	});
	type CloseFn = () => void;
</script>

<svelte:head>
	<title>{pageTitle}</title>
</svelte:head>

{#snippet contextMenu(e: maplibregl.MapMouseEvent, close: CloseFn)}
	{#if activeTab == 'isochrones'}
		<Button
			variant="outline"
			onclick={() => {
				one = posToLocation(e.lngLat, zoom > LEVEL_MIN_ZOOM ? level : undefined);
				oneMarker?.setLngLat(one.match!);
				close();
			}}
		>
			{t.position}
		</Button>
	{/if}
	<Button
		variant="outline"
		onclick={() => {
			from = posToLocation(e.lngLat, zoom > LEVEL_MIN_ZOOM ? level : undefined);
			fromMarker?.setLngLat(from.match!);
			setActiveTab('connections');
			close();
		}}
	>
		From
	</Button>
	<Button
		variant="outline"
		onclick={() => {
			to = posToLocation(e.lngLat, zoom > LEVEL_MIN_ZOOM ? level : undefined);
			toMarker?.setLngLat(to.match!);
			setActiveTab('connections');
			close();
		}}
	>
		To
	</Button>
{/snippet}
{#snippet resultContent()}
	<Control class="min-h-0 shrink-0 overflow-hidden">
		<Tabs.Root
			bind:value={() => activeTab, setActiveTab}
			class="flex h-full min-h-0 max-h-[97dvh] max-w-full w-[520px] flex-col overflow-hidden"
		>
			<Tabs.List class="grid shrink-0 grid-cols-3">
				<Tabs.Trigger value="connections">{t.connections}</Tabs.Trigger>
				<Tabs.Trigger value="departures"
					>{page.state.stopArriveBy ? t.arrivals : t.departures}</Tabs.Trigger
				>
				<Tabs.Trigger value="timetable">{t.timetable.title}</Tabs.Trigger>
			</Tabs.List>
			<Tabs.Content value="connections" class="min-h-0 overflow-hidden">
				<Card class="max-h-[calc(97dvh-2.5rem)] overflow-hidden bg-background rounded-lg">
					<SearchMask
						geocodingBiasPlace={center}
						{serverConfig}
						bind:advancedOptionsOpen
						bind:from
						bind:to
						bind:time={() => time, setTime}
						followingClock={!manualTime}
						onFollowClock={() => (manualTime = undefined)}
						onSearchAgain={searchAgain}
						{searchingAgain}
						searchAgainDisabled={cannotSearchAgain}
						bind:arriveBy
						bind:useRoutedTransfers
						bind:maxTransfers
						bind:pedestrianProfile
						bind:requireCarTransport
						bind:requireBikeTransport
						bind:noCompulsoryReservation
						bind:transitModes
						bind:allowedAgencies
						bind:preTransitModes
						bind:postTransitModes
						bind:directModes
						bind:elevationCosts
						bind:maxPreTransitTime
						bind:maxPostTransitTime
						bind:maxDirectTime
						bind:ignorePreTransitRentalReturnConstraints
						bind:ignorePostTransitRentalReturnConstraints
						bind:ignoreDirectRentalReturnConstraints
						bind:preTransitProviderGroups
						bind:postTransitProviderGroups
						bind:directProviderGroups
						bind:vehicleHeight
						bind:vehicleWidth
						bind:vehicleLength
						bind:vehicleWeight
						bind:vehicleHazmat
						bind:vehicleHazmatWater
						bind:vehicleAxleCount
						bind:vehicleAxleLoad
						bind:vehicleTrailer
						bind:vehicleTopSpeed
						bind:vehicleLezAccess
						bind:via
						bind:viaMinimumStay
						bind:viaLabels
						bind:pedestrianSpeed
						bind:cyclingSpeed
						bind:additionalTransferTime
						bind:transferTimeFactor
						{hasDebug}
					/>
					<!-- Beneath the search rather than in its results, so that it is seen
					with a journey or trip open as well, where the search can be repeated. -->
					<StaleNote
						since={resultsStaleSince}
						failed={pressedSearchFailed}
						class={resultsStaleSince ? '-mt-2 px-4 pb-3' : undefined}
					/>
				</Card>
			</Tabs.Content>
			<Tabs.Content value="departures" class="min-h-0 overflow-hidden">
				<Card
					class="max-h-[calc(97dvh-2.5rem)] overflow-y-auto overflow-x-hidden bg-background rounded-lg"
				>
					<DeparturesMask
						bind:this={departuresMask}
						bind:modes={stopsTransitModes}
						stopName={stopNameFromResponse}
						stopCode={boardStopCode}
					/>
				</Card>
			</Tabs.Content>
			<Tabs.Content
				value="timetable"
				class="min-h-0 flex-col overflow-hidden data-[state=active]:flex"
			>
				<!-- In the bottom sheet the card ends at the foot of the screen, so that
				a route's stepping controls stay in view below its stops. -->
				<Card
					class="flex {isSmallScreen.current
						? 'max-h-[calc(100dvh-8rem)]'
						: 'max-h-[calc(97dvh-2.5rem)]'} min-h-0 flex-col overflow-hidden bg-background rounded-lg"
				>
					<!-- The search stays, with its text and results, while a route is
					open, so that going back shows it as it was. -->
					<div class={page.state.timetable ? 'hidden' : 'flex min-h-0 flex-col'}>
						<RouteSearch
							place={center}
							onSelect={(route) => showRoute({ routeId: route.routeId, fromSearch: true }, false)}
						/>
					</div>
					{#if activeTab === 'timetable' && page.state.timetable}
						{#key page.state.timetable.routeId}
							<RouteTimetable
								view={page.state.timetable}
								onClose={closeTimetable}
								bind:routeName={timetableRouteName}
							/>
						{/key}
					{/if}
				</Card>
			</Tabs.Content>
			<!-- No tab leads here any more; the isochrones stay for the upstream code. -->
			<Tabs.Content value="isochrones" class="min-h-0 overflow-hidden">
				<Card class="max-h-[calc(97dvh-2.5rem)] overflow-hidden bg-background rounded-lg">
					<IsochronesMask
						bind:advancedOptionsOpen={isochronesAdvancedOptionsOpen}
						bind:one
						{serverConfig}
						bind:maxTravelTime
						geocodingBiasPlace={center}
						bind:time={() => time, setTime}
						followingClock={!manualTime && followedMinute === $currentMinute}
						onFollowClock={() => {
							// The minute keeps still on this tab, so it is brought up to date.
							manualTime = undefined;
							followedMinute = $currentMinute;
						}}
						bind:useRoutedTransfers
						bind:pedestrianProfile
						bind:requireCarTransport
						bind:requireBikeTransport
						bind:noCompulsoryReservation
						bind:transitModes
						bind:maxTransfers
						bind:preTransitModes
						bind:postTransitModes
						bind:additionalTransferTime
						bind:transferTimeFactor
						bind:cyclingSpeed
						bind:pedestrianSpeed
						bind:maxPreTransitTime
						bind:maxPostTransitTime
						bind:arriveBy
						bind:elevationCosts
						bind:ignorePreTransitRentalReturnConstraints
						bind:ignorePostTransitRentalReturnConstraints
						bind:options={isochronesOptions}
						bind:preTransitProviderGroups
						bind:postTransitProviderGroups
						bind:directProviderGroups
						bind:vehicleHeight
						bind:vehicleWidth
						bind:vehicleLength
						bind:vehicleWeight
						bind:vehicleHazmat
						bind:vehicleHazmatWater
						bind:vehicleAxleCount
						bind:vehicleAxleLoad
						bind:vehicleTrailer
						bind:vehicleTopSpeed
						bind:vehicleLezAccess
						{hasDebug}
					/>
				</Card>
			</Tabs.Content>
		</Tabs.Root>
	</Control>

	{#if activeTab == 'connections' && routingResponses.length !== 0 && !page.state.selectedItinerary}
		<Control class="min-h-0 md:flex md:flex-col md:mb-2} ">
			<Card
				class="scrollable w-[520px] h-full md:h-[70vh] {isSmallScreen.current
					? 'border-0 shadow-none'
					: ''} overflow-x-hidden bg-background rounded-lg mb-2"
			>
				{#key resultLists}
					<ItineraryList
						{baseResponse}
						bind:routingResponses
						{baseQuery}
						selectItinerary={(selectedItinerary) => {
							onSelectItinerary(selectedItinerary);
						}}
						updateStartDest={preprocessItinerary(from, to)}
					/>
				{/key}
			</Card>
		</Control>
		{#if showMap && !page.state.selectedItinerary}
			{#each routingResponses as r, rI (rI)}
				{#await r then r}
					{#each r.itineraries as it, i (i)}
						<ItineraryGeoJson
							itinerary={it}
							id="{rI}-{i}"
							selected={false}
							selectItinerary={() => {
								onSelectItinerary(it);
							}}
							{level}
							{theme}
						/>
					{/each}
				{/await}
			{/each}
		{/if}
	{/if}

	{#if activeTab == 'connections' && page.state.selectedItinerary}
		<Control class="min-h-0 md:mb-2 md:flex">
			<Card class="w-[520px] bg-background rounded-lg  flex flex-col mb-2">
				<div class="w-full flex justify-between items-center shadow-md pl-1 mb-1">
					<div class="ml-2 flex items-baseline gap-2">
						<h2 class="text-base font-semibold">{t.journeyDetails}</h2>
						{#if page.state.selectedItinerary.legs.length > 0}
							{@const firstLeg = page.state.selectedItinerary.legs[0]}
							<span class="text-sm text-muted-foreground">
								{formatDate(new Date(firstLeg.startTime), firstLeg.from.tz)}
							</span>
						{/if}
					</div>
					<div class="flex items-center">
						<Button
							variant="ghost"
							size="icon"
							title={changedJourney ? t.changedJourneyNotUpdated : t.refreshItinerary}
							aria-label={changedJourney ? t.changedJourneyNotUpdated : t.refreshItinerary}
							disabled={refreshingItinerary ||
								(!page.state.tripId && !page.state.selectedItinerary.id)}
							onclick={() => refreshSelectedItinerary()}
						>
							<RefreshCw class={refreshingItinerary ? 'animate-spin' : ''} />
						</Button>
						<Button
							variant="ghost"
							size="icon"
							onclick={() => {
								history.back();
							}}
						>
							<X />
						</Button>
					</div>
				</div>
				<div
					class={'p-2 md:p-4 overflow-y-auto overflow-x-hidden min-h-0 ' +
						(showMap ? 'md:max-h-[60vh]' : '')}
				>
					{#if changedJourney}
						<p class="mb-2 text-sm text-muted-foreground">{t.changedJourneyNotUpdated}</p>
					{/if}
					<ConnectionDetail itinerary={page.state.selectedItinerary} />
				</div>
			</Card>
		</Control>
		{#if showMap}
			<ItineraryGeoJson itinerary={page.state.selectedItinerary} selected={true} {level} {theme} />
			<StopGeoJSON itinerary={page.state.selectedItinerary} {theme} />
		{/if}
	{/if}

	{#if activeTab == 'departures' && page.state.selectedStop}
		<Control class="min-h-0 md:mb-2">
			<Card class="w-[520px] md:max-h-[60vh] h-full bg-background rounded-lg flex flex-col mb-2">
				<div class="w-full flex justify-between items-center shadow-md pl-1 mb-1">
					<h2 class="ml-2 text-base font-semibold">
						{#if page.state.stopArriveBy}
							{t.arrivalsAt(stopNameFromResponse)}
						{:else}
							{t.departuresAt(stopNameFromResponse)}
						{/if}
						<StopCode
							code={boardStopCode}
							codes={page.state.exactRadius ? undefined : page.state.selectedStop.stopCodes}
							name={stopNameFromResponse}
							class="ml-1"
						/>
					</h2>
					<Button
						variant="ghost"
						onclick={() => {
							history.back();
						}}
					>
						<X />
					</Button>
				</div>
				<div class="p-2 md:p-4 overflow-y-auto overflow-x-hidden min-h-0 md:max-h-[60vh]">
					<!-- Each time a stop is chosen the board starts afresh, without any
					earlier or later pages. -->
					{#key page.state.selectedStop}
						<StopTimes
							stopId={page.state.selectedStop.stopId}
							time={page.state.selectedStop.time}
							bind:stop
							bind:stopMarker
							bind:stopNameFromResponse
							bind:stopCodeFromResponse
							arriveBy={page.state.stopArriveBy}
							exactRadius={page.state.exactRadius}
							groupCodes={page.state.selectedStop.stopCodes}
							modes={stopsTransitModes}
						/>
					{/key}
				</div>
			</Card>
		</Control>
	{/if}

	{#if activeTab == 'isochrones' && one.match}
		<Control class="min-h-0 md:mb-2 {isochronesOptions.status == 'DONE' ? 'hide' : ''}">
			<Card class="w-[520px] overflow-y-auto overflow-x-hidden bg-background rounded-lg">
				<IsochronesInfo options={isochronesOptions} />
			</Card>
		</Control>
	{/if}
{/snippet}
{#if dataLoaded}
	<Map
		bind:map
		bind:bounds
		bind:zoom
		bind:center
		bind:bearing
		class="h-dvh pt-2 overflow-clip"
		style={showMap ? style : undefined}
		shieldFill={theme === 'dark' ? 'hsl(0, 0%, 16%)' : 'hsl(0, 0%, 98%)'}
		shieldStroke={theme === 'dark' ? 'hsl(0, 0%, 30%)' : 'hsl(0, 0%, 75%)'}
		attribution={false}
	>
		{#if hasDebug}
			<Control position="top-right" class="text-right">
				<Debug {bounds} {level} {zoom} />
				<Button
					size="icon"
					variant={showRoutes ? 'default' : 'outline'}
					aria-label="Toggle routes overlay"
					onclick={() => {
						showRoutes = !showRoutes;
					}}
				>
					<Waypoints class="w-5 h-5" />
				</Button>
			</Control>
		{/if}

		<LevelSelect {bounds} {zoom} bind:level />

		{#if browser}
			{#if isSmallScreen.current}
				<Drawer class="relative z-10 h-full mt-3 flex flex-col" bind:showMap>
					{@render resultContent()}
				</Drawer>
			{:else}
				<div class="maplibregl-ctrl-top-left flex flex-col max-h-[97vh]">
					{@render resultContent()}
				</div>
			{/if}
		{/if}

		<div class="maplibregl-ctrl-{isSmallScreen.current ? 'top-left' : 'bottom-right'}">
			<div class="maplibregl-ctrl maplibregl-ctrl-attrib">
				<div class="maplibregl-ctrl-attrib-inner">
					&copy; <a href="http://www.openstreetmap.org/copyright" target="_blank">OpenStreetMap</a>
					{#if withHillshades}
						| <a href="https://mapterhorn.com/attribution" target="_blank">Mapterhorn</a>
					{/if}
					{#if dataAttributionLink}
						| <a href={dataAttributionLink} target="_blank">{t.timetableSources}</a>
					{/if}
				</div>
			</div>
		</div>

		{#if showMap}
			{#if activeTab != 'isochrones'}
				<Control position="top-right" class="w-fit float-right">
					{@const selectedColorMode = colorModeOptions.find((o) => o.value == colorMode)}
					<Select.Root type="single" bind:value={colorMode} items={colorModeOptions}>
						<Select.Trigger class="bg-background w-40 gap-2">
							{#if selectedColorMode}
								{@const Icon = selectedColorMode.icon}
								<Icon class="h-[1.2rem] w-[1.2rem]" />
								<span class="grow text-left">{selectedColorMode.label}</span>
							{/if}
						</Select.Trigger>
						<Select.Content align="end">
							{#each colorModeOptions as option (option.value)}
								{@const Icon = option.icon}
								<Select.Item value={option.value} label={option.label} class="gap-2">
									<Icon class="h-[1.2rem] w-[1.2rem]" />
									{option.label}
								</Select.Item>
							{/each}
						</Select.Content>
					</Select.Root>
				</Control>
				<Control position="top-right" class="w-fit float-right pb-4">
					<Button
						class={bearing === 0 ? 'hidden' : null}
						size="icon"
						title={t.resetToNorth}
						onclick={() => map!.resetNorth()}
					>
						<Compass class="w-5 h-5" />
					</Button>
					<Button size="icon" title={t.showMyLocation} onclick={() => getLocation()}>
						<LocateFixed class="w-5 h-5" />
					</Button>
					<Button
						size="icon"
						title={t.toggleHillshades}
						variant={withHillshades ? 'default' : 'outline'}
						onclick={() => (withHillshades = !withHillshades)}
					>
						<MountainSnow class="w-5 h-5" />
					</Button>
				</Control>
				{#if showRoutes}
					<Routes
						{map}
						{bounds}
						{zoom}
						shapesDebugEnabled={serverConfig?.shapesDebugEnabled === true}
					/>
				{/if}
				<Rentals
					{map}
					{bounds}
					{zoom}
					{theme}
					isSmallScreen={isSmallScreen.current}
					debug={hasDebug}
				/>
			{/if}

			{#if colorMode === 'stops'}
				<StopsView {map} {bounds} {zoom} {level} {theme} />
			{/if}
			<RailViz
				{map}
				{bounds}
				{zoom}
				colorMode={colorMode === 'rt' || colorMode === 'route' || colorMode === 'mode'
					? colorMode
					: 'none'}
			/>
			<Isochrones
				{map}
				{isochronesData}
				streetModes={arriveBy ? preTransitModes : postTransitModes}
				wheelchair={pedestrianProfile === 'WHEELCHAIR'}
				maxAllTime={arriveBy ? maxPreTransitTime : maxPostTransitTime}
				{maxTravelTime}
				active={activeTab == 'isochrones'}
				options={isochronesOptions}
			/>

			<Popup trigger="contextmenu" children={contextMenu} />

			{#if map && openTripLeg}
				<TripPositionMarker {map} leg={openTripLeg} />
			{:else if map && activeTab == 'connections' && !openTripId && page.state.selectedItinerary}
				{#each page.state.selectedItinerary.legs as leg, i (i)}
					{#if isTransitLeg(leg)}
						<TripPositionMarker {map} {leg} withEstimate={false} />
					{/if}
				{/each}
			{/if}

			{#if from && activeTab == 'connections'}
				<Marker
					color="green"
					draggable={true}
					{level}
					bind:location={from}
					bind:marker={fromMarker}
				/>
			{/if}

			{#if stop && activeTab == 'departures'}
				<Marker
					color="black"
					draggable={false}
					{level}
					bind:location={stop}
					bind:marker={stopMarker}
				/>
			{/if}

			{#if to && activeTab == 'connections'}
				<Marker color="red" draggable={true} {level} bind:location={to} bind:marker={toMarker} />
			{/if}

			{#if one && activeTab == 'isochrones'}
				<Marker
					color="yellow"
					draggable={true}
					{level}
					bind:location={one}
					bind:marker={oneMarker}
				/>
			{/if}
		{/if}
	</Map>
{/if}
