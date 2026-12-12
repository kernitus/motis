<script lang="ts">
	import {
		ArrowUpDown,
		ChevronFirst,
		ChevronLast,
		ChevronLeft,
		ChevronRight,
		CircleX,
		LoaderCircle,
		Radio,
		X
	} from '@lucide/svelte';
	import { page } from '$app/state';
	import { Button } from '$lib/components/ui/button';
	import * as Select from '$lib/components/ui/select';
	import DaySeparator from '$lib/DaySeparator.svelte';
	import { t } from '$lib/i18n/translation';
	import Route from '$lib/Route.svelte';
	import StopCode from '$lib/StopCode.svelte';
	import Time from '$lib/Time.svelte';
	import { formatDate, formatTime } from '$lib/toDateTime';
	import { currentMinute } from '$lib/minuteClock';
	import { onClickStop, onClickTrip } from '$lib/utils';
	import { routeBorderColor } from '$lib/modeStyle';
	import {
		cachedTimetable,
		chosenRoute,
		loadTimetable,
		routeBadge,
		TimetableError,
		type RouteHeader,
		type RouteTimetable
	} from './api';
	import { showRoute, type TimetableView } from './navigation';
	import {
		addDays,
		daysBetween,
		findNextRun,
		isSaneServiceDate,
		nearestRunIndex,
		needsYesterday,
		nextRunAround,
		runDeparture,
		runsOf,
		serviceSearchDays,
		stepRun,
		type LoadDay
	} from './runs';

	let {
		view,
		onClose,
		routeName = $bindable()
	}: {
		// The route, direction, service day and run shown, as in the page state.
		view: TimetableView;
		onClose: () => void;
		// For the page title, once the route is known.
		routeName?: string;
	} = $props();

	// Today's runs, which offer the route's directions to choose from before
	// its runs are shown.
	let today = $state.raw<RouteTimetable>();
	const load: LoadDay = (date) =>
		!date && today ? Promise.resolve(today) : loadTimetable(view.routeId, date);
	const choosing = $derived(view.direction === undefined);
	const direction = $derived(view.direction ?? 0);
	const timetable = $derived(view.date ? cachedTimetable(view.routeId, view.date) : undefined);
	// The route as last loaded, which the header keeps showing while another
	// day loads.
	let known = $state.raw<RouteTimetable>();
	$effect(() => {
		if (timetable) known = timetable;
	});
	// Before anything has loaded, the route as the search found it.
	const header = $derived<RouteHeader | undefined>(known ?? chosenRoute(view.routeId));
	$effect(() => {
		routeName = header ? header.shortName || header.longName : undefined;
	});
	const directions = $derived(known?.directions ?? []);
	const runs = $derived(timetable ? runsOf(timetable, direction) : []);
	const runIndex = $derived(view.tripId ? runs.findIndex((r) => r.tripId === view.tripId) : -1);
	const run = $derived(runIndex === -1 ? undefined : runs[runIndex]);
	const stops = $derived(run && timetable ? timetable.patterns[run.pattern].stops : []);
	const tz = $derived(timetable?.tz);
	const departure = $derived(run ? runDeparture(run) : undefined);

	// Whether this view is still the one shown, after waiting for a request.
	const stillShown = (shown: TimetableView) => page.state.timetable === shown;

	const show = (changes: Partial<TimetableView>) => {
		notice = undefined;
		retry = undefined;
		showRoute({ ...view, ...changes }, true);
	};

	// Opening the route: the service day and run are found once, and are in the
	// URL from then on.
	let loadError = $state<TimetableError>();
	let noServiceAhead = $state(false);
	let attempts = $state(0);
	// A route with one direction has nothing to choose and shows its runs.
	const offerDirections = async (shown: TimetableView) => {
		loadError = undefined;
		try {
			const day = today ?? (await load());
			if (!stillShown(shown)) return;
			today = day;
			known = day;
			if (day.directions.length <= 1) showRoute({ ...shown, direction: 0 }, true);
		} catch (e) {
			console.log(e);
			if (stillShown(shown)) {
				loadError = e instanceof TimetableError ? e : new TimetableError(String(e), undefined);
			}
		}
	};
	const choose = (i: number) => showRoute({ ...view, direction: i, fromChooser: true }, false);
	// Yesterday's runs, for each direction's next departure in the list, as a
	// run leaving after midnight can belong to yesterday. Loaded only when a
	// direction needs it; null if it could not be loaded, which leaves today's.
	let yesterday = $state.raw<RouteTimetable | null>();
	const yesterdayNeeded = $derived(
		choosing &&
			!!today &&
			today.directions.some((_, i) => needsYesterday(today!, i, $currentMinute))
	);
	$effect(() => {
		if (!yesterdayNeeded || !today || yesterday !== undefined) return;
		const day = today;
		load(addDays(day.date, -1)).then(
			(loaded) => {
				if (today === day) yesterday = loaded;
			},
			(e) => {
				console.log(e);
				if (today === day) yesterday = null;
			}
		);
	});
	// The next departure in a direction, once the days it may be on are there.
	const nextDeparture = (i: number): number | undefined => {
		if (!today) return undefined;
		if (yesterday === undefined && needsYesterday(today, i, $currentMinute)) return undefined;
		const next = nextRunAround(today, yesterday ?? undefined, i, $currentMinute);
		return next && runDeparture(runsOf(next.timetable, i)[next.run]);
	};

	const resolve = async (shown: TimetableView) => {
		loadError = undefined;
		try {
			if (!shown.date) {
				const found = await findNextRun(load, shown.direction ?? 0, Date.now());
				if (!stillShown(shown)) return;
				const runs = runsOf(found.timetable, shown.direction ?? 0);
				noServiceAhead = found.run === undefined;
				showRoute(
					{
						...shown,
						direction: shown.direction ?? 0,
						date: found.timetable.date,
						tripId: found.run === undefined ? undefined : runs[found.run].tripId
					},
					true
				);
				return;
			}
			const day = await load(shown.date);
			// A run that is not on the day, as from an old link, gives way to the
			// day's first.
			const dayRuns = runsOf(day, shown.direction ?? 0);
			if (shown.tripId && !dayRuns.some((r) => r.tripId === shown.tripId) && stillShown(shown)) {
				showRoute({ ...shown, tripId: dayRuns[0]?.tripId }, true);
			}
		} catch (e) {
			console.log(e);
			if (stillShown(shown)) {
				loadError = e instanceof TimetableError ? e : new TimetableError(String(e), undefined);
			}
		}
	};
	$effect(() => {
		void attempts;
		const shown = view;
		if (shown.direction === undefined) {
			void offerDirections(shown);
			return;
		}
		if (shown.date && cachedTimetable(shown.routeId, shown.date) && (!shown.tripId || run)) return;
		void resolve(shown);
	});
	$effect(() => {
		if (view.tripId) noServiceAhead = false;
	});

	// Stepping, reversing and choosing a day keep the run shown until the next
	// one is there, with progress on the control that was used.
	type Action = 'first' | 'previous' | 'next' | 'last' | 'date';
	let pending = $state<Action>();
	let notice = $state<string>();
	let retry = $state<() => void>();
	let actions = 0;
	// Drops an action still waiting, as another one has taken its place.
	const supersede = () => {
		actions++;
		pending = undefined;
	};
	const act = async (action: Action, work: (shown: TimetableView) => Promise<void>) => {
		const generation = ++actions;
		const shown = view;
		pending = action;
		notice = undefined;
		retry = undefined;
		try {
			await work(shown);
		} catch (e) {
			console.log(e);
			if (generation === actions && stillShown(shown)) {
				notice = t.timetable.dayLoadFailed;
				retry = () => act(action, work);
			}
		} finally {
			if (generation === actions) pending = undefined;
		}
	};

	const step = (delta: 1 | -1) =>
		act(delta === 1 ? 'next' : 'previous', async (shown) => {
			if (!timetable) return;
			const found = await stepRun(
				load,
				{ timetable, run: run ? runIndex : undefined },
				direction,
				delta
			);
			if (!stillShown(shown)) return;
			if (!found) {
				notice =
					delta === 1
						? t.timetable.noLaterService(serviceSearchDays)
						: t.timetable.noEarlierService(serviceSearchDays);
				return;
			}
			show({
				date: found.timetable.date,
				tripId: runsOf(found.timetable, direction)[found.run].tripId
			});
		});

	// The day asked for in the date field, while it loads.
	let requestedDate: string | undefined = undefined;
	const jumpTo = (date: string) =>
		act('date', async (shown) => {
			const day = await load(date);
			if (!stillShown(shown)) return;
			const dayRuns = runsOf(day, direction);
			// The run at about the same time of day, or else the day's first.
			const nearest =
				departure !== undefined && view.date
					? nearestRunIndex(dayRuns, departure + daysBetween(view.date, date) * 86_400_000)
					: 0;
			show({ date, tripId: dayRuns[nearest ?? 0]?.tripId });
		});

	// A date being typed passes through dates such as the year 0002, so a date
	// typed in the field is read once it is left or Enter is pressed. A day
	// picked from the browser's calendar, opened by pointer or touch, is read
	// at once. A date far from
	// today, or one that does not load, gives way to the day shown.
	let typingDate = false;
	const commitDate = (input: HTMLInputElement) => {
		typingDate = false;
		const shownDate = (timetable ?? known)?.date ?? '';
		const value = input.value;
		if (value === shownDate || value === requestedDate) return;
		if (!isSaneServiceDate(value, Date.now())) {
			input.value = shownDate;
			return;
		}
		requestedDate = value;
		void jumpTo(value).then(() => {
			requestedDate = undefined;
			input.value = (timetable ?? known)?.date ?? '';
		});
	};

	// The other direction shows its run nearest in time to the one shown.
	const reverseTo = (target: number) => {
		if (!timetable) return;
		const targetRuns = runsOf(timetable, target);
		const nearest = nearestRunIndex(targetRuns, departure ?? Date.now());
		supersede();
		show({
			direction: target,
			tripId: nearest === undefined ? undefined : targetRuns[nearest].tripId
		});
	};

	const directionLabel = (d: { from: string; to: string }) => `${d.from} → ${d.to}`;
	// The service day at noon, which is that day in any time zone in use, for
	// the first stop's day separator.
	const serviceDay = $derived(timetable ? `${timetable.date}T12:00:00Z` : undefined);
	const serviceDateLabel = $derived(
		timetable ? formatDate(new Date(`${timetable.date}T12:00:00Z`), 'UTC') : ''
	);
