<script lang="ts">
	import { ChevronDown } from '@lucide/svelte';
	import type { FareProduct } from '@motis-project/motis-client';
	import { language, t } from '$lib/i18n/translation';
	import { SvelteMap } from 'svelte/reactivity';

	const { products }: { products: FareProduct[] } = $props();
	const primary = $derived(
		products.find((product) => product.riderCategory?.isDefaultFareCategory) ?? products[0]
	);
	const groups = $derived.by(() => {
		const byProduct = new SvelteMap<string, FareProduct[]>();
		for (const product of products) {
			const key = productKey(product);
			const group = byProduct.get(key);
			if (group) group.push(product);
			else byProduct.set(key, [product]);
		}
		return Array.from(byProduct);
	});

	function productKey({ name, currency, media }: FareProduct) {
		return JSON.stringify([name, currency, media?.fareMediaType, media?.fareMediaName]);
	}

	function formatPrice({ amount, currency }: FareProduct) {
		if (!/^[A-Z]{3}$/.test(currency)) return `${amount} ${currency}`;
		return new Intl.NumberFormat(language, { style: 'currency', currency }).format(amount);
	}

	function mediaName(product: FareProduct) {
		return product.media?.fareMediaName || product.media?.fareMediaType;
	}

	function eligibilityLink(product: FareProduct) {
		const url = product.riderCategory?.eligibilityUrl;
		return /^https?:\/\//i.test(url ?? '') ? url : undefined;
	}
</script>

{#snippet price(product: FareProduct)}
	<span class="font-semibold tabular-nums whitespace-nowrap">{formatPrice(product)}</span>
{/snippet}

{#snippet preview(product: FareProduct)}
	<span class="min-w-0 flex-1 text-left">
		<span class="block font-medium">{product.name}</span>
		{#if product.riderCategory || product.media}
			<span class="block text-xs text-muted-foreground">
				{product.riderCategory?.riderCategoryName}
				{#if product.riderCategory && product.media}·{/if}
				{mediaName(product)}
			</span>
		{/if}
	</span>
	{@render price(product)}
{/snippet}

{#if primary && products.length > 1}
	<details class="group mb-2 overflow-hidden rounded-md border text-sm">
		<summary
			class="flex cursor-pointer list-none items-center gap-2 px-3 py-2 hover:bg-muted/50 [&::-webkit-details-marker]:hidden"
		>
			{@render preview(primary)}
			<ChevronDown
				class="size-4 shrink-0 text-muted-foreground group-open:rotate-180"
				aria-hidden="true"
			/>
		</summary>
		<div aria-label={t.ticketOptions} role="group" class="space-y-2 border-t px-3 py-2">
			{#each groups as [key, group] (key)}
				{@const product = group[0]}
				<div>
					{#if key !== productKey(primary)}
						<p class="font-medium">{product.name}</p>
						{#if product.media}
							<p class="text-xs text-muted-foreground">{mediaName(product)}</p>
						{/if}
					{/if}
					<dl class="space-y-1">
						{#each group as variant (variant)}
							{@const url = eligibilityLink(variant)}
							<div class="flex items-start justify-between gap-2 text-sm">
								<dt class="min-w-0">
									{#if url}
										<a class="underline underline-offset-2" href={url}>
											{variant.riderCategory?.riderCategoryName}
										</a>
									{:else}
										{variant.riderCategory?.riderCategoryName ?? t.ticket}
									{/if}
								</dt>
								<dd>{@render price(variant)}</dd>
							</div>
						{/each}
					</dl>
				</div>
			{/each}
		</div>
	</details>
{:else if primary}
	<div class="mb-2 flex items-center gap-2 rounded-md border px-3 py-2 text-sm">
		{@render preview(primary)}
	</div>
{/if}
