import { expect, test, type Page, type Request } from '@playwright/test';

const tz = 'Europe/Dublin';
const at = (hhmm: string) => `2026-12-10T${hhmm}:00Z`;
const gate = { name: 'Harbour Gate', stopId: 'test_harbour_gate', tz, lat: 53.35, lon: -6.3 };
const cross = { name: 'Market Cross', stopId: 'test_market_cross', tz, lat: 53.35, lon: -6.24 };

const isDepartures = (r: Request) => new URL(r.url()).pathname === '/api/v6/stoptimes';
const params = (r: Request) => new URL(r.url()).searchParams;

type GeocodeTrace = { requests: string[]; completed: number };
type TestWindow = Window & { geocodeTrace: GeocodeTrace };

async function observeGeocodes(page: Page) {
	await page.addInitScript(() => {
		const trace: GeocodeTrace = { requests: [], completed: 0 };
		(window as unknown as TestWindow).geocodeTrace = trace;
		const fetch = window.fetch;
		window.fetch = async (input, init) => {
			const url = new URL(input instanceof Request ? input.url : input, location.href);
			if (url.pathname !== '/api/v1/geocode') return fetch(input, init);
			trace.requests.push(url.searchParams.get('text')!);
			const response = await fetch(input, init);
			const json = response.json.bind(response);
			response.json = async () => {
				const body = await json();
				// The message task runs after the client consumes the JSON and
				// Svelte applies its pending updates.
				const channel = new MessageChannel();
				channel.port1.onmessage = () => {
					trace.completed++;
					window.dispatchEvent(new Event('test-geocode-completed'));
					channel.port1.close();
					channel.port2.close();
				};
				channel.port2.postMessage(null);
				return body;
			};
			return response;
		};
	});
	return () => page.evaluate(() => (window as unknown as TestWindow).geocodeTrace.requests);
}

test.use({
	viewport: { width: 1440, height: 900 },
	timezoneId: tz,
	contextOptions: { reducedMotion: 'reduce' }
});

