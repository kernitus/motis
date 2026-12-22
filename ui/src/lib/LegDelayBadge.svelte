<script lang="ts">
	import type { Leg } from '@motis-project/motis-client';
	import { t } from '$lib/i18n/translation';
	import { formatMinutesWithUnit } from '$lib/toDateTime';
	import { formatOffset, isRealtime, minuteOffset, offsetTextClass } from '$lib/timeOffset';
	import { cn } from '$lib/utils';

	// A corner marker for a route badge with the leg's real-time offset where it is
	// boarded. It sits on a background-coloured base because the badge is filled with
	// the route colour, and hangs low enough to clear the descenders of the route
	// name. Like VehicleSignalBadge, it sits inside a button, so its parent must be
	// positioned.
	const { leg, class: className }: { leg: Leg; class?: string } = $props();

	const minutes = $derived(
		isRealtime(
			leg.from.departureTimestampReason,
			leg.realTime,
			leg.startTime,
			leg.scheduledStartTime
		)
			? minuteOffset(Date.parse(leg.startTime), Date.parse(leg.scheduledStartTime))
			: 0
	);
	const label = $derived(
		(minutes > 0 ? t.lateAt : t.earlyAt)(formatMinutesWithUnit(Math.abs(minutes)), leg.from.name)
	);
</script>

{#if minutes}
	<span
		role="img"
		aria-label={label}
		title={label}
		class={cn(
			'absolute -bottom-2 -right-2 rounded-full bg-background px-1 text-xs leading-4 tabular-nums',
			offsetTextClass(minutes),
			className
		)}>{formatOffset(minutes)}</span
	>
{/if}
