<script lang="ts">
	import { TimerReset } from '@lucide/svelte';
	import Button from '$lib/components/ui/button/button.svelte';
	import { t } from '$lib/i18n/translation';
	import { cn } from './utils';

	let {
		value = $bindable(),
		class: className,
		followingClock = true,
		onFollowClock
	}: {
		value: Date;
		class?: string;
		// With onFollowClock, a time the user chose can be dropped to go back to
		// the current time.
		followingClock?: boolean;
		onFollowClock?: () => void;
	} = $props();

	let el: undefined | HTMLInputElement;

	$effect(() => {
		if (el !== undefined) {
			value.setSeconds(0, 0);
			const dateTimeLocalValue = new Date(value.getTime() - value.getTimezoneOffset() * 60000)
				.toISOString()
				.slice(0, -1);
			el.value = dateTimeLocalValue;
		}
	});
</script>

{#snippet input()}
	<input
		type="datetime-local"
		class={cn(
			'flex h-9 rounded-md border border-input bg-transparent px-3 py-1 text-sm shadow-sm transition-colors file:border-0 file:bg-transparent file:text-sm file:font-medium placeholder:text-muted-foreground focus-visible:outline-none focus-visible:ring-1 focus-visible:ring-ring disabled:cursor-not-allowed disabled:opacity-50',
			className
		)}
		bind:this={el}
		onchange={(e) => {
			// @ts-expect-error target exists, value exists
			const dateTimeLocalValue = e.target!.value!;
			const fakeUtcTime = new Date(`${dateTimeLocalValue}Z`);
			if (!isNaN(fakeUtcTime.getTime())) {
				/* eslint-disable-next-line svelte/prefer-svelte-reactivity */
				value = new Date(fakeUtcTime.getTime() + fakeUtcTime.getTimezoneOffset() * 60000);
			}
		}}
	/>
{/snippet}

{#if onFollowClock}
	<!-- Hidden, the button takes no room, so that the controls beside the field
	stay on its row on a phone. Shown on a narrow screen, it covers the trailing
	edge of the field, where the field's own picker icon is; a touch screen opens
	the picker wherever the field is tapped. On a wider screen it follows the
	field. Either way the field itself does not move. -->
	<div class="relative flex items-center gap-1">
		{@render input()}
		{#if !followingClock}
			<Button
				variant="ghost"
				size="icon"
				class="absolute inset-y-px right-px h-auto w-8 rounded-l-none bg-background md:static md:h-9 md:w-9 md:rounded-md md:bg-transparent"
				title={t.useCurrentTime}
				aria-label={t.useCurrentTime}
				onclick={onFollowClock}
			>
				<TimerReset class="w-5 h-5" />
			</Button>
		{/if}
	</div>
{:else}
	{@render input()}
{/if}
