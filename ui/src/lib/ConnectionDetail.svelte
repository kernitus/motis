<script lang="ts">
	import {
		ArrowRight,
		ArrowUp,
		ArrowDown,
		DollarSign,
		CircleX,
		Clock3,
		TriangleAlert,
		Bike,
		Accessibility,
		ExternalLink
	} from '@lucide/svelte';
	import type {
		Itinerary,
		Leg,
		Mode,
		Place,
		StepInstruction,
		VehiclePosition
	} from '@motis-project/motis-client';
	import Time from '$lib/Time.svelte';
	import DaySeparator from '$lib/DaySeparator.svelte';
	import ReservationRequired from '$lib/ReservationRequired.svelte';
	import { routeBorderColor, routeColor } from '$lib/modeStyle';
	import { formatDurationSec, formatDistanceMeters } from '$lib/formatDuration';
	import { Button } from '$lib/components/ui/button';
	import Route from '$lib/Route.svelte';
	import Alerts from '$lib/Alerts.svelte';
	import FareOptions from '$lib/FareOptions.svelte';
	import { getModeName } from '$lib/getModeName';
	import { language, t } from '$lib/i18n/translation';
	import { isRealtime } from '$lib/timeOffset';
	import { getMissedMinutes, isVehicleLeg } from '$lib/missedConnection';
	import { isRelevantLeg, isTransitLeg } from '$lib/preprocessItinerary';
	import { onClickStop, onClickTrip } from '$lib/utils';
	import { normalizedContains } from '$lib/normalizedContains';
	import { formatDate, formatTime } from './toDateTime';
	import { getModeLabel } from './map/getModeLabel';
	import { pushState } from '$app/navigation';
	import { page } from '$app/state';
	import VehiclePositionIndicator from './VehiclePosition.svelte';
	import VehicleSignal from './VehicleSignal.svelte';
	import StopCode from './StopCode.svelte';
	import {
		getTripOperatingPeriod,
		getTripProgress,
		hasFinishedLeg,
		upcomingStopIndex,
		type TripProgress
	} from './tripProgress';
	import { describeObservation, vehicleClock } from './vehicleClock';
	const {
		itinerary
	}: {
		itinerary: Itinerary;
	} = $props();

	let legs = $derived<Leg[]>(itinerary.legs);

	const standaloneLeg = $derived(
		page.state.tripId && legs.length === 1 && legs[0].tripId ? legs[0] : undefined
	);
	// Where each leg's vehicle is, by the leg's own stops: its departure at zero
	// and its arrival after its intermediate stops. A leg of a journey is usually
	// only part of its trip, unlike a trip opened on its own.
	const legProgress = $derived(
		legs.map((leg) => getTripProgress(leg, $vehicleClock, { partOfTrip: leg !== standaloneLeg }))
	);
	const upcomingIndexes = $derived(legProgress.map(upcomingStopIndex));
	// A leg whose vehicle is placed nowhere on it, once its arrival time has
	// come, has been travelled to its end.
	const finishedLegs = $derived(
		legs.map((leg, i) => upcomingIndexes[i] === undefined && hasFinishedLeg(leg, $vehicleClock))
	);
	const lastStopIndex = (leg: Leg) => (leg.intermediateStops?.length ?? 0) + 1;
	const callId = (legIndex: number, index: number) => `${stopListId}-${legIndex}-call-${index}`;
	const operatingPeriod = $derived(
		standaloneLeg && !standaloneLeg.cancelled && !legProgress[0]
			? getTripOperatingPeriod(standaloneLeg)
			: undefined
	);
	const lastLeg = $derived(legs.findLast(isRelevantLeg));
	const lastLegIndex = $derived(lastLeg ? legs.indexOf(lastLeg) : -1);
	const stopListId = $props.id();
	// A leg with a trip shows its vehicle in its progress, the others beside
	// their departure time.
	const signalAtDeparture = (leg: Leg) => (leg.tripId ? undefined : leg.vehiclePosition);
	const hasVehiclePositions = $derived(legs.some(signalAtDeparture));
	const hasFareProducts = $derived(
		itinerary.fareTransfers?.some(
			(fare) =>
				fare.transferProducts?.length ||
				fare.effectiveFareLegProducts.some((options) => options.flat().length)
		)
	);
	const coordinates = new Intl.NumberFormat(language, { maximumFractionDigits: 5 });

	const observationPlace = (progress: Extract<TripProgress, { kind: 'observed' }>) => {
		const { lat, lon, nearbyStopName, nearbyStreetName } = progress.position;
		const name = progress.stop?.name || nearbyStopName || nearbyStreetName;
		return name
			? t.vehiclePosition.near(name)
			: `${coordinates.format(lat)}, ${coordinates.format(lon)}`;
	};

	const markerAt = (progress: TripProgress | undefined, index: number) => {
		if (progress?.stopIndex === index) {
			return { progress, between: progress.kind === 'estimated' && !progress.atStop };
		}
		if (progress?.kind !== 'observed') return;
		if (progress.estimate?.stopIndex === index) {
			return { progress: progress.estimate, between: !progress.estimate.atStop };
		}
		if (progress.stopIndex === undefined && progress.nextStopIndex === index) {
			return { progress, between: true };
		}
	};

	type ProgressState = 'passed' | 'next' | undefined;
	const progressState = (legIndex: number, index: number): ProgressState => {
		if (finishedLegs[legIndex]) return 'passed';
		const upcomingIndex = upcomingIndexes[legIndex];
		return upcomingIndex === undefined || index > upcomingIndex
			? undefined
			: index < upcomingIndex
				? 'passed'
				: 'next';
	};

	function revealCall(id: string) {
		const row = document.getElementById(id);
		if (!row) return;
		const details = row.closest('details');
		if (details) details.open = true;

		// In the mobile drawer the outer panel can own scrolling instead.
		for (
			let panel = row.parentElement;
			panel && panel !== document.body;
			panel = panel.parentElement
		) {
			if (
				panel.scrollHeight <= panel.clientHeight ||
				!/^(auto|scroll)$/.test(getComputedStyle(panel).overflowY)
			) {
				continue;
			}
			const top = row.getBoundingClientRect().top - panel.getBoundingClientRect().top;
			panel.scrollTop += top - (panel.clientHeight - row.offsetHeight) / 2;
			break;
		}
		row.tabIndex = -1;
		row.focus({ preventScroll: true });
	}

	const dayOffset = (t: string, ref: string, tz: string | undefined): number => {
		const fmt = new Intl.DateTimeFormat('en-CA', {
			timeZone: tz,
			year: 'numeric',
			month: '2-digit',
			day: '2-digit'
		});
		const tDay = Date.parse(fmt.format(new Date(t)));
		const refDay = Date.parse(fmt.format(new Date(ref)));
		return Math.round((tDay - refDay) / 86400000);
	};

	const shortWeekday = (t: string, tz: string | undefined): string =>
		new Intl.DateTimeFormat(language, { weekday: 'long', timeZone: tz }).format(new Date(t));

	const applyAlternative = (target: Leg, alt: Leg[]) => {
		const idx = legs.indexOf(target);
		if (idx < 0) {
			return;
		}
		const altTransitIdx = alt.findIndex(isTransitLeg);
		if (altTransitIdx < 0) {
			return;
		}

		// At journey boundaries (no prev/next transit), replace all non-transit
		// legs on that side so sharing/on-demand chains like WALK-RENTAL-WALK
		// get fully swapped. Elsewhere, replace at most the single walk transfer.
		const hasPrevTransit = legs.slice(0, idx).some(isTransitLeg);
		const hasNextTransit = legs.slice(idx + 1).some(isTransitLeg);
		const ingressStart = hasPrevTransit ? idx - 1 : 0;
		const egressEnd = hasNextTransit ? idx + 2 : legs.length;

		const currentIngress = legs.slice(ingressStart, idx);
		const currentEgress = legs.slice(idx + 1, egressEnd);
		const altIngress = alt.slice(0, altTransitIdx);
		const altEgress = alt.slice(altTransitIdx + 1);

		// Make currently displayed connection an alternative
		// so the user can switch back.
		const oldEntry: Leg[] = [
			...currentIngress,
			{ ...target, alternatives: undefined },
			...currentEgress
		];

		// Drop picked alternative.
		const transitStart = (entry: Leg[]) => entry.find(isTransitLeg)?.startTime ?? '';
		const remainingAlts = (target.alternatives ?? []).filter((a) => a !== alt);
		const newAlternatives = [...remainingAlts, oldEntry].sort((a, b) =>
			!hasPrevTransit && hasNextTransit
				? transitStart(b).localeCompare(transitStart(a))
				: transitStart(a).localeCompare(transitStart(b))
		);

		const newTransit: Leg = {
			...alt[altTransitIdx],
			alternatives: newAlternatives
		};
		const newLegs: Leg[] = [...altIngress, newTransit, ...altEgress];
		const updated = [...legs];
		updated.splice(ingressStart, egressEnd - ingressStart, ...newLegs);
		// The server cannot rebuild an edited journey, so it gets an empty id, like
		// any journey that cannot be refreshed, and is not refreshed back into the
		// original one.
		pushState('', {
			...page.state,
			selectedItinerary: { ...itinerary, id: '', legs: updated, fareTransfers: undefined }
		});
	};
