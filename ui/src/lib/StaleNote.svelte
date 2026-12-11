<script lang="ts">
	import { t } from '$lib/i18n/translation';
	import { formatTime } from './toDateTime';
	import { cn } from './utils';

	let {
		since,
		class: className
	}: {
		// When the shown results last arrived, if refreshing them has failed for
		// long enough to say so.
		since: number | undefined;
		class?: string;
	} = $props();
</script>

<!-- Present while empty, so that assistive technology hears the note when it
appears. Empty, it takes no space. -->
<p role="status" class={cn('text-xs text-muted-foreground', since && 'py-1', className)}>
	{#if since}
		{t.notUpdatedSince(formatTime(new Date(since), undefined))}
	{/if}
</p>