test('the stop named in the departures field can always be shown again', async ({ page }) => {
	const geocodes = await observeGeocodes(page);
	await page.clock.install({ time: new Date(at('09:50')) });
	await page.clock.pauseAt(new Date('2026-12-10T09:50:30Z'));
	await page.route('**/api/v1/map/initial', (route) =>
		route.fulfill({ json: { lat: 53.35, lon: -6.27, zoom: 14, serverConfig: {} } })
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
						headsign: 'Market Cross',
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
	const nextDepartures = () => page.waitForRequest(isDepartures);
	const board = page.getByRole('heading', { name: 'Departures at Harbour Gate' });
	const close = () => board.locator('xpath=following-sibling::button').click();
	const stopField = page.getByRole('tabpanel').getByPlaceholder('From');
	const timeField = page.getByRole('tabpanel').locator('input[type="datetime-local"]');
	const chooseStop = async (page: Page) => {
		await stopField.fill('');
		await stopField.pressSequentially('Harbour');
		await page.clock.fastForward(150);
		const [request] = await Promise.all([
			nextDepartures(),
			page.getByRole('option', { name: /Harbour Gate/ }).click()
		]);
		return request;
	};

	await page.goto('/?language=en');
	await page.getByRole('tab', { name: 'Departures' }).click();
	await chooseStop(page);
	await expect(board).toBeVisible();
	await page.clock.runFor(150);
	expect(await geocodes()).toEqual(['Harbour']);

	// Closed, the field still names the stop, and choosing it again shows it.
	await close();
	await expect(board).toBeHidden();
	await expect(stopField).toHaveValue('Harbour Gate');
	await chooseStop(page);
	await expect(board).toBeVisible();

	// The same from the places chosen before, listed when the field is clicked.
	await close();
	await expect(board).toBeHidden();
	await stopField.click();
	await Promise.all([nextDepartures(), page.getByRole('option', { name: /Harbour Gate/ }).click()]);
	await expect(board).toBeVisible();

	// Closed again, a new time shows the board for the stop in the field.
	await close();
	await expect(board).toBeHidden();
	const [timed] = await Promise.all([nextDepartures(), timeField.fill('2026-12-10T11:00')]);
	expect(params(timed).get('stopId')).toBe(gate.stopId);
	expect(params(timed).get('time')).toBe('2026-12-10T11:00:00.000Z');
	await expect(board).toBeVisible();

	// Leaving the tab and coming back shows the board again, from now, as the
	// time field then says.
	await page.getByRole('tab', { name: 'Connections' }).click();
	await expect(board).toBeHidden();
	const [returned] = await Promise.all([
		nextDepartures(),
		page.getByRole('tab', { name: 'Departures' }).click()
	]);
	expect(params(returned).get('stopId')).toBe(gate.stopId);
	expect(params(returned).has('time')).toBe(false);
	await expect(board).toBeVisible();
	await expect(stopField).toHaveValue('Harbour Gate');
	await expect(timeField).toHaveValue('2026-12-10T09:50');
	await page.clock.runFor(150);
	expect(await geocodes()).toEqual(['Harbour', 'Harbour']);

	await page.reload();
	await expect(board).toBeVisible();
	await expect(stopField).toHaveValue('Harbour Gate');
	await page.clock.runFor(150);
	expect(await geocodes()).toEqual([]);
	await stopField.click();
	await expect(page.getByRole('option', { name: /Harbour Gate/ })).toBeVisible();
	await stopField.press('Escape');
	await expect(stopField).toHaveValue('Harbour Gate');
	await page.clock.runFor(150);
	expect(await geocodes()).toEqual([]);

	// Deliberately entering the selected label still offers matching stops.
	await stopField.click();
	await stopField.fill('Harbour Gate');
	await page.clock.runFor(150);
	await expect(page.getByRole('option', { name: /Harbour Gate/ })).toBeVisible();
	expect(await geocodes()).toEqual(['Harbour Gate']);
});

test('an earlier geocode cannot replace results after editing away and back', async ({ page }) => {
	const geocodes = await observeGeocodes(page);
	await page.clock.install({ time: new Date(at('09:50')) });
	await page.clock.pauseAt(new Date(at('09:51')));
	await page.route('**/api/v1/map/initial', (route) =>
		route.fulfill({ json: { lat: 53.35, lon: -6.27, zoom: 14, serverConfig: {} } })
	);
	await page.route('**/tiles/**/*.mvt', (route) => route.fulfill({ body: Buffer.alloc(0) }));
	await page.route('**/api/v1/rentals**', (route) =>
		route.fulfill({
			json: { providerGroups: [], providers: [], stations: [], vehicles: [], zones: [] }
		})
	);
	const first = Promise.withResolvers<void>();
	const release = Promise.withResolvers<void>();
	let calls = 0;
	await page.route('**/api/v1/geocode?*', async (route) => {
		const request = ++calls;
		if (request === 1) {
			first.resolve();
			await release.promise;
		}
		const stop = request === 1 ? cross : gate;
		await route.fulfill({
			json: [
				{
					type: 'STOP',
					id: stop.stopId,
					name: stop.name,
					lat: stop.lat,
					lon: stop.lon,
					level: 0,
					areas: [],
					tokens: [],
					score: 1
				}
			]
		});
	});

	await page.goto('/?language=en');
	await page.getByRole('tab', { name: 'Departures' }).click();
	const field = page.getByRole('tabpanel').getByPlaceholder('From');
	await field.fill('Harbour');
	await page.clock.runFor(150);
	await first.promise;
	await field.fill('Market');
	await field.fill('Harbour');
	await page.clock.runFor(150);
	await expect(page.getByRole('option', { name: /Harbour Gate/ })).toBeVisible();
	release.resolve();
	await page.evaluate(
		() =>
			new Promise<void>((resolve) => {
				const complete = () => {
					if ((window as unknown as TestWindow).geocodeTrace.completed === 2) {
						window.removeEventListener('test-geocode-completed', complete);
						resolve();
					}
				};
				window.addEventListener('test-geocode-completed', complete);
				complete();
			})
	);
	await expect(page.getByRole('option', { name: /Harbour Gate/ })).toBeVisible();
	await expect(page.getByRole('option', { name: /Market Cross/ })).toHaveCount(0);
	expect(await geocodes()).toEqual(['Harbour', 'Harbour']);
});

async function openSharedJourney(page: Page) {
	const geocodes = await observeGeocodes(page);
	await page.clock.install({ time: new Date(at('09:50')) });
	await page.clock.pauseAt(new Date(at('09:51')));
	await page.route('**/api/v1/map/initial', (route) =>
		route.fulfill({ json: { lat: 53.35, lon: -6.27, zoom: 14, serverConfig: {} } })
	);
	await page.route('**/tiles/**/*.mvt', (route) => route.fulfill({ body: Buffer.alloc(0) }));
	await page.route('**/api/v1/rentals**', (route) =>
		route.fulfill({
			json: { providerGroups: [], providers: [], stations: [], vehicles: [], zones: [] }
		})
	);
	await page.route('**/api/v6/plan?*', (route) =>
		route.fulfill({ json: { from: gate, to: cross, direct: [], itineraries: [] } })
	);
	await page.route('**/api/v1/geocode?*', (route) =>
		route.fulfill({
			json: [
				{
					type: 'STOP',
					id: 'test_harbour_north',
					name: 'Harbour Gate North',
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
	const query = new URLSearchParams({
		language: 'en',
		fromPlace: gate.stopId,
		fromName: gate.name,
		toPlace: cross.stopId,
		toName: cross.name
	});
	await page.goto('/?' + query);
	const field = page.getByRole('tabpanel').getByPlaceholder('From');
	await expect(field).toHaveValue(gate.name);
	await page.clock.runFor(150);
	expect(await geocodes()).toEqual([]);
	return { field, geocodes };
}

for (const key of ['ArrowDown', 'ArrowUp', 'PageDown', 'PageUp']) {
	test(`${key} looks up the label of a stop prefilled from a shared journey`, async ({ page }) => {
		const { field, geocodes } = await openSharedJourney(page);
		await field.press(key);
		await page.clock.runFor(150);
		await expect(page.getByRole('option', { name: /Harbour Gate North/ })).toBeVisible();
		await field.press('ArrowDown');
		await field.press('Enter');
		await expect(field).toHaveValue('Harbour Gate North');
		await page.clock.runFor(150);
		expect(await geocodes()).toEqual([gate.name]);
	});
}

test('editing a prefilled field looks up only the edited text', async ({ page }) => {
	const { field, geocodes } = await openSharedJourney(page);
	await field.press('End');
	await field.pressSequentially('X');
	await expect(field).toHaveValue('Harbour GateX');
	await page.clock.runFor(150);
	await expect(page.getByRole('option', { name: /Harbour Gate North/ })).toBeVisible();
	expect(await geocodes()).toEqual(['Harbour GateX']);
});

test('choosing current coordinates clears suggestions from the previous stop', async ({ page }) => {
	await page.context().grantPermissions(['geolocation']);
	await page.context().setGeolocation({ latitude: 53.354, longitude: -6.253 });
	const { field, geocodes } = await openSharedJourney(page);
	const suggestion = page.getByRole('option', { name: /Harbour Gate North/ });
	await field.press('PageDown');
	await page.clock.runFor(150);
	await expect(suggestion).toBeVisible();
	await field.press('Escape');

	await page.getByTitle('My location', { exact: true }).click();
	await expect(field).toHaveValue('53.354,-6.253,0');
	await field.press('PageDown');
	await expect(field).toHaveAttribute('aria-expanded', 'true');
	await page.clock.runFor(150);
	await expect(suggestion).toHaveCount(0);
	expect(await geocodes()).toEqual([gate.name]);
});

test('a board a trip was opened from is shown again at its time on going back to the tab, and closing it stays on the tab', async ({
	page
}) => {
	await page.clock.install({ time: new Date(at('09:50')) });
	await page.clock.pauseAt(new Date('2026-12-10T09:50:30Z'));
	await page.route('**/api/v1/map/initial', (route) =>
		route.fulfill({ json: { lat: 53.35, lon: -6.27, zoom: 14, serverConfig: {} } })
	);
	await page.route('**/tiles/**/*.mvt', (route) => route.fulfill({ body: Buffer.alloc(0) }));
	await page.route('**/api/v1/rentals**', (route) =>
		route.fulfill({
			json: { providerGroups: [], providers: [], stations: [], vehicles: [], zones: [] }
		})
	);
	const departure = { ...gate, departure: at('11:05'), scheduledDeparture: at('11:05') };
	const arrival = { ...cross, arrival: at('11:20'), scheduledArrival: at('11:20') };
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
						headsign: 'Market Cross',
						mode: 'BUS',
						realTime: false,
						pickupDropoffType: 'NORMAL',
						cancelled: false,
						tripCancelled: false,
						place: departure,
						tripTo: cross
					}
				]
			}
		})
	);
	await page.route('**/api/v6/trip?*', (route) =>
		route.fulfill({
			json: {
				startTime: at('11:05'),
				endTime: at('11:20'),
				duration: 900,
				transfers: 0,
				legs: [
					{
						tripId: 'test_B1',
						displayName: 'B1',
						headsign: 'Market Cross',
						mode: 'BUS',
						from: departure,
						to: arrival,
						startTime: at('11:05'),
						endTime: at('11:20'),
						scheduledStartTime: at('11:05'),
						scheduledEndTime: at('11:20'),
						duration: 900,
						scheduled: true,
						realTime: false,
						legGeometry: { length: 0, points: '', precision: 6 }
					}
				]
			}
		})
	);
	const board = page.getByRole('heading', { name: 'Departures at Harbour Gate' });
	const close = () => board.locator('xpath=following-sibling::button').click();
	const departuresTab = page.getByRole('tab', { name: 'Departures' });
	const timeField = page.getByRole('tabpanel').locator('input[type="datetime-local"]');
	const chosen = '2026-12-10T11:00:00.000Z';

	// A board at a chosen time, and a trip opened from it.
	await Promise.all([
		page.waitForRequest(isDepartures),
		page.goto(`/?language=en&stopId=${gate.stopId}&time=${chosen}`)
	]);
	await expect(board).toBeVisible();
	await page.getByRole('button', { name: 'B1', exact: true }).click();
	await expect(page.getByRole('heading', { name: 'Journey Details' })).toBeVisible();
	await expect(page.getByRole('tab', { name: 'Connections' })).toHaveAttribute(
		'aria-selected',
		'true'
	);

	// Back on the departures tab the board is there again, at its time.
	const [reopened] = await Promise.all([page.waitForRequest(isDepartures), departuresTab.click()]);
	expect(params(reopened).get('stopId')).toBe(gate.stopId);
	expect(params(reopened).get('time')).toBe(chosen);
	await expect(board).toBeVisible();
	await expect(timeField).toHaveValue('2026-12-10T11:00');

	// Closing it leaves the tab open, with the stop in its field.
	await close();
	await expect(board).toBeHidden();
	await expect(departuresTab).toHaveAttribute('aria-selected', 'true');
	await expect(page.getByRole('tabpanel').getByPlaceholder('From')).toHaveValue('Harbour Gate');
	await expect(page.getByRole('heading', { name: 'Journey Details' })).toBeHidden();
});
