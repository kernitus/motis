import { expect, test, type Request } from '@playwright/test';

const tz = 'Europe/Dublin';
const museum = { name: 'Museum', stopId: 'test_museum', tz, lat: 53.35, lon: -6.25 };
const station = { name: 'Station', stopId: 'test_station', tz, lat: 53.37, lon: -6.24 };
const far = { name: 'Far', stopId: 'test_far', tz, lat: 53.6, lon: -7.2 };

function leg(
	from: typeof museum,
	to: typeof museum,
	time: string,
	startMinutes: number,
	name: string
) {
	const startTime = new Date(Date.parse(time) + startMinutes * 60_000).toISOString();
	const endTime = new Date(Date.parse(time) + (startMinutes + 20) * 60_000).toISOString();
	return {
		tripId: `test_${name}`,
		displayName: name,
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
	};
}

// A direct journey and one by way of a distant stop, so that the overview of
// both covers more than either journey alone.
function journeys(time: string) {
	const direct = leg(museum, station, time, 5, 'A1');
	const out = leg(museum, far, time, 10, 'B1');
	const back = leg(far, station, time, 40, 'B2');
	return [
		{
			id: `a_${time}`,
			legs: [direct],
			startTime: direct.startTime,
			endTime: direct.endTime,
			duration: 1200,
			transfers: 0
		},
		{
			id: `b_${time}`,
			legs: [out, back],
			startTime: out.startTime,
			endTime: back.endTime,
			duration: 3000,
			transfers: 1
		}
	];
}

const isPlan = (r: Request) => new URL(r.url()).pathname === '/api/v6/plan';
const timeOf = (r: Request) => new URL(r.url()).searchParams.get('time');

// With reduced motion the map jumps instead of flying, so any camera move is immediate.
test.use({
	viewport: { width: 1440, height: 900 },
	timezoneId: tz,
	contextOptions: { reducedMotion: 'reduce' }
});

for (const minuteFirst of [false, true]) {
	test(`closing a journey returns the map to the overview${minuteFirst ? ' after the list has followed the clock' : ''}`, async ({
		page
	}) => {
		// The clock runs until the map has loaded, which needs its animation
		// frames; from then on only the test moves it.
		await page.clock.install({ time: new Date('2026-12-10T09:50:00Z') });
		await page.route('**/api/v1/map/initial', (route) =>
			route.fulfill({ json: { lat: 50, lon: 0, zoom: 5, serverConfig: {} } })
		);
		await page.route('**/tiles/**/*.mvt', (route) => route.fulfill({ body: Buffer.alloc(0) }));
		await page.route('**/api/v1/rentals**', (route) =>
			route.fulfill({
				json: { providerGroups: [], providers: [], stations: [], vehicles: [], zones: [] }
			})
		);
		const served = new Map<string, unknown>();
		await page.route('**/api/v6/plan?*', (route) => {
			const itineraries = journeys(timeOf(route.request())!);
			itineraries.forEach((it) => served.set(it.id, it));
			return route.fulfill({
				json: {
					from: museum,
					to: station,
					direct: [],
					itineraries,
					previousPageCursor: '',
					nextPageCursor: ''
				}
			});
		});
		await page.route('**/api/v6/refresh-itinerary?*', (route) =>
			route.fulfill({
				json: served.get(new URL(route.request().url()).searchParams.get('itineraryId')!)
			})
		);
		const card = (hhmm: string) => page.locator('button', { hasText: hhmm }).first();
		// The start and destination markers sit wherever the camera puts them on screen.
		const markers = page.locator('.maplibregl-marker');
		const markerPlaces = () =>
			markers.evaluateAll((els) => els.map((el) => (el as HTMLElement).style.transform));

		await Promise.all([
			page.waitForRequest(isPlan),
			page.goto(
				`/?language=en&fromPlace=${museum.lat},${museum.lon}&toPlace=${station.lat},${station.lon}`
			)
		]);
		await expect(card('09:55')).toBeVisible();
		await expect(markers).toHaveCount(2);
		// The initial view is far away, so a URL with another view means the map
		// has moved to the journeys.
		await page.waitForURL((url) => !!url.hash && !url.hash.startsWith('#5/'));
		await page.clock.pauseAt(new Date('2026-12-10T09:50:40Z'));
		// Camera moves run on the page clock, so moving it on finishes any of them.
		await page.clock.fastForward(1_000);
		const overview = await markerPlaces();

		let first = '09:55';
		if (minuteFirst) {
			await Promise.all([page.waitForRequest(isPlan), page.clock.fastForward(20_000)]);
			await expect(card('09:56')).toBeVisible();
			first = '09:56';
			await page.clock.fastForward(1_000);
			expect(await markerPlaces()).toEqual(overview);
		}

		await card(first).click();
		await expect(page.getByRole('heading', { name: 'Journey Details' })).toBeVisible();
		await page.clock.fastForward(1_000);
		expect(await markerPlaces()).not.toEqual(overview);

		await page.goBack();
		await expect(card(first)).toBeVisible();
		await page.clock.fastForward(1_000);
		expect(await markerPlaces()).toEqual(overview);
	});
}
