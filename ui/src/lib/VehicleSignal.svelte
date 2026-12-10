<script lang="ts">
	import { Rss } from '@lucide/svelte';
	import { cn } from '$lib/utils';

	let { stale, class: className }: { stale: boolean; class?: string } = $props();
</script>

<Rss
	aria-hidden="true"
	class={cn(
		stale
			? 'text-muted-foreground [&_path]:opacity-80 [&_path]:[stroke-dasharray:3_4]'
			: 'text-emerald-700 dark:text-emerald-400',
		className
	)}
/>
