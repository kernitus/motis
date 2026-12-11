<script lang="ts">
	import AddressTypeahead from '$lib/AddressTypeahead.svelte';
	import { type Location } from '$lib/Location';
	import { t } from '$lib/i18n/translation';
	import { onClickStop } from '$lib/utils';
	import { page } from '$app/state';
	import DateInput from '$lib/DateInput.svelte';
	import DepartureArrivalSwitch from '$lib/DepartureArrivalSwitch.svelte';
	import TransitModeSelect from '$lib/TransitModeSelect.svelte';
	import type { Mode } from '@motis-project/motis-client';
	import { currentMinute } from '$lib/minuteClock';
	import { untrack } from 'svelte';

	let {
		modes = $bindable(),
		stopName
	}: {
		modes: Mode[];
		// The name of the stop on the board, once it is known.
		stopName: string;
	} = $props();

	// The time the user chose. Until they choose one, the field shows the current
	// minute and the board asks for departures from now.
	let manualTime = $derived(page.state.selectedStop?.time);
	let time = $derived(manualTime ?? new Date($currentMinute));
	let arriveBy = $derived(page.state.stopArriveBy ?? false);
	let from = $state<Location>() as Location;
	let fromItems = $state<Array<Location>>([]);
	// Without a board open, the stop named in the field is the one to show, so
	// that closing a board or leaving the tab does not leave the field naming a
	// stop that nothing can bring back.
	const refreshStops = (location?: Location) => {
		let selectedStop =
			location && location.match
				? { label: location.label, id: location.match.id }
				: page.state.selectedStop
					? { label: page.state.selectedStop.name, id: page.state.selectedStop.stopId }
					: from?.match
						? { label: from.label ?? from.match.name, id: from.match.id }
						: null;
		if (selectedStop) {
			onClickStop(
				selectedStop.label,
				selectedStop.id,
				manualTime,
				arriveBy,
				false,
				// preserve exactRadius unless a search result was selected
				location ? false : page.state.exactRadius
			);
		}
		return !!selectedStop;
	};

	// Shows the field's stop again when the tab is entered without a board.
	// Returns whether there was one to show.
	export const reopen = () => refreshStops();

	// A board opened from elsewhere, such as the map or a journey, is named in
	// the field, so that the field always says which stop the board shows.
	$effect(() => {
		const shown = page.state.selectedStop;
		if (!shown) return;
		const name = shown.name || stopName;
		untrack(() => {
			if (from?.match?.id === shown.stopId && (!name || from.label === name)) return;
			from = {
				label: name,
				match: {
					type: 'STOP',
					id: shown.stopId,
					name,
					lat: 0,
					lon: 0,
					level: 0,
					areas: [],
					tokens: [],
					score: 0
				}
			};
		});
	});
</script>

<div id="searchmask-container" class="flex flex-col space-y-4 p-4 relative">
	<AddressTypeahead
		name="from"
		placeholder={t.from}
		bind:selected={from}
		bind:items={fromItems}
		type="STOP"
		onChange={refreshStops}
	/>
	<div class="flex min-h-0 flex-row gap-2 flex-wrap">
		<DateInput
			bind:value={
				() => time,
				(v) => {
					// Using $effect on time to refresh the stops is not possible
					// because it leads to an infinite effect-update loop,
					// so we refresh the stops in the setter part of bind
					manualTime = v;
					refreshStops();
				}
			}
			followingClock={!manualTime}
			onFollowClock={() => {
				manualTime = undefined;
				refreshStops();
			}}
		/>
		<DepartureArrivalSwitch
			bind:arriveBy={
				() => arriveBy,
				(v) => {
					arriveBy = v;
					refreshStops();
				}
			}
		/>
	</div>
	<TransitModeSelect bind:transitModes={modes} />
</div>
