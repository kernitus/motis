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
		stopName,
		stopCode
	}: {
		modes: Mode[];
		// The name of the stop on the board, once it is known.
		stopName: string;
		// The number on its pole, if it has one.
		stopCode?: string;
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
	// A stop found by its number is that one pole, whose board leaves out the
	// stops of the same name nearby. Any other stop's board includes them.
	const exactOf = (l: Location | undefined) => !!l?.match?.exactStop;
	const groupCodesOf = (l: Location | undefined) =>
		l?.match && !l.match.stopCode ? l.match.stopCodes : undefined;
	const refreshStops = (location?: Location) => {
		const shown = page.state.selectedStop;
		let selectedStop =
			location && location.match
				? {
						label: location.label,
						id: location.match.id,
						exact: exactOf(location),
						codes: groupCodesOf(location)
					}
				: shown
					? {
							label: shown.name,
							id: shown.stopId,
							exact: page.state.exactRadius ?? false,
							codes: shown.stopCodes
						}
					: from?.match
						? {
								label: from.label ?? from.match.name,
								id: from.match.id,
								exact: exactOf(from),
								codes: groupCodesOf(from)
							}
						: null;
		if (selectedStop) {
			onClickStop(
				selectedStop.label,
				selectedStop.id,
				manualTime,
				arriveBy,
				false,
				selectedStop.exact,
				selectedStop.codes
			);
		}
	};

	// Shows a board again when the tab is entered: the one given, which the page
	// state held before the tab's own entry replaced it, or else the field's
	// stop.
	export const reopen = (board?: {
		selectedStop: NonNullable<typeof page.state.selectedStop>;
		stopArriveBy?: boolean;
		exactRadius?: boolean;
	}) => {
		if (!board) {
			refreshStops();
			return;
		}
		const { selectedStop: shown, stopArriveBy, exactRadius } = board;
		onClickStop(
			shown.name,
			shown.stopId,
			shown.time,
			stopArriveBy ?? false,
			false,
			exactRadius,
			shown.stopCodes
		);
	};

	// The number the field took from the shared number of the rows of a board
	// that is not exact, which it gives up once the rows no longer share one.
	let codeFromRows: string | undefined = undefined;
	// A board opened from elsewhere, such as the map or a journey, is named in
	// the field, so that the field always says which stop the board shows. A
	// group and the exact board of the pole whose id it carries differ only in
	// exactness, which the field follows too.
	$effect(() => {
		const shown = page.state.selectedStop;
		if (!shown) return;
		const name = shown.name || stopName;
		const code = stopCode;
		const exact = page.state.exactRadius ?? false;
		untrack(() => {
			const match = from?.match;
			const staleCode = !exact && !code && !!match?.stopCode && match.stopCode === codeFromRows;
			// A stop grouping several poles keeps all their numbers, whichever of
			// them the board's rows happen to share.
			if (
				match?.id === shown.stopId &&
				!!match.exactStop === exact &&
				(!name || from.label === name) &&
				!staleCode &&
				(!code || match.stopCode === code || !!match.stopCodes?.length)
			) {
				return;
			}
			codeFromRows = exact ? undefined : code;
			from = {
				label: name,
				match: {
					type: 'STOP',
					id: shown.stopId,
					stopCode: code,
					...(shown.stopCodes?.length ? { stopCodes: shown.stopCodes } : {}),
					...(exact ? { exactStop: true } : {}),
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
