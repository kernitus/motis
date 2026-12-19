import { expect, test, type Response } from '@playwright/test';
import polyline from '@mapbox/polyline';
import type { Itinerary, Leg, Place, VehiclePosition } from '@motis-project/motis-client';

const time = (hhmmss: string) => `2026-12-10T${hhmmss}Z`;

function call(name: string, longitude: number, at: string): Place {
	return {
		name,
		stopId: `test_${name.replaceAll(' ', '_').toLowerCase()}`,
		tz: 'Europe/Dublin',
		lat: 53.35,
		lon: longitude,
		arrival: time(at),
		departure: time(at),
		scheduledArrival: time(at),
		scheduledDeparture: time(at)
	};
}

const museum = call('Museum', -6.31, '09:00:00');
const market = call('Market', -6.27, '09:10:00');
const airport = call('Airport', -6.19, '09:40:00');

function bus(displayName: string, from: Place, to: Place, vehiclePosition?: VehiclePosition): Leg {
	return {
		tripId: `test_${displayName}`,
		displayName,
		headsign: to.name,
		mode: 'BUS',
		from,
		to,
		startTime: from.departure!,
		endTime: to.arrival!,
		scheduledStartTime: from.scheduledDeparture!,
		scheduledEndTime: to.scheduledArrival!,
		duration: (Date.parse(to.arrival!) - Date.parse(from.departure!)) / 1000,
		scheduled: true,
		realTime: true,
		intermediateStops: [],
		legGeometry: {
			points: polyline.encode(
				[from, to].map((p) => [p.lat, p.lon]),
				6
			),
			precision: 6,
			length: 2
		},
		vehiclePosition
	};
}

// The traveller rides bus 17, which runs now by its timetable but sends no
// reports. The connecting bus 16 reports from its way to the market, where it
// leaves later. Opened on its own, bus 17 would show an estimate on the map.
const firstReport: VehiclePosition = {
	observedAt: time('09:04:50'),
	lat: 53.36,
	lon: -6.29,
	nearbyStreetName: 'Canal Road'
};
const movedReport: VehiclePosition = {
	observedAt: time('09:06:05'),
	lat: 53.355,
	lon: -6.28,
	nearbyStreetName: 'Bridge Street'
};

function journey(report?: VehiclePosition): Itinerary {
	const legs = [bus('17', museum, market), bus('16', market, airport, report)];
	return {
		id: 'test_journey',
		legs,
		startTime: legs[0].startTime,
		endTime: legs[1].endTime,
		duration: 40 * 60,
		transfers: 1
	};
}

const isRefresh = (r: Response) => new URL(r.url()).pathname === '/api/v6/refresh-itinerary';

// With reduced motion the map jumps instead of flying, so any camera move is immediate.
test.use({ viewport: { width: 1440, height: 900 }, contextOptions: { reducedMotion: 'reduce' } });

test('a selected journey shows where its tracked vehicles last reported on the map, without estimates, and follows each refresh', async ({
	page
}) => {
	await page.clock.install({ time: new Date(time('09:05:00')) });
	let report: VehiclePosition | undefined = firstReport;
	await page.route('**/api/v1/map/initial', (route) =>
		route.fulfill({ json: { lat: 53.35, lon: -6.27, zoom: 12, serverConfig: {} } })
	);
	await page.route('**/tiles/**/*.mvt', (route) => route.fulfill({ body: Buffer.alloc(0) }));
	await page.route('**/api/v1/rentals**', (route) =>
		route.fulfill({
			json: { providerGroups: [], providers: [], stations: [], vehicles: [], zones: [] }
		})
	);
	await page.route('**/api/v6/refresh-itinerary?*', (route) =>
		route.fulfill({ json: journey(report) })
	);
	await page.route('**/api/v6/trip?*', (route) =>
		route.fulfill({ json: { ...journey(report), legs: [bus('17', museum, market)] } })
	);

	await page.goto('/?language=en&itineraryId=test_journey');
	await expect(page.getByRole('heading', { name: 'Journey Details' })).toBeVisible();
	await page.waitForURL((u) => !!u.hash && !u.hash.startsWith('#5/'));

	const markers = page.locator('.maplibregl-marker');
	const reported = markers.getByRole('button', { name: 'Vehicle position' });
	// Each marker is drawn in the same update as the others, so once the report
	// is on the map an estimate would be too.
	await expect(reported).toHaveCount(1);
	await expect(markers.getByText(/^Estimated/)).toHaveCount(0);
	const reportMarker = markers.filter({
		has: page.getByRole('button', { name: 'Vehicle position' })
	});
	await reported.hover();
	const tooltip = page.getByRole('tooltip');
	await expect(tooltip).toContainText('Last seen just now');
	await expect(tooltip).toContainText('Near Canal Road');

	// From here on only the test moves the clock, so each tick refreshes once. The
	// pause is at an instant the running clock cannot reach within the test
	// timeout. The refresh button is disabled while a refresh runs; enabled again
	// after the response means the page has applied it.
	const refreshButton = page.getByRole('button', { name: 'Refresh journey' });
	await page.clock.pauseAt(new Date(time('09:06:00')));
	await expect(refreshButton).toBeEnabled();
	const tick = async () => {
		await Promise.all([page.waitForResponse(isRefresh), page.clock.fastForward(10_000)]);
		await expect(refreshButton).toBeEnabled();
	};

	const firstPlace = await reportMarker.evaluate((el) => el.style.transform);
	report = movedReport;
	await tick();
	await expect.poll(() => reportMarker.evaluate((el) => el.style.transform)).not.toBe(firstPlace);
	await expect(reported).toHaveCount(1);

	report = undefined;
	await tick();
	await expect(reported).toHaveCount(0);
	await expect(markers.getByText(/^Estimated/)).toHaveCount(0);

	// Bus 17 opened on its own keeps the trip view's estimate, and the journey's
	// report leaves the map.
	report = movedReport;
	await tick();
	await expect(reported).toHaveCount(1);
	await page.getByRole('button', { name: '17', exact: true }).click();
	await expect(markers.getByText('Estimated next stop · Market', { exact: true })).toBeVisible();
	await expect(reported).toHaveCount(0);
});
