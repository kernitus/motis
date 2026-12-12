import { expect, test, type Page, type Request } from '@playwright/test';

const tz = 'Europe/Dublin';
const at = (hhmm: string) => `2026-12-10T${hhmm}:00Z`;
const gate = { name: 'Harbour Gate', stopId: 'test_harbour_gate', tz, lat: 53.35, lon: -6.3 };
const cross = { name: 'Market Cross', stopId: 'test_market_cross', tz, lat: 53.35, lon: -6.24 };

const departure = (line: string, hhmm: string) => ({
	tripId: `test_${line}_${hhmm}`,
	displayName: line,
	routeShortName: line,
	headsign: 'Market Cross',
	mode: 'BUS',
	realTime: false,
	pickupDropoffType: 'NORMAL',
	cancelled: false,
	tripCancelled: false,
	place: { ...gate, departure: at(hhmm), scheduledDeparture: at(hhmm) },
	tripTo: cross
});

const isDepartures = (r: Request) => new URL(r.url()).pathname === '/api/v6/stoptimes';
const params = (r: Request) => new URL(r.url()).searchParams;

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

test('an open departures board refreshes in place, follows the clock until a time is chosen, returns to it on request and rests while hidden', async ({
	page
}) => {
	// Paused from the start, the page runs a timer only when the test moves the clock.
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
	// Each request gets the board as it is when the request arrives. A held
	// answer waits until the test lets it go.
	let stopTimes = [departure('B1', '09:52'), departure('B2', '09:58')];
	let held: Promise<void> | undefined;
	await page.route('**/api/v6/stoptimes?*', async (route) => {
		const json = { place: gate, previousPageCursor: '', nextPageCursor: 'more', stopTimes };
		await held;
		await route.fulfill({ json });
	});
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
		if (isDepartures(r)) requests.push(r);
	});
	const nextDepartures = () => page.waitForRequest(isDepartures);

	// Opened without a time, the board asks for departures from now and the URL
	// carries no time, so opening it again later starts from that moment.
	const [opened] = await Promise.all([
		nextDepartures(),
		page.goto('/?language=en&stopId=test_harbour_gate')
	]);
	expect(params(opened).has('time')).toBe(false);
	await expect(page.getByRole('heading', { name: 'Departures at Harbour Gate' })).toBeVisible();
	await expect(page).toHaveURL((url) => url.searchParams.has('stopId'));
	expect(new URL(page.url()).searchParams.has('time')).toBe(false);
	const field = page.getByRole('tabpanel').locator('input[type="datetime-local"]');
	await expect(field).toHaveValue('2026-12-10T09:50');
	const firstRow = page.getByRole('button', { name: 'B1', exact: true });
	await expect(page.getByText('09:52', { exact: true })).toBeVisible();
	const firstRowElement = await firstRow.elementHandle();

	// Ten seconds on, the board asks again. Until the answer arrives the rows
	// stay as they are, with no loading spinner in their place.
	stopTimes = [departure('B1', '09:53'), departure('B2', '09:58')];
	const release = hold();
	const [refreshed] = await Promise.all([nextDepartures(), page.clock.fastForward(10_000)]);
	expect(params(refreshed).has('time')).toBe(false);
	await expect(page.getByText('09:52', { exact: true })).toBeVisible();
	await expect(page.locator('.animate-spin')).toHaveCount(0);
	release();
	await expect(page.getByText('09:53', { exact: true })).toBeVisible();
	await expect(page.getByText('09:52', { exact: true })).toHaveCount(0);
	// The row was updated where it stands rather than drawn again.
	expect(await firstRowElement!.evaluate((el) => el.isConnected)).toBe(true);

	// As a new minute begins the time field moves on with it.
	const [nextMinute] = await Promise.all([nextDepartures(), page.clock.fastForward(30_000)]);
	expect(params(nextMinute).has('time')).toBe(false);
	await expect(field).toHaveValue('2026-12-10T09:51');

	// A hidden page does not ask. Shown again three hours later, it asks at once
	// for departures from then and shows only those. Requests are reported in
	// the order they are made, so one made while hidden would be counted by now.
	const beforeHidden = requests.length;
	await setHidden(page, true);
	await page.clock.fastForward(3 * 60 * 60_000);
	stopTimes = [departure('B7', '12:55')];
	const [shown] = await Promise.all([nextDepartures(), setHidden(page, false)]);
	expect(requests.length).toBe(beforeHidden + 1);
	expect(params(shown).has('time')).toBe(false);
	await expect(field).toHaveValue('2026-12-10T12:51');
	await expect(page.getByText('12:55', { exact: true })).toBeVisible();
	await expect(firstRow).toHaveCount(0);

	// A time the user chooses stays, in the field, the URL and each refresh.
	// The control that returns to the current time appears beside the field
	// without moving it.
	const useNow = page.getByRole('tabpanel').getByRole('button', { name: 'Use the current time' });
	await expect(useNow).toBeHidden();
	const fieldBox = await field.boundingBox();
	const chosen = '2026-12-10T15:00:00.000Z';
	const [manual] = await Promise.all([nextDepartures(), field.fill('2026-12-10T15:00')]);
	expect(params(manual).get('time')).toBe(chosen);
	await expect(page).toHaveURL((url) => url.searchParams.get('time') === chosen);
	const [kept] = await Promise.all([nextDepartures(), page.clock.fastForward(60_000)]);
	expect(params(kept).get('time')).toBe(chosen);
	await expect(field).toHaveValue('2026-12-10T15:00');
	await expect(useNow).toBeVisible();
	expect(await field.boundingBox()).toEqual(fieldBox);

	// Going back to the current time opens the board again without a time.
	const [followed] = await Promise.all([nextDepartures(), useNow.click()]);
	expect(params(followed).has('time')).toBe(false);
	await expect(page).toHaveURL(
		(url) => url.searchParams.has('stopId') && !url.searchParams.has('time')
	);
	await expect(field).toHaveValue('2026-12-10T12:52');
	await expect(useNow).toBeHidden();
	const [following] = await Promise.all([nextDepartures(), page.clock.fastForward(60_000)]);
	expect(params(following).has('time')).toBe(false);
	await expect(field).toHaveValue('2026-12-10T12:53');
});

