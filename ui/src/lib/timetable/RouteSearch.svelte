<script lang="ts">
	import { browser } from '$app/environment';
	import { LoaderCircle } from '@lucide/svelte';
	import { createQuery, keepPreviousData } from '@tanstack/svelte-query';
	import * as maplibregl from 'maplibre-gl';
	import { Button } from '$lib/components/ui/button';
	import { Input } from '$lib/components/ui/input';
	import { t } from '$lib/i18n/translation';
	import Route from '$lib/Route.svelte';
	import { rememberRoute, routeBadge, searchRoutes, type RouteMatch } from './api';

	let {
		place,
		onSelect
	}: {
		// Results near it come first, as with the other searches.
		place?: maplibregl.LngLatLike;
		onSelect: (route: RouteMatch) => void;
	} = $props();

	let text = $state('');
	// Text without a letter or digit, such as a lone dash, names no route and
	// the server refuses it, so it is treated as no text at all.
	const typed = $derived(/[\p{L}\p{N}]/u.test(text) ? text.trim() : '');
	// What was last searched for, once typing has paused as in the stop and
	// address fields. The map position is taken at that moment, so that moving
	// the map does not search again.
	let searched = $state.raw<{ text: string; place?: string }>({ text: '' });
	$effect(() => {
		const query = typed;
		if (!query) {
			searched = { text: '' };
			return;
		}
		const timer = setTimeout(() => {
			const pos = place ? maplibregl.LngLat.convert(place) : undefined;
			searched = { text: query, place: pos ? `${pos.lat},${pos.lng}` : undefined };
		}, 150);
		return () => clearTimeout(timer);
	});

	const routes = createQuery(() => ({
		queryKey: ['route-search', searched],
		queryFn: ({ signal }) => searchRoutes(searched.text, searched.place, signal),
		enabled: browser && !!searched.text,
		staleTime: 5 * 60 * 1000,
		retry: false,
		// The previous results stay in place while the next ones load.
		placeholderData: keepPreviousData
	}));

	const searching = $derived(!!typed && (typed !== searched.text || routes.isFetching));
	const shown = $derived(typed ? (routes.data ?? []) : []);
</script>

<div class="flex min-h-0 flex-col gap-3 p-4">
	<Input
		type="search"
		placeholder={t.timetable.search}
		aria-label={t.timetable.search}
		autocomplete="off"
		bind:value={text}
	/>
	<div role="status" class="text-sm text-muted-foreground empty:hidden">
		{#if !typed}
			{t.timetable.searchHint}
		{:else if searching}
			<span class="flex items-center gap-2">
				<LoaderCircle class="size-4 motion-safe:animate-spin" aria-hidden="true" />
				{t.timetable.searching}
			</span>
		{:else if routes.isError}
			<span class="flex flex-wrap items-center justify-between gap-2 text-foreground">
				{t.timetable.searchFailed}
				<Button variant="outline" size="sm" onclick={() => routes.refetch()}>
					{t.timetable.retry}
				</Button>
			</span>
		{:else if routes.isSuccess && shown.length === 0}
			{t.timetable.noRoutes}
		{/if}
	</div>
	{#if shown.length}
		<ul class="-mx-2 min-h-0 overflow-y-auto" aria-label={t.timetable.title}>
			{#each shown as route (route.routeId)}
				<li>
					<button
						type="button"
						class="flex w-full cursor-pointer items-center gap-3 rounded-sm px-2 py-2.5 text-left text-sm hover:bg-accent focus-visible:outline-none focus-visible:ring-1 focus-visible:ring-inset focus-visible:ring-ring"
						onclick={() => {
							rememberRoute(route);
							onSelect(route);
						}}
					>
						<Route class="shrink-0" l={routeBadge({ mode: route.mode, ...route.transitRoute })} />
						<span class="flex min-w-0 flex-col">
							<span class="truncate font-semibold" title={route.transitRoute.longName}>
								{route.transitRoute.longName}
							</span>
							{#if route.agencyName}
								<span class="truncate text-muted-foreground">{route.agencyName}</span>
							{/if}
						</span>
					</button>
				</li>
			{/each}
		</ul>
	{/if}
</div>
