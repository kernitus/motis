import { expect, test, type Page } from '@playwright/test';
import type { Itinerary, Leg, Place } from '@motis-project/motis-client';

const time = (hhmm: string) => `2026-12-10T${hhmm}:00Z`;
const stop = (name: string, lat: number, lon = -6.25): Place => ({
	name,
	stopId: `test_${name.replaceAll(' ', '_').toLowerCase()}`,
	tz: 'Europe/Dublin',
	lat,
	lon
});
const orchard = stop('Orchard', 53.3);
const weavers = stop('Weavers Row', 53.32);
const mill = stop('Mill Bridge', 53.32, -6.24);
const lighthouse = stop('Lighthouse', 53.34, -6.24);

function leg(from: Place, to: Place, start: string, end: string, rest: Partial<Leg>): Leg {
	return {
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
		...rest
	};
}
const tram = (arrival: string, rest?: Partial<Leg>) =>
	leg(orchard, weavers, '13:40', arrival, {
		mode: 'TRAM',
		tripId: 'test_T1',
		displayName: 'T1',
		headsign: 'Weavers Row',
		scheduledEndTime: time('14:02'),
		...rest
	});
const walk = () => leg(weavers, mill, '14:02', '14:08', { mode: 'WALK', realTime: false });
// The server's answer when it finds no transfer in time: the times first planned
// for, no distance and a text of its own.
const brokenWalk = (): Leg => ({
	...walk(),
	cancelled: true,
	alerts: [{ headerText: 'no transfer footpath', descriptionText: '' }]
});
// A bus timetabled for 13:47 that the server expects later itself, while no report
// confirms it.
const moved = (departure: string, arrival: string): Leg =>
	leg(
		{ ...mill, departureTimestampReason: 'INCONSISTENT_RT' },
		{ ...lighthouse, arrivalTimestampReason: 'INCONSISTENT_RT' },
		departure,
		arrival,
		{
			tripId: 'test_B52',
			displayName: 'B52',
			headsign: 'Lighthouse',
			scheduledStartTime: time('13:47'),
			scheduledEndTime: time('14:09'),
			realTime: false,
			alternatives: [
				[
					leg(mill, lighthouse, '14:20', '14:42', {
						tripId: 'test_B54',
						displayName: 'B54',
						headsign: 'Lighthouse'
					})
				]
			]
		}
	);
const journey = (id: string, legs: Leg[]): Itinerary => ({
	id,
	legs,
	startTime: legs[0].startTime,
	endTime: legs.at(-1)!.endTime,
	duration: (Date.parse(legs.at(-1)!.endTime) - Date.parse(legs[0].startTime)) / 1000,
	transfers: legs.filter((l) => l.tripId).length - 1
});

const fits = () => journey('test_change', [tram('14:02'), walk(), moved('14:08', '14:30')]);
const misses = () => journey('test_change', [tram('14:05'), brokenWalk(), moved('14:08', '14:30')]);

// Lists the journeys with the clock held, so that only the test moves it, and
// answers every refresh with the journey `refreshed` returns at that moment.
async function search(page: Page, itineraries: Itinerary[], refreshed: () => Itinerary) {
	await page.clock.install({ time: new Date('2026-12-10T13:29:59Z') });
	await page.clock.pauseAt(new Date(time('13:30')));
	await page.route('**/api/v1/map/initial', (route) =>
		route.fulfill({ json: { lat: 53.32, lon: -6.25, zoom: 13, serverConfig: {} } })
	);
	await page.route('**/tiles/**/*.mvt', (route) => route.fulfill({ body: Buffer.alloc(0) }));
	await page.route('**/api/v1/rentals**', (route) =>
		route.fulfill({
			json: { providerGroups: [], providers: [], stations: [], vehicles: [], zones: [] }
		})
	);
	await page.route('**/api/v6/plan?*', (route) =>
		route.fulfill({
			json: {
				from: orchard,
				to: lighthouse,
				direct: [],
				itineraries,
				previousPageCursor: '',
				nextPageCursor: ''
			}
		})
	);
	await page.route('**/api/v6/refresh-itinerary?*', (route) =>
		route.fulfill({ json: refreshed() })
	);
	await page.goto(
		`/?language=en&fromPlace=${orchard.lat},${orchard.lon}&toPlace=${lighthouse.lat},${lighthouse.lon}`
	);
}

