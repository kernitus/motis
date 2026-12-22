<script lang="ts">
	import {
		type Mode,
		type StopTime,
		stoptimes,
		type StoptimesError,
		type StoptimesResponse
	} from '@motis-project/motis-client';
	import { LoaderCircle, ArrowRight, CircleX } from '@lucide/svelte';
	import ErrorMessage from '$lib/ErrorMessage.svelte';
	import Time from '$lib/Time.svelte';
	import DaySeparator from '$lib/DaySeparator.svelte';
	import { PagedEntries } from '$lib/PagedEntries.svelte';
	import Route from '$lib/Route.svelte';
	import { language, t } from '$lib/i18n/translation';
	import type { RequestResult } from '@hey-api/client-fetch';
	import { isRealtime } from '$lib/timeOffset';
	import { onClickTrip } from '$lib/utils';
	import { normalizedContains } from '$lib/normalizedContains';
	import { getModeLabel } from './map/getModeLabel';
	import { posToLocation } from './Location';
	import { vehiclePositionRefreshInterval } from './vehicleClock';
	import type { Location } from './Location';
	import * as maplibregl from 'maplibre-gl';
	import Alerts from './Alerts.svelte';
	import StaleNote from './StaleNote.svelte';
	import { timeoutSignal } from './timeoutSignal';
	import StopCode from './StopCode.svelte';

	let {
		stopId,
		time: queryTime,
		stopNameFromResponse = $bindable(),
		stopCodeFromResponse = $bindable(),
		stop = $bindable(),
		stopMarker = $bindable(),
		arriveBy,
		modes,
		exactRadius = false,
		groupCodes
	}: {
		stopId: string;
		// Without a time the board starts from now.
		time?: Date;
		arriveBy?: boolean;
		stopNameFromResponse: string;
		// The number the board's heading names: the pole's on an exact board,
		// otherwise the one every row's stop shares, if they share one and the
		// stop is not known to group several numbers.
		stopCodeFromResponse?: { stopId: string; exact: boolean; code?: string };
		stop: Location | undefined;
		stopMarker: maplibregl.Marker | undefined;
		modes: Mode[];
		// only show the events of this exact stop (no parent / child / equivalent stops)
		exactRadius?: boolean;
		// The numbers of the poles a stop groups, if known.
		groupCodes?: string[];
	} = $props();

	let query = $derived({
		stopId,
		time: queryTime?.toISOString(),
		arriveBy,
		mode: modes,
		// Only this pole, without the stops of the same name nearby.
		...(exactRadius ? { exactRadius: true, radius: 0 } : {}),
		n: 10,
		language: [language]
	});
	type Page = StoptimesResponse | Promise<StoptimesResponse>;
	// A page still loading is a promise. Once it arrives it is put in its place
	// as the page itself, as is a page from a refresh, and {#await} shows that
	// at once without its loading state. Raw state keeps pages plain objects, so
	// the list is replaced rather than changed in place.
	let responses = $state.raw<Page[]>([]);
	// Pages that could not be loaded and show their error instead.
	const failed = new WeakSet<Promise<StoptimesResponse>>();
	// Counts each change to which pages are shown, so that a refresh started
	// before one of them is dropped.
	let generation = 0;
	// With an earlier page shown the user is looking back, so refreshing waits
	// until the board is opened again or asks for another stop or time.
	let earlierLoaded = false;
	// How many rows a board following the clock asks for once "later" has added
	// to it. Only pages loaded with "later" add to it: the server returns more
	// rows than asked when several leave in the same minute as the last, and
	// counting those would make the board grow by itself.
	let followedRows: number | undefined = undefined;
	// When an answer last arrived. Once refreshing has failed for three
	// intervals the board says how old its rows are.
	const staleAfter = 3 * vehiclePositionRefreshInterval;
	let lastAnswer: number | undefined = undefined;
	let staleSince = $state<number>();
	const answered = () => {
		lastAnswer = Date.now();
		staleSince = undefined;
	};
	const unanswered = () => {
		if (lastAnswer !== undefined && Date.now() - lastAnswer >= staleAfter) staleSince = lastAnswer;
	};
	const showPages = (pages: Page[]) => {
		generation++;
		responses = pages;
	};
	const track = (page: Promise<StoptimesResponse>) => {
		page.then(
			(data) => {
				answered();
				if (responses.includes(page)) responses = responses.map((p) => (p === page ? data : p));
			},
			() => failed.add(page)
		);
		return page;
	};
	$effect(() => {
		earlierLoaded = false;
		followedRows = undefined;
		lastAnswer = undefined;
		staleSince = undefined;
		showPages([track(throwOnError(stoptimes({ query })))]);
	});
	const loadPage = (pageCursor: string) => {
		generation++;
		return track(throwOnError(stoptimes({ query: { ...query, pageCursor } })));
	};

	// A refresh still unanswered after this long has failed. It is shorter than
	// the refresh interval, so that the next interval asks again and a stalled
	// server makes the rows stale as soon as a failing one does.
	const refreshTimeout = 8_000;

	const fetchPage = async (pageQuery: typeof query & { pageCursor?: string }) => {
		const { data, error } = await stoptimes({
			query: pageQuery,
			signal: timeoutSignal(refreshTimeout)
		});
		if (error || !data) throw error;
		return data;
	};

	// The board keeps the rows it shows until the new ones are there, so it
	// does not flicker or lose its place. A failed refresh leaves the rows as
	// they are and the next one tries again. The stop is the same, so unlike a
	// new search a refresh leaves the stop marker and the map where they are.
	let refreshing = false;
	// Svelte's {#await} keeps a failed page's error in the place where the page
	// would go, so a page that replaces a failed one needs a block of its own.
	let recoveries = $state(0);
	const refresh = async () => {
		if (document.hidden || earlierLoaded) return;
		if (refreshing) {
			// The rows age while a refresh is still on its way.
			unanswered();
			return;
		}
		const shown = responses;
		// A page asked for with "later" and still on its way would be lost.
		if (shown.length > 1 && shown.some((p) => p instanceof Promise && !failed.has(p))) return;
		// The pages that arrived, from the first up to any that failed.
		const end = shown.findIndex((p) => p instanceof Promise);
		const loaded = (end === -1 ? shown : shown.slice(0, end)) as StoptimesResponse[];
		refreshing = true;
		const started = generation;
		let count: number | undefined = undefined;
		try {
			let fresh: StoptimesResponse[];
			if (loaded.length === 0) {
				// Nothing has arrived yet, so this is the first answer for the stop,
				// which names it and places its marker.
				fresh = [await throwOnError(stoptimes({ query }))];
			} else if (!queryTime) {
				// From now on, in one page, so that rows loaded with "later" stay.
				count =
					(followedRows ?? query.n) + loaded.slice(1).reduce((n, p) => n + p.stopTimes.length, 0);
				fresh = [await fetchPage({ ...query, n: count })];
			} else {
				// At a fixed time each page is asked for again where it began.
				fresh = await Promise.all(
					loaded.map((_, i) =>
						fetchPage(i === 0 ? query : { ...query, pageCursor: loaded[i - 1].nextPageCursor })
					)
				);
			}
			answered();
			if (started === generation) {
				if (loaded.length === 0) recoveries++;
				if (count !== undefined) followedRows = count;
				showPages(fresh);
			}
		} catch (e) {
			console.log(e);
			unanswered();
		} finally {
			refreshing = false;
		}
	};
	$effect(() => {
		const timer = window.setInterval(refresh, vehiclePositionRefreshInterval);
		document.addEventListener('visibilitychange', refresh);
		return () => {
			window.clearInterval(timer);
			document.removeEventListener('visibilitychange', refresh);
		};
	});

	// A board that is not exact also lists the stops of the same name nearby,
	// and the heading names a number only if all the rows' stops share it. An
	// exact board names its stop's number, though a station's board also lists
	// its platforms. A row names its own stop's number where the heading does
	// not name the same one. A group known to have several numbers is named by
	// all of them, so that its board never passes for that of one of its poles
	// when the rows loaded happen to leave from that pole alone.
	let placeStopCode = $state<string>();
	const namedByGroup = $derived(!exactRadius && (groupCodes?.length ?? 0) > 1);
	const sharedRowCode = $derived.by(() => {
		const codes = new Set(
			responses.flatMap((r) =>
				r instanceof Promise ? [] : r.stopTimes.map((s) => s.place.stopCode ?? '')
			)
		);
		const [only] = codes;
		return codes.size === 1 && only ? only : undefined;
	});
	const headingCode = $derived(
		exactRadius ? placeStopCode : namedByGroup ? undefined : sharedRowCode
	);
	$effect(() => {
		// Until rows arrive the number named before stays, so that loading the
		// same stop again does not take it away for a moment.
		if (responses.every((r) => r instanceof Promise)) return;
		stopCodeFromResponse = { stopId, exact: exactRadius, code: headingCode };
	});

	const pages = new PagedEntries(
		() => responses,
		(r: StoptimesResponse) => r.stopTimes
	);

	const scheduledTimestampOf = (stopTime: StopTime) =>
		arriveBy ? stopTime.place.scheduledArrival! : stopTime.place.scheduledDeparture!;

	const throwOnError = (promise: RequestResult<StoptimesResponse, StoptimesError, false>) =>
		promise.then((response) => {
			if (response.error) {
				console.log(response.error);
				throw { error: response.error.error, status: response.response.status };
			}
			stopNameFromResponse = response.data?.place?.name || '';
			placeStopCode = response.data?.place?.stopCode;
			let placeFromResponse = response.data?.place;
			stop = posToLocation(
				maplibregl.LngLat.convert([placeFromResponse.lon, placeFromResponse.lat])
			);
			stopMarker?.setLngLat(stop.match!);
			return response.data!;
		});
