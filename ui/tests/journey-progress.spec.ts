import { expect, test, type Page } from '@playwright/test';
import type { Itinerary, Leg, Place } from '@motis-project/motis-client';

const time = (hhmm: string) => `2026-12-10T${hhmm}:00Z`;
const stop = (name: string, lat: number, hhmm: string, lon = -6.25): Place => ({
	name,
	stopId: `test_${name.replaceAll(' ', '_').toLowerCase()}`,
	tz: 'Europe/Dublin',
	lat,
	lon,
	arrival: time(hhmm),
	departure: time(hhmm),
	scheduledArrival: time(hhmm),
	scheduledDeparture: time(hhmm)
});
type Position = {
	lat: number;
	lon: number;
	observedAt: string;
	nearbyStreetName?: string;
};

// Stops about 330 m apart on a line running north.
const quay = stop('Quay', 53.3, '10:00');
const bridge = Array.from({ length: 5 }, (_, i) =>
	stop(`Bridge ${i + 1}`, 53.303 + i * 0.003, `10:${String(2 + 2 * i).padStart(2, '0')}`)
);
const mill = stop('Mill', 53.318, '10:12');
const millGate = stop('Mill Gate', 53.318, '10:20', -6.24);
const hill = [stop('Hill 1', 53.321, '10:23', -6.24), stop('Hill 2', 53.324, '10:26', -6.24)];
const summit = stop('Summit', 53.327, '10:30', -6.24);
const home = { ...stop('Home', 53.32, '10:17'), stopId: undefined };

function transit(displayName: string, [from, ...rest]: Place[], vehiclePosition?: Position): Leg {
	const to = rest.at(-1)!;
	return {
		tripId: `test_${displayName}`,
		displayName,
		headsign: to.name,
		mode: 'BUS',
		from,
		to,
		intermediateStops: rest.slice(0, -1),
		startTime: from.departure!,
		endTime: to.arrival!,
		scheduledStartTime: from.departure!,
		scheduledEndTime: to.arrival!,
		duration: (Date.parse(to.arrival!) - Date.parse(from.departure!)) / 1000,
		scheduled: true,
		realTime: false,
		legGeometry: { length: 0, points: '', precision: 6 },
		vehiclePosition
	};
}

function walk(from: Place, to: Place, start: string, end: string): Leg {
	return {
		mode: 'WALK',
		from,
		to,
		startTime: time(start),
		endTime: time(end),
		scheduledStartTime: time(start),
		scheduledEndTime: time(end),
		duration: (Date.parse(time(end)) - Date.parse(time(start))) / 1000,
		distance: 300,
		scheduled: true,
		realTime: false,
		legGeometry: { length: 0, points: '', precision: 6 }
	};
}

const journey = (legs: Leg[]): Itinerary => ({
	id: 'test_journey',
	legs,
	startTime: legs[0].startTime,
	endTime: legs.at(-1)!.endTime,
	duration: (Date.parse(legs.at(-1)!.endTime) - Date.parse(legs[0].startTime)) / 1000,
	transfers: legs.filter((l) => l.tripId).length - 1
});
const busAndWalk = (position?: Position) =>
	journey([transit('B1', [quay, ...bridge, mill], position), walk(mill, home, '10:12', '10:17')]);

const isRefresh = (url: string) => new URL(url).pathname === '/api/v6/refresh-itinerary';

// Opens the journey with the clock held at `now`, so that only the test moves it.
async function openJourney(page: Page, now: string, itinerary: () => Itinerary) {
	await page.clock.install({ time: new Date(Date.parse(now) - 1_000) });
	await page.clock.pauseAt(new Date(now));
	await page.route('**/api/v1/map/initial', (route) =>
		route.fulfill({ json: { lat: 53.31, lon: -6.25, zoom: 13, serverConfig: {} } })
	);
	await page.route('**/tiles/**/*.mvt', (route) => route.fulfill({ body: Buffer.alloc(0) }));
	await page.route('**/api/v6/refresh-itinerary?*', (route) =>
		route.fulfill({ json: itinerary() })
	);
	await Promise.all([
		page.waitForResponse((r) => isRefresh(r.url())),
		page.goto('/?language=en&itineraryId=test_journey')
	]);
	await expect(page.getByRole('heading', { name: 'Journey Details' })).toBeVisible();
}

