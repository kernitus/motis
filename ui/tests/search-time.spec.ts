import { expect, test, type Page, type Request } from '@playwright/test';

const tz = 'Europe/Dublin';
const museum = { name: 'Museum', stopId: 'test_museum', tz, lat: 53.35, lon: -6.25 };
const station = { name: 'Station', stopId: 'test_station', tz, lat: 53.37, lon: -6.24 };

// Each search finds one bus, leaving five minutes after the time asked for.
function journeyAfter(time: string) {
	const startTime = new Date(Date.parse(time) + 5 * 60_000).toISOString();
	const endTime = new Date(Date.parse(time) + 25 * 60_000).toISOString();
	const leg = {
		tripId: 'test_B1',
		displayName: 'B1',
		headsign: 'Station',
		mode: 'BUS',
		from: museum,
		to: station,
		startTime,
		endTime,
		scheduledStartTime: startTime,
		scheduledEndTime: endTime,
		duration: 1200,
		scheduled: true,
		realTime: false,
		legGeometry: { length: 0, points: '', precision: 6 }
	};
	return { id: `test_${startTime}`, legs: [leg], startTime, endTime, duration: 1200, transfers: 0 };
}

const isPlan = (r: Request) => new URL(r.url()).pathname === '/api/v6/plan';
const timeOf = (r: Request) => new URL(r.url()).searchParams.get('time');

const setHidden = (page: Page, hidden: boolean) =>
	page.evaluate((hidden) => {
		Object.defineProperty(document, 'hidden', { configurable: true, get: () => hidden });
		Object.defineProperty(document, 'visibilityState', {
			configurable: true,
			get: () => (hidden ? 'hidden' : 'visible')
		});
		document.dispatchEvent(new Event('visibilitychange'));
	}, hidden);

test.use({
	viewport: { width: 1440, height: 900 },
	timezoneId: tz,
	contextOptions: { reducedMotion: 'reduce' }
});

