import { expect, test, type Page, type Request } from '@playwright/test';

const tz = 'Europe/Dublin';
const at = (hhmm: string) => `2026-12-10T${hhmm}:00Z`;
const gate = { name: 'Harbour Gate', stopId: 'test_harbour_gate', tz, lat: 53.35, lon: -6.3 };
const cross = { name: 'Market Cross', stopId: 'test_market_cross', tz, lat: 53.35, lon: -6.24 };

const isDepartures = (r: Request) => new URL(r.url()).pathname === '/api/v6/stoptimes';

type TestWindow = Window & { cameraHashes: string[] };

// The map writes its camera to the URL hash as zoom/latitude/longitude after
// each move, but the app's own navigation drops the hash until the next move.
// Recording every hash written keeps the camera the map last reported.
async function observeCamera(page: Page) {
	await page.addInitScript(() => {
		const hashes: string[] = [];
		(window as unknown as TestWindow).cameraHashes = hashes;
		const replaceState = history.replaceState.bind(history);
		history.replaceState = (state, unused, url) => {
			const hash = url ? new URL(url, location.href).hash : '';
			if (hash) hashes.push(hash);
			replaceState(state, unused, url);
		};
	});
	return async () => {
		const hash = await page.evaluate(() => (window as unknown as TestWindow).cameraHashes.at(-1));
		const [zoom, lat, lon] = hash!.slice(1).split('/').map(Number);
		return { zoom, lat, lon };
	};
}

// With reduced motion the map jumps instead of flying, so any camera move is immediate.
test.use({
	viewport: { width: 1440, height: 900 },
	timezoneId: tz,
	contextOptions: { reducedMotion: 'reduce' }
});

test('opening a departures board zooms to the stop even when it is already in view', async ({
	page
}) => {
	const camera = await observeCamera(page);
	// The clock runs until the map has loaded, which needs its animation
	// frames; from then on only the test moves it.
	await page.clock.install({ time: new Date(at('09:50')) });
	// A regional view centred two kilometres from the stop.
	await page.route('**/api/v1/map/initial', (route) =>
		route.fulfill({ json: { lat: 53.35, lon: -6.27, zoom: 9, serverConfig: {} } })
	);
	await page.route('**/tiles/**/*.mvt', (route) => route.fulfill({ body: Buffer.alloc(0) }));
	await page.route('**/api/v1/rentals**', (route) =>
		route.fulfill({
			json: { providerGroups: [], providers: [], stations: [], vehicles: [], zones: [] }
		})
	);
	await page.route('**/api/v1/geocode?*', (route) =>
		route.fulfill({
			json: [
				{
					type: 'STOP',
					id: gate.stopId,
					name: gate.name,
					lat: gate.lat,
					lon: gate.lon,
					level: 0,
					areas: [],
					tokens: [],
					score: 1
				}
			]
		})
	);
	await page.route('**/api/v6/stoptimes?*', (route) =>
		route.fulfill({
			json: {
				place: gate,
				previousPageCursor: '',
				nextPageCursor: '',
				stopTimes: [
					{
						tripId: 'test_B1',
						displayName: 'B1',
						routeShortName: 'B1',
						headsign: cross.name,
						mode: 'BUS',
						realTime: false,
						pickupDropoffType: 'NORMAL',
						cancelled: false,
						tripCancelled: false,
						place: { ...gate, departure: at('10:00'), scheduledDeparture: at('10:00') },
						tripTo: cross
					}
				]
			}
		})
	);

	await page.goto('/?language=en');
	// The map writes its camera to the URL once it has loaded.
	await page.waitForURL((u) => !!u.hash);
	await page.clock.pauseAt(new Date('2026-12-10T09:50:30Z'));
	// Camera moves run on the page clock, so moving it on finishes any of them.
	await page.clock.fastForward(1_000);
	// About two degrees of longitude are on screen, so the stop is in view.
	expect(await camera()).toEqual({ zoom: 9, lat: 53.35, lon: -6.27 });

	await page.getByRole('tab', { name: 'Departures' }).click();
	const stopField = page.getByRole('tabpanel').getByPlaceholder('From');
	await stopField.pressSequentially('Harbour');
	await page.clock.fastForward(150);
	await Promise.all([
		page.waitForRequest(isDepartures),
		page.getByRole('option', { name: /Harbour Gate/ }).click()
	]);
	await expect(page.getByRole('heading', { name: 'Departures at Harbour Gate' })).toBeVisible();
	await page.clock.fastForward(1_000);

	expect(await camera()).toEqual({ zoom: 18, lat: gate.lat, lon: gate.lon });
});
