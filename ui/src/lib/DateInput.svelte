<script lang="ts">
	import { LoaderCircle, TimerReset } from '@lucide/svelte';
	import Button from '$lib/components/ui/button/button.svelte';
	import { t } from '$lib/i18n/translation';
	import { cn } from './utils';

	let {
		value = $bindable(),
		class: className,
		followingClock = true,
		onFollowClock,
		onSearchAgain,
		searchingAgain = false,
		searchAgainDisabled = false
	}: {
		value: Date;
		class?: string;
		// With onFollowClock, a time the user chose can be dropped to go back to
		// the current time.
		followingClock?: boolean;
		onFollowClock?: () => void;
		// With onSearchAgain as well, the same control stays while the time follows
		// the clock and then searches again from now. searchingAgain shows that such
		// a search is under way.
		onSearchAgain?: () => void;
		searchingAgain?: boolean;
		// Keeps the control in place but unusable while there is nothing to search.
		searchAgainDisabled?: boolean;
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
	<!-- The control follows the field, except on a narrow touch screen, where it
	covers the trailing edge of the field so that the controls beside the field
	stay on its row. That edge holds the field's own picker icon, which a touch
	screen does not need, as a tap anywhere on the field opens the picker. With a
	mouse the icon stays in reach, and a narrow window may wrap the row instead.
	Either way the field itself does not move. -->
	<div class="relative flex items-center gap-1">
		{@render input()}
		{#if !followingClock || onSearchAgain}
			{@const label = followingClock ? t.searchAgain : t.useCurrentTime}
			<!-- Over the field, the backing hides its picker icon even while the
			disabled button is dimmed. It holds the tooltip, as a disabled button lets
			the pointer through to it. -->
			<span
				class="flex w-9 max-md:[@media(pointer:coarse)]:absolute max-md:[@media(pointer:coarse)]:inset-y-px max-md:[@media(pointer:coarse)]:right-px max-md:[@media(pointer:coarse)]:w-8 max-md:[@media(pointer:coarse)]:rounded-r-md max-md:[@media(pointer:coarse)]:bg-background"
				title={label}
			>
				<Button
					variant="ghost"
					size="icon"
					class="h-9 w-full max-md:[@media(pointer:coarse)]:h-full max-md:[@media(pointer:coarse)]:rounded-l-none"
					aria-label={label}
					aria-busy={followingClock && searchingAgain}
					disabled={followingClock && searchAgainDisabled}
					onclick={followingClock ? onSearchAgain : onFollowClock}
				>
					{#if followingClock && searchingAgain}
						<LoaderCircle class="w-5 h-5 animate-spin" />
					{:else}
						<TimerReset class="w-5 h-5" />
					{/if}
				</Button>
			</span>
		{/if}
	</div>
{:else}
	{@render input()}
{/if}
