<script lang="ts">
	import { Clock3 } from '@lucide/svelte';
	import type { Leg } from '@motis-project/motis-client';
	import { Marker, type Map as TransitMap } from 'maplibre-gl';
	import { t } from '$lib/i18n/translation';
	import { getTripProgress } from '$lib/tripProgress';
	import { hasValidCoordinates, vehicleClock } from '$lib/vehicleClock';
	import VehiclePosition from '$lib/VehiclePosition.svelte';

	let {
		map,
		leg,
		withEstimate = true
	}: {
		map: TransitMap;
		leg: Leg;
		// Without it only a reported position is drawn, as for each leg of a
		// journey, where a marker for every estimate would crowd the map.
		withEstimate?: boolean;
	} = $props();
	const progress = $derived(getTripProgress(leg, $vehicleClock));
	const observed = $derived(progress?.kind === 'observed' ? progress : undefined);
	const estimate = $derived(
		!withEstimate ? undefined : progress?.kind === 'estimated' ? progress : observed?.estimate
	);

	function placeMarker(node: HTMLElement, coordinates: [number, number]) {
		const marker = new Marker({ element: node }).setLngLat(coordinates).addTo(map);
		return {
			update(next: [number, number]) {
				marker.setLngLat(next);
			},
			destroy() {
				marker.remove();
			}
		};
	}
</script>

{#if observed}
	<div use:placeMarker={[observed.position.lon, observed.position.lat]} class="z-[2]">
		<VehiclePosition position={observed.position} timeZone={leg.from.tz} mapMarker />
	</div>
{/if}
{#if estimate && estimate.stopIndex !== observed?.stopIndex && hasValidCoordinates(estimate.stop)}
	<div
		use:placeMarker={[estimate.stop.lon, estimate.stop.lat]}
		class="pointer-events-none z-[1] flex size-7 items-center justify-center rounded-full border border-foreground bg-background text-foreground shadow-sm"
	>
		<Clock3 class="size-4" aria-hidden="true" />
		<span
			class="absolute left-full ml-1 w-max max-w-48 rounded border bg-background px-2 py-1 text-xs font-medium text-foreground shadow-sm"
		>
			{estimate.atStop
				? t.tripProgress.estimatedAt(estimate.stop.name)
				: t.tripProgress.estimatedNext(estimate.stop.name)}
		</span>
	</div>
{/if}
