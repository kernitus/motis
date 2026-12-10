<script lang="ts" module>
	import { language } from '$lib/i18n/translation';
	const coordinates = new Intl.NumberFormat(language, { maximumFractionDigits: 5 });
</script>

<script lang="ts">
	import VehicleSignal from '$lib/VehicleSignal.svelte';
	import type { VehiclePosition } from '@motis-project/motis-client';
	import { Tooltip } from 'bits-ui';
	import { t } from '$lib/i18n/translation';
	import {
		vehicleClock,
		vehiclePositionAge,
		vehiclePositionStaleAfter,
		isValidObservation
	} from '$lib/vehicleClock';
	import { buttonVariants } from '$lib/components/ui/button';
	import { formatDate, formatTime, getTz, isSameDay } from '$lib/toDateTime';

	const {
		position,
		timeZone,
		mapMarker = false
	}: { position: VehiclePosition; timeZone: string | undefined; mapMarker?: boolean } = $props();
	let open = $state(false);
	const observedAt = $derived(new Date(position.observedAt));
	const nearbyName = $derived(position.nearbyStopName || position.nearbyStreetName);
	const age = $derived($vehicleClock - observedAt.getTime());
	const stale = $derived(age >= vehiclePositionStaleAfter);
	const valid = $derived(isValidObservation(position, $vehicleClock));
	const relativeAge = $derived(vehiclePositionAge(position.observedAt, $vehicleClock));
</script>

{#if valid}
	<Tooltip.Root bind:open disableCloseOnTriggerClick ignoreNonKeyboardFocus>
		<Tooltip.Trigger
			aria-label={stale ? t.vehiclePosition.staleReport : t.vehiclePosition.label}
			title=""
			class={buttonVariants({
				variant: 'ghost',
				size: 'icon',
				class: `${mapMarker ? 'size-9 rounded-full border-2 border-current bg-background shadow-md [&_svg]:size-5' : 'size-6'} shrink-0 ${stale ? 'text-muted-foreground hover:text-muted-foreground' : 'text-emerald-700 dark:text-emerald-400'}`
			})}
			onclick={(event) => {
				event.stopPropagation();
				open = 'pointerType' in event && event.pointerType === 'touch' ? !open : true;
			}}
		>
			<VehicleSignal {stale} />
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
						{age < 60_000 ? t.vehiclePosition.justSeen : t.vehiclePosition.lastSeen(relativeAge)}
					{/if}
				</p>
				<p class="text-muted-foreground">
					<time datetime={position.observedAt}>
						{isSameDay(observedAt, new Date($vehicleClock), timeZone)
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
