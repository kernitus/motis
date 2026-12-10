import { expect, test, type Page } from '@playwright/test';
import polyline from '@mapbox/polyline';
import type { Itinerary, Leg, Place, VehiclePosition } from '@motis-project/motis-client';

const now = '2026-12-10T09:05:00Z';
const tripId = '20261210_09:00_test_r1';

function call(name: string, longitude: number, arrival: string, departure = arrival): Place {
	return {
		name,
		stopId: `test_${name.replaceAll(' ', '_').toLowerCase()}`,
		tz: 'Europe/Dublin',
		lat: 53.35,
		lon: longitude,
		arrival,
		departure,
		scheduledArrival: arrival,
		scheduledDeparture: departure
	};
}

const from = call('West Station', -6.31, '2026-12-10T09:00:00Z');
const quay = call('Quay Station', -6.27, '2026-12-10T09:05:00Z', '2026-12-10T09:05:30Z');
const hill = call('Hill Station', -6.23, '2026-12-10T09:10:00Z');
const to = call('East Station', -6.19, '2026-12-10T09:20:00Z');
const firstReport: VehiclePosition = {
	observedAt: '2026-12-10T09:04:55Z',
	lat: quay.lat,
	lon: quay.lon,
	nearbyStopName: quay.name
};
const movedReport: VehiclePosition = {
	observedAt: '2026-12-10T09:05:50Z',
	lat: 53.35,
	lon: -6.25,
	nearbyStreetName: 'Harbour Road'
};

function journey(vehiclePosition?: VehiclePosition): Itinerary {
	const leg: Leg = {
		tripId,
		displayName: 'R1',
		mode: 'REGIONAL_RAIL',
		from,
		to,
		startTime: from.departure!,
		endTime: to.arrival!,
		scheduledStartTime: from.scheduledDeparture!,
		scheduledEndTime: to.scheduledArrival!,
		duration: 1200,
		scheduled: true,
		realTime: false,
		intermediateStops: [quay, hill],
		legGeometry: {
			points: polyline.encode(
				[from, quay, hill, to].map((p) => [p.lat, p.lon]),
				6
			),
			precision: 6,
			length: 4
		},
		vehiclePosition
	};
	return {
		id: 'test_r1_journey',
		legs: [leg],
		startTime: leg.startTime,
		endTime: leg.endTime,
		duration: leg.duration,
		transfers: 0
	};
}

async function openBoard(page: Page) {
	await page.route('**/api/v1/map/initial', (route) =>
		route.fulfill({
			json: { lat: from.lat, lon: from.lon, zoom: 13, serverConfig: {} }
		})
	);
	await page.route('**/tiles/**/*.mvt', (route) => route.fulfill({ body: Buffer.alloc(0) }));
	await page.route('**/api/v1/rentals**', (route) =>
		route.fulfill({
			json: { providerGroups: [], providers: [], stations: [], vehicles: [], zones: [] }
		})
	);
	await page.route('**/api/v6/stoptimes?*', (route) =>
		route.fulfill({
			json: {
				place: from,
				previousPageCursor: '',
				nextPageCursor: '',
				stopTimes: [
					{
						tripId,
						displayName: 'R1',
						mode: 'REGIONAL_RAIL',
						realTime: false,
						place: from,
						tripFrom: from,
						tripTo: to,
						vehiclePosition: firstReport
					}
				]
			}
		})
	);
	await page.goto(
		'/?language=en&' + new URLSearchParams({ stopId: from.stopId!, time: from.departure! })
	);
	await expect(page.getByRole('heading', { name: 'Departures at West Station' })).toBeVisible();
	await page.waitForURL((u) => !!u.hash);
}

test.use({ viewport: { width: 1440, height: 900 } });

test('opening a train follows its reports and shows a clearly labelled stop estimate after GPS is lost', async ({
	page
}) => {
	await page.clock.install({ time: new Date(now) });
	let position: VehiclePosition | undefined = firstReport;
	await page.route('**/api/v6/trip?*', (route) => route.fulfill({ json: journey(position) }));
	await openBoard(page);

	const markers = page.locator('.maplibregl-marker');
	const mapPosition = markers.getByRole('button', { name: 'Vehicle position' });
	await expect(mapPosition).toHaveCount(0);
	const boardHash = new URL(page.url()).hash;
	await page.getByRole('button', { name: 'R1', exact: true }).click();
	await expect(page.getByRole('heading', { name: 'Journey Details' })).toBeVisible();
	await expect(page.getByText('Near Quay Station', { exact: true })).toBeVisible();
	await expect(mapPosition).toBeVisible();
	await page.waitForURL((u) => !!u.hash && u.hash !== boardHash);

	const firstMarker = markers.filter({
		has: page.getByRole('button', { name: 'Vehicle position' })
	});
	const originalTransform = await firstMarker.evaluate((el) => getComputedStyle(el).transform);
	await page.locator('summary').filter({ hasText: '2 intermediate stops' }).click();
	const quayRow = page
		.getByRole('button', { name: quay.name, exact: true })
		.locator(
			'xpath=ancestor::div[contains(concat(" ", normalize-space(@class), " "), " relative ")][1]'
		);
	await expect(quayRow.locator('svg.lucide-rss')).toBeVisible();

	const refreshTrip = async (minutes = 1) => {
		await Promise.all([
			page.waitForResponse(
				(r) =>
					new URL(r.url()).pathname === '/api/v6/trip' &&
					new URL(r.url()).searchParams.get('tripId') === tripId &&
					r.ok()
			),
			page.clock.fastForward(minutes * 60_000)
		]);
	};
	position = movedReport;
	await refreshTrip();
	await expect(page.getByText('Near Harbour Road', { exact: true })).toBeVisible();
	await expect
		.poll(() => firstMarker.evaluate((el) => getComputedStyle(el).transform))
		.not.toBe(originalTransform);

	await refreshTrip(3);
	await expect(markers.getByRole('button', { name: 'Stale GPS report' })).toBeVisible();
	await expect(page.getByText('Based on stop times', { exact: true })).toBeVisible();
	await expect(
		markers.getByText('Estimated next stop · Hill Station', { exact: true })
	).toBeVisible();

	position = undefined;
	await refreshTrip();
	await expect(
		markers.getByRole('button', { name: /^(Vehicle position|Stale GPS report)$/ })
	).toHaveCount(0);
	const nextStation = markers.getByText('Estimated next stop · East Station', { exact: true });
	await expect(nextStation).toBeVisible();

	await page.goBack();
	await expect(page.getByRole('heading', { name: 'Departures at West Station' })).toBeVisible();
	await expect(nextStation).toHaveCount(0);
});
