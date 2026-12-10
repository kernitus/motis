<script lang="ts" module>
	import { language } from '$lib/i18n/translation';
	import { readable } from 'svelte/store';

	const minute = 60_000;
	const hour = 60 * minute;
	const day = 24 * hour;
	const staleAfter = 3 * minute;
	const now = readable(0, (set) => {
		const update = () => set(Date.now());
		update();
		const timer = setInterval(update, 15_000);
		return () => clearInterval(timer);
	});
	const relativeTime = new Intl.RelativeTimeFormat(language, { style: 'short' });
	const coordinates = new Intl.NumberFormat(language, { maximumFractionDigits: 5 });
</script>

<script lang="ts">
	import { Rss } from '@lucide/svelte';
	import type { VehiclePosition } from '@motis-project/motis-client';
	import { Tooltip } from 'bits-ui';
	import { t } from '$lib/i18n/translation';
	import { buttonVariants } from '$lib/components/ui/button';
	import { formatDate, formatTime, getTz, isSameDay } from '$lib/toDateTime';

	const { position, timeZone }: { position: VehiclePosition; timeZone: string | undefined } =
		$props();
	let open = $state(false);
	const observedAt = $derived(new Date(position.observedAt));
	const nearbyName = $derived(position.nearbyStopName || position.nearbyStreetName);
	const age = $derived($now - observedAt.getTime());
	const stale = $derived(age >= staleAfter);
	const valid = $derived(
		Number.isFinite(observedAt.getTime()) &&
			age >= 0 &&
			Number.isFinite(position.lat) &&
			Math.abs(position.lat) <= 90 &&
			Number.isFinite(position.lon) &&
			Math.abs(position.lon) <= 180
	);
	const relativeAge = $derived.by(() => {
		if (age < hour) {
			return relativeTime.format(-Math.floor(age / minute), 'minute');
		}
		if (age < day) {
			return relativeTime.format(-Math.floor(age / hour), 'hour');
		}
		return relativeTime.format(-Math.floor(age / day), 'day');
	});
</script>

{#if valid}
	<Tooltip.Root bind:open disableCloseOnTriggerClick ignoreNonKeyboardFocus>
		<Tooltip.Trigger
			aria-label={stale ? t.vehiclePosition.staleReport : t.vehiclePosition.label}
			title=""
			class={buttonVariants({
				variant: 'ghost',
				size: 'icon',
				class: `size-6 shrink-0 ${stale ? 'text-muted-foreground hover:text-muted-foreground' : 'text-emerald-700 dark:text-emerald-400'}`
			})}
			onclick={(event) => {
				event.stopPropagation();
				open = 'pointerType' in event && event.pointerType === 'touch' ? !open : true;
			}}
		>
			<Rss
				aria-hidden="true"
				class={stale ? '[&_path]:opacity-80 [&_path]:[stroke-dasharray:3_4]' : undefined}
			/>
		</Tooltip.Trigger>
		<Tooltip.Portal>
			<Tooltip.Content
				role="tooltip"
				side="right"
				sideOffset={6}
				collisionPadding={8}
				hideWhenDetached
				class="z-50 max-w-[min(16rem,calc(100vw_-_1rem))] rounded-md border bg-popover px-3 py-2 text-sm text-popover-foreground shadow-md"
			>
				{@const offset = getTz(observedAt, timeZone)}
				<p class="font-medium">
					{#if stale}
						{t.vehiclePosition.staleReport} · {relativeAge}
					{:else}
						{age < minute ? t.vehiclePosition.justSeen : t.vehiclePosition.lastSeen(relativeAge)}
					{/if}
				</p>
				<p class="text-muted-foreground">
					<time datetime={position.observedAt}>
						{isSameDay(observedAt, new Date($now), timeZone)
							? ''
							: formatDate(observedAt, timeZone) + ' '}
						{formatTime(observedAt, timeZone)}
						{offset ? ' ' + offset : ''}
					</time>
					·
					{nearbyName
						? t.vehiclePosition.near(nearbyName)
						: `${coordinates.format(position.lat)}, ${coordinates.format(position.lon)}`}
				</p>
			</Tooltip.Content>
		</Tooltip.Portal>
	</Tooltip.Root>
{/if}
