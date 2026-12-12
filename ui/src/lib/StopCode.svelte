<script lang="ts">
	import { t } from '$lib/i18n/translation';
	import { compactStopCodes, shownStopCode, shownStopCodes } from './stopCode';
	import { cn } from './utils';

	let {
		code,
		codes,
		name,
		variant = 'badge',
		class: className
	}: {
		// The number on the stop's pole, if it has one.
		code: string | undefined | null;
		// Without one number, those of the poles the stop groups, if any.
		codes?: string[] | null;
		// The name shown beside it, which may already contain the number.
		name: string | undefined | null;
		variant?: 'badge' | 'suggestion';
		class?: string;
	} = $props();

	const single = $derived(shownStopCode(code, name));
	const several = $derived(single ? [] : shownStopCodes(codes, name));
	const shown = $derived(single ?? (several.length ? compactStopCodes(several) : undefined));
	const suggestion = $derived(variant === 'suggestion');
	const description = $derived(
		single
			? t.stopNumber(single)
			: several.length === 1
				? t.stopNumber(several[0])
				: t.stopNumbers(several.join(', '))
	);
</script>

<!-- Assistive technology gets the full list even when the visible badge is compacted. -->
{#if shown}
	<span
		class={cn(
			'rounded text-xs leading-4 tabular-nums',
			suggestion
				? 'inline-flex max-w-full items-center gap-1 self-start border border-foreground/30 px-1 py-px font-medium'
				: 'inline-block shrink-0 whitespace-nowrap bg-muted px-1 align-baseline font-normal text-muted-foreground',
			className
		)}
		title={!suggestion || several.length > 3 ? description : undefined}
	>
		<span class="sr-only">{description}</span>
		{#if suggestion}
			<svg
				aria-hidden="true"
				class="size-3.5 shrink-0"
				viewBox="0 0 16 16"
				fill="none"
				stroke="currentColor"
				stroke-width="1.5"
				stroke-linecap="round"
			>
				<rect x="2.75" y="1.75" width="10.5" height="7.5" rx="1.5" />
				<path d="M5.5 5.5h5M8 9.25v4.5" />
			</svg>
		{/if}
		<span aria-hidden="true" class={suggestion ? 'min-w-0 break-words' : undefined}>
			{shown}
		</span>
	</span>
{/if}