// A board whose pages hold `n` rows each, named after the version of the
// timetable, the page and the row, such as "A1-4" for the fifth row of the
// second page. The page before the first is page -1.
async function openBoard(page: Page, url: string) {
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
	const board = { version: 'A', requests: [] as Request[] };
	await page.route('**/api/v6/stoptimes?*', (route) => {
		const query = params(route.request());
		const cursor = query.get('pageCursor');
		const index = cursor ? Number(cursor.replace('page', '')) : 0;
		const n = Number(query.get('n') ?? 10);
		const first = Date.parse(at('10:00')) + index * n * 60_000;
		return route.fulfill({
			json: {
				place: gate,
				previousPageCursor: `page${index - 1}`,
				nextPageCursor: `page${index + 1}`,
				stopTimes: Array.from({ length: n }, (_, i) => {
					const hhmm = new Date(first + i * 60_000).toISOString().slice(11, 16);
					return departure(`${board.version}${index}-${i}`, hhmm);
				})
			}
		});
	});
	page.on('request', (r) => {
		if (isDepartures(r)) board.requests.push(r);
	});
	await Promise.all([page.waitForRequest(isDepartures), page.goto(url)]);
	await expect(page.getByRole('heading', { name: 'Departures at Harbour Gate' })).toBeVisible();
	return board;
}

const nextDepartures = (page: Page) => page.waitForRequest(isDepartures);
// Types into the departures field as a person would, which opens its list.
const typeStop = async (page: Page, text: string) => {
	const field = page.getByRole('tabpanel').getByPlaceholder('From');
	await field.fill('');
	await field.pressSequentially(text);
};
const rows = (page: Page, version: string) =>
	page.getByRole('button', { name: new RegExp(`^${version}-?\\d+-\\d+$`) });