</script>

{#snippet progressMarker(progress: TripProgress | undefined, index: number, terminal = false)}
	{@const marker = markerAt(progress, index)}
	{#if marker}
		<span
			aria-hidden="true"
			class="absolute z-10 grid size-5 place-items-center rounded-full bg-background {terminal
				? '-left-3'
				: '-left-7 sm:-left-9'} {marker.between ? '-top-2' : 'top-0.5'}"
		>
			{#if marker.progress.kind === 'observed'}
				<VehicleSignal
					stale={describeObservation(marker.progress.position, $vehicleClock).stale}
					class="size-4"
				/>
			{:else}
				<Clock3 class="size-4 text-muted-foreground" />
			{/if}
		</span>
	{/if}
{/snippet}

{#snippet revealLocation(label: string, legIndex: number, index?: number)}
	{#if index === undefined}
		{label}
	{:else}
		<button
			type="button"
			class="text-left underline decoration-muted-foreground/60 underline-offset-2 hover:decoration-current focus-visible:outline focus-visible:outline-2 focus-visible:outline-ring"
			aria-controls={callId(legIndex, index)}
			onclick={() => revealCall(callId(legIndex, index))}
		>
			{label}
		</button>
	{/if}
{/snippet}

{#snippet progressSummary(progress: TripProgress, legIndex: number, timeZone?: string)}
	{@const estimate = progress.kind === 'observed' ? progress.estimate : progress}
	<div class="mb-2 mt-4 space-y-2 pr-4 text-sm">
		{#if progress.kind === 'observed'}
			<div class="flex min-w-0 items-center gap-1.5">
				<VehiclePositionIndicator position={progress.position} {timeZone} />
				<div class="min-w-0">
					<p class="font-medium">
						{describeObservation(progress.position, $vehicleClock).label}
					</p>
					<p class="break-words text-muted-foreground">
						{@render revealLocation(observationPlace(progress), legIndex, progress.stopIndex)}
					</p>
					{#if !progress.stale && progress.stopIndex === undefined && progress.nextStop}
						<p class="break-words">
							{@render revealLocation(
								t.tripProgress.nextStop(progress.nextStop.name),
								legIndex,
								progress.nextStopIndex
							)}
						</p>
					{/if}
				</div>
			</div>
		{/if}
		{#if estimate}
			<div class="flex min-w-0 items-center gap-1.5">
				<div class="grid size-6 shrink-0 place-items-center">
					<Clock3 class="size-4 text-muted-foreground" aria-hidden="true" />
				</div>
				<div class="min-w-0">
					<p class="font-medium">
						{@render revealLocation(
							estimate.atStop
								? t.tripProgress.estimatedAt(estimate.stop.name)
								: t.tripProgress.estimatedNext(estimate.stop.name),
							legIndex,
							estimate.stopIndex
						)}
					</p>
					<p class="text-muted-foreground">{t.tripProgress.basedOnTimes}</p>
				</div>
			</div>
		{/if}
	</div>
{/snippet}

{#snippet stopTimes(
	timestamp: string,
	scheduledTimestamp: string,
	isRealtime: boolean,
	p: Place,
	mode: Mode,
	isStartOrEnd: number,
	prevScheduledTimestamp: string | undefined,
	hidePlatform?: boolean,
	vehiclePosition?: VehiclePosition,
	state?: ProgressState
)}
	{@const textColor = state === 'next' ? 'font-bold' : isStartOrEnd == 0 ? '' : 'font-semibold'}
	{@const passedColor = state === 'passed' ? 'text-muted-foreground' : ''}
	<DaySeparator
		class="mb-2"
		previous={prevScheduledTimestamp}
		timestamp={scheduledTimestamp}
		timeZone={p.tz}
	/>
	<div class="flex items-baseline w-full {textColor} {passedColor}">
		<div
			class="grid shrink-0 tabular-nums {hasVehiclePositions
				? 'grid-cols-[minmax(4.5rem,max-content)_minmax(4.25rem,max-content)] md:grid-cols-[minmax(4.75rem,max-content)_minmax(4.75rem,max-content)]'
				: 'grid-cols-[minmax(3.5rem,max-content)_minmax(5.25rem,max-content)] md:grid-cols-[minmax(4rem,max-content)_minmax(5.5rem,max-content)]'}"
		>
			<Time
				variant="schedule"
				timeZone={p.tz}
				{isRealtime}
				{timestamp}
				{scheduledTimestamp}
				{vehiclePosition}
				class="pr-1"
			/>
			<Time
				variant="realtime"
				timeZone={p.tz}
				{isRealtime}
				{timestamp}
				{scheduledTimestamp}
				class="pr-1"
			/>
		</div>
		<div class="min-w-0 flex-1">
			{#if p.stopId}
				{@const pickupNotAllowedOrEnd = p.pickupType == 'NOT_ALLOWED' && isStartOrEnd != 1}
				{@const dropoffNotAllowedOrStart = p.dropoffType == 'NOT_ALLOWED' && isStartOrEnd != -1}
				<div class="flex items-center justify-between">
					<div class="flex min-w-0 flex-row items-center justify-center">
						<!-- A block, so that the stop number follows the last word of a name
						that wraps. -->
						<Button
							class="block min-w-0 text-[length:inherit] leading-none text-wrap p-0 text-left {textColor} {passedColor}"
							variant="link"
							aria-current={state === 'next' ? 'step' : undefined}
							onclick={() => onClickStop(p.name, p.stopId!, new Date(timestamp))}
						>
							{p.name}<StopCode code={p.stopCode} name={p.name} class="ml-1.5" />
						</Button>

						<Alerts alerts={p.alerts} tz={p.tz} variant="icon" />
					</div>
					{#if p.track && !hidePlatform}
						{@const fullName =
							(getModeLabel(mode) == 'Track' ? t.track : t.platform) + ' ' + p.track}
						<span
							class="text-nowrap px-2 border rounded-xl ml-1 mr-4"
							title={fullName}
							aria-label={fullName}
						>
							{getModeLabel(mode) == 'Track' ? t.trackAbr : t.platformAbr}
							{p.track}
						</span>
					{/if}
				</div>
				<div>
					{#if (p as Place & { switchTo?: Leg }).switchTo}
						{@const switchTo = (p as Place & { switchTo: Leg }).switchTo}
						<div class="flex items-center text-sm mt-1">
							{t.continuesAs}
							{switchTo.displayName!}
							<ArrowRight class="mx-1 size-4" />
							{switchTo.headsign}
						</div>
					{/if}
					{#if pickupNotAllowedOrEnd || dropoffNotAllowedOrStart}
						<div class="flex items-center text-destructive text-sm mt-1">
							<CircleX class="stroke-destructive size-4" />
							<span class="ml-1 leading-none">
								{pickupNotAllowedOrEnd && dropoffNotAllowedOrStart
									? t.inOutDisallowed
									: pickupNotAllowedOrEnd
										? t.inDisallowed
										: t.outDisallowed}
							</span>
						</div>
					{/if}
				</div>
			{:else}
				<span aria-current={state === 'next' ? 'step' : undefined}>{p.name || p.flex}</span>
			{/if}
		</div>
	</div>
{/snippet}

{#snippet streetLeg(l: Leg)}
	{@const stepsWithElevation = l.steps?.filter(
		(s: StepInstruction) => s.elevationUp || s.elevationDown
	)}
	{@const stepsWithToll = l.steps?.filter((s: StepInstruction) => s.toll)}
	{@const stepsWithAccessRestriction = l.steps?.filter((s: StepInstruction) => s.accessRestriction)}

	<div class="py-12 flex flex-col gap-y-4 text-muted-foreground">
		<span class="ml-6">
			{formatDurationSec(l.duration)}
			{getModeName(l)}
			{formatDistanceMeters(l.distance)}
		</span>
		{#if l.rental && l.rental.systemName}
			<span class="ml-6">
				{t.sharingProvider}:
				<a href={l.rental.url} target="_blank" class="hover:underline">{l.rental.systemName}</a>
			</span>
		{/if}
		{#if l.rental?.returnConstraint == 'ROUNDTRIP_STATION'}
			<span class="ml-6">
				{t.roundtripStationReturnConstraint}
			</span>
		{/if}
		{#if l.rental?.rentalUriWeb}
			<span class="ml-6">
				<Button class="font-bold" variant="outline" href={l.rental.rentalUriWeb} target="_blank">
					{t.rent}
				</Button>
			</span>
		{/if}
		{#if stepsWithElevation && stepsWithElevation.length > 0}
			<div class="ml-6 flex items-center gap-2 text-xs">
				{t.incline}
				<div class="flex items-center">
					<ArrowUp class="size-4" />
					{stepsWithElevation.reduce((acc: number, s: StepInstruction) => acc + s.elevationUp!, 0)} m
				</div>
				<div class="flex items-center">
					<ArrowDown class="size-4" />
					{stepsWithElevation.reduce(
						(acc: number, s: StepInstruction) => acc + s.elevationDown!,
						0
					)} m
				</div>
			</div>
		{/if}
		{#if stepsWithToll && stepsWithToll.length > 0}
			<div class="ml-6 flex items-center gap-2 text-sm text-orange-500">
				<DollarSign class="size-4" />
				{t.toll}
			</div>
		{/if}
		{#if stepsWithAccessRestriction && stepsWithAccessRestriction.length > 0}
			<div class="ml-6 flex items-center gap-2 text-sm text-orange-500">
				<CircleX class="size-4" />
				{t.accessRestriction}
				({stepsWithAccessRestriction
					.map((s) => s.accessRestriction)
					.filter((value, index, array) => array.indexOf(value) === index)
					.join(', ')})
			</div>
		{/if}
	</div>
{/snippet}

{#snippet ticketInfo(prevTransitLeg: Leg | undefined, leg: Leg)}
	{#if leg.fareTransferIndex !== undefined && leg.effectiveFareLegIndex !== undefined}
		{@const fare = itinerary.fareTransfers?.[leg.fareTransferIndex]}
		{#if fare}
			{@const index = leg.effectiveFareLegIndex}
			{@const sharedTransfer = prevTransitLeg?.fareTransferIndex === leg.fareTransferIndex}
			{@const sameEffectiveLeg = sharedTransfer && prevTransitLeg?.effectiveFareLegIndex === index}
			{@const options =
				index === 0 && fare.rule === 'AB'
					? fare.transferProducts
					: fare.effectiveFareLegProducts[index]?.flat()}
			{#if sharedTransfer && index === 1 && prevTransitLeg?.effectiveFareLegIndex === 0 && fare.rule !== 'AB' && fare.transferProducts?.length}
				<div class="mt-4 mr-4">
					<FareOptions products={fare.transferProducts} />
				</div>
			{/if}
			{#if (index > 0 && (fare.rule === 'AB' || fare.rule === 'A_AB')) || (sameEffectiveLeg && options?.length)}
				<p class="mt-4 mr-4 text-sm text-muted-foreground">{t.includedInTicket}</p>
			{:else if options?.length}
				<div class="mt-4 mr-4">
					<FareOptions products={options} />
				</div>
			{:else if hasFareProducts && fare.rule !== 'AB'}
				<p class="mt-4 mr-4 text-sm text-muted-foreground">{t.fareUnavailable}</p>
			{/if}
		{/if}
	{:else if hasFareProducts}
		<p class="mt-4 mr-4 text-sm text-muted-foreground">{t.fareUnavailable}</p>
	{/if}
{/snippet}

<div class="text-lg max-w-full">
	{#each legs as l, i (i)}
		{@const isLast = i == legs.length - 1}
		{@const isLastPred = i == legs.length - 2}
		{@const pred = i == 0 ? undefined : legs[i - 1]}
		{@const next = isLast ? undefined : legs[i + 1]}
		{@const prevTransitLeg = legs.slice(0, i).findLast(isVehicleLeg)}
		{@const missedMinutes = getMissedMinutes(legs, i)}
		{@const progress = legProgress[i]}
		{@const rowId = (index: number) => (l.tripId ? callId(i, index) : undefined)}
		{#if isVehicleLeg(l)}
			<div class="w-full flex justify-between items-center space-x-1">
				<Route {onClickTrip} {l} vehiclePosition={l.vehiclePosition} />
				{#if pred && i != 1 && !isVehicleLeg(pred) && (pred.from.track || isRelevantLeg(pred))}
					<div class="border-t h-0 grow shrink"></div>
					<div class="text-sm text-muted-foreground leading-none px-2 text-center">
						{#if pred.duration}
							{formatDurationSec(pred.duration)} {t.walk}
						{/if}
						{#if pred.distance}
							({Math.round(pred.distance)} m)
						{/if}
					</div>
				{/if}
				<div class="border-t h-0 grow shrink"></div>
			</div>
			{#if prevTransitLeg}
				<!-- Present while empty, so that assistive technology hears the warning when
				it appears. A refresh that leaves its text as it is says nothing again. -->
				<div
					role="status"
					class="relative left-4 border-l-4 pl-4 sm:pl-6"
					style={routeBorderColor(l)}
				>
					{#if missedMinutes}
						<p class="flex gap-2 pr-4 pt-3 text-sm font-bold text-amber-700 dark:text-amber-400">
							<TriangleAlert class="mt-0.5 size-4 shrink-0" aria-hidden="true" />
							{t.missedConnection(formatDurationSec(missedMinutes * 60))}
						</p>
					{/if}
				</div>
			{/if}

			<div class="pt-4 pb-2 pl-4 sm:pl-6 border-l-4 left-4 relative" style={routeBorderColor(l)}>
				<div
					class="relative focus-visible:outline focus-visible:outline-2 focus-visible:outline-ring"
					id={rowId(0)}
				>
					{@render progressMarker(progress, 0)}
					{@render stopTimes(
						l.startTime,
						l.scheduledStartTime,
						isRealtime(
							l.from.departureTimestampReason,
							l.realTime,
							l.startTime,
							l.scheduledStartTime
						),
						l.from,
						l.mode,
						-1,
						pred?.scheduledEndTime,
						false,
						signalAtDeparture(l),
						progressState(i, 0)
					)}
				</div>
				<div class="flex items-center">
					<ArrowRight class="stroke-muted-foreground size-4" />
					<span class="ml-1">
						{#if l.tripTo}
							<Button
								class="text-[length:inherit] text-muted-foreground leading-none justify-normal text-wrap text-left "
								variant="link"
								onclick={() =>
									onClickStop(
										l.tripTo!.name,
										l.tripTo!.stopId!,
										new Date(l.tripTo!.arrival!),
										true
									)}
							>
								{l.headsign}
								{#if !l.headsign || !normalizedContains(l.headsign, l.tripTo.name)}
									<br />({l.tripTo.name})
								{/if}
							</Button>
						{:else}
							{l.headsign}
						{/if}
					</span>
				</div>

				{#if progress}
					{@render progressSummary(progress, i, l.from.tz)}
				{:else if l === standaloneLeg && operatingPeriod}
					{#if $vehicleClock < operatingPeriod.start}
						<p class="mt-4 pr-4 text-sm text-muted-foreground">
							{t.tripProgress.expectedStart(formatTime(new Date(operatingPeriod.start), l.from.tz))}
						</p>
					{:else if $vehicleClock >= operatingPeriod.end}
						<p class="mt-4 pr-4 text-sm text-muted-foreground">{t.tripProgress.pastEnd}</p>
					{/if}
				{/if}

				<Alerts alerts={l.alerts} tz={l.from.tz || l.to.tz} variant="full" />

				{#if l.alternatives && l.alternatives.length > 0}
					{@const hasPrevTransit = legs.slice(0, i).some(isTransitLeg)}
					{@const hasNextTransit = legs.slice(i + 1).some(isTransitLeg)}
					<div class="mt-3 mb-1 pl-2 text-xs text-muted-foreground">
						{!hasPrevTransit && hasNextTransit ? t.earlierAlternatives : t.laterAlternatives}
					</div>
					<div class="mb-3 flex gap-2 overflow-x-auto">
						{#each l.alternatives.slice(0, 3) as alt, ai (ai)}
							{@const transit = alt.find(isTransitLeg)!}
							{@const startOffset = dayOffset(transit.startTime, l.startTime, transit.from.tz)}
							{@const fromDiffers = transit.from.name !== l.from.name}
							{@const toDiffers = transit.to.name !== l.to.name}
							<button
								type="button"
								class="flex-none flex flex-col gap-1 rounded-lg border border-border bg-muted hover:brightness-95 dark:hover:brightness-125 transition p-2 min-w-fit text-left cursor-pointer"
								onclick={() => applyAlternative(l, alt)}
							>
								<div
									class="flex items-baseline justify-center gap-1 text-xs text-muted-foreground tabular-nums"
								>
									{#if startOffset !== 0}
										{shortWeekday(transit.startTime, transit.from.tz)}
									{/if}
									<Time
										variant="compact"
										isRealtime={isRealtime(
											transit.from.departureTimestampReason,
											transit.realTime,
											transit.startTime,
											transit.scheduledStartTime
										)}
										timestamp={transit.startTime}
										scheduledTimestamp={transit.scheduledStartTime}
										timeZone={transit.from.tz}
									/>
									<span aria-hidden="true">–</span>
									<Time
										variant="compact"
										isRealtime={isRealtime(
											transit.to.arrivalTimestampReason,
											transit.realTime,
											transit.endTime,
											transit.scheduledEndTime
										)}
										timestamp={transit.endTime}
										scheduledTimestamp={transit.scheduledEndTime}
										timeZone={transit.to.tz}
									/>
								</div>
								{#if fromDiffers || toDiffers}
									<div
										class="flex items-center justify-center gap-1 text-xs text-orange-500"
										title="{t.differentStops}: {transit.from.name} → {transit.to.name}"
									>
										<TriangleAlert class="size-4" />
										<span>{t.differentStops}</span>
									</div>
								{/if}
								<Route {onClickTrip} l={transit} compact class="pointer-events-none" />
							</button>
						{/each}
					</div>
				{/if}

				<div class="m-4">
					{#if l.reservation == 'COMPULSORY'}
						<div title={t.compulsoryReservation} class="inline">
							<ReservationRequired aria-label={t.compulsoryReservation} class="inline" />
						</div>
					{/if}

					{#if l.bikesAllowed}
						<div title={t.bikesAllowed} class="inline">
							<Bike aria-label={t.bikesAllowed} class="inline" />
						</div>
					{/if}

					{#if l.wheelchairAccessible == 'ACCESSIBLE'}
						<div title={t.wheelchairAccessible} class="inline">
							<Accessibility aria-label={t.wheelchairAccessible} class="inline" />
						</div>
					{/if}
				</div>

				{#if l.routeUrl || l.ticketUrls?.web || l.agencyFareUrl || (l.agencyUrl && l.agencyName)}
					<div class="mt-2 mr-4">
						{#if l.routeUrl}
							<Button
								variant="secondary"
								href={l.routeUrl}
								target="_blank"
								class="overflow-hidden text-ellipsis whitespace-nowrap px-4 inline-block"
							>
								<ExternalLink class="inline" />
								{t.routeInformation}
							</Button>
						{/if}
						{#if (l.ticketUrls && l.ticketUrls.web) || l.agencyFareUrl}
							<Button
								variant="secondary"
								href={(l.ticketUrls && l.ticketUrls.web) || l.agencyFareUrl}
								target="_blank"
								class="overflow-hidden text-ellipsis whitespace-nowrap px-4 inline-block"
							>
								<ExternalLink class="inline" />
								{t.tickets}
							</Button>
						{/if}
						{#if l.agencyUrl && l.agencyName}
							<Button
								variant="secondary"
								href={l.agencyUrl}
								target="_blank"
								class="overflow-hidden text-ellipsis whitespace-nowrap px-4 inline-block"
							>
								<ExternalLink class="inline" />
								{l.agencyName}
							</Button>
						{/if}
					</div>
				{/if}

				{#if l.loopedCalendarSince}
					<div class="mt-2 flex items-center text-destructive leading-none">
						{t.dataExpiredSince}
						{formatDate(new Date(l.loopedCalendarSince), l.from.tz)}
					</div>
				{/if}
				{#if l.cancelled}
					<div class="mt-2 flex items-center text-destructive leading-none">
						<CircleX class="stroke-destructive size-4" />
						<span class="ml-1 font-bold">{t.tripCancelled}</span>
					</div>
				{/if}
				{#if !l.scheduled}
					<div class="mt-2 flex items-center text-green-600 leading-none">
						<span class="ml-1">{t.unscheduledTrip}</span>
					</div>
				{/if}
				{@render ticketInfo(prevTransitLeg, l)}
				{#if !l.intermediateStops?.length}
					<div class="py-10 pl-4 md:pl-4 flex items-center text-muted-foreground">
						{t.tripIntermediateStops(0)} ({formatDurationSec(l.duration)})
					</div>
				{:else}
					<details class="[&_.collapsible]:open:-rotate-180 my-2">
						<summary class="py-10 pl-4 md:pl-4 flex items-center text-muted-foreground">
							<svg
								class="collapsible rotate-0 transform transition-all duration-300"
								fill="none"
								height="20"
								width="20"
								stroke="currentColor"
								stroke-linecap="round"
								stroke-linejoin="round"
								stroke-width="2"
								viewBox="0 0 24 24"
							>
								<polyline points="6 9 12 15 18 9"></polyline>
							</svg>
							<span class="ml-2 cursor-pointer">
								{t.tripIntermediateStops(l.intermediateStops?.length ?? 0)}
								({formatDurationSec(l.duration)})
							</span>
						</summary>
						<div class="grid gap-2 items-start content-start pb-2">
							{#each l.intermediateStops! as s, si (si)}
								{@const state = progressState(i, si + 1)}
								<div
									class="relative focus-visible:outline focus-visible:outline-2 focus-visible:outline-ring"
									id={rowId(si + 1)}
								>
									{@render progressMarker(progress, si + 1)}
									{@render stopTimes(
										s.arrival!,
										s.scheduledArrival!,
										isRealtime(s.arrivalTimestampReason, l.realTime, s.arrival, s.scheduledArrival),
										s,
										l.mode,
										0,
										undefined,
										false,
										undefined,
										state
									)}
								</div>
							{/each}
						</div>
					</details>
				{/if}

				{#if !isLast && !(isLastPred && !isRelevantLeg(next!))}
					<div
						class="relative focus-visible:outline focus-visible:outline-2 focus-visible:outline-ring"
						id={rowId(lastStopIndex(l))}
					>
						{@render progressMarker(progress, lastStopIndex(l))}
						{@render stopTimes(
							l.endTime!,
							l.scheduledEndTime!,
							isRealtime(l.to.arrivalTimestampReason, l.realTime, l.endTime, l.scheduledEndTime),
							l.to,
							l.mode,
							1,
							l.scheduledStartTime,
							false,
							undefined,
							progressState(i, lastStopIndex(l))
						)}
					</div>
				{/if}

				{#if isLast || (isLastPred && !isRelevantLeg(next!))}
					<!-- fill visual gap -->
					<div class="pb-2"></div>
				{/if}
			</div>
		{:else if !(isLast && !isRelevantLeg(l)) && ((i == 0 && isRelevantLeg(l)) || !next || !isTransitLeg(next) || l.mode != 'WALK' || (pred && (pred.mode == 'BIKE' || (l.mode == 'WALK' && pred.mode == 'CAR') || pred.mode == 'RENTAL')))}
			<Route {onClickTrip} {l} />
			<div class="pt-2 pb-2 pl-4 sm:pl-6 border-l-4 left-4 relative" style={routeBorderColor(l)}>
				{@render stopTimes(
					l.startTime,
					l.startTime,
					false,
					l.from,
					l.mode,
					-1,
					pred?.scheduledEndTime,
					true
				)}
				{#if l.mode == 'FLEX'}
					<div class="mt-2 flex items-center leading-none">
						<span class="ml-1 text-sm">
							{formatTime(new Date(l.from.flexStartPickupDropOffWindow!), l.from.tz)} -
							{formatTime(new Date(l.from.flexEndPickupDropOffWindow!), l.from.tz)}
						</span>
					</div>
				{/if}
				{@render streetLeg(l)}
				{#if !isLast}
					{@render stopTimes(l.endTime, l.endTime, false, l.to, l.mode, 1, l.startTime, true)}
				{/if}
			</div>
		{/if}
	{/each}
	<div
		class="relative pl-4 md:pl-6 left-5 focus-visible:outline focus-visible:outline-2 focus-visible:outline-ring"
		id={lastLeg?.tripId ? callId(lastLegIndex, lastStopIndex(lastLeg)) : undefined}
	>
		<div
			class="absolute left-[-9px] w-[15px] h-[15px] rounded-full"
			style={routeColor(lastLeg!)}
		></div>
		{@render progressMarker(legProgress[lastLegIndex], lastStopIndex(lastLeg!), true)}
		<div class="relative top-[-6px] mb-[-6px]">
			{@render stopTimes(
				lastLeg!.endTime,
				isTransitLeg(lastLeg!) ? lastLeg!.scheduledEndTime : lastLeg!.endTime,
				isTransitLeg(lastLeg!) &&
					isRealtime(
						lastLeg!.to.arrivalTimestampReason,
						lastLeg!.realTime,
						lastLeg!.endTime,
						lastLeg!.scheduledEndTime
					),
				lastLeg!.to,
				lastLeg!.mode,
				1,
				isTransitLeg(lastLeg!) ? lastLeg!.scheduledStartTime : lastLeg!.startTime,
				false,
				undefined,
				progressState(lastLegIndex, lastStopIndex(lastLeg!))
			)}
		</div>
	</div>
</div>
