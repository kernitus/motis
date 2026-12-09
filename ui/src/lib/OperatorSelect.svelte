<script lang="ts">
	import { browser } from '$app/environment';
	import { Button, buttonVariants } from '$lib/components/ui/button';
	import { Input } from '$lib/components/ui/input';
	import { language, t } from '$lib/i18n/translation';
	import { ChevronDown, LoaderCircle } from '@lucide/svelte';
	import { agencies, type Agency } from '@motis-project/motis-client';
	import { createQuery } from '@tanstack/svelte-query';
	import { Collapsible } from 'bits-ui';
	import { SvelteMap, SvelteSet } from 'svelte/reactivity';

	let {
		selected = $bindable(),
		fromPlace,
		toPlace
	}: { selected: string[] | null; fromPlace?: string; toPlace?: string } = $props();
	const worldwideLimit = 50;
	let open = $state(false);
	const filters = $state({ nearby: '', worldwide: '' });
	let searchWorldwide = $state(false);
	let debouncedFilter = $state('');
	const selectedIds = $derived(new SvelteSet(selected ?? []));
	const knownOperators = new SvelteMap<string, Agency>();
	const hasJourneyPlace = $derived(Boolean(fromPlace || toPlace));
	const worldwide = $derived(searchWorldwide || !hasJourneyPlace);
	const filterScope = $derived(worldwide ? 'worldwide' : 'nearby');
	const filter = $derived(filters[filterScope]);

	const normalise = (value: string) =>
		value
			.normalize('NFD')
			.replace(/[\s\p{Dash_Punctuation}\p{Diacritic}]/gu, '')
			.toLocaleLowerCase();
	const searchText = $derived(normalise(filter) ? filter.trim() : '');
	const waitingForInput = $derived(worldwide && !searchText);
	const waitingForSearch = $derived(worldwide && searchText !== debouncedFilter);
	$effect(() => {
		if (!worldwide) return;
		const query = searchText;
		const timer = setTimeout(() => (debouncedFilter = query), 200);
		return () => clearTimeout(timer);
	});

	const operatorQuery = createQuery(() => {
		const query = worldwide
			? { language: [language], q: debouncedFilter, limit: worldwideLimit + 1 }
			: { language: [language], fromPlace, toPlace };
		return {
			queryKey: ['agencies', query],
			queryFn: async ({ signal }) => (await agencies({ query, signal, throwOnError: true })).data,
			enabled: browser && open && !waitingForInput && !waitingForSearch,
			staleTime: 5 * 60 * 1000,
			retry: false
		};
	});

	const unknownIds = $derived([...selectedIds].filter((id) => !knownOperators.has(id)).sort());
	const selectedQuery = createQuery(() => {
		const query = { language: [language], ids: unknownIds };
		return {
			queryKey: ['agencies', query],
			queryFn: async ({ signal }) => (await agencies({ query, signal, throwOnError: true })).data,
			enabled: browser && query.ids.length > 0,
			staleTime: 5 * 60 * 1000,
			retry: false
		};
	});

	$effect(() => {
		for (const operator of selectedQuery.data ?? []) {
			knownOperators.set(operator.id, operator);
		}
	});

	const results = $derived(operatorQuery.data ?? []);
	const resultsById = $derived(new SvelteMap(results.map((operator) => [operator.id, operator])));
	const matches = $derived.by(() => {
		if (worldwide) {
			return waitingForInput || waitingForSearch ? [] : results.slice(0, worldwideLimit);
		}
		const query = normalise(filter);
		return results.filter(
			({ id, name }) => normalise(name).includes(query) || normalise(id).includes(query)
		);
	});
	const matchedIds = $derived(new SvelteSet(matches.map(({ id }) => id)));
	const chosenOperators = $derived(
		[...selectedIds].map((id) => resultsById.get(id) ?? knownOperators.get(id) ?? { id, name: id })
	);
	const selectedOutside = $derived(chosenOperators.filter(({ id }) => !matchedIds.has(id)));

	const duplicateNames = $derived.by(() => {
		const names = new SvelteSet<string>();
		const duplicates = new SvelteSet<string>();
		for (const { name } of [
			...results,
			...selectedOutside.filter(({ id }) => !resultsById.has(id))
		]) {
			if (names.has(name)) duplicates.add(name);
			names.add(name);
		}
		return duplicates;
	});

	const selectedNames = $derived(chosenOperators.map(({ name }) => name).join(', '));
	const summary = $derived(
		selected === null ? t.operators.all : selectedNames || t.operators.noSelection
	);

	function switchScope() {
		if (!worldwide) {
			filters.worldwide = filters.nearby;
		}
		searchWorldwide = !worldwide;
	}

	function toggle(operator: Agency) {
		if (selectedIds.has(operator.id)) {
			selected = [...selectedIds].filter((id) => id !== operator.id);
		} else {
			knownOperators.set(operator.id, operator);
			selected = [...selectedIds, operator.id];
		}
	}

	function selectAll() {
		for (const operator of matches) {
			knownOperators.set(operator.id, operator);
		}
		selected = [...new SvelteSet([...selectedIds, ...matches.map(({ id }) => id)])];
	}

	function deselectAll() {
		selected = [...selectedIds].filter((id) => !matchedIds.has(id));
	}