</script>

{#snippet stepButton(action: Action, label: string, Icon: typeof ChevronFirst, disabled: boolean)}
	<Button
		variant="ghost"
		size="icon"
		class="shrink-0"
		title={label}
		aria-label={label}
		aria-busy={pending === action}
		{disabled}
		onclick={() => {
			if (action === 'first') {
				supersede();
				show({ tripId: runs[0].tripId });
			} else if (action === 'last') {
				supersede();
				show({ tripId: runs[runs.length - 1].tripId });
			} else {
				step(action === 'next' ? 1 : -1);
			}
		}}
	>
		{#if pending === action}
			<LoaderCircle class="motion-safe:animate-spin" aria-hidden="true" />
		{:else}
			<Icon aria-hidden="true" />
		{/if}
	</Button>
{/snippet}

<div class="flex min-h-0 flex-1 flex-col">
	<div class="shrink-0 px-3 pb-2 pt-2 shadow-md">
		<div class="flex items-start gap-2">
			<div class="flex min-w-0 flex-1 flex-wrap items-center gap-x-2 gap-y-1">
				{#if header}
					<Route class="shrink-0" l={routeBadge(header)} />
					<div class="min-w-0 flex-1">
						<h2 class="truncate text-base font-semibold leading-tight" title={header.longName}>
							{header.longName || header.shortName}
						</h2>
						{#if header.agencyName}
							<p class="truncate text-sm text-muted-foreground">{header.agencyName}</p>
						{/if}
					</div>
				{/if}
			</div>
			<Button
				variant="ghost"
				size="icon"
				class="shrink-0"
				title={t.timetable.backToSearch}
				aria-label={t.timetable.backToSearch}
				onclick={onClose}
			>
				<X />
			</Button>
		</div>
		{#if known && !choosing && directions[direction]}
			{@const shownDirection = directions[direction]}
			<div class="mt-1 flex items-center gap-2">
				<p class="min-w-0 flex-1 break-words text-sm font-medium">
					{directionLabel(shownDirection)}
				</p>
				{#if directions.length === 1}
					<!-- Not disabled, so that its explanation shows on hover and focus. -->
					<Button
						variant="outline"
						size="icon"
						class="shrink-0 cursor-not-allowed opacity-50"
						title={t.timetable.oneDirection}
						aria-label={t.timetable.oneDirection}
						aria-disabled="true"
					>
						<ArrowUpDown aria-hidden="true" />
					</Button>
				{:else if directions.length === 2}
					<Button
						variant="outline"
						size="icon"
						class="shrink-0"
						title={t.timetable.reverse}
						aria-label={t.timetable.reverse}
						disabled={!timetable}
						onclick={() => reverseTo(1 - direction)}
					>
						<ArrowUpDown aria-hidden="true" />
					</Button>
				{:else}
					<Select.Root
						type="single"
						value={String(direction)}
						onValueChange={(v) => reverseTo(Number(v))}
						items={directions.map((d, i) => ({ value: String(i), label: directionLabel(d) }))}
					>
						<Select.Trigger
							class="w-auto shrink-0 gap-1 px-2"
							title={t.timetable.chooseDirection}
							aria-label={t.timetable.chooseDirection}
							disabled={!timetable}
						>
							<ArrowUpDown class="size-4" aria-hidden="true" />
						</Select.Trigger>
						<Select.Content align="end" class="max-w-[90vw]">
							{#each directions as d, i (i)}
								<Select.Item value={String(i)} label={directionLabel(d)}>
									<span class="flex min-w-0 flex-col">
										<span class="whitespace-normal">{directionLabel(d)}</span>
										{#if d.headsign && d.headsign !== d.to}
											<span class="text-xs text-muted-foreground">{d.headsign}</span>
										{/if}
									</span>
								</Select.Item>
							{/each}
						</Select.Content>
					</Select.Root>
				{/if}
			</div>
		{/if}
	</div>

	<div class="min-h-0 flex-1 overflow-y-auto overflow-x-hidden px-3 py-2">
		{#if choosing && today}
			<h3 class="mb-1 text-sm text-muted-foreground">{t.timetable.chooseDirection}</h3>
			<ul class="-mx-2">
				{#each today.directions as d, i (i)}
					{@const next = nextDeparture(i)}
					<li>
						<button
							type="button"
							class="flex w-full cursor-pointer items-center gap-3 rounded-sm px-2 py-2.5 text-left text-sm hover:bg-accent focus-visible:outline-none focus-visible:ring-1 focus-visible:ring-inset focus-visible:ring-ring"
							onclick={() => choose(i)}
						>
							<span class="flex min-w-0 flex-1 flex-col">
								<span class="break-words font-medium">{directionLabel(d)}</span>
								{#if d.headsign && d.headsign !== d.to}
									<span class="text-muted-foreground">{d.headsign}</span>
								{/if}
							</span>
							{#if next !== undefined}
								<span class="shrink-0 text-muted-foreground tabular-nums">
									{t.timetable.nextDeparture(formatTime(new Date(next), today.tz))}
								</span>
							{/if}
						</button>
					</li>
				{/each}
			</ul>
		{:else if loadError && !(choosing ? today : timetable)}
			<div class="flex flex-col items-start gap-2 py-6 text-sm" role="alert">
				<p>
					{loadError.status === 404 ? t.timetable.routeNotFound : t.timetable.loadFailed}
				</p>
				<Button variant="outline" size="sm" onclick={() => attempts++}>
					{t.timetable.retry}
				</Button>
			</div>
		{:else if choosing || !timetable}
			<p class="flex items-center gap-2 py-6 text-sm text-muted-foreground" role="status">
				<LoaderCircle class="size-4 motion-safe:animate-spin" aria-hidden="true" />
				{t.timetable.loading}
			</p>
		{:else if !run}
			<div class="py-6 text-sm text-muted-foreground" role="status">
				<p>{t.timetable.noServiceOnDate(serviceDateLabel)}</p>
				{#if noServiceAhead}
					<p>{t.timetable.noServiceAhead(serviceSearchDays)}</p>
				{/if}
			</div>
		{:else}
			<div class="mb-2 flex flex-wrap items-center justify-between gap-2">
				<p class="text-sm text-muted-foreground">
					{t.timetable.scheduledTimes} · {t.timetable.runPosition(runIndex + 1, runs.length)}
				</p>
				<Button variant="outline" size="sm" onclick={() => onClickTrip(run.tripId)}>
					<Radio aria-hidden="true" />
					{t.timetable.liveTrip}
				</Button>
			</div>
			<ol class="grid gap-2 border-l-4 pl-3" style={routeBorderColor(routeBadge(timetable))}>
				<!-- Boarding and alighting notices only at intermediate stops: the
				timetable's values at a run's ends are not reliable. -->
				{#each stops as stop, i (i)}
					{@const times = run.stopTimes[i]}
					{@const time = times.departure ?? times.arrival!}
					{@const previous = i === 0 ? serviceDay : (run.stopTimes[i - 1].departure ?? undefined)}
					{@const intermediate = i !== 0 && i !== stops.length - 1}
					{@const noPickup = intermediate && stop.pickupType === 'NOT_ALLOWED'}
					{@const noDropoff = intermediate && stop.dropoffType === 'NOT_ALLOWED'}
					<li>
						<DaySeparator class="mb-1" {previous} timestamp={time} timeZone={tz} />
						<div class="flex w-full items-baseline">
							<div class="w-16 shrink-0 tabular-nums">
								{#if times.arrival && times.departure}
									<span class="block text-xs text-muted-foreground">
										<span class="sr-only">{t.arrival}</span>
										{formatTime(new Date(times.arrival), tz)}
									</span>
								{/if}
								<Time
									variant="schedule"
									timeZone={tz}
									isRealtime={false}
									timestamp={time}
									scheduledTimestamp={time}
								/>
							</div>
							<div class="min-w-0 flex-1">
								{#if stop.stopId}
									<!-- A block, so that the stop number follows the last word of a
									name that wraps. -->
									<Button
										class="block h-auto min-w-0 p-0 text-left text-[length:inherit] leading-snug text-wrap"
										variant="link"
										onclick={() => onClickStop(stop.name, stop.stopId!, new Date(time))}
									>
										{stop.name}<StopCode code={stop.stopCode} name={stop.name} class="ml-1.5" />
									</Button>
								{:else}
									{stop.name}
								{/if}
								{#if noPickup || noDropoff}
									<div class="mt-1 flex items-center text-sm text-destructive">
										<CircleX class="size-4 stroke-destructive" aria-hidden="true" />
										<span class="ml-1 leading-none">
											{noPickup && noDropoff
												? t.inOutDisallowed
												: noPickup
													? t.inDisallowed
													: t.outDisallowed}
										</span>
									</div>
								{/if}
							</div>
						</div>
					</li>
				{/each}
			</ol>
		{/if}
	</div>

	<div class={choosing ? 'hidden' : 'shrink-0 border-t px-2 pb-2 pt-1'}>
		{#if notice}
			<p class="flex flex-wrap items-center gap-2 px-1 py-1 text-sm" role="status">
				{notice}
				{#if retry}
					<Button variant="outline" size="sm" onclick={retry}>{t.timetable.retry}</Button>
				{/if}
			</p>
		{/if}
		<div class="flex items-center justify-between gap-1">
			<div class="flex">
				{@render stepButton('first', t.timetable.firstRun, ChevronFirst, !run || runIndex === 0)}
				{@render stepButton('previous', t.timetable.previousRun, ChevronLeft, !timetable)}
			</div>
			<div class="flex min-w-0 flex-col items-center">
				<span class="text-lg font-semibold leading-tight tabular-nums">
					{departure !== undefined ? formatTime(new Date(departure), tz) : '–'}
				</span>
				<span class="relative flex items-center gap-1">
					<input
						type="date"
						class="h-7 rounded-md border border-input bg-transparent px-1 text-xs focus-visible:outline-none focus-visible:ring-1 focus-visible:ring-ring disabled:opacity-50"
						title={t.timetable.serviceDate}
						aria-label={t.timetable.serviceDate}
						value={(timetable ?? known)?.date ?? ''}
						disabled={!known}
						onchange={(e) => {
							if (!typingDate) commitDate(e.currentTarget);
						}}
						onblur={(e) => commitDate(e.currentTarget)}
						onkeydown={(e) => {
							if (e.key === 'Enter') commitDate(e.currentTarget);
							else typingDate = true;
						}}
						onpointerdown={() => (typingDate = false)}
					/>
					{#if pending === 'date'}
						<LoaderCircle
							class="absolute -right-5 size-4 motion-safe:animate-spin"
							aria-label={t.timetable.loading}
						/>
					{/if}
				</span>
			</div>
			<div class="flex">
				{@render stepButton('next', t.timetable.nextRun, ChevronRight, !timetable)}
				{@render stepButton(
					'last',
					t.timetable.lastRun,
					ChevronLast,
					!run || runIndex === runs.length - 1
				)}
			</div>
		</div>
	</div>
</div>
