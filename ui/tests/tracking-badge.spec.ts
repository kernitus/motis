import { expect, test, type Locator, type Page, type Request, type Route } from '@playwright/test';
import type { Itinerary, Leg, Place, VehiclePosition } from '@motis-project/motis-client';

const now = '2026-12-10T00:01:00Z';
const tz = 'Europe/Dublin';
const time = (hhmm: string) => `2026-12-10T${hhmm}:00Z`;
const place = (name: string, lat: number): Place => ({
	name,
	stopId: `test_${name.toLowerCase()}`,
	tz,
	lat,
	lon: -6.25
});
const museum = place('Museum', 53.35);
const market = place('Market', 53.39);
const airport = place('Airport', 53.43);

const tracked: VehiclePosition = {
	observedAt: '2026-12-09T23:59:00Z',
	lat: 53.355,
	lon: -6.25,
	stopName: 'Market',
	status: 'IN_TRANSIT_TO',
	nearbyStopName: 'Market Street'
};

function bus(
	displayName: string,
	from: Place,
	to: Place,
	start: string,
	end: string,
	vehiclePosition?: VehiclePosition
): Leg {
	return {
		tripId: `test_${displayName}`,
		displayName,
		headsign: to.name,
		mode: 'BUS',
		from,
		to,
		startTime: time(start),
		endTime: time(end),
		scheduledStartTime: time(start),
		scheduledEndTime: time(end),
		duration: (Date.parse(time(end)) - Date.parse(time(start))) / 1000,
		scheduled: true,
		realTime: true,
		legGeometry: { length: 0, points: '', precision: 6 },
		vehiclePosition
	};
}

const journey = (id: string, legs: Leg[]): Itinerary => ({
	id,
	legs,
	startTime: legs[0].startTime,
	endTime: legs.at(-1)!.endTime,
	duration: (Date.parse(legs.at(-1)!.endTime) - Date.parse(legs[0].startTime)) / 1000,
	transfers: legs.length - 1
});

// Bus 16 has reported its position and bus 17 has not. Bus 19 carries a report
// timestamped after now, which the planner must not trust.
const changing = journey('test_changing', [
	bus('16', museum, market, '00:05', '00:20', tracked),
	bus('17', market, airport, '00:25', '00:40')
]);
const future = journey('test_future', [
	bus('19', museum, airport, '00:15', '00:45', { ...tracked, observedAt: time('00:45') })
]);

const isPlan = (r: Request) => new URL(r.url()).pathname === '/api/v6/plan';
const planned = (itineraries: Itinerary[]) => ({
	from: museum,
	to: airport,
	direct: [],
	itineraries,
	previousPageCursor: '',
	nextPageCursor: ''
});

// Opens the search results with the clock held at `now`, so that only the test moves it.
async function search(
	page: Page,
	answer: (route: Route) => Promise<void> = (route) =>
		route.fulfill({ json: planned([changing, future]) })
) {
	await page.clock.install({ time: new Date(Date.parse(now) - 1_000) });
	await page.clock.pauseAt(new Date(now));
	await page.route('**/api/v1/map/initial', (route) =>
		route.fulfill({ json: { lat: 53.39, lon: -6.25, zoom: 11, serverConfig: {} } })
	);
	await page.route('**/tiles/**/*.mvt', (route) => route.fulfill({ body: Buffer.alloc(0) }));
	await page.route('**/api/v6/plan?*', answer);
	await page.route('**/api/v6/refresh-itinerary?*', (route) => route.fulfill({ json: changing }));
	await Promise.all([
		page.waitForRequest(isPlan),
		page.goto(
			`/?language=en&time=${now}&fromPlace=${museum.lat},${museum.lon}&toPlace=${airport.lat},${airport.lon}`
		)
	]);
	await expect(chip(page, '17')).toBeVisible();
}

// The leg chips in the search results show the route name as their only text,
// and a journey of one leg wraps its only chip in a box with the same text.
const chip = (page: Page, name: string) =>
	page
		.locator('div')
		.filter({ hasText: new RegExp(`^\\s*${name}\\s*$`), hasNot: page.locator('div') });
// The mode icon is an image as well, so the marker is told apart by its name.
const marker = (scope: Locator) =>
	scope.getByRole('img', { name: /^(Last seen|Stale GPS report)/ });
const lastSeen = /^Last seen 2 min\.? ago$/;

test.use({ viewport: { width: 1440, height: 900 }, timezoneId: tz });

test('marks the leg whose vehicle has reported in the search results', async ({ page }) => {
	await search(page);
	const tracked = marker(chip(page, '16'));
	await expect(tracked).toHaveAccessibleName(lastSeen);
	await expect(tracked).toHaveAttribute('title', lastSeen);
	await expect(marker(chip(page, '17'))).toHaveCount(0);
	// The marker names the tracked leg to anyone using the result as a button.
	await expect(page.getByRole('button', { name: /16 Last seen 2 min\.? ago 17/ })).toBeVisible();
});

