<script lang="ts">
	import type { VehiclePosition as Observation } from '@motis-project/motis-client';
	import { language } from '$lib/i18n/translation';
	import VehiclePosition from './VehiclePosition.svelte';
	import { formatOffsetWithUnit, formatTime } from './toDateTime';
	import { formatOffset, minuteOffset, offsetTextClass } from './timeOffset';
	import { cn } from './utils';

	let {
		class: className,
		timestamp,
		scheduledTimestamp,
		isRealtime,
		variant,
		timeZone,
		vehiclePosition
	}: {
		class?: string;
		timestamp: string;
		scheduledTimestamp: string;
		isRealtime: boolean;
		variant: 'schedule' | 'realtime' | 'realtime-show-always' | 'compact';
		timeZone: string | undefined;
		vehiclePosition?: Observation;
	} = $props();

	const t = $derived(new Date(timestamp));
	const scheduled = $derived(new Date(scheduledTimestamp));
	const offsetMinutes = $derived(isRealtime ? minuteOffset(t.getTime(), scheduled.getTime()) : 0);
	const isValidDate = $derived(scheduled instanceof Date && !isNaN(scheduled.getTime()));
	const displayTime = $derived(isRealtime || !isValidDate ? t : scheduled);

	const timeZoneOffset = $derived(
		isValidDate
			? new Intl.DateTimeFormat(language, { timeZone, timeZoneName: 'shortOffset' })
					.formatToParts(scheduled)
					.find((part) => part.type === 'timeZoneName')!.value
			: undefined
	);
	const isSameAsBrowserTimezone = $derived(() => {
		if (!isValidDate) return false;
		return (
			new Intl.DateTimeFormat(language, { timeZoneName: 'shortOffset' })
				.formatToParts(scheduled)
				.find((part) => part.type === 'timeZoneName')!.value == timeZoneOffset
		);
	});
</script>

<div class={cn('text-nowrap flex flex-col', className)} title={timeZoneOffset}>
	{#if variant == 'schedule'}
		<div class={vehiclePosition ? 'inline-flex items-center gap-0.5' : undefined}>
			{formatTime(scheduled, timeZone)}
			{#if vehiclePosition}
				<VehiclePosition position={vehiclePosition} {timeZone} />
			{/if}
		</div>
		<div class="text-xs font-normal">{isSameAsBrowserTimezone() ? '' : timeZoneOffset}</div>
	{:else if variant !== 'realtime' || isRealtime}
		<div class={vehiclePosition ? 'inline-flex items-center gap-0.5' : undefined}>
			<span class={offsetTextClass(offsetMinutes)}>
				{formatTime(displayTime, timeZone)}
				{#if offsetMinutes}
					{@const description = formatOffsetWithUnit(offsetMinutes)}
					<span class="text-xs tabular-nums" title={description} aria-hidden="true">
						{formatOffset(offsetMinutes)}
					</span>
					<span class="sr-only">{description}</span>
				{/if}
			</span>
			{#if vehiclePosition}
				<VehiclePosition position={vehiclePosition} {timeZone} />
			{/if}
		</div>
		{#if variant === 'realtime-show-always' && !isSameAsBrowserTimezone()}
			<div class="text-xs font-normal">
				{isSameAsBrowserTimezone() ? '' : timeZoneOffset}
			</div>
		{/if}
	{/if}
</div>
