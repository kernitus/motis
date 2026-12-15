<script lang="ts">
	import { onDestroy } from 'svelte';
	import { Combobox } from 'bits-ui';
	import { geocode, type LocationType, type Match, type Mode } from '@motis-project/motis-client';
	import { MapPinHouse as House, MapPin as Place, Trash2 } from '@lucide/svelte';
	import { parseCoordinatesToLocation, type Location } from './Location';
	import { language, t } from './i18n/translation';
	import * as maplibregl from 'maplibre-gl';
	import { getModeStyle, type LegLike } from './modeStyle';
	import { clearHistoryLocations, getHistoryLocations, recordHistoryLocation } from './history';
	import { cn } from './utils';
	import { locationKeys } from './locationKeys';
	import StopCode from './StopCode.svelte';
	import { shownStopCode, shownStopCodes } from './stopCode';

	const stopCodeOf = (match: Match | undefined) =>
		match?.type === 'STOP' ? match.stopCode : undefined;
	// The numbers of a stop grouping several poles, where it has no single one.
	const stopCodesOf = (match: Match | undefined) =>
		match?.type === 'STOP' && !match.stopCode ? match.stopCodes : undefined;

	let {
		items = $bindable([]),
		selected = $bindable(),
		placeholder,
		name,
		place,
		type,
		transitModes,
		onChange = () => {},
		class: className,
		stopCodeInset = '0.5rem'
	}: {
		items?: Array<Location>;
		selected: Location;
		placeholder?: string;
		name?: string;
		place?: maplibregl.LngLatLike;
		type?: undefined | LocationType;
		transitModes?: Mode[];
		onChange?: (location: Location) => void;
		class?: string;
		// How far from the field's trailing edge the chosen stop's number sits,
		// clear of any control placed over the field.
		stopCodeInset?: string;
	} = $props();

	let inputValue = $state('');
	let match = $state('');
	let open = $state(false);
	let lookupTimer: ReturnType<typeof setTimeout>;
	let lookupGeneration = 0;
	let lookupText: string | undefined;

	const cancelLookup = () => {
		clearTimeout(lookupTimer);
		lookupGeneration++;
		lookupText = undefined;
	};
	onDestroy(cancelLookup);

	const historyForType = () => {
		const locations = getHistoryLocations();
		return type ? locations.filter((l) => l.match?.type === type) : locations;
	};

	const showHistoryHint = $derived(!inputValue && items.length > 0);
	const itemKeys = $derived(locationKeys(items));

	// The chosen stop's number sits inside the field rather than in its text, so
	// that it is not searched for. It gives way as soon as the text is edited.
	const selectedStopCode = $derived(
		selected?.label && inputValue === selected.label
			? shownStopCode(stopCodeOf(selected.match), selected.label)
			: undefined
	);
	const selectedStopCodes = $derived(
		selected?.label && inputValue === selected.label && !selectedStopCode
			? shownStopCodes(stopCodesOf(selected.match), selected.label)
			: []
	);
	const hasSelectedStopCode = $derived(!!selectedStopCode || selectedStopCodes.length > 0);
	let stopCodeWidth = $state(0);

	const restoreSelectedLabel = () => {
		if (!inputValue && selected?.label) {
			cancelLookup();
			inputValue = selected.label;
		}
	};

	const getDisplayArea = (match: Match | undefined) => {
		if (match) {
			const matchedArea = match.areas.find((a) => a.matched);
			const defaultArea = match.areas.find((a) => a.default);
			if (matchedArea?.name.match(/^[0-9]*$/)) {
				matchedArea.name += ' ' + defaultArea?.name;
			}

			/* eslint-disable-next-line svelte/prefer-svelte-reactivity */
			const areas = new Set<number>();

			match.areas.forEach((a, i) => {
				if (a.matched || a.unique || a.default || a.adminLevel == 2 || a.adminLevel == 4) {
					if (a.name != match.name) {
						areas.add(i);
					}
				}
			});

			const sorted = Array.from(areas);
			sorted.sort((a, b) => b - a);

			return sorted.map((a) => match.areas[a].name).join(', ');
		}
		return '';
	};

	const getLabel = (match: Match) => {
		const displayArea = getDisplayArea(match);
		return displayArea ? match.name + ', ' + displayArea : match.name;
	};

	const updateGuesses = async (text: string, generation: number) => {
		const coord = parseCoordinatesToLocation(text);
		if (coord) {
			selected = coord;
			items = [];
			onChange(selected);
			return;
		}

		const pos = place ? maplibregl.LngLat.convert(place) : undefined;
		const biasPlace = pos ? { place: `${pos.lat},${pos.lng}` } : {};
		const { data: matches, error } = await geocode({
			query: {
				...biasPlace,
				text,
				language: [language],
				mode: transitModes,
				type: type ? [type] : undefined
			}
		});
		// Editing away and back can leave an older request for the same text.
		if (generation !== lookupGeneration) {
			return;
		}
		if (error) {
			lookupText = undefined;
			console.error('TYPEAHEAD ERROR: ', error);
			return;
		}
		items = matches!.map((match: Match): Location => {
			return {
				label: getLabel(match),
				match
			};
		});
	};

	const scheduleLookup = (text: string, fromOpening = false) => {
		lookupText = text;
		const generation = lookupGeneration;
		lookupTimer = setTimeout(() => {
			if (fromOpening && !open) {
				lookupText = undefined;
				return;
			}
			void updateGuesses(text, generation);
		}, 150);
	};

	const editInput = (e: Event) => {
		cancelLookup();
		inputValue = (e.currentTarget as HTMLInputElement).value;
		if (inputValue) scheduleLookup(inputValue);
	};

	const openSelectedSuggestions = () => {
		if (
			!inputValue ||
			inputValue !== selected?.label ||
			inputValue === lookupText ||
			parseCoordinatesToLocation(inputValue)
		) {
			return;
		}
		// Bits UI can open on keydown before the input changes. The edit
		// replaces this lookup, so only the edited text is sent.
		items = [];
		scheduleLookup(inputValue, true);
	};

	// Each suggestion's value starts with the number of choices made so far, so
	// that choosing the place already in the field again still counts as a
	// choice, which for instance shows a closed departures board again.
	let picks = $state(0);
	const deserialize = (s: string): Location => {
		const x = JSON.parse(s.slice(s.indexOf('|') + 1));
		return {
			match: x,
			label: getLabel(x)
		};
	};

	$effect(() => {
		cancelLookup();
		if (selected) {
			items = [];
			match = JSON.stringify(selected.match);
			inputValue = selected.label!;
		}
	});

	let ref = $state<HTMLElement | null>(null);
	$effect(() => {
		if (ref) {
			(ref as HTMLInputElement).value = inputValue;
		}
	});

	$effect(() => {
		if (!inputValue) {
			items = historyForType();
		}
	});