</script>

{#snippet operatorRow(operator: Agency)}
	<label
		class="flex min-h-11 cursor-pointer items-center gap-3 rounded-sm px-2 py-1.5 text-sm hover:bg-accent focus-within:ring-1 focus-within:ring-inset focus-within:ring-ring"
	>
		<input
			type="checkbox"
			class="size-4 shrink-0 accent-primary"
			checked={selectedIds.has(operator.id)}
			onchange={() => toggle(operator)}
		/>
		<span class="min-w-0 break-words">
			{operator.name}
			{#if duplicateNames.has(operator.name)}
				<span class="block text-xs text-muted-foreground">{operator.id}</span>
			{/if}
		</span>
	</label>
{/snippet}

<Collapsible.Root bind:open>
	<Collapsible.Trigger
		class={buttonVariants({ variant: 'outline', class: 'w-full min-w-0 justify-start' })}
	>
		{t.operators.label}
		<span class="ml-auto min-w-0 truncate font-normal text-muted-foreground" title={summary}>
			{summary}
		</span>
		<ChevronDown class={open ? 'rotate-180' : ''} aria-hidden="true" />
	</Collapsible.Trigger>
	<Collapsible.Content class="space-y-2 rounded-md border p-2 mt-2">
		<div class="flex flex-wrap items-center justify-between gap-2">
			<span class="text-sm font-medium"
				>{worldwide ? t.operators.worldwide : t.operators.nearby}</span
			>
			{#if hasJourneyPlace}
				<Button variant="ghost" size="sm" onclick={switchScope}>
					{worldwide ? t.operators.showNearby : t.operators.searchWorldwide}
				</Button>
			{/if}
		</div>
		<div class="flex flex-wrap items-center gap-2">
			<Input
				type="search"
				class="min-w-[10rem] flex-1"
				placeholder={t.operators.search}
				aria-label={t.operators.search}
				autocomplete="off"
				bind:value={filters[filterScope]}
			/>
			<div class="flex flex-wrap gap-2">
				<Button
					variant="outline"
					size="sm"
					disabled={matches.every(({ id }) => selectedIds.has(id))}
					onclick={selectAll}
				>
					{t.operators.selectAll} ({matches.length})
				</Button>
				<Button
					variant="outline"
					size="sm"
					disabled={!matches.some(({ id }) => selectedIds.has(id))}
					onclick={deselectAll}
				>
					{t.operators.deselectAll} ({matches.length})
				</Button>
			</div>
		</div>
		{#if waitingForInput}
			<p class="text-sm text-muted-foreground">{t.operators.typeToSearch}</p>
		{:else if waitingForSearch || operatorQuery.isPending}
			<p class="flex items-center gap-2 text-sm text-muted-foreground" role="status">
				<LoaderCircle class="size-4 motion-safe:animate-spin" aria-hidden="true" />
				{t.operators.loading}
			</p>
		{:else if operatorQuery.isError}
			<div class="flex flex-wrap items-center justify-between gap-2">
				<p class="text-sm" role="status">{t.operators.error}</p>
				<Button variant="outline" size="sm" onclick={() => operatorQuery.refetch()}>
					{t.operators.retry}
				</Button>
			</div>
		{/if}
		{#if matches.length > 0}
			<fieldset class="max-h-52 min-w-0 overflow-auto overscroll-contain">
				<legend class="sr-only">{t.operators.label}</legend>
				{#each matches as operator (operator.id)}
					{@render operatorRow(operator)}
				{/each}
			</fieldset>
			{#if worldwide && results.length > worldwideLimit}
				<p class="text-sm text-muted-foreground" role="status">{t.operators.refine}</p>
			{/if}
		{:else if operatorQuery.isSuccess && !waitingForInput && !waitingForSearch}
			<p class="text-sm text-muted-foreground" role="status">
				{!worldwide && !searchText ? t.operators.noneNearby : t.operators.noMatches}
			</p>
		{/if}

		{#if selectedOutside.length > 0}
			<fieldset class="max-h-32 min-w-0 overflow-auto overscroll-contain border-t pt-2">
				<legend class="text-sm font-medium">{t.operators.selectedOutside}</legend>
				{#each selectedOutside as operator (operator.id)}
					{@render operatorRow(operator)}
				{/each}
			</fieldset>
		{/if}

		{#if selected === null && matches.length > 0}
			<p class="px-2 text-sm text-muted-foreground">{t.operators.choose}</p>
		{:else if selected !== null}
			{#if selected.length === 0}
				<p class="px-2 text-sm" role="status">{t.operators.emptyDraft}</p>
			{/if}
			<Button variant="ghost" size="sm" onclick={() => (selected = null)}>
				{t.operators.removeFilter}
			</Button>
		{/if}
	</Collapsible.Content>
</Collapsible.Root>