test('the journey search follows the clock until a time is chosen, without disturbing the list or an open journey', async ({
	page
}) => {
	// Paused from the start, the page runs a timer only when the test moves the clock.
	await page.clock.install({ time: new Date('2026-12-10T09:50:00Z') });
	await page.clock.pauseAt(new Date('2026-12-10T09:50:30Z'));
	await page.route('**/api/v1/map/initial', (route) =>
		route.fulfill({ json: { lat: 53.36, lon: -6.25, zoom: 13, serverConfig: {} } })
	);
	await page.route('**/tiles/**/*.mvt', (route) => route.fulfill({ body: Buffer.alloc(0) }));
	await page.route('**/api/v1/rentals**', (route) =>
		route.fulfill({
			json: { providerGroups: [], providers: [], stations: [], vehicles: [], zones: [] }
		})
	);
	const served = new Map<string, ReturnType<typeof journeyAfter>>();
	let held: Promise<void> | undefined;
	await page.route('**/api/v6/plan?*', async (route) => {
		const journey = journeyAfter(timeOf(route.request())!);
		served.set(journey.id, journey);
		const json = {
			from: museum,
			to: station,
			direct: [],
			itineraries: [journey],
			previousPageCursor: '',
			nextPageCursor: ''
		};
		await held;
		await route.fulfill({ json });
	});
	await page.route('**/api/v6/refresh-itinerary?*', (route) =>
		route.fulfill({
			json: served.get(new URL(route.request().url()).searchParams.get('itineraryId')!)
		})
	);
	const hold = () => {
		let release!: () => void;
		held = new Promise((resolve) => (release = resolve));
		return () => {
			held = undefined;
			release();
		};
	};
	const requests: Request[] = [];
	page.on('request', (r) => {
		if (isPlan(r)) requests.push(r);
	});
	const nextPlan = () => page.waitForRequest(isPlan);
	const card = (hhmm: string) => page.locator('button', { hasText: hhmm });

	// Without a time in the URL the search starts from now and the URL gets none.
	const [first] = await Promise.all([
		nextPlan(),
		page.goto(
			`/?language=en&fromPlace=${museum.lat},${museum.lon}&toPlace=${station.lat},${station.lon}`
		)
	]);
	expect(timeOf(first)).toBe('2026-12-10T09:50:00.000Z');
	const field = page.getByRole('tabpanel').locator('input[type="datetime-local"]');
	await expect(field).toHaveValue('2026-12-10T09:50');
	await expect(card('09:55')).toBeVisible();
	await expect(page).toHaveURL((url) => url.searchParams.has('fromPlace'));
	expect(new URL(page.url()).searchParams.has('time')).toBe(false);
	const entries = await page.evaluate(() => history.length);
	const shownCard = await card('09:55').elementHandle();

	// As a new minute begins the field moves on and the search runs again. Until
	// its answer arrives the list keeps the journey it shows, without a spinner.
	const release = hold();
	const [ticked] = await Promise.all([nextPlan(), page.clock.fastForward(40_000)]);
	expect(timeOf(ticked)).toBe('2026-12-10T09:51:00.000Z');
	await expect(field).toHaveValue('2026-12-10T09:51');
	await expect(card('09:55')).toBeVisible();
	await expect(page.locator('.animate-spin')).toHaveCount(0);
	release();
	await expect(card('09:56')).toBeVisible();
	await expect(card('09:55')).toHaveCount(0);
	expect(await shownCard!.evaluate((el) => el.isConnected)).toBe(true);
	expect(new URL(page.url()).searchParams.has('time')).toBe(false);
	expect(await page.evaluate(() => history.length)).toBe(entries);

	// An open journey stays open while the minutes pass. Requests are reported in
	// the order they are made, so a search made meanwhile would be counted by the
	// time the one that follows closing the journey is seen.
	await card('09:56').click();
	const details = page.getByRole('heading', { name: 'Journey Details' });
	await expect(details).toBeVisible();
	const beforeDetails = requests.length;
	await page.clock.fastForward(60_000);
	await expect(details).toBeVisible();
	await expect(page).toHaveURL((url) => url.searchParams.has('itineraryId'));
	const [closed] = await Promise.all([nextPlan(), page.goBack()]);
	expect(requests.length).toBe(beforeDetails + 1);
	expect(timeOf(closed)).toBe('2026-12-10T09:52:00.000Z');
	await expect(field).toHaveValue('2026-12-10T09:52');
	await expect(card('09:57')).toBeVisible();

	// A hidden page does not search. Shown again hours later, it searches from then.
	const beforeHidden = requests.length;
	await setHidden(page, true);
	await page.clock.fastForward(3 * 60 * 60_000);
	const [shown] = await Promise.all([nextPlan(), setHidden(page, false)]);
	expect(requests.length).toBe(beforeHidden + 1);
	expect(timeOf(shown)).toBe('2026-12-10T12:52:00.000Z');
	await expect(field).toHaveValue('2026-12-10T12:52');
	await expect(card('12:57')).toBeVisible();

	// A time the user chooses goes into the URL and stays as the clock moves on.
	// The next search is the one for the next time chosen.
	const chosen = '2026-12-10T15:00:00.000Z';
	await field.fill('2026-12-10T15:00');
	const [manual] = await Promise.all([nextPlan(), page.clock.fastForward(400)]);
	expect(timeOf(manual)).toBe(chosen);
	await expect(page).toHaveURL((url) => url.searchParams.get('time') === chosen);
	const beforeTick = requests.length;
	await page.clock.fastForward(60_000);
	await expect(field).toHaveValue('2026-12-10T15:00');
	await field.fill('2026-12-10T16:00');
	const [rechosen] = await Promise.all([nextPlan(), page.clock.fastForward(400)]);
	expect(requests.length).toBe(beforeTick + 1);
	expect(timeOf(rechosen)).toBe('2026-12-10T16:00:00.000Z');

	// The control beside the field goes back to the current time, which leaves
	// the URL, and the search follows the clock again.
	const useNow = page.getByRole('tabpanel').getByRole('button', { name: 'Use the current time' });
	await useNow.click();
	await expect(useNow).toBeHidden();
	await expect(field).toHaveValue('2026-12-10T12:53');
	const [followed] = await Promise.all([nextPlan(), page.clock.fastForward(400)]);
	expect(timeOf(followed)).toBe('2026-12-10T12:53:00.000Z');
	await expect(page).toHaveURL(
		(url) => url.searchParams.has('fromPlace') && !url.searchParams.has('time')
	);
	const [following] = await Promise.all([nextPlan(), page.clock.fastForward(60_000)]);
	expect(timeOf(following)).toBe('2026-12-10T12:54:00.000Z');
	await expect(field).toHaveValue('2026-12-10T12:54');
});

