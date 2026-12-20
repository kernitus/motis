import { expect, test, type Page, type Request } from '@playwright/test';

const tz = 'Europe/Dublin';
const from = { name: 'Museum', stopId: 'test_museum', lat: 53.35, lon: -6.25, tz };
const to = { name: 'Station', stopId: 'test_station', lat: 53.37, lon: -6.24, tz };
const startTime = '2026-12-09T17:03:00Z';
const endTime = '2026-12-09T17:23:00Z';
const journey = {
	id: 'test_journey',
	startTime,
	endTime,
	duration: 1200,
	transfers: 0,
	legs: [
		{
			tripId: 'test_B1',
			displayName: 'B1',
			headsign: to.name,
			mode: 'BUS',
			from,
			to,
			startTime,
			endTime,
			scheduledStartTime: startTime,
			scheduledEndTime: endTime,
			duration: 1200,
			scheduled: true,
			realTime: false,
			legGeometry: { length: 0, points: '', precision: 6 }
		}
	]
};

const requestTo = (path: string) => (r: Request) => new URL(r.url()).pathname === path;
const params = (url: string) => new URL(url).searchParams;

async function openSearch(page: Page, options: string) {
	await page.route('**/api/v6/plan?*', (route) =>
		route.fulfill({
			json: {
				from,
				to,
				direct: [],
				itineraries: [journey],
				previousPageCursor: '',
				nextPageCursor: ''
			}
		})
	);
	await page.route('**/api/v6/refresh-itinerary?*', (route) => route.fulfill({ json: journey }));
	const [search] = await Promise.all([
		page.waitForRequest(requestTo('/api/v6/plan')),
		page.goto(
			`/?language=en&fromPlace=${from.lat},${from.lon}&toPlace=${to.lat},${to.lon}&time=${startTime}&${options}`
		)
	]);
	await page.locator('button', { hasText: '17:03' }).click();
	const [refresh] = await Promise.all([
		page.waitForRequest(requestTo('/api/v6/refresh-itinerary')),
		page.getByRole('button', { name: 'Refresh journey' }).click()
	]);
	return { search: params(search.url()), refresh: params(refresh.url()) };
}

// The server walks slower for a wheelchair, but only when no speed is named.
test('a wheelchair search leaves the walking speed to the server until one is chosen', async ({
	page
}) => {
	const { search, refresh } = await openSearch(page, 'pedestrianProfile=WHEELCHAIR');
	expect(search.get('pedestrianProfile')).toBe('WHEELCHAIR');
	expect(search.get('pedestrianSpeed')).toBeNull();
	expect(refresh.get('pedestrianProfile')).toBe('WHEELCHAIR');
	expect(refresh.get('pedestrianSpeed')).toBeNull();
	expect(params(page.url()).get('pedestrianSpeed')).toBeNull();
});

test('a chosen walking speed is used for the search and for refreshing its journeys', async ({
	page
}) => {
	const { search, refresh } = await openSearch(
		page,
		'pedestrianProfile=WHEELCHAIR&pedestrianSpeed=0.9'
	);
	expect(search.get('pedestrianSpeed')).toBe('0.9');
	expect(refresh.get('pedestrianSpeed')).toBe('0.9');
});
