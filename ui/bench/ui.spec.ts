import { expect, test, type Page, type Request } from '@playwright/test';
import type {
	Itinerary,
	Match,
	Place,
	StopTime,
	StoptimesResponse
} from '@motis-project/motis-client';

const date = '2026-12-10';
const at = (time: string) => `${date}T${time}:00Z`;
const tz = 'Europe/Dublin';
const gate = { name: 'Harbour Gate', stopId: 'bench_gate', tz, lat: 53.35, lon: -6.3 };
const cross = { name: 'Market Cross', stopId: 'bench_cross', tz, lat: 53.37, lon: -6.24 };
const isEndpoint = (path: string) => (request: Request) => new URL(request.url()).pathname === path;
const planPath = '/api/v6/plan';
const boardPath = '/api/v6/stoptimes';
const geocodePath = '/api/v1/geocode';
const mapInitialPath = '/api/v1/map/initial';
const rentalsPath = '/api/v1/rentals';
const stopsPath = '/api/v6/map/stops';
const tripsPath = '/api/v6/map/trips';
const searchEndpoints = [mapInitialPath, geocodePath, planPath, boardPath];

function journey(time: string): Itinerary {
	const startTime = new Date(Date.parse(time) + 5 * 60_000).toISOString();
	const endTime = new Date(Date.parse(time) + 25 * 60_000).toISOString();
	const leg = {
		tripId: 'bench_B1',
		displayName: 'B1',
		headsign: cross.name,
		mode: 'BUS' as const,
		from: gate,
		to: cross,
		startTime,
		endTime,
		scheduledStartTime: startTime,
		scheduledEndTime: endTime,
		duration: 1200,
		scheduled: true,
		realTime: false,
		legGeometry: { length: 0, points: '', precision: 6 }
	};
	return {
		id: `bench_${startTime}`,
		legs: [leg],
		startTime,
		endTime,
		duration: 1200,
		transfers: 0
	};
}

function board(rows: number, time: string): StoptimesResponse {
	const place = { ...gate, departure: time, scheduledDeparture: time };
	const stopTimes = Array.from({ length: rows }, (_, index): StopTime => {
		const line = `B${index + 1}`;
		return {
			tripId: `bench_${line}`,
			displayName: line,
			routeShortName: line,
			headsign: cross.name,
			mode: 'BUS',
			realTime: false,
			pickupDropoffType: 'NORMAL',
			cancelled: false,
			tripCancelled: false,
			tripFrom: gate,
			place,
			tripTo: cross,
			agencyId: 'bench_operator',
			agencyName: 'Example Buses',
			agencyUrl: '',
			routeId: `bench_${line}`,
			directionId: '0',
			routeLongName: cross.name,
			tripShortName: '',
			bikesAllowed: false,
			wheelchairAccessible: 'ACCESSIBLE',
			reservation: 'NONE',
			source: 'benchmark'
		};
	});
	return { place: gate, previousPageCursor: '', nextPageCursor: '', stopTimes };
}

function match(place: Place): Match {
	return {
		type: 'STOP',
		id: place.stopId!,
		name: place.name,
		lat: place.lat,
		lon: place.lon,
		level: 0,
		areas: [],
		tokens: [],
		score: 1
	};
}

async function mockApi(page: Page, baseURL: string, departures?: () => Promise<StoptimesResponse>) {
	const requests: { endpoint: string; query?: string | null }[] = [];
	const unexpected: string[] = [];
	await page.context().route('**/*', async (route) => {
		const url = new URL(route.request().url());
		if (!['http:', 'https:'].includes(url.protocol)) return route.continue();
		if (url.origin !== baseURL) return route.abort();
		const endpoint = url.pathname;
		if (endpoint.startsWith('/tiles/') && endpoint.endsWith('.mvt')) {
			return route.fulfill({
				contentType: 'application/vnd.mapbox-vector-tile',
				body: ''
			});
		}
		if (!endpoint.startsWith('/api/')) return route.continue();
		const query = url.searchParams.get('text');
		requests.push({ endpoint, ...(query === null ? {} : { query }) });
		switch (endpoint) {
			case mapInitialPath:
				return route.fulfill({ json: { lat: 53.35, lon: -6.27, zoom: 14, serverConfig: {} } });
			case rentalsPath:
				return route.fulfill({
					json: { providerGroups: [], providers: [], stations: [], vehicles: [], zones: [] }
				});
			case stopsPath:
			case tripsPath:
			case '/api/v1/map/levels':
				return route.fulfill({ json: [] });
			case geocodePath:
				return route.fulfill({ json: [match(query?.startsWith('Market') ? cross : gate)] });
			case planPath:
				return route.fulfill({
					json: {
						from: gate,
						to: cross,
						direct: [],
						itineraries: [journey(url.searchParams.get('time')!)],
						previousPageCursor: '',
						nextPageCursor: ''
					}
				});
			case boardPath:
				if (departures) return route.fulfill({ json: await departures() });
				break;
			default:
				break;
		}
		unexpected.push(endpoint);
		return route.fulfill({ status: 501, json: { error: 'Missing benchmark fixture' } });
	});
	return {
		take: (endpoints: string[]) => {
			const counts: Record<string, number> = {};
			const geocodes: string[] = [];
			for (const { endpoint, query } of requests.splice(0)) {
				if (!endpoints.includes(endpoint)) continue;
				counts[endpoint] = (counts[endpoint] ?? 0) + 1;
				if (query) geocodes.push(query);
			}
			return { counts, ...(geocodes.length ? { geocodes } : {}) };
		},
		unexpected
	};
}