const stopName = (page: Page, name: string) => page.getByRole('button', { name, exact: true });
const stopRow = (page: Page, name: string) =>
	stopName(page, name).locator(
		'xpath=ancestor::div[contains(concat(" ", normalize-space(@class), " "), " relative ")][1]'
	);
// Links fade between colours, so settle any running transition before reading one.
const textColour = (page: Page, name: string) =>
	stopName(page, name).evaluate((el) => {
		for (const animation of el.getAnimations()) animation.finish();
		return getComputedStyle(el).color;
	});
async function expectPassedBefore(page: Page, passed: string[], upcoming: string[]) {
	const muted = await textColour(page, passed[0]);
	for (const name of passed) expect(await textColour(page, name)).toBe(muted);
	for (const name of upcoming) expect(await textColour(page, name)).not.toBe(muted);
}
const expand = (page: Page, stops: number) =>
	page
		.locator('summary')
		.filter({ hasText: `${stops} intermediate stops` })
		.click();

test.use({ viewport: { width: 1440, height: 900 }, contextOptions: { reducedMotion: 'reduce' } });

test('a journey leg shows where its vehicle is, collapsed and expanded, and follows each refresh', async ({
	page
}) => {
	let position: Position = { lat: 53.3075, lon: -6.25, observedAt: '2026-12-10T10:04:50Z' };
	await openJourney(page, time('10:05'), () => busAndWalk(position));

	// Collapsed, the summary at the top of the leg says where the vehicle is.
	await expect(page.getByText('Last seen just now')).toBeVisible();
	await expect(
		page.getByRole('button', { name: 'Next stop · Bridge 3', exact: true })
	).toBeVisible();
	await expect(stopName(page, 'Bridge 3')).toBeHidden();
	// The leg shows its vehicle once, in that summary.
	await expect(page.getByRole('button', { name: 'Vehicle position' })).toHaveCount(1);

	await expand(page, 5);
	await expect(stopName(page, 'Bridge 3')).toHaveAttribute('aria-current', 'step');
	await expect(stopRow(page, 'Bridge 3').locator('svg.lucide-rss')).toBeVisible();
	await expectPassedBefore(page, ['Quay', 'Bridge 1', 'Bridge 2'], ['Bridge 4', 'Bridge 5']);

	// The next refresh brings a newer report, and the marker moves with it.
	position = { lat: 53.3135, lon: -6.25, observedAt: '2026-12-10T10:05:05Z' };
	await Promise.all([
		page.waitForResponse((r) => isRefresh(r.url())),
		page.clock.fastForward(10_000)
	]);
	await expect(
		page.getByRole('button', { name: 'Next stop · Bridge 5', exact: true })
	).toBeVisible();
	await expect(stopName(page, 'Bridge 5')).toHaveAttribute('aria-current', 'step');
	await expect(stopRow(page, 'Bridge 5').locator('svg.lucide-rss')).toBeVisible();
	await expect(stopRow(page, 'Bridge 3').locator('svg')).toHaveCount(0);
	await expectPassedBefore(page, ['Quay', 'Bridge 4'], ['Bridge 5']);
	await expect(page.locator('[aria-current="step"]')).toHaveCount(1);
});

test('each transit leg of a journey shows the progress of its own vehicle', async ({ page }) => {
	await openJourney(page, time('10:05'), () =>
		journey([
			transit('B1', [quay, ...bridge, mill], {
				lat: bridge[1].lat,
				lon: bridge[1].lon,
				observedAt: '2026-12-10T10:04:50Z'
			}),
			walk(mill, millGate, '10:12', '10:15'),
			// Still on its way to the stop where the second bus is boarded.
			transit('R7', [millGate, ...hill, summit], {
				lat: 53.316,
				lon: -6.24,
				observedAt: '2026-12-10T10:04:55Z',
				nearbyStreetName: 'Canal Road'
			})
		])
	);
	await expect(page.getByText('Last seen just now')).toHaveCount(2);
	await expect(page.getByRole('button', { name: 'Near Bridge 2', exact: true })).toBeVisible();
	await expect(page.getByText('Near Canal Road', { exact: true })).toBeVisible();
	await expect(page.getByText(/^Next stop|^Estimated/)).toHaveCount(0);
	await expect(page.getByRole('button', { name: 'Vehicle position' })).toHaveCount(2);

	await expand(page, 5);
	await expand(page, 2);
	await expect(stopRow(page, 'Bridge 2').locator('svg.lucide-rss')).toBeVisible();
	await expectPassedBefore(page, ['Quay', 'Bridge 1'], ['Bridge 2', 'Mill Gate', 'Hill 1']);
	await expect(page.locator('[aria-current="step"]')).toHaveCount(1);
	await expect(stopName(page, 'Bridge 2')).toHaveAttribute('aria-current', 'step');
	for (const name of ['Mill Gate', 'Hill 1', 'Hill 2']) {
		await expect(stopRow(page, name).locator('svg.lucide-rss')).toHaveCount(0);
	}
});

