<script lang="ts">
	import type { VehiclePosition } from '@motis-project/motis-client';
	import VehicleSignal from '$lib/VehicleSignal.svelte';
	import { describeObservation, isValidObservation, vehicleClock } from '$lib/vehicleClock';
	import { cn } from '$lib/utils';

	// A corner marker for a route badge that sits inside a button, so it cannot
	// hold the interactive tooltip of VehiclePosition. Its parent must be positioned.
	const { position, class: className }: { position: VehiclePosition | undefined; class?: string } =
		$props();

	const observation = $derived(
		isValidObservation(position, $vehicleClock)
			? describeObservation(position, $vehicleClock)
			: undefined
	);
</script>

{#if observation}
	<span
		role="img"
		aria-label={observation.label}
		title={observation.label}
		class={cn(
			'absolute -right-2 -top-2 grid size-5 place-items-center rounded-full bg-background',
			className
		)}
	>
		<VehicleSignal stale={observation.stale} class="size-4" />
	</span>
{/if}