async function pauseClock(page: Page) {
	await page.clock.install({ time: new Date(at('09:50')) });
	await page.clock.pauseAt(new Date(`${date}T09:50:30Z`));
}

test('location search, journey search and tab changes', async ({ page, baseURL }, info) => {
	await pauseClock(page);
	const api = await mockApi(page, baseURL!);
	const tab = (name: string) => page.getByRole('tab', { name });
	const card = (time: string) => page.locator('button', { hasText: time });
	const selectPlace = async (label: string, place: Place) => {
		await page.getByRole('combobox', { name: label, exact: true }).fill(place.name.split(' ')[0]);
		await page.clock.runFor(200);
		await page.getByRole('option', { name: place.name }).click();
	};

	await page.goto('/?language=en');
	await tab('Connections').waitFor();
	const opening = api.take(searchEndpoints);
	await selectPlace('From', gate);
	await selectPlace('To', cross);
	await page.clock.runFor(200);
	await card('09:55').waitFor();
	const search = api.take(searchEndpoints);
	await tab('Timetable').click();
	await expect(tab('Timetable')).toHaveAttribute('aria-selected', 'true');
	await tab('Connections').click();
	await page.clock.runFor(200);
	await card('09:55').waitFor();
	const tabs = api.take(searchEndpoints);
	await page.clock.fastForward(30_000);
	await card('09:56').waitFor();
	const refresh = api.take(searchEndpoints);
	console.log(JSON.stringify({ viewport: info.project.name, opening, search, tabs, refresh }));
	await page.screenshot({
		path: info.outputPath('connections.png'),
		animations: 'disabled',
		scale: 'css'
	});
	expect(api.unexpected).toEqual([]);
});