test('a journey leg without a vehicle position estimates its progress from the stop times', async ({
	page
}) => {
	await openJourney(page, time('10:05'), () => busAndWalk());
	await expect(page.getByText('Based on stop times')).toBeVisible();
	await expect(
		page.getByRole('button', { name: /Estimated next stop .* Bridge 3$/ })
	).toBeVisible();
	await expect(page.getByRole('button', { name: 'Vehicle position' })).toHaveCount(0);
	await expand(page, 5);
	await expect(stopName(page, 'Bridge 3')).toHaveAttribute('aria-current', 'step');
	await expect(stopRow(page, 'Bridge 3').locator('svg.lucide-clock-3')).toBeVisible();
	await expectPassedBefore(page, ['Quay', 'Bridge 2'], ['Bridge 3', 'Bridge 5']);
});

test('a late vehicle short of the boarding stop is not shown as having left it', async ({
	page
}) => {
	// Past the timetabled departure, with the bus still 200 m short of the stop.
	await openJourney(page, time('10:01'), () =>
		busAndWalk({
			lat: 53.2982,
			lon: -6.25,
			observedAt: '2026-12-10T10:00:50Z',
			nearbyStreetName: 'Harbour Road'
		})
	);
	await expect(page.getByText('Last seen just now')).toBeVisible();
	await expect(page.getByText('Near Harbour Road', { exact: true })).toBeVisible();
	await expect(page.getByText(/^Next stop|^Estimated|Based on stop times/)).toHaveCount(0);
	await expand(page, 5);
	await expect(page.locator('[aria-current="step"]')).toHaveCount(0);
	// The waves mark the route badge and the report, and no stop.
	await expect(page.locator('svg.lucide-rss')).toHaveCount(2);
	await expect(
		page.getByRole('img', { name: 'Last seen just now' }).locator('svg.lucide-rss')
	).toHaveCount(1);
});

test('a leg whose vehicle has reached its end shows every one of its stops as passed', async ({
	page
}) => {
	// During the second bus, with no reports, so that only the times place them.
	await openJourney(page, time('10:25'), () =>
		journey([
			transit('B1', [quay, ...bridge, mill]),
			walk(mill, millGate, '10:12', '10:15'),
			transit('R7', [millGate, ...hill, summit])
		])
	);
	await expand(page, 5);
	await expand(page, 2);
	await expect(stopName(page, 'Hill 2')).toHaveAttribute('aria-current', 'step');
	await expect(page.locator('[aria-current="step"]')).toHaveCount(1);
	await expectPassedBefore(
		page,
		['Quay', 'Bridge 1', 'Bridge 5', 'Mill', 'Mill Gate', 'Hill 1'],
		['Hill 2', 'Summit']
	);
});

test('a leg that the server moved later itself is not shown as travelled before its shown times', async ({
	page
}) => {
	// Half an hour later than its timetable, by which it would have arrived.
	const later = (hhmm: string) => new Date(Date.parse(hhmm) + 30 * 60_000).toISOString();
	const moved = [millGate, ...hill, summit].map(
		(s): Place => ({
			...s,
			arrival: later(s.arrival!),
			departure: later(s.departure!),
			arrivalTimestampReason: 'INCONSISTENT_RT',
			departureTimestampReason: 'INCONSISTENT_RT'
		})
	);
	await openJourney(page, time('10:35'), () =>
		journey([
			transit('B1', [quay, ...bridge, mill]),
			walk(mill, millGate, '10:12', '10:15'),
			{
				...transit('R7', moved),
				scheduledStartTime: millGate.scheduledDeparture!,
				scheduledEndTime: summit.scheduledArrival!
			}
		])
	);
	await expect(page.getByText('10:50+30')).toBeVisible();
	await expect(page.getByText('11:00+30')).toBeVisible();
	await expand(page, 5);
	await expand(page, 2);
	await expectPassedBefore(
		page,
		['Quay', 'Bridge 5', 'Mill'],
		['Mill Gate', 'Hill 1', 'Hill 2', 'Summit']
	);
});