</script>

<StaleNote since={staleSince} class="px-3" />
{#each responses as r, rI (`${recoveries}-${rI}`)}
	{#await r}
		<div class="flex items-center justify-center">
			<LoaderCircle
				class="animate-spin w-20 h-20 my-60
				"
			/>
		</div>
	{:then r}
		{#if rI === 0 && r.previousPageCursor.length}
			<div class="col-span-full flex justify-center items-center border-b pb-4">
				<button
					onclick={() => {
						earlierLoaded = true;
						responses = [loadPage(r.previousPageCursor), ...responses];
					}}
					class="px-2 py-1 bg-blue-600 hover:!bg-blue-700 text-white font-bold text-sm border rounded-lg text-nowrap"
				>
					{t.earlier}
				</button>
			</div>
		{/if}
		{#each r.stopTimes as stopTime, i (i)}
			{@const timestamp = arriveBy ? stopTime.place.arrival! : stopTime.place.departure!}
			{@const scheduledTimestamp = scheduledTimestampOf(stopTime)}
			{@const vehiclePosition = stopTime.tripCancelled ? undefined : stopTime.vehiclePosition}
			{@const realtime = isRealtime(
				arriveBy ? stopTime.place.arrivalTimestampReason : stopTime.place.departureTimestampReason,
				stopTime.realTime,
				timestamp,
				scheduledTimestamp
			)}
			{@const previous = pages.previous(r, rI, i)}
			<DaySeparator
				class="px-3 pt-3"
				previous={previous ? scheduledTimestampOf(previous) : (queryTime ?? new Date())}
				timestamp={scheduledTimestamp}
				timeZone={stopTime.place.tz}
			/>

			<div
				class="gap-y-2 p-3 w-full text-base grid grid-cols-[auto_1fr] border-b duration-500 ease-out transition-all"
			>
				<div class="flex flex-col w-24">
					<Time
						variant="schedule"
						timeZone={stopTime.place.tz}
						isRealtime={realtime}
						{timestamp}
						{scheduledTimestamp}
						{vehiclePosition}
					/>
					<Time
						variant="realtime"
						timeZone={stopTime.place.tz}
						isRealtime={realtime}
						{timestamp}
						{scheduledTimestamp}
					/>
				</div>
				<div class="flex-col text-base">
					<div class="flex justify-between">
						<Route class="text-ellipsis mb-2" l={stopTime} {onClickTrip} />
						{#if stopTime.place.stopCode !== headingCode}
							<StopCode
								code={stopTime.place.stopCode}
								name={stopTime.place.name}
								class="ml-auto mt-1.5 h-fit"
							/>
						{/if}
						{#if stopTime.place.track}
							{@const fullName =
								(getModeLabel(stopTime.mode) == 'Track' ? t.track : t.platform) +
								' ' +
								stopTime.place.track}
							<span
								class="text-nowrap ml-3 h-fit px-1 text-base border font-semibold rounded-lg"
								title={fullName}
								aria-label={fullName}
							>
								{getModeLabel(stopTime.mode) == 'Track' ? t.trackAbr : t.platformAbr}
								{stopTime.place.track}
							</span>
						{/if}
					</div>
					<div class="flex items-center justify-between">
						<div class="flex items-center gap-3">
							<ArrowRight class="shrink-0 stroke-muted-foreground h-4 w-4" />
							<span class="leading-none">
								{stopTime.headsign}
								{#if !stopTime.headsign}
									{stopTime.tripTo.name}
								{:else if !normalizedContains(stopTime.headsign, stopTime.tripTo.name)}
									<span class="stroke-muted-foreground">({stopTime.tripTo.name})</span>
								{/if}
							</span>
						</div>
						<Alerts tz={stopTime.place.tz} alerts={stopTime.place.alerts} />
					</div>
				</div>
				{#if stopTime.pickupDropoffType == 'NOT_ALLOWED'}
					<div class="flex ml-28 items-center col-span-full text-destructive text-sm">
						<CircleX class="stroke-destructive h-4 w-4" />
						<span class="ml-1 leading-none">
							{stopTime.tripCancelled
								? t.tripCancelled
								: stopTime.cancelled
									? t.stopCancelled
									: arriveBy
										? t.outDisallowed
										: t.inDisallowed}
						</span>
					</div>
				{/if}
			</div>
		{/each}
		{#if !r.stopTimes.length}
			<div class="col-span-full w-full flex items-center justify-center">
				<ErrorMessage message={t.noItinerariesFound} status={204} />
			</div>
		{/if}

		{#if rI === responses.length - 1 && r.nextPageCursor.length}
			<div class="col-span-full flex mt-4 justify-center items-center">
				<button
					onclick={() => {
						responses = [...responses, loadPage(r.nextPageCursor)];
					}}
					class="px-2 py-1 bg-blue-600 hover:!bg-blue-700 text-white text-sm font-bold border rounded-lg text-nowrap"
				>
					{t.later}
				</button>
			</div>
		{/if}
	{:catch e}
		<div class="col-span-full w-full flex items-center justify-center">
			<ErrorMessage message={e.error} status={e.status} />
		</div>
	{/await}
{/each}