for (const rows of [10, 100]) {
	test(`departure board with ${rows} rows`, async ({ page, baseURL }, info) => {
		await pauseClock(page);
		let time = at('10:00');
		let releaseInitial!: () => void;
		const initial = new Promise<void>((resolve) => (releaseInitial = resolve));
		const api = await mockApi(page, baseURL!, async () => {
			await initial;
			return board(rows, time);
		});
		const session = await page.context().newCDPSession(page);
		await session.send('Performance.enable');
		const readMetrics = async () =>
			Object.fromEntries(
				(await session.send('Performance.getMetrics')).metrics.map(({ name, value }) => [
					name,
					value
				])
			);
		const boardHeading = page.getByRole('heading', { name: 'Departures at Harbour Gate' });
		const first = page.getByRole('button', { name: 'B1', exact: true });
		const last = page.getByRole('button', { name: `B${rows}`, exact: true });
		const readLayout = () =>
			page.evaluate(() => {
				// A layout read includes layout work needed for the inserted rows.
				document.body.getBoundingClientRect();
				return document.body.querySelectorAll('*').length;
			});

		await Promise.all([
			page.waitForRequest(isEndpoint(boardPath)),
			page.goto(`/?language=en&stopId=${gate.stopId}`)
		]);
		// Arm the observer before releasing the response. Role queries during
		// rendering would add the cost of scanning every row to the sample.
		const rendered = await page.evaluateHandle(
			(label) => ({
				done: new Promise<void>((resolve) => {
					const observer = new MutationObserver(() => {
						if (document.body.textContent?.includes(label)) {
							observer.disconnect();
							resolve();
						}
					});
					observer.observe(document.body, { childList: true, subtree: true, characterData: true });
				})
			}),
			`B${rows}`
		);
		const beforeElements = await readLayout();
		const before = await readMetrics();
		const started = performance.now();
		releaseInitial();
		await rendered.evaluate(({ done }) => done);
		const afterElements = await readLayout();
		const elapsedMs = Math.round(performance.now() - started);
		const after = await readMetrics();
		await rendered.dispose();
		const milliseconds = (key: string) => Math.round((after[key] - before[key]) * 10000) / 10;
		await boardHeading.waitFor();
		await expect(page.getByRole('button', { name: /^B\d+$/ })).toHaveCount(rows);
		await expect(page.getByRole('combobox', { name: 'From', exact: true })).toHaveValue(gate.name);
		await page.clock.runFor(200);
		const opening = api.take(searchEndpoints);
		await page.screenshot({
			path: info.outputPath('departures.png'),
			animations: 'disabled',
			scale: 'css'
		});

		const firstBeforeRefresh = await first.elementHandle();
		time = at('10:01');
		await page.clock.fastForward(10_000);
		await page.getByText('10:01', { exact: true }).first().waitFor();
		const retainedFirstRow = await firstBeforeRefresh?.evaluate((row) => row.isConnected);
		const refresh = api.take(searchEndpoints);
		await page.getByRole('tab', { name: 'Connections' }).click();
		await boardHeading.waitFor({ state: 'hidden' });
		await page.getByRole('tab', { name: 'Departures' }).click();
		await last.waitFor({ state: 'attached' });
		await page.clock.runFor(200);
		const tabs = api.take(searchEndpoints);
		console.log(
			JSON.stringify({
				viewport: info.project.name,
				rows,
				elapsedMs,
				addedElements: afterElements - beforeElements,
				taskMs: milliseconds('TaskDuration'),
				layoutMs: milliseconds('LayoutDuration'),
				styleMs: milliseconds('RecalcStyleDuration'),
				opening,
				refresh,
				tabs,
				retainedFirstRow
			})
		);
		expect(api.unexpected).toEqual([]);
	});
}

test('map opening, pan and trip overlay', async ({ page, baseURL, isMobile }, info) => {
	await page.clock.setFixedTime(new Date(at('09:50')));
	const api = await mockApi(page, baseURL!);
	const completed = (path: string, matches: (request: Request) => boolean = () => true) =>
		page
			.context()
			.waitForEvent('requestfinished', (request) => isEndpoint(path)(request) && matches(request));
	const bounds = (request: Request) => {
		const query = new URL(request.url()).searchParams;
		return { min: query.get('min'), max: query.get('max') };
	};
	const sameBounds = (a: Request, b: Request) => {
		const first = bounds(a);
		const second = bounds(b);
		return first.min === second.min && first.max === second.max;
	};
	const describe = async (request: Request) => ({
		endpoint: new URL(request.url()).pathname,
		status: (await request.response())?.status(),
		...bounds(request)
	});

	const openingStart = performance.now();
	const [initial, rentals, firstStops] = await Promise.all([
		completed(mapInitialPath),
		completed(rentalsPath),
		completed(stopsPath),
		(async () => {
			await page.goto('/?language=en');
			if (isMobile) await page.locator('button:has(.lucide-chevron-down)').first().click();
		})()
	]);
	const openingMs = performance.now() - openingStart;
	await page.locator('canvas.maplibregl-canvas').focus();
	const panStart = performance.now();
	const [pannedStops] = await Promise.all([
		completed(stopsPath, (request) => !sameBounds(request, firstStops)),
		page.keyboard.press('ArrowRight')
	]);
	const panMs = performance.now() - panStart;
	await page.screenshot({ path: info.outputPath('map.png'), animations: 'disabled', scale: 'css' });

	await page.getByRole('button', { name: 'Stops', exact: true }).click();
	const overlayStart = performance.now();
	const [trips] = await Promise.all([
		completed(tripsPath, (request) => sameBounds(request, pannedStops)),
		page.getByText('Timetable: Transport Modes', { exact: true }).click()
	]);
	const overlayMs = performance.now() - overlayStart;
	console.log(
		JSON.stringify({
			viewport: info.project.name,
			openingMs,
			panMs,
			overlayMs,
			openingResponses: await Promise.all([initial, rentals, firstStops].map(describe)),
			panResponse: await describe(pannedStops),
			overlayResponse: await describe(trips)
		})
	);
	expect(api.unexpected).toEqual([]);
});