// The refresh button is disabled while a refresh runs, so enabled again after the
// response means that the page shows the new journey.
async function refresh(page: Page) {
	await Promise.all([
		page.waitForResponse((r) => new URL(r.url()).pathname === '/api/v6/refresh-itinerary'),
		page.clock.fastForward(10_000)
	]);
	await expect(page.getByRole('button', { name: 'Refresh journey' })).toBeEnabled();
}

const card = (page: Page, index: number) =>
	page.getByRole('button', { name: /^Departure / }).nth(index);
const warning = (page: Page) => page.getByRole('status').filter({ hasText: 'miss' });

// The device is in another time zone than the stops, whose own times are shown.
test.use({
	viewport: { width: 1440, height: 900 },
	timezoneId: 'Europe/Berlin',
	contextOptions: { reducedMotion: 'reduce' }
});

test('a later time that the server set itself is shown on the results and in the details', async ({
	page
}) => {
	await search(page, [fits(), journey('test_direct', [moved('14:08', '14:30')])], fits);

	// Arrival of the first result, departure and arrival of the second.
	await expect(card(page, 0).locator('sup')).toHaveText(['+21']);
	await expect(card(page, 0)).toContainText('14:30+21');
	await expect(card(page, 1).locator('sup')).toHaveText(['+21', '+21']);
	await expect(card(page, 1)).toContainText('14:08+21');
	await expect(
		card(page, 0).getByRole('img', { name: '21 minutes late at Mill Bridge' })
	).toHaveText('+21');

	await card(page, 0).click();
	await expect(page.getByRole('heading', { name: 'Journey Details' })).toBeVisible();
	await expect(page.locator('s')).toHaveText(['Scheduled 13:47', 'Scheduled 14:09']);
	await expect(page.getByText('14:08+21')).toBeVisible();
	await expect(page.getByText('14:30+21')).toBeVisible();
});

test('a connection missed after a refresh is explained on its walk until it fits again', async ({
	page
}) => {
	let current = fits();
	await search(page, [fits()], () => current);
	await card(page, 0).click();
	await expect(page.getByRole('heading', { name: 'Journey Details' })).toBeVisible();

	// Six minutes from 14:02 reach the 14:08 exactly.
	await refresh(page);
	await expect(page.getByText('6 min Walk')).toBeVisible();
	await expect(warning(page)).toHaveCount(0);

	current = misses();
	await refresh(page);
	await expect(warning(page)).toHaveText('Connection missed by 3 min');
	await expect(warning(page).locator('svg.lucide-triangle-alert')).toBeVisible();
	await expect(page.getByText('no transfer footpath')).toHaveCount(0);

	// Between the walk and the departure, with the alternatives still below it.
	const top = async (locator: ReturnType<Page['locator']>) => (await locator.boundingBox())!.y;
	const order = [
		await top(page.getByText('6 min Walk')),
		await top(warning(page)),
		await top(page.getByRole('button', { name: 'Mill Bridge', exact: true })),
		await top(page.getByText('Later alternatives'))
	];
	expect(order).toEqual(order.toSorted((a, b) => a - b));
	await expect(page.getByRole('button', { name: 'B54', exact: true })).toBeVisible();

	// A refresh that changes nothing leaves the live region untouched, so it is not
	// read out again.
	const changes = await warning(page).evaluateHandle((region) => {
		const seen: string[] = [];
		new MutationObserver((records) => seen.push(...records.map((r) => r.type))).observe(region, {
			subtree: true,
			childList: true,
			characterData: true,
			attributes: true
		});
		return seen;
	});
	await refresh(page);
	expect(await changes.jsonValue()).toEqual([]);

	current = journey('test_change', [tram('14:05'), walk(), moved('14:11', '14:33')]);
	await refresh(page);
	await expect(page.getByText('14:11+24')).toBeVisible();
	await expect(warning(page)).toHaveCount(0);

	// A cancelled vehicle says so itself.
	current = journey('test_change', [
		tram('14:05', { cancelled: true }),
		brokenWalk(),
		moved('14:08', '14:30')
	]);
	await refresh(page);
	await expect(page.getByText('Trip cancelled')).toBeVisible();
	await expect(warning(page)).toHaveCount(0);

	// Two vehicles at the same stop, with no walk between them and none shown.
	current = journey('test_change', [tram('14:05', { to: mill }), moved('14:04', '14:26')]);
	await refresh(page);
	await expect(warning(page)).toHaveText('Connection missed by 1 min');
	await expect(page.getByText('min Walk')).toHaveCount(0);
});
