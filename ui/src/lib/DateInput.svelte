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
		// the current time. Its button keeps its place while hidden, so that
		// showing it moves nothing.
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
	<div class="flex items-center gap-1">
		{@render input()}
		<Button
			variant="ghost"
			size="icon"
			class={followingClock ? 'invisible' : undefined}
			title={t.useCurrentTime}
			aria-label={t.useCurrentTime}
			onclick={onFollowClock}
		>
			<TimerReset class="w-5 h-5" />
		</Button>
	</div>
{:else}
	{@render input()}
{/if}