test('a board following the clock stays live with a later page, asking for as many rows from now in one page', async ({
	page
}) => {
	const board = await openBoard(page, '/?language=en&stopId=test_harbour_gate');
	await expect(rows(page, 'A')).toHaveCount(10);
	const [later] = await Promise.all([
		nextDepartures(page),
		page.getByRole('button', { name: 'later', exact: true }).click()
	]);
	expect(params(later).get('pageCursor')).toBe('page1');
	await expect(rows(page, 'A')).toHaveCount(20);

	board.version = 'B';
	const [refreshed] = await Promise.all([nextDepartures(page), page.clock.fastForward(10_000)]);
	expect(params(refreshed).has('pageCursor')).toBe(false);
	expect(params(refreshed).has('time')).toBe(false);
	expect(params(refreshed).get('n')).toBe('20');
	await expect(rows(page, 'B')).toHaveCount(20);
	await expect(page.getByRole('button', { name: 'B0-19', exact: true })).toBeVisible();
	await expect(rows(page, 'A')).toHaveCount(0);

	board.version = 'C';
	const [again] = await Promise.all([nextDepartures(page), page.clock.fastForward(10_000)]);
	expect(params(again).get('n')).toBe('20');
	await expect(rows(page, 'C')).toHaveCount(20);
});

test('a board at a chosen time stays live with a later page, asking for each page again', async ({
	page
}) => {
	const chosen = '2026-12-10T11:00:00.000Z';
	const board = await openBoard(page, `/?language=en&stopId=test_harbour_gate&time=${chosen}`);
	await Promise.all([
		nextDepartures(page),
		page.getByRole('button', { name: 'later', exact: true }).click()
	]);
	await expect(rows(page, 'A')).toHaveCount(20);

	board.version = 'B';
	const [first, second] = await Promise.all([
		page.waitForRequest((r) => isDepartures(r) && !params(r).has('pageCursor')),
		page.waitForRequest((r) => isDepartures(r) && params(r).get('pageCursor') === 'page1'),
		page.clock.fastForward(10_000)
	]);
	for (const request of [first, second]) {
		expect(params(request).get('time')).toBe(chosen);
		expect(params(request).get('n')).toBe('10');
	}
	await expect(rows(page, 'B')).toHaveCount(20);
	await expect(rows(page, 'A')).toHaveCount(0);
});

test('a board with an earlier page waits until the stop is chosen again', async ({ page }) => {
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
	const board = await openBoard(page, '/?language=en&stopId=test_harbour_gate');
	const [earlier] = await Promise.all([
		nextDepartures(page),
		page.getByRole('button', { name: 'earlier', exact: true }).click()
	]);
	expect(params(earlier).get('pageCursor')).toBe('page-1');
	await expect(rows(page, 'A')).toHaveCount(20);

	// Looking back, the board does not refresh. Requests are reported in the
	// order they are made, so a refresh would be counted by the time the request
	// for the stop chosen again is seen.
	const paused = board.requests.length;
	await page.clock.fastForward(10_000);
	await typeStop(page, 'Harbour');
	await page.clock.fastForward(150);
	const [reopened] = await Promise.all([
		nextDepartures(page),
		page.getByRole('option', { name: /Harbour Gate/ }).click()
	]);
	expect(board.requests.length).toBe(paused + 1);
	expect(params(reopened).has('pageCursor')).toBe(false);
	await expect(rows(page, 'A')).toHaveCount(10);

	board.version = 'B';
	await Promise.all([nextDepartures(page), page.clock.fastForward(10_000)]);
	await expect(rows(page, 'B')).toHaveCount(10);
});