test('the journey list keeps following the clock with later journeys loaded and waits while earlier ones are shown', async ({
	page
}) => {
	await page.clock.install({ time: new Date('2026-12-10T09:50:00Z') });
	await page.clock.pauseAt(new Date('2026-12-10T09:50:30Z'));
	await page.route('**/api/v1/map/initial', (route) =>
		route.fulfill({ json: { lat: 53.36, lon: -6.25, zoom: 13, serverConfig: {} } })
	);
	await page.route('**/tiles/**/*.mvt', (route) => route.fulfill({ body: Buffer.alloc(0) }));
	await page.route('**/api/v1/rentals**', (route) =>
		route.fulfill({
			json: { providerGroups: [], providers: [], stations: [], vehicles: [], zones: [] }
		})
	);
	// Each page holds as many journeys as asked for, six unless said otherwise,
	// and a first page one more, as a planner may find more than asked. Each has
	// a bus named after the version of the timetable, the page and the journey,
	// such as "A1x2" for the third journey of the second page.
	let version = 'A';
	await page.route('**/api/v6/plan?*', (route) => {
		const query = new URL(route.request().url()).searchParams;
		const cursor = query.get('pageCursor');
		const index = cursor ? Number(cursor.replace('page', '')) : 0;
		const n = Number(query.get('numItineraries') ?? 6) + (index === 0 ? 1 : 0);
		const itineraries = Array.from({ length: n }, (_, i) => {
			const start = new Date(Date.parse(query.get('time')!) + (index * n + i) * 5 * 60_000);
			const journey = journeyAfter(start.toISOString());
			journey.legs[0].displayName = `${version}${index}x${i}`;
			return journey;
		});
		return route.fulfill({
			json: {
				from: museum,
				to: station,
				direct: [],
				itineraries,
				previousPageCursor: `page${index - 1}`,
				nextPageCursor: `page${index + 1}`
			}
		});
	});
	const requests: Request[] = [];
	page.on('request', (r) => {
		if (isPlan(r)) requests.push(r);
	});
	const nextPlan = () => page.waitForRequest(isPlan);
	const journeys = (v: string) =>
		page.locator('button', { hasText: new RegExp(`${v}-?\\d+x\\d+`) });
	const field = page.getByRole('tabpanel').locator('input[type="datetime-local"]');

	await Promise.all([
		nextPlan(),
		page.goto(
			`/?language=en&fromPlace=${museum.lat},${museum.lon}&toPlace=${station.lat},${station.lon}`
		)
	]);
	await expect(journeys('A')).toHaveCount(7);
	const [later] = await Promise.all([
		nextPlan(),
		page.getByRole('button', { name: 'later', exact: true }).click()
	]);
	expect(new URL(later.url()).searchParams.get('pageCursor')).toBe('page1');
	await expect(journeys('A')).toHaveCount(13);

	// With later journeys loaded, a new minute asks for as many journeys from
	// then in one page, and they take the place of the ones shown.
	version = 'B';
	const [ticked] = await Promise.all([nextPlan(), page.clock.fastForward(40_000)]);
	const tickedQuery = new URL(ticked.url()).searchParams;
	expect(tickedQuery.get('time')).toBe('2026-12-10T09:51:00.000Z');
	expect(tickedQuery.get('numItineraries')).toBe('13');
	expect(tickedQuery.has('pageCursor')).toBe(false);
	await expect(journeys('B')).toHaveCount(14);
	await expect(journeys('A')).toHaveCount(0);
	await expect(field).toHaveValue('2026-12-10T09:51');

	// Every following minute asks for that many again. The one journey more
	// that the planner returned does not add to it.
	version = 'C';
	const [tickedAgain] = await Promise.all([nextPlan(), page.clock.fastForward(60_000)]);
	const tickedAgainQuery = new URL(tickedAgain.url()).searchParams;
	expect(tickedAgainQuery.get('time')).toBe('2026-12-10T09:52:00.000Z');
	expect(tickedAgainQuery.get('numItineraries')).toBe('13');
	await expect(journeys('C')).toHaveCount(14);
	await expect(journeys('B')).toHaveCount(0);

	// With earlier journeys shown, a new minute moves the field on without a
	// search. A change to the search then asks once, from the current minute;
	// requests are reported in the order they are made, so a search for the
	// new minute alone would be counted by then.
	await Promise.all([
		nextPlan(),
		page.getByRole('button', { name: 'earlier', exact: true }).click()
	]);
	await expect(journeys('C')).toHaveCount(20);
	const beforeTick = requests.length;
	await page.clock.fastForward(60_000);
	await expect(field).toHaveValue('2026-12-10T09:53');
	await expect(journeys('C')).toHaveCount(20);
	await page.getByRole('tabpanel').getByText('Arrival', { exact: true }).click();
	const [changed] = await Promise.all([nextPlan(), page.clock.fastForward(400)]);
	expect(requests.length).toBe(beforeTick + 1);
	const changedQuery = new URL(changed.url()).searchParams;
	expect(changedQuery.get('time')).toBe('2026-12-10T09:53:00.000Z');
	expect(changedQuery.get('arriveBy')).toBe('true');
	expect(changedQuery.has('numItineraries')).toBe(false);
});