</script>

{#snippet modeCircle(mode: Mode)}
	{@const modeIcon = getModeStyle({ mode } as LegLike)[0]}
	{@const modeColor = getModeStyle({ mode } as LegLike)[1]}
	<div
		style="background-color: {modeColor}; fill: white;"
		class="rounded-full flex items-center justify-center p-1"
	>
		<svg class="relative size-4 rounded-full">
			<use xlink:href={`#${modeIcon}`}></use>
		</svg>
	</div>
{/snippet}

<Combobox.Root
	type="single"
	allowDeselect={false}
	value={match}
	bind:open
	onOpenChange={(o: boolean) => {
		if (o) {
			openSelectedSuggestions();
		} else {
			restoreSelectedLabel();
		}
	}}
	onValueChange={(e: string) => {
		if (e) {
			cancelLookup();
			picks++;
			selected = deserialize(e);
			inputValue = selected.label!;
			recordHistoryLocation(selected);
			onChange(selected);
		}
	}}
>
	<div class="relative">
		<Combobox.Input
			{placeholder}
			{name}
			bind:ref
			style={hasSelectedStopCode
				? `padding-right: calc(${stopCodeInset} + ${stopCodeWidth}px + 0.5rem)`
				: undefined}
			class={cn(
				'flex h-9 w-full rounded-md border border-input bg-transparent px-3 py-1 text-sm shadow-sm transition-colors file:border-0 file:bg-transparent file:text-sm file:font-medium placeholder:text-muted-foreground focus-visible:outline-none focus-visible:ring-1 focus-visible:ring-ring disabled:cursor-not-allowed disabled:opacity-50',
				className
			)}
			autocomplete="off"
			oninput={editInput}
			onfocus={() => {
				if (!inputValue) {
					open = true;
				}
			}}
			onpointerdown={() => {
				if (!open) {
					cancelLookup();
					inputValue = '';
					open = true;
				}
			}}
			onblur={restoreSelectedLabel}
			aria-label={placeholder}
			data-combobox-input={inputValue}
		/>
		{#if hasSelectedStopCode}
			<span
				class="pointer-events-none absolute top-1/2 flex -translate-y-1/2"
				style="right: {stopCodeInset}"
				bind:offsetWidth={stopCodeWidth}
			>
				<StopCode code={selectedStopCode} codes={selectedStopCodes} name={undefined} />
			</span>
		{/if}
	</div>
	{#if items.length !== 0}
		<Combobox.Portal>
			<Combobox.Content
				align="start"
				class="absolute top-2 w-[var(--bits-combobox-anchor-width)] z-50 max-h-[60vh] overflow-y-auto overflow-x-hidden rounded-md border bg-popover text-popover-foreground shadow-md outline-none"
			>
				{#if showHistoryHint}
					<div class="flex items-center justify-between border-b px-4 py-2 text-sm text-foreground">
						<span>{t.history}</span>

						<button
							class="rounded p-1 hover:bg-accent"
							onpointerdown={(e) => e.preventDefault()}
							onclick={() => {
								clearHistoryLocations();
								items = historyForType();
							}}
							aria-label="Clear history"
						>
							<Trash2 class="size-4" />
						</button>
					</div>
				{/if}

				<!-- Stops found by their number can share a name and a number, so each
				row is told apart by its area. Keys never repeat: see locationKeys. -->
				{#each items as item, i (itemKeys[i])}
					{@const area = getDisplayArea(item.match)}
					<Combobox.Item
						class="flex w-full cursor-pointer select-none rounded-sm py-4 pl-4 pr-2 text-sm outline-none data-[disabled]:pointer-events-none data-[highlighted]:bg-accent data-[highlighted]:text-accent-foreground data-[disabled]:opacity-50"
						value={`${picks}|${JSON.stringify(item.match)}`}
						label={item.label}
					>
						<div class="flex min-w-0 items-center grow">
							<div class="size-6 shrink-0">
								{#if item.match?.type == 'STOP'}
									{@render modeCircle(item.match.modes?.length ? item.match.modes![0] : 'BUS')}
								{:else if item.match?.type == 'ADDRESS'}
									<House class="size-5" />
								{:else if item.match?.type == 'PLACE'}
									{#if !item.match?.category || item.match?.category == 'none'}
										<Place class="size-5" />
									{:else}
										<img
											src={`icons/categories/${item.match?.category}.svg`}
											alt={item.match?.category}
											class="size-5"
										/>
									{/if}
								{/if}
							</div>
							<div class="ml-4 flex min-w-0 flex-col gap-0.5">
								<span class="font-semibold text-nowrap text-ellipsis overflow-hidden">
									{item.match?.name}
								</span>
								<StopCode
									code={stopCodeOf(item.match)}
									codes={stopCodesOf(item.match)}
									name={item.match?.name}
									variant="suggestion"
								/>
								{#if area}
									<span class="text-nowrap text-ellipsis overflow-hidden text-muted-foreground">
										{area}
									</span>
								{/if}
							</div>
						</div>
						{#if item.match?.type == 'STOP'}
							<div
								class="mt-1 ml-4 flex max-w-[40%] shrink-0 flex-wrap items-center justify-end gap-1.5"
							>
								{#each item.match.modes! as mode, i (i)}
									{@render modeCircle(mode)}
								{/each}
							</div>
						{/if}
					</Combobox.Item>
				{/each}
			</Combobox.Content>
		</Combobox.Portal>
	{/if}
</Combobox.Root>
