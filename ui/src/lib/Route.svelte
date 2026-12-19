<script lang="ts">
	import { getModeStyle, routeColor, type LegLike } from './modeStyle';
	import { cn } from './utils';
	import type { VehiclePosition } from '@motis-project/motis-client';
	import VehicleSignalBadge from './VehicleSignalBadge.svelte';

	const {
		l,
		class: className,
		onClickTrip,
		compact = false,
		vehiclePosition
	}: {
		l: LegLike;
		class?: string;
		// Without it the badge only names the route and is not a button.
		onClickTrip?: (tripId: string) => void;
		compact?: boolean;
		// Marks the badge when this vehicle has reported where it is.
		vehiclePosition?: VehiclePosition;
	} = $props();

	const modeIcon = $derived(getModeStyle(l)[0]);
	const badgeClass = $derived(
		cn(
			'flex items-center text-nowrap rounded-full font-bold',
			compact ? 'pl-1.5 pr-0.5 h-6 text-xs' : 'pl-2 pr-1 h-8',
			l.displayName ? (compact ? 'pr-2' : 'pr-3') : undefined,
			vehiclePosition && 'relative',
			className
		)
	);
</script>

{#snippet content()}
	<svg
		class={cn(
			'relative',
			compact ? 'mr-1 min-w-4 min-h-4 max-w-4 max-h-4' : 'mr-2 min-w-6 min-h-6 max-w-6 max-h-6'
		)}
	>
		<use xlink:href={`#${modeIcon}`}></use>
	</svg>
	<span class="text-center">
		{l.displayName}
	</span>
	<!-- Only legs that carry a report subscribe to the vehicle clock. -->
	{#if vehiclePosition}
		<VehicleSignalBadge position={vehiclePosition} />
	{/if}
{/snippet}

{#if onClickTrip}
	<button
		class={badgeClass}
		style={routeColor(l)}
		onclick={() => {
			if (l.tripId) {
				onClickTrip(l.tripId);
			} else {
				console.log('tripId missing', l);
			}
		}}
	>
		{@render content()}
	</button>
{:else}
	<span class={badgeClass} style={routeColor(l)}>
		{@render content()}
	</span>
{/if}