test('a journey list whose search failed shows the journeys of the next minute, and says since when they are once searching keeps failing', async ({
	page
}) => {
	await page.clock.install({ time: new Date('2026-12-10T09:50:00Z') });
	await page.clock.pauseAt(new Date('2026-12-10T09:50:30Z'));
	await page.route('**/api/v1/map/initial', (route) =>
		route.fulfill({ json: { lat: 53.36, lon: -6.25, zoom: 13, serverConfig: {} } })
	);
	await page.route('**/tiles/**/*.mvt', (route) => route.fulfill({ body: Buffer.alloc(0) }));
	let failing = true;
	await page.route('**/api/v6/plan?*', (route) =>
		failing
			? route.fulfill({ status: 500, json: { error: 'Planner unavailable' } })
			: route.fulfill({
					json: {
						from: museum,
						to: station,
						direct: [],
						itineraries: [journeyAfter(timeOf(route.request())!)],
						previousPageCursor: '',
						nextPageCursor: ''
					}
				})
	);
	const answer = (ok: boolean) => page.waitForResponse((r) => isPlan(r.request()) && r.ok() === ok);
	const card = (hhmm: string) => page.locator('button', { hasText: hhmm });
	const note = page.getByRole('status').filter({ hasText: /Not updated since/ });

	await Promise.all([
		answer(false),
		page.goto(
			`/?language=en&fromPlace=${museum.lat},${museum.lon}&toPlace=${station.lat},${station.lon}`
		)
	]);
	await expect(page.getByText('Planner unavailable')).toBeVisible();

	// The next minute's search succeeds and its journeys take the error's place.
	failing = false;
	await Promise.all([answer(true), page.clock.fastForward(40_000)]);
	await expect(card('09:56')).toBeVisible();
	await expect(page.getByText('Planner unavailable')).toHaveCount(0);

	// Then searching fails. Two minutes after the last journeys arrived the list
	// says how old they are, and keeps showing them.
	failing = true;
	for (let i = 0; i < 2; i++) {
		await Promise.all([answer(false), page.clock.fastForward(60_000)]);
	}
	await expect(note).toHaveText('Not updated since 09:51');
	await expect(card('09:56')).toBeVisible();
	failing = false;
	await Promise.all([answer(true), page.clock.fastForward(60_000)]);
	await expect(note).toHaveCount(0);
	await expect(card('09:59')).toBeVisible();

	// Back from hours in the background, a failing first search says so at once.
	await setHidden(page, true);
	await page.clock.fastForward(3 * 60 * 60_000);
	failing = true;
	await Promise.all([answer(false), setHidden(page, false)]);
	await expect(note).toHaveText('Not updated since 09:54');
	await expect(card('09:59')).toBeVisible();
});

test('a journey list whose searches stall gives each up and says since when its journeys are', async ({
	page
}) => {
	await page.clock.install({ time: new Date('2026-12-10T09:50:00Z') });
	await page.clock.pauseAt(new Date('2026-12-10T09:50:30Z'));
	await page.route('**/api/v1/map/initial', (route) =>
		route.fulfill({ json: { lat: 53.36, lon: -6.25, zoom: 13, serverConfig: {} } })
	);
	await page.route('**/tiles/**/*.mvt', (route) => route.fulfill({ body: Buffer.alloc(0) }));
	// A stalled search is never answered; only the page can give it up.
	let stalled = false;
	await page.route('**/api/v6/plan?*', (route) => {
		if (stalled) return;
		return route.fulfill({
			json: {
				from: museum,
				to: station,
				direct: [],
				itineraries: [journeyAfter(timeOf(route.request())!)],
				previousPageCursor: '',
				nextPageCursor: ''
			}
		});
	});
	const answered = () => page.waitForResponse((r) => isPlan(r.request()));
	const given = () => page.waitForEvent('requestfailed', (r) => isPlan(r));
	const nextPlan = () => page.waitForRequest(isPlan);
	const card = (hhmm: string) => page.locator('button', { hasText: hhmm });
	const note = page.getByRole('status').filter({ hasText: /Not updated since/ });

	await Promise.all([
		answered(),
		page.goto(
			`/?language=en&fromPlace=${museum.lat},${museum.lon}&toPlace=${station.lat},${station.lon}`
		)
	]);
	await expect(card('09:55')).toBeVisible();

	// Each minute's search is given up after 45 seconds. The second leaves the
	// journeys more than two minutes old.
	stalled = true;
	await Promise.all([nextPlan(), page.clock.fastForward(30_000)]);
	await Promise.all([given(), page.clock.fastForward(45_000)]);
	await expect(note).toHaveCount(0);
	await Promise.all([nextPlan(), page.clock.fastForward(15_000)]);
	await Promise.all([given(), page.clock.fastForward(45_000)]);
	await expect(note).toHaveText('Not updated since 09:50');
	await expect(card('09:55')).toBeVisible();

	stalled = false;
	await Promise.all([answered(), page.clock.fastForward(15_000)]);
	await expect(note).toHaveCount(0);
	await expect(card('09:58')).toBeVisible();
});