test('a board whose first answer failed names its stop once a refresh succeeds', async ({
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
	await page.route('**/api/v1/geocode?*', (route) =>
		route.fulfill({
			json: [
				{
					type: 'STOP',
					id: cross.stopId,
					name: cross.name,
					lat: cross.lat,
					lon: cross.lon,
					level: 0,
					areas: [],
					tokens: [],
					score: 1
				}
			]
		})
	);
	let crossFails = true;
	await page.route('**/api/v6/stoptimes?*', (route) => {
		const stop = params(route.request()).get('stopId') === cross.stopId ? cross : gate;
		if (stop === cross && crossFails) {
			return route.fulfill({ status: 500, json: { error: 'Stop unavailable' } });
		}
		return route.fulfill({
			json: {
				place: stop,
				previousPageCursor: '',
				nextPageCursor: '',
				stopTimes: [
					{
						...departure('B1', '10:00'),
						place: { ...stop, departure: at('10:00'), scheduledDeparture: at('10:00') }
					}
				]
			}
		});
	});
	await page.goto('/?language=en&stopId=test_harbour_gate');
	await expect(page.getByRole('heading', { name: 'Departures at Harbour Gate' })).toBeVisible();

	// Another stop is chosen and its first answer fails.
	await typeStop(page, 'Market');
	await page.clock.fastForward(150);
	await page.getByRole('option', { name: /Market Cross/ }).click();
	await expect(page.getByText('Stop unavailable')).toBeVisible();

	// The next refresh brings the board for that stop, named as it should be.
	crossFails = false;
	await Promise.all([
		page.waitForResponse((r) => isDepartures(r.request()) && r.ok()),
		page.clock.fastForward(10_000)
	]);
	await expect(page.getByRole('heading', { name: 'Departures at Market Cross' })).toBeVisible();
	await expect(page.getByText('Stop unavailable')).toHaveCount(0);
	await expect(page.getByRole('button', { name: 'B1', exact: true })).toBeVisible();
});

test('a board following the clock keeps asking for the same number of rows when the server returns more', async ({
	page
}) => {
	await page.clock.install({ time: new Date(at('09:50')) });
	await page.clock.pauseAt(new Date('2026-12-10T09:50:30Z'));
	await page.route('**/api/v1/map/initial', (route) =>
		route.fulfill({ json: { lat: 53.35, lon: -6.27, zoom: 14, serverConfig: {} } })
	);
	await page.route('**/tiles/**/*.mvt', (route) => route.fulfill({ body: Buffer.alloc(0) }));
	// One row more than asked for, as when another leaves in the same minute as
	// the last.
	await page.route('**/api/v6/stoptimes?*', (route) => {
		const query = params(route.request());
		const n = Number(query.get('n') ?? 10) + 1;
		const page = query.get('pageCursor') ? 1 : 0;
		return route.fulfill({
			json: {
				place: gate,
				previousPageCursor: '',
				nextPageCursor: 'page1',
				stopTimes: Array.from({ length: n }, (_, i) =>
					departure(`R${page}-${i}`, `10:${String(10 + i).padStart(2, '0')}`)
				)
			}
		});
	});
	await Promise.all([nextDepartures(page), page.goto('/?language=en&stopId=test_harbour_gate')]);
	await expect(page.getByRole('heading', { name: 'Departures at Harbour Gate' })).toBeVisible();
	for (let i = 0; i < 3; i++) {
		const [refresh] = await Promise.all([nextDepartures(page), page.clock.fastForward(10_000)]);
		expect(params(refresh).get('n')).toBe('10');
	}

	// A later page adds its rows to the count, once.
	await Promise.all([
		nextDepartures(page),
		page.getByRole('button', { name: 'later', exact: true }).click()
	]);
	await expect(page.getByRole('button', { name: 'R1-10', exact: true })).toBeVisible();
	for (let i = 0; i < 2; i++) {
		const [refresh] = await Promise.all([nextDepartures(page), page.clock.fastForward(10_000)]);
		expect(params(refresh).get('n')).toBe('21');
	}
});

test('a board that cannot be refreshed for half a minute says since when its rows are', async ({
	page
}) => {
	await page.clock.install({ time: new Date(at('09:50')) });
	await page.clock.pauseAt(new Date('2026-12-10T09:50:30Z'));
	await page.route('**/api/v1/map/initial', (route) =>
		route.fulfill({ json: { lat: 53.35, lon: -6.27, zoom: 14, serverConfig: {} } })
	);
	await page.route('**/tiles/**/*.mvt', (route) => route.fulfill({ body: Buffer.alloc(0) }));
	let failing = false;
	await page.route('**/api/v6/stoptimes?*', (route) =>
		failing
			? route.fulfill({ status: 500, json: { error: 'Departures unavailable' } })
			: route.fulfill({
					json: {
						place: gate,
						previousPageCursor: '',
						nextPageCursor: '',
						stopTimes: [departure('B1', '10:00')]
					}
				})
	);
	const answer = (ok: boolean) =>
		page.waitForResponse((r) => isDepartures(r.request()) && r.ok() === ok);
	const note = page.getByRole('status').filter({ hasText: /Not updated since/ });
	await Promise.all([answer(true), page.goto('/?language=en&stopId=test_harbour_gate')]);
	await expect(page.getByRole('button', { name: 'B1', exact: true })).toBeVisible();

	// Three failed refreshes, ten seconds apart, make the last answer 30 seconds old.
	failing = true;
	for (let i = 0; i < 3; i++) {
		await Promise.all([answer(false), page.clock.fastForward(10_000)]);
	}
	await expect(note).toHaveText('Not updated since 09:50');
	await expect(page.getByRole('button', { name: 'B1', exact: true })).toBeVisible();

	failing = false;
	await Promise.all([answer(true), page.clock.fastForward(10_000)]);
	await expect(note).toHaveCount(0);

	// Back from hours in the background, a failing first refresh says so at once.
	await setHidden(page, true);
	await page.clock.fastForward(3 * 60 * 60_000);
	failing = true;
	await Promise.all([answer(false), setHidden(page, false)]);
	await expect(note).toHaveText('Not updated since 09:51');
});

test('a board whose refreshes stall gives each up, says since when its rows are and refreshes once answers come', async ({
	page
}) => {
	await page.clock.install({ time: new Date(at('09:50')) });
	await page.clock.pauseAt(new Date('2026-12-10T09:50:30Z'));
	await page.route('**/api/v1/map/initial', (route) =>
		route.fulfill({ json: { lat: 53.35, lon: -6.27, zoom: 14, serverConfig: {} } })
	);
	await page.route('**/tiles/**/*.mvt', (route) => route.fulfill({ body: Buffer.alloc(0) }));
	// A stalled request is never answered; only the page can give it up.
	let stalled = false;
	await page.route('**/api/v6/stoptimes?*', (route) => {
		if (stalled) return;
		return route.fulfill({
			json: {
				place: gate,
				previousPageCursor: '',
				nextPageCursor: '',
				stopTimes: [departure('B1', '10:00')]
			}
		});
	});
	const given = () => page.waitForEvent('requestfailed', (r) => isDepartures(r));
	const note = page.getByRole('status').filter({ hasText: /Not updated since/ });
	await Promise.all([
		page.waitForResponse((r) => isDepartures(r.request())),
		page.goto('/?language=en&stopId=test_harbour_gate')
	]);
	await expect(page.getByRole('button', { name: 'B1', exact: true })).toBeVisible();

	// Each refresh, ten seconds apart, is given up after eight. The third leaves
	// the last answer more than 30 seconds old.
	stalled = true;
	await Promise.all([nextDepartures(page), page.clock.fastForward(10_000)]);
	for (let i = 0; i < 3; i++) {
		if (i > 0) await Promise.all([nextDepartures(page), page.clock.fastForward(2_000)]);
		await Promise.all([given(), page.clock.fastForward(8_000)]);
		if (i < 2) await expect(note).toHaveCount(0);
	}
	await expect(note).toHaveText('Not updated since 09:50');
	await expect(page.getByRole('button', { name: 'B1', exact: true })).toBeVisible();

	// The next interval asks again, and its answer clears the note.
	stalled = false;
	await Promise.all([
		page.waitForResponse((r) => isDepartures(r.request())),
		page.clock.fastForward(2_000)
	]);
	await expect(note).toHaveCount(0);
});
