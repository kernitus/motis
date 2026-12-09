<script lang="ts">
	import { browser } from '$app/environment';
	import { Button, buttonVariants } from '$lib/components/ui/button';
	import { Input } from '$lib/components/ui/input';
	import { language, t } from '$lib/i18n/translation';
	import { ChevronDown, LoaderCircle } from '@lucide/svelte';
	import { agencies } from '@motis-project/motis-client';
	import { createQuery } from '@tanstack/svelte-query';
	import { Collapsible } from 'bits-ui';
	import { SvelteMap, SvelteSet } from 'svelte/reactivity';

	let { selected = $bindable() }: { selected: string[] } = $props();
	let open = $state(false);
	let filter = $state('');

	const operatorQuery = createQuery(() => ({
		queryKey: ['agencies', language],
		queryFn: async () =>
			(await agencies({ query: { language: [language] }, throwOnError: true })).data,
		enabled: browser && (open || selected.length > 0),
		staleTime: 5 * 60 * 1000,
		retry: false
	}));

	const options = $derived.by(() => {
		const available = operatorQuery.data ?? [];
		const byId = new SvelteMap(available.map((operator) => [operator.id, operator]));
		for (const id of selected) {
			if (!byId.has(id)) byId.set(id, { id, name: id });
		}
		return Array.from(byId.values());
	});

	const duplicateNames = $derived.by(() => {
		const names = new SvelteSet<string>();
		const duplicates = new SvelteSet<string>();
		for (const { name } of options) {
			if (names.has(name)) duplicates.add(name);
			names.add(name);
		}
		return duplicates;
	});

	const normalise = (value: string) =>
		value
			.normalize('NFD')
			.replace(/[\s\p{Dash_Punctuation}\p{Diacritic}]/gu, '')
			.toLocaleLowerCase();
	const matches = $derived.by(() => {
		const query = normalise(filter);
		return options.filter(
			({ id, name }) => normalise(name).includes(query) || normalise(id).includes(query)
		);
	});
	const selectedNames = $derived(
		options
			.filter(({ id }) => selected.includes(id))
			.map(({ name }) => name)
			.join(', ')
	);
	const summary = $derived(selectedNames || t.operators.all);

	function toggle(id: string) {
		selected = selected.includes(id) ? selected.filter((item) => item !== id) : [...selected, id];
	}
</script>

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
		{#if operatorQuery.isPending}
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

		{#if options.length > 0}
			<div class="flex flex-wrap items-center gap-2">
				<Input
					type="search"
					class="min-w-[10rem] flex-1"
					placeholder={t.operators.search}
					aria-label={t.operators.search}
					autocomplete="off"
					bind:value={filter}
				/>
				{#if selected.length > 0}
					<Button variant="ghost" size="sm" onclick={() => (selected = [])}>
						{t.operators.reset}
					</Button>
				{/if}
			</div>
			{#if matches.length > 0}
				<fieldset class="max-h-52 min-w-0 overflow-auto overscroll-contain">
					<legend class="sr-only">{t.operators.label}</legend>
					{#each matches as { id, name } (id)}
						<label
							class="flex min-h-11 cursor-pointer items-center gap-3 rounded-sm px-2 py-1.5 text-sm hover:bg-accent focus-within:ring-1 focus-within:ring-inset focus-within:ring-ring"
						>
							<input
								type="checkbox"
								class="size-4 shrink-0 accent-primary"
								checked={selected.includes(id)}
								onchange={() => toggle(id)}
							/>
							<span class="min-w-0 break-words">
								{name}
								{#if duplicateNames.has(name)}
									<span class="block text-xs text-muted-foreground">{id}</span>
								{/if}
							</span>
						</label>
					{/each}
				</fieldset>
			{:else}
				<p class="text-sm text-muted-foreground" role="status">{t.operators.noMatches}</p>
			{/if}
		{:else if operatorQuery.isSuccess}
			<p class="text-sm text-muted-foreground" role="status">{t.operators.none}</p>
		{/if}
	</Collapsible.Content>
</Collapsible.Root>
