<script lang="ts">
	import { t } from '$lib/i18n/translation';
	import { compactStopCodes, shownStopCode, shownStopCodes } from './stopCode';
	import { cn } from './utils';

	let {
		code,
		codes,
		name,
		class: className
	}: {
		// The number on the stop's pole, if it has one.
		code: string | undefined | null;
		// Without one number, those of the poles the stop groups, if any.
		codes?: string[] | null;
		// The name shown beside it, which may already contain the number.
		name: string | undefined | null;
		class?: string;
	} = $props();

	const single = $derived(shownStopCode(code, name));
	const several = $derived(single ? [] : shownStopCodes(codes, name));
	const shown = $derived(single ?? (several.length ? compactStopCodes(several) : undefined));
	const description = $derived(
		single
			? t.stopNumber(single)
			: several.length === 1
				? t.stopNumber(several[0])
				: t.stopNumbers(several.join(', '))
	);
</script>

<!-- The number never shrinks or wraps; where room is short the name beside it
gives way. Assistive technology reads it as a stop number, or as the list of
all of them where several are shown in short. -->
{#if shown}
	<span
		class={cn(
			'inline-block shrink-0 whitespace-nowrap rounded bg-muted px-1 align-baseline text-xs font-normal leading-4 tabular-nums text-muted-foreground',
			className
		)}
		title={description}
	>
		<span class="sr-only">{description}</span>
		<span aria-hidden="true">{shown}</span>
	</span>
{/if}
