<script lang="ts">
	import { Card } from '$lib/components/ui/card';
	import ErrorMessage from '$lib/ErrorMessage.svelte';
	import { Separator } from '$lib/components/ui/separator';
	import { formatDurationSec } from '$lib/formatDuration';
	import { getModeStyle, routeColor } from '$lib/modeStyle';
	import {
		plan,
		type Itinerary,
		type Leg,
		type PlanData,
		type PlanError,
		type PlanResponse,
		type Error as ApiError
	} from '@motis-project/motis-client';
	import Time from '$lib/Time.svelte';
	import DaySeparator from '$lib/DaySeparator.svelte';
	import { PagedEntries } from '$lib/PagedEntries.svelte';
	import { isRealtime } from '$lib/timeOffset';
	import { isRelevantLeg, isTransitLeg } from '$lib/preprocessItinerary';
	import { LoaderCircle } from '@lucide/svelte';
	import { t } from '$lib/i18n/translation';
	import DirectConnection from '$lib/DirectConnection.svelte';
	import VehicleSignalBadge from '$lib/VehicleSignalBadge.svelte';
	import LegDelayBadge from '$lib/LegDelayBadge.svelte';
	import type { RequestResult } from '@hey-api/client-fetch';
	import { journeySearchTimeout, timeoutSignal } from '$lib/timeoutSignal';

	let {
		routingResponses = $bindable(),
		baseResponse,
		baseQuery,
		selectItinerary,
		updateStartDest
	}: {
		// A page that has already arrived is shown at once, without a loading state.
		// The pages are replaced rather than changed in place, as they are not
		// deeply reactive.
		routingResponses: Array<PlanResponse | Promise<PlanResponse>>;
		baseResponse: PlanResponse | Promise<PlanResponse> | undefined;
		baseQuery: PlanData | undefined;
		selectItinerary: (it: Itinerary) => void;
		updateStartDest: (r: Awaited<RequestResult<PlanResponse, ApiError, false>>) => PlanResponse;
	} = $props();

	const throwOnError = (promise: RequestResult<PlanResponse, PlanError, false>) =>
		promise.then((res) => {
			if (res.error) {
				throw { error: res.error.error, status: res.response.status };
			}
			return res;
		});

	const pages = new PagedEntries(
		() => routingResponses,
		(r: PlanResponse) => r.itineraries
	);
</script>

