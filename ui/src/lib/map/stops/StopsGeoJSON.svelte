<script lang="ts">
	import Layer from '$lib/map/Layer.svelte';
	import GeoJSON from '$lib/map/GeoJSON.svelte';
	import type { Itinerary, Leg, Place } from '@motis-project/motis-client';
	import { onClickStop } from '../../utils';
	import { getColor } from '../../modeStyle';
	import { shownStopCode, stopLabelExpression } from '$lib/stopCode';

	let {
		itinerary = $bindable(),
		theme
	}: {
		itinerary: Itinerary;
		theme: 'dark' | 'light';
	} = $props();

	// The label and stop number of a stop. A stop without a number to show has
	// none in its properties at all, which the label layer tests for.
	const labelOf = (p: Place) => {
		const stopCode = shownStopCode(p.stopCode, p.name);
		return { label: p.name, ...(stopCode ? { stopCode } : {}) };
	};

	function stopsToGeoJSON(legs: Leg[]): GeoJSON.GeoJSON {
		return {
			type: 'FeatureCollection',
			features: legs
				.filter((l) => {
					return l.mode !== 'WALK' && l.mode !== 'BIKE' && l.mode !== 'CAR';
				})
				.flatMap((l) => {
					const stops = [
						{
							type: 'Feature' as const,
							geometry: { type: 'Point' as const, coordinates: [l.from.lon, l.from.lat] },
							properties: {
								stopId: l.from.stopId,
								name: l.from.name,
								...labelOf(l.from),
								time: l.from.arrival ?? l.from.departure,
								color: getColor(l)[0]
							}
						},
						{
							type: 'Feature' as const,
							geometry: { type: 'Point' as const, coordinates: [l.to.lon, l.to.lat] },
							properties: {
								stopId: l.to.stopId,
								name: l.to.name,
								...labelOf(l.to),
								time: l.to.arrival,
								color: getColor(l)[0]
							}
						}
					];
					const intermediateStops = l.intermediateStops
						? l.intermediateStops.map((s) => ({
								type: 'Feature' as const,
								geometry: {
									type: 'Point' as const,
									coordinates: [s.lon, s.lat]
								},
								properties: {
									stopId: s.stopId,
									name: s.name,
									...labelOf(s),
									time: s.arrival,
									color: getColor(l)[0]
								}
							}))
						: [];

					return [...stops, ...intermediateStops];
				})
		};
	}
	const geojson = $derived(stopsToGeoJSON(itinerary.legs));
</script>

<GeoJSON id="stops" data={geojson}>
	<Layer
		id="stops"
		type="circle"
		beforeLayerId="itinerary-anchor"
		layout={{}}
		filter={['all']}
		paint={{
			'circle-radius': 5,
			'circle-color': 'white',
			'circle-stroke-width': 4,
			'circle-stroke-color': ['get', 'color']
		}}
		onclick={(e) => {
			const s = e.features?.[0];
			if (!s?.properties?.stopId) {
				return;
			}
			console.log('Clicked Stop:', s.properties.name);
			onClickStop(s.properties.name, s.properties.stopId, new Date(s.properties.time));
		}}
		onmousemove={(_, map) => (map.getCanvas().style.cursor = 'pointer')}
		onmouseleave={(_, map) => (map.getCanvas().style.cursor = '')}
	/>
	<Layer
		id="intermediate-stops-name"
		type="symbol"
		beforeLayerId="itinerary-anchor"
		layout={{
			'text-field': stopLabelExpression(theme == 'dark' ? '#bbbbbb' : '#555555'),
			'text-font': ['Noto Sans Regular'],
			'text-size': 12,
			'text-offset': [0, 1],
			'text-anchor': 'top'
		}}
		filter={true}
		paint={{
			'text-halo-width': 2,
			// Use a darker hue of the line color for dark theme and a lighter hue for light theme
			'text-halo-color': [
				'interpolate-hcl',
				['linear'],
				0.6,
				0,
				['get', 'color'],
				1,
				theme == 'dark' ? '#000' : '#fff'
			],
			'text-color': theme == 'dark' ? '#fff' : '#000'
		}}
	/>
</GeoJSON>
