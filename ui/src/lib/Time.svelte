<script module lang="ts">
	import { language } from '$lib/i18n/translation';

	const offsetWithUnit = new Intl.NumberFormat(language, {
		style: 'unit',
		unit: 'minute',
		unitDisplay: 'long',
		signDisplay: 'always'
	});
</script>

<script lang="ts">
	import { formatTime } from './toDateTime';
	import { cn } from './utils';

	let {
		class: className,
		timestamp,
		scheduledTimestamp,
		isRealtime,
		variant,
		timeZone,
		arriveBy,
		showOffset = false
	}: {
		class?: string;
		timestamp: string;
		scheduledTimestamp: string;
		isRealtime: boolean;
		variant: 'schedule' | 'realtime' | 'realtime-show-always';
		timeZone: string | undefined;
		arriveBy?: boolean | undefined;
		showOffset?: boolean;
	} = $props();

	const t = $derived(new Date(timestamp));
	const scheduled = $derived(new Date(scheduledTimestamp));
	// Match the clock minutes the passenger sees, even when the feed supplies seconds.
	const offsetMinutes = $derived(
		Math.floor(t.getTime() / 60000) - Math.floor(scheduled.getTime() / 60000)
	);
	const delayMinutes = $derived((t.getTime() - scheduled.getTime()) / 60000);
	const highDelay = $derived(isRealtime && delayMinutes > 3);
	const lowDelay = $derived(isRealtime && delayMinutes <= 3);
	const early = $derived(isRealtime && delayMinutes <= -1);
	const notOnTime = $derived(arriveBy ? highDelay : highDelay || early);
	const roughlyOnTime = $derived(arriveBy ? lowDelay : lowDelay && !early);
	const isValidDate = $derived(scheduled instanceof Date && !isNaN(scheduled.getTime()));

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
		<div>
			{formatTime(scheduled, timeZone)}
		</div>
		<div class="text-xs font-normal">{isSameAsBrowserTimezone() ? '' : timeZoneOffset}</div>
	{:else if variant === 'realtime-show-always' || (variant === 'realtime' && isRealtime)}
		<span
			class:text-destructive={showOffset ? offsetMinutes > 0 : notOnTime}
			class:text-green-600={showOffset ? offsetMinutes < 0 : roughlyOnTime}
		>
			{formatTime(t, timeZone)}
			{#if showOffset && offsetMinutes}
				{@const description = offsetWithUnit.format(offsetMinutes)}
				<span class="text-xs tabular-nums" title={description} aria-hidden="true">
					{offsetMinutes > 0 ? '+' : '−'}{Math.abs(offsetMinutes)}
				</span>
				<span class="sr-only">{description}</span>
			{/if}
		</span>
		{#if variant === 'realtime-show-always' && !isSameAsBrowserTimezone()}
			<div class="text-xs font-normal">
				{isSameAsBrowserTimezone() ? '' : timeZoneOffset}
			</div>
		{/if}
	{/if}
</div>