{#snippet legSummary(l: Leg)}
	<div
		class="relative flex items-center py-1 px-2 rounded-lg font-bold text-sm h-8 text-nowrap"
		style={routeColor(l)}
	>
		<svg class="relative mr-1 w-4 h-4 rounded-full">
			<use xlink:href={`#${getModeStyle(l)[0]}`}></use>
		</svg>
		{#if l.displayName}
			{l.displayName}
		{:else}
			{formatDurationSec(l.duration)}
		{/if}
		<VehicleSignalBadge position={l.vehiclePosition} />
		{#if isTransitLeg(l)}
			<LegDelayBadge leg={l} />
		{/if}
	</div>
{/snippet}

{#if baseResponse}
	{#await baseResponse}
		<div class="flex items-center justify-center w-full">
			<LoaderCircle class="animate-spin w-12 h-12 m-20" />
		</div>
	{:then r}
		{#if r.direct.length !== 0}
			<div class="my-4 flex flex-wrap gap-x-3 gap-y-3">
				{#each r.direct as d, i (i)}
					<DirectConnection
						{d}
						onclick={() => {
							selectItinerary(d);
						}}
					/>
				{/each}
			</div>
		{/if}

		{#if r.itineraries.length !== 0}
			<div class="flex flex-col space-y-6 px-4 py-8">
				{#each routingResponses as r, rI (rI)}
					{#await r}
						<div class="flex items-center justify-center w-full">
							<LoaderCircle class="animate-spin w-12 h-12 m-20" />
						</div>
					{:then r}
						{#if rI === 0 && baseQuery && r.previousPageCursor}
							<div class="w-full flex justify-between items-center space-x-4">
								<div class="border-t w-full h-0"></div>
								<button
									onclick={() => {
										routingResponses = [
											throwOnError(
												plan({
													query: { ...baseQuery.query, pageCursor: r.previousPageCursor },
													signal: timeoutSignal(journeySearchTimeout)
												})
											).then(updateStartDest),
											...routingResponses
										];
									}}
									class="px-2 py-1 bg-blue-600 hover:!bg-blue-700 text-white font-bold text-sm border rounded-lg text-nowrap"
								>
									{t.earlier}
								</button>
								<div class="border-t w-full h-0"></div>
							</div>
						{/if}
						{#each r.itineraries as it, i (i)}
							{@const first = it.legs.find(isRelevantLeg) ?? it.legs[0]}
							{@const last = it.legs.findLast(isRelevantLeg) ?? it.legs[it.legs.length - 1]}
							{@const startsOnTransit = isTransitLeg(first) && first.startTime === it.startTime}
							{@const endsOnTransit = isTransitLeg(last) && last.endTime === it.endTime}
							<DaySeparator
								previous={pages.previous(r, rI, i)?.startTime ??
									baseQuery?.query.time ??
									new Date()}
								timestamp={it.startTime}
								timeZone={first.from.tz}
							/>
							<button
								onclick={() => {
									selectItinerary(it);
								}}
							>
								<Card class="p-3 sm:p-4">
									<div class="flex items-start gap-x-1 w-full text-sm sm:text-base">
										<div class="min-w-[4.25rem] flex-1">
											<div class="text-xs font-bold uppercase text-slate-400">{t.departure}</div>
											<Time
												isRealtime={startsOnTransit &&
													isRealtime(
														first.from.departureTimestampReason,
														first.realTime,
														first.startTime,
														first.scheduledStartTime
													)}
												timestamp={it.startTime}
												scheduledTimestamp={startsOnTransit
													? first.scheduledStartTime
													: it.startTime}
												variant="realtime-show-always"
												timeZone={first.from.tz}
											/>
										</div>
										<Separator orientation="vertical" />
										<div class="min-w-[4.25rem] flex-1">
											<div class="text-xs font-bold uppercase text-slate-400">{t.arrival}</div>
											<Time
												isRealtime={endsOnTransit &&
													isRealtime(
														last.to.arrivalTimestampReason,
														last.realTime,
														last.endTime,
														last.scheduledEndTime
													)}
												timestamp={it.endTime}
												scheduledTimestamp={endsOnTransit ? last.scheduledEndTime : it.endTime}
												variant="realtime-show-always"
												timeZone={last.to.tz}
											/>
										</div>
										<Separator orientation="vertical" />
										<div class="min-w-0 flex-1">
											<div class="text-xs font-bold uppercase text-slate-400">
												{t.transfers}
											</div>
											<div class="text-center text-nowrap">
												{it.transfers}
											</div>
										</div>
										<Separator orientation="vertical" />
										<div class="min-w-0 flex-1">
											<div class="text-xs font-bold uppercase text-slate-400">
												{t.duration}
											</div>
											<div class="text-center text-nowrap">
												{formatDurationSec(it.duration)}
											</div>
										</div>
									</div>
									<Separator class="my-2" />
									<!-- The rows are far enough apart that the offset below one badge and the
									live marker above the badge under it cannot touch. -->
									<div class="mt-4 flex flex-wrap gap-x-3 gap-y-[1.125rem]">
										{#each it.legs.filter((l, i) => (i == 0 && l.duration > 1) || (i == it.legs.length - 1 && l.duration > 1) || l.displayName || l.mode != 'WALK') as l, i (i)}
											{@render legSummary(l)}
										{/each}
									</div>
								</Card>
							</button>
						{/each}
						{#if rI === routingResponses.length - 1 && baseQuery && r.nextPageCursor}
							<div class="w-full flex justify-between items-center space-x-4">
								<div class="border-t w-full h-0"></div>
								<button
									onclick={() => {
										routingResponses = [
											...routingResponses,
											throwOnError(
												plan({
													query: { ...baseQuery.query, pageCursor: r.nextPageCursor },
													signal: timeoutSignal(journeySearchTimeout)
												})
											).then(updateStartDest)
										];
									}}
									class="px-2 py-1 bg-blue-600 hover:!bg-blue-700 text-white text-sm font-bold border rounded-lg text-nowrap"
								>
									{t.later}
								</button>
								<div class="border-t w-full h-0"></div>
							</div>
						{/if}
					{:catch e}
						<ErrorMessage message={e.error ?? e} status={e.status ?? 0} />
					{/await}
				{/each}
			</div>
		{:else if r.direct.length === 0}
			<ErrorMessage message={t.noItinerariesFound} status={204} />
		{/if}
	{:catch e}
		<ErrorMessage message={e.error ?? e} status={e.status ?? 0} />
	{/await}
{/if}