test('turns the search result marker stale three minutes after the report', async ({ page }) => {
	await search(page);
	const tracked = marker(chip(page, '16'));
	await expect(tracked).toHaveAccessibleName(lastSeen);
	const freshColour = await tracked
		.locator('svg')
		.evaluate((element) => getComputedStyle(element).stroke);
	await page.clock.fastForward(60_000);
	await expect(tracked).toHaveAccessibleName(/^Stale GPS report · 3 min\.? ago$/);
	expect(
		await tracked.locator('svg').evaluate((element) => getComputedStyle(element).stroke)
	).not.toBe(freshColour);
});

test('ignores a report timestamped in the future', async ({ page }) => {
	await search(page);
	await expect(marker(chip(page, '16'))).toHaveCount(1);
	await expect(chip(page, '19')).toBeVisible();
	await expect(marker(chip(page, '19'))).toHaveCount(0);
});

test('marks the route badge of the tracked leg in the journey details', async ({ page }) => {
	await search(page);
	await page.getByRole('button', { name: /16 Last seen 2 min\.? ago 17/ }).click();
	await expect(page.getByRole('heading', { name: 'Journey Details' })).toBeVisible();
	const trackedBadge = page.getByRole('button', { name: /^16 Last seen 2 min\.? ago$/ });
	await expect(marker(trackedBadge)).toHaveAccessibleName(lastSeen);
	const untrackedBadge = page.getByRole('button', { name: '17', exact: true });
	await expect(untrackedBadge).toBeVisible();
	await expect(marker(untrackedBadge)).toHaveCount(0);
});

// The vehicle clock reads the time when the list first shows a marker and then
// every 15 seconds. A report made after the latest reading is only trusted once
// the clock has caught up with it, so the pages of journeys that deliver one
// must bring the clock up to date themselves. The clock is moved with runFor,
// which fires every timer on the way in order, as a running clock would.
test('marks a report delivered by a later page at once, before the next clock tick', async ({
	page
}) => {
	const fresh = journey('test_fresh', [
		bus('21', museum, airport, '00:30', '00:55', {
			...tracked,
			observedAt: '2026-12-10T00:01:03Z'
		})
	]);
	await search(page, (route) => {
		const later = new URL(route.request().url()).searchParams.get('pageCursor') === 'later';
		return route.fulfill({
			json: { ...planned(later ? [fresh] : [changing]), nextPageCursor: 'later' }
		});
	});

	// Five seconds on, the next reading is still ten seconds away.
	await page.clock.runFor(5_000);
	await Promise.all([
		page.waitForResponse((r) => isPlan(r.request())),
		page.getByRole('button', { name: 'later', exact: true }).click()
	]);
	await expect(marker(chip(page, '21'))).toHaveAccessibleName('Last seen just now');
});

test('marks a report delivered by the search of a new minute at once, before the next clock tick', async ({
	page
}) => {
	// Readings fall at 5, 20, 35 and 50 seconds past each minute.
	await page.clock.install({ time: new Date('2026-12-10T00:01:04Z') });
	await page.clock.pauseAt(new Date('2026-12-10T00:01:05Z'));
	await page.route('**/api/v1/map/initial', (route) =>
		route.fulfill({ json: { lat: 53.39, lon: -6.25, zoom: 11, serverConfig: {} } })
	);
	await page.route('**/tiles/**/*.mvt', (route) => route.fulfill({ body: Buffer.alloc(0) }));
	// Bus 16 first reports five seconds after the reading at 50 seconds past.
	const report = { ...tracked, observedAt: '2026-12-10T00:01:55Z' };
	const newMinute = '2026-12-10T00:02:00.000Z';
	await page.route('**/api/v6/plan?*', (route) => {
		const reported = new URL(route.request().url()).searchParams.get('time') === newMinute;
		const legs = changing.legs.map((leg) =>
			leg.displayName === '16' ? { ...leg, vehiclePosition: reported ? report : undefined } : leg
		);
		return route.fulfill({ json: planned([{ ...changing, legs }, future]) });
	});
	await Promise.all([
		page.waitForRequest(isPlan),
		page.goto(
			`/?language=en&fromPlace=${museum.lat},${museum.lon}&toPlace=${airport.lat},${airport.lon}`
		)
	]);
	await expect(chip(page, '17')).toBeVisible();
	await expect(marker(chip(page, '19'))).toHaveCount(0);
	await expect(marker(chip(page, '16'))).toHaveCount(0);

	await Promise.all([
		page.waitForResponse(
			(r) => isPlan(r.request()) && new URL(r.url()).searchParams.get('time') === newMinute
		),
		page.clock.runFor(56_000)
	]);
	await expect(marker(chip(page, '16'))).toHaveAccessibleName('Last seen just now');
});
