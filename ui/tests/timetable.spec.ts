import { expect, test, type Page, type Request } from '@playwright/test';
import type { RouteMatch, RouteTimetable } from '@motis-project/motis-client';

const tz = 'Europe/Dublin';
const now = new Date('2026-12-10T09:50:30Z');

const stop = (name: string, stopCode?: string) => ({
	name,
	stopId: `test_${name.replaceAll(' ', '_').toLowerCase()}`,
	stopCode,
	lat: 53.35,
	lon: -6.27,
	tz
});
const harbour = stop('Harbour Gate', '7591');
const cross = stop('Market Cross');
const hill = stop('Hill Road');

const at = (date: string, hhmm: string, minutes = 0) => {
	const [h, m] = hhmm.split(':').map(Number);
	return new Date(Date.parse(`${date}T00:00:00Z`) + (h * 60 + m + minutes) * 60_000).toISOString();
};
const tripId = (route: string, date: string, direction: number, hhmm: string) =>
	`${route}_${date}_${direction}_${hhmm}`;

// Runs call at their pattern's stops ten minutes apart.
const runs = (route: string, date: string, direction: number, times: string[], stops: number) =>
	times.map((hhmm) => ({
		tripId: tripId(route, date, direction, hhmm),
		pattern: direction,
		stopTimes: Array.from({ length: stops }, (_, i) =>
			i === 0
				? { departure: at(date, hhmm) }
				: i === stops - 1
					? { arrival: at(date, hhmm, i * 10) }
					: { departure: at(date, hhmm, i * 10) }
		)
	}));

// Route 41 runs both ways on the 9th, 10th and 12th, and not on the 11th.
const outbound: Record<string, string[]> = {
	'2026-12-09': ['08:00', '22:00'],
	'2026-12-10': ['08:00', '09:00', '10:00', '11:00'],
	'2026-12-12': ['07:00', '08:30']
};
const inbound: Record<string, string[]> = {
	'2026-12-09': ['09:00'],
	'2026-12-10': ['09:30', '10:40'],
	'2026-12-12': ['07:30']
};
const route41 = (date: string, out = outbound, back = inbound): RouteTimetable => ({
	routeId: 'test_41',
	mode: 'BUS',
	shortName: '41',
	longName: 'Harbour Gate – Hill Road',
	color: '0b6e4f',
	textColor: 'ffffff',
	agencyName: 'Harbour Buses',
	date,
	tz,
	patterns: [{ stops: [harbour, cross, hill] }, { stops: [hill, cross, harbour] }],
	directions: [
		{
			directionId: 0,
			from: 'Harbour Gate',
			to: 'Hill Road',
			runs: runs('test_41', date, 0, out[date] ?? [], 3)
		},
		{
			directionId: 1,
			from: 'Hill Road',
			to: 'Harbour Gate',
			runs: runs('test_41', date, 1, back[date] ?? [], 3)
		}
	]
});

// Route 7 has a short working as a third direction, and 40 stops.
const longStops = Array.from({ length: 40 }, (_, i) => stop(`Avenue Stop ${i + 1}`));
const route7 = (date: string): RouteTimetable => ({
	routeId: 'test_7',
	mode: 'TRAM',
	shortName: '7',
	longName: 'Avenue Line',
	agencyName: 'City Trams',
	date,
	tz,
	patterns: [
		{ stops: longStops },
		{ stops: [...longStops].reverse() },
		{ stops: longStops.slice(0, 10) }
	],
	directions: [
		{ from: 'Avenue Stop 1', to: 'Avenue Stop 40', runs: runs('test_7', date, 0, ['10:00'], 40) },
		{ from: 'Avenue Stop 40', to: 'Avenue Stop 1', runs: runs('test_7', date, 1, ['10:15'], 40) },
		{ from: 'Avenue Stop 1', to: 'Avenue Stop 10', runs: runs('test_7', date, 2, ['10:05'], 10) }
	]
});

const match = (t: RouteTimetable, routeId = t.routeId): RouteMatch => ({
	mode: t.mode,
	routeId,
	transitRoute: {
		id: routeId,
		shortName: t.shortName,
		longName: t.longName,
		color: t.color,
		textColor: t.textColor
	},
	agencyName: t.agencyName,
	routeIndexes: [0],
	score: 1
});

const isSearch = (r: Request) => new URL(r.url()).pathname === '/api/experimental/map/route-search';
const dateOf = (r: Request) => new URL(r.url()).searchParams.get('date');

async function setUp(page: Page, time = now) {
	await page.clock.install({ time: new Date(time.getTime() - 30_000) });
	await page.clock.pauseAt(time);
	await page.route('**/api/v1/map/initial', (route) =>
		route.fulfill({ json: { lat: 53.35, lon: -6.27, zoom: 14, serverConfig: {} } })
	);
	await page.route('**/tiles/**/*.mvt', (route) => route.fulfill({ body: Buffer.alloc(0) }));
	await page.route('**/api/v1/rentals**', (route) =>
		route.fulfill({
			json: { providerGroups: [], providers: [], stations: [], vehicles: [], zones: [] }
		})
	);
	const timetableRequests: Request[] = [];
	await page.route('**/api/experimental/route-timetable?*', (route) => {
		const request = route.request();
		timetableRequests.push(request);
		const params = new URL(request.url()).searchParams;
		const date = params.get('date') ?? '2026-12-10';
		const routeId = params.get('routeId');
		if (routeId === 'test_41') return route.fulfill({ json: route41(date) });
		if (routeId === 'test_7') return route.fulfill({ json: route7(date) });
		return route.fulfill({ status: 404, json: { error: 'unknown route' } });
	});
	await page.route('**/api/experimental/map/route-search?*', (route) => {
		const text = new URL(route.request().url()).searchParams.get('text');
		route.fulfill({
			json: {
				routes:
					text === '41'
						? [match(route41('2026-12-10'))]
						: text === '7'
							? [match(route7('2026-12-10'))]
							: []
			}
		});
	});
	return timetableRequests;
}

const field = (page: Page) => page.getByRole('searchbox', { name: 'Find a route' });
const runParam = (page: Page) => new URL(page.url()).searchParams.get('run');
const expectRun = async (
	page: Page,
	date: string,
	direction: number,
	hhmm: string,
	route = 'test_41'
) =>
	expect(page).toHaveURL(
		(url) => url.searchParams.get('run') === tripId(route, date, direction, hhmm)
	);

// A direction in the list a route with several offers before its runs.
const directionChoice = (page: Page, label: string) =>
	page.getByRole('button', { name: new RegExp(`^${label}( Next at \\d\\d:\\d\\d)?$`) });

async function openRoute(page: Page, text: string, name: RegExp, direction: string) {
	await page.getByRole('tab', { name: 'Timetable' }).click();
	await field(page).fill(text);
	await Promise.all([page.waitForRequest(isSearch), page.clock.fastForward(150)]);
	await page.getByRole('button', { name }).click();
	await directionChoice(page, direction).click();
}

test.use({ timezoneId: tz, contextOptions: { reducedMotion: 'reduce' } });

test.describe('on a wide screen', () => {
	test.use({ viewport: { width: 1440, height: 900 } });

	test('the timetable tab takes the place of the isochrones, which a link no longer opens', async ({
		page
	}) => {
		await setUp(page);
		await page.goto('/?language=en&one=53.35,-6.27');
		await expect(page.getByRole('tab')).toHaveText(['Connections', 'Departures', 'Timetable']);
		await expect(page.getByRole('tab', { name: 'Connections' })).toHaveAttribute(
			'aria-selected',
			'true'
		);
	});

	test('the route search says it is searching at once, then shows results, an empty answer or a failure with retry', async ({
		page
	}) => {
		await setUp(page);
		let failing = true;
		await page.route('**/api/experimental/map/route-search?*', (route, request) => {
			const text = new URL(request.url()).searchParams.get('text');
			if (text === 'broken' && failing) {
				return route.fulfill({ status: 500, json: { error: 'search unavailable' } });
			}
			return route.fallback();
		});
		await page.goto('/?language=en');
		await page.getByRole('tab', { name: 'Timetable' }).click();
		await expect(page.getByText('Type a route number or name.')).toBeVisible();

		await field(page).fill('41');
		await expect(page.getByRole('status').getByText('Searching routes')).toBeVisible();
		await Promise.all([page.waitForRequest(isSearch), page.clock.fastForward(150)]);
		const result = page.getByRole('button', { name: /41 Harbour Gate – Hill Road Harbour Buses/ });
		await expect(result).toBeVisible();
		await expect(page.getByText('Searching routes')).toBeHidden();

		// The search and its results belong to their tab alone.
		for (const tab of ['Departures', 'Connections', 'Timetable']) {
			await page.getByRole('tab', { name: tab }).click();
			await expect(field(page)).toBeVisible({ visible: tab === 'Timetable' });
			await expect(result).toBeVisible({ visible: tab === 'Timetable' });
		}

		await field(page).fill('nothing');
		await Promise.all([page.waitForRequest(isSearch), page.clock.fastForward(150)]);
		await expect(page.getByText('No routes found.')).toBeVisible();
		await expect(result).toBeHidden();

		await field(page).fill('broken');
		await Promise.all([page.waitForRequest(isSearch), page.clock.fastForward(150)]);
		await expect(page.getByText('Could not search routes.')).toBeVisible();
		await expect(page.getByText('No routes found.')).toBeHidden();
		failing = false;
		await Promise.all([
			page.waitForRequest(isSearch),
			page.getByRole('button', { name: 'Retry' }).click()
		]);
		await expect(page.getByText('No routes found.')).toBeVisible();
		await expect(field(page)).toHaveValue('broken');
	});

	test('text without a letter or digit is not searched for and keeps the hint', async ({
		page
	}) => {
		await setUp(page);
		const searched: string[] = [];
		page.on('request', (r) => {
			if (isSearch(r)) searched.push(new URL(r.url()).searchParams.get('text') ?? '');
		});
		await page.goto('/?language=en');
		await page.getByRole('tab', { name: 'Timetable' }).click();
		await field(page).fill('-');
		await page.clock.fastForward(150);
		await expect(page.getByText('Type a route number or name.')).toBeVisible();
		await expect(page.getByText('Searching routes')).toBeHidden();

		// The next search sent is the first one.
		await field(page).fill('41');
		await Promise.all([page.waitForRequest(isSearch), page.clock.fastForward(150)]);
		expect(searched).toEqual(['41']);
	});

	test('a chosen route opens on the next run from now and steps through the day and on to the next day with service', async ({
		page
	}) => {
		const requests = await setUp(page);
		await page.goto('/?language=en');
		await openRoute(page, '41', /^41 Harbour Gate/, 'Harbour Gate → Hill Road');

		await expect(page.getByRole('heading', { name: 'Harbour Gate – Hill Road' })).toBeVisible();
		await expect(page.getByText('Harbour Buses').filter({ visible: true })).toBeVisible();
		await expect(page.getByText('Harbour Gate → Hill Road')).toBeVisible();
		await expectRun(page, '2026-12-10', 0, '10:00');
		await expect(page.getByText('Scheduled times · run 3 of 4')).toBeVisible();
		await expect(page.getByLabel('Service date')).toHaveValue('2026-12-10');
		await expect(page).toHaveTitle('41 timetable');

		await page.getByRole('button', { name: 'Previous run' }).click();
		await expectRun(page, '2026-12-10', 0, '09:00');
		await page.getByRole('button', { name: 'Next run' }).click();
		await page.getByRole('button', { name: 'Next run' }).click();
		await expectRun(page, '2026-12-10', 0, '11:00');
		await expect(page.getByRole('button', { name: 'Last run of the day' })).toBeDisabled();

		// Past the last run of the day, the 11th has no service and the 12th's
		// first run follows.
		const before = requests.length;
		await page.getByRole('button', { name: 'Next run' }).click();
		await expectRun(page, '2026-12-12', 0, '07:00');
		await expect(page.getByLabel('Service date')).toHaveValue('2026-12-12');
		expect(requests.slice(before).map(dateOf)).toEqual(['2026-12-11', '2026-12-12']);

		// Back across the empty day, the days already loaded are not asked for again.
		await page.getByRole('button', { name: 'Previous run' }).click();
		await expectRun(page, '2026-12-10', 0, '11:00');
		expect(requests.slice(before).map(dateOf)).toEqual(['2026-12-11', '2026-12-12']);

		await page.getByRole('button', { name: 'First run of the day' }).click();
		await expectRun(page, '2026-12-10', 0, '08:00');
		await expect(page.getByRole('button', { name: 'First run of the day' })).toBeDisabled();
		await page.getByRole('button', { name: 'Last run of the day' }).click();
		await expectRun(page, '2026-12-10', 0, '11:00');
	});

	test('while the next day loads the run stays shown and the pressed control shows progress', async ({
		page
	}) => {
		await setUp(page);
		let release: () => void = () => {};
		const held = new Promise<void>((resolve) => (release = resolve));
		await page.route('**/api/experimental/route-timetable?*', async (route, request) => {
			if (dateOf(request) === '2026-12-11') await held;
			return route.fallback();
		});
		await page.goto(
			'/?language=en&route=test_41&direction=0&date=2026-12-10&run=' +
				tripId('test_41', '2026-12-10', 0, '11:00')
		);
		await expect(page.getByText('Scheduled times · run 4 of 4')).toBeVisible();
		const next = page.getByRole('button', { name: 'Next run' });
		await Promise.all([page.waitForRequest((r) => dateOf(r) === '2026-12-11'), next.click()]);
		await expect(next).toHaveAttribute('aria-busy', 'true');
		await expect(page.getByText('Scheduled times · run 4 of 4')).toBeVisible();
		await expect(page.getByRole('button', { name: 'Previous run' })).toBeEnabled();
		release();
		await expectRun(page, '2026-12-12', 0, '07:00');
		await expect(next).toHaveAttribute('aria-busy', 'false');
	});

	test('reversing shows the run in the other direction nearest in time', async ({ page }) => {
		await setUp(page);
		await page.goto('/?language=en');
		await openRoute(page, '41', /^41 Harbour Gate/, 'Harbour Gate → Hill Road');
		await expectRun(page, '2026-12-10', 0, '10:00');
		await page.getByRole('button', { name: 'Reverse direction' }).click();
		await expect(page.getByText('Hill Road → Harbour Gate')).toBeVisible();
		await expectRun(page, '2026-12-10', 1, '09:30');
		await expect(page).toHaveURL((url) => url.searchParams.get('direction') === '1');
	});

	test("a chosen route shows its header at once and offers its directions with each one's next departure", async ({
		page
	}) => {
		await setUp(page);
		let release: () => void = () => {};
		const held = new Promise<void>((resolve) => (release = resolve));
		await page.route('**/api/experimental/route-timetable?*', async (route, request) => {
			if (!dateOf(request)) await held;
			return route.fallback();
		});
		await page.goto('/?language=en');
		await page.getByRole('tab', { name: 'Timetable' }).click();
		await field(page).fill('41');
		await Promise.all([page.waitForRequest(isSearch), page.clock.fastForward(150)]);
		await Promise.all([
			page.waitForRequest((r) => r.url().includes('route-timetable')),
			page.getByRole('button', { name: /^41 Harbour Gate/ }).click()
		]);
		await expect(page.getByRole('heading', { name: 'Harbour Gate – Hill Road' })).toBeVisible();
		await expect(page.getByRole('status').getByText('Loading timetable')).toBeVisible();
		release();

		await expect(directionChoice(page, 'Harbour Gate → Hill Road')).toHaveAccessibleName(
			'Harbour Gate → Hill Road Next at 10:00'
		);
		await expect(directionChoice(page, 'Hill Road → Harbour Gate')).toHaveAccessibleName(
			'Hill Road → Harbour Gate Next at 10:40'
		);
		await expect(page.getByRole('button', { name: 'Next run' })).toBeHidden();
		await directionChoice(page, 'Hill Road → Harbour Gate').click();
		await expectRun(page, '2026-12-10', 1, '10:40');
		await expect(page.getByRole('button', { name: 'Reverse direction' })).toBeVisible();

		// The run view closes to the search, past the list of directions.
		await page.getByRole('button', { name: 'Back to route search' }).click();
		await expect(page.getByRole('button', { name: /^41 Harbour Gate/ })).toBeVisible();
		await expect(field(page)).toHaveValue('41');
	});

	test("after midnight the list of directions offers yesterday's run still to leave, which opening the direction shows", async ({
		page
	}) => {
		await setUp(page, new Date('2026-12-10T00:30:30Z'));
		const lateOut = { '2026-12-09': ['22:00', '24:45'], '2026-12-10': ['05:30', '06:30'] };
		const lateIn = { '2026-12-10': ['06:00'] };
		await page.route('**/api/experimental/route-timetable?*', (route, request) =>
			route.fulfill({ json: route41(dateOf(request) ?? '2026-12-10', lateOut, lateIn) })
		);
		await page.goto('/?language=en&route=test_41');
		await expect(directionChoice(page, 'Harbour Gate → Hill Road')).toHaveAccessibleName(
			'Harbour Gate → Hill Road Next at 00:45'
		);
		await expect(directionChoice(page, 'Hill Road → Harbour Gate')).toHaveAccessibleName(
			'Hill Road → Harbour Gate Next at 06:00'
		);
		await directionChoice(page, 'Harbour Gate → Hill Road').click();
		await expectRun(page, '2026-12-09', 0, '24:45');
	});

	test('a date typed in the date field is taken once entered, at the same time of day', async ({
		page
	}) => {
		const requests = await setUp(page);
		await page.goto(
			'/?language=en&route=test_41&direction=0&date=2026-12-10&run=' +
				tripId('test_41', '2026-12-10', 0, '10:00')
		);
		await expect(page.getByText('Scheduled times · run 3 of 4')).toBeVisible();
		const before = requests.length;
		const date = page.getByLabel('Service date');
		await date.focus();
		// Month, day and year, typed as a person would, passing through years
		// such as 0002 on the way.
		await date.pressSequentially('12122026');
		await date.press('Enter');
		await expectRun(page, '2026-12-12', 0, '08:30');
		await expect(date).toHaveValue('2026-12-12');
		expect(requests.slice(before).map(dateOf)).toEqual(['2026-12-12']);
	});

	test('a day picked from the calendar is taken at once, while the field keeps focus', async ({
		page
	}) => {
		const requests = await setUp(page);
		await page.goto(
			'/?language=en&route=test_41&direction=0&date=2026-12-10&run=' +
				tripId('test_41', '2026-12-10', 0, '10:00')
		);
		await expect(page.getByText('Scheduled times · run 3 of 4')).toBeVisible();
		const before = requests.length;
		const date = page.getByLabel('Service date');
		// Filling sets the value and fires change without any key, as the
		// calendar does.
		await date.fill('2026-12-12');
		await expectRun(page, '2026-12-12', 0, '08:30');
		await expect(date).toBeFocused();
		await expect(date).toHaveValue('2026-12-12');

		// Leaving the field does not load the day again: the next day picked is
		// the only request after it.
		await date.blur();
		await date.fill('2026-12-09');
		await expectRun(page, '2026-12-09', 0, '08:00');
		expect(requests.slice(before).map(dateOf)).toEqual(['2026-12-12', '2026-12-09']);
	});

	test('a route with three directions offers a list of them', async ({ page }) => {
		await setUp(page);
		await page.goto('/?language=en');
		await openRoute(page, '7', /^7 Avenue Line/, 'Avenue Stop 1 → Avenue Stop 40');
		await expectRun(page, '2026-12-10', 0, '10:00', 'test_7');
		await page.getByRole('button', { name: 'Choose direction' }).click();
		await expect(page.getByRole('option')).toHaveText([
			'Avenue Stop 1 → Avenue Stop 40',
			'Avenue Stop 40 → Avenue Stop 1',
			'Avenue Stop 1 → Avenue Stop 10'
		]);
		await page.getByRole('option', { name: 'Avenue Stop 1 → Avenue Stop 10' }).click();
		await expectRun(page, '2026-12-10', 2, '10:05', 'test_7');
	});

	test('a route running one way explains why it cannot be reversed', async ({ page }) => {
		await setUp(page);
		await page.route('**/api/experimental/route-timetable?*', (route, request) => {
			const json = route41(dateOf(request) ?? '2026-12-10');
			return route.fulfill({ json: { ...json, directions: json.directions.slice(0, 1) } });
		});
		await page.goto('/?language=en&route=test_41');
		await expectRun(page, '2026-12-10', 0, '10:00');
		const reverse = page.getByRole('button', { name: 'This route runs in one direction only' });
		await expect(reverse).toHaveAttribute('aria-disabled', 'true');
		await reverse.click({ force: true });
		await expectRun(page, '2026-12-10', 0, '10:00');
	});

	test('a stop opens its departures board and the run opens in the trip view by its trip', async ({
		page
	}) => {
		await setUp(page);
		await page.route('**/api/v6/stoptimes?*', (route) =>
			route.fulfill({
				json: { place: cross, previousPageCursor: '', nextPageCursor: '', stopTimes: [] }
			})
		);
		await page.route('**/api/v6/trip?*', (route) =>
			route.fulfill({ status: 404, json: { error: 'gone' } })
		);
		page.on('dialog', (dialog) => dialog.dismiss());
		await page.goto('/?language=en');
		await openRoute(page, '41', /^41 Harbour Gate/, 'Harbour Gate → Hill Road');
		await expectRun(page, '2026-12-10', 0, '10:00');

		const [trip] = await Promise.all([
			page.waitForRequest((r) => new URL(r.url()).pathname === '/api/v6/trip'),
			page.getByRole('button', { name: 'Show live trip' }).click()
		]);
		expect(new URL(trip.url()).searchParams.get('tripId')).toBe(
			tripId('test_41', '2026-12-10', 0, '10:00')
		);

		const [board] = await Promise.all([
			page.waitForRequest((r) => new URL(r.url()).pathname === '/api/v6/stoptimes'),
			page.getByRole('button', { name: 'Market Cross', exact: true }).click()
		]);
		const query = new URL(board.url()).searchParams;
		expect(query.get('stopId')).toBe(cross.stopId);
		expect(query.get('time')).toBe('2026-12-10T10:10:00.000Z');
		await expect(page.getByRole('heading', { name: 'Departures at Market Cross' })).toBeVisible();

		// Back from the board, the run is shown again.
		await page.goBack();
		await expect(page.getByText('Scheduled times · run 3 of 4')).toBeVisible();
	});

	test('the URL restores the route, direction, day and run, and going back leaves the route for its search and then the tab before', async ({
		page
	}) => {
		await setUp(page);
		await page.goto('/?language=en');
		await openRoute(page, '41', /^41 Harbour Gate/, 'Harbour Gate → Hill Road');
		await expectRun(page, '2026-12-10', 0, '10:00');
		await page.getByRole('button', { name: 'Reverse direction' }).click();
		await page.getByRole('button', { name: 'Next run' }).click();
		await expectRun(page, '2026-12-10', 1, '10:40');
		const url = new URL(page.url());
		expect(Object.fromEntries(url.searchParams)).toMatchObject({
			route: 'test_41',
			direction: '1',
			date: '2026-12-10',
			run: tripId('test_41', '2026-12-10', 1, '10:40')
		});

		// Stepping has not added history entries: one step back is the list of
		// directions, then the search.
		await page.goBack();
		await expect(directionChoice(page, 'Hill Road → Harbour Gate')).toBeVisible();
		await page.goBack();
		await expect(page.getByRole('button', { name: /^41 Harbour Gate/ })).toBeVisible();
		await expect(field(page)).toHaveValue('41');
		await expect(page.getByRole('tab', { name: 'Timetable' })).toHaveAttribute(
			'aria-selected',
			'true'
		);
		await page.goBack();
		await expect(page.getByRole('tab', { name: 'Connections' })).toHaveAttribute(
			'aria-selected',
			'true'
		);

		await page.goto(url.toString());
		await expect(page.getByRole('tab', { name: 'Timetable' })).toHaveAttribute(
			'aria-selected',
			'true'
		);
		await expect(page.getByText('Hill Road → Harbour Gate')).toBeVisible();
		await expect(page.getByText('Scheduled times · run 2 of 2')).toBeVisible();
		expect(runParam(page)).toBe(tripId('test_41', '2026-12-10', 1, '10:40'));
	});

	test('leaving the tab and coming back shows the same run, and going back from it the search', async ({
		page
	}) => {
		await setUp(page);
		await page.goto('/?language=en');
		await openRoute(page, '41', /^41 Harbour Gate/, 'Harbour Gate → Hill Road');
		await expectRun(page, '2026-12-10', 0, '10:00');
		await page.getByRole('button', { name: 'Next run' }).click();
		await expectRun(page, '2026-12-10', 0, '11:00');
		await page.getByRole('tab', { name: 'Connections' }).click();
		await expect(page.getByText('Scheduled times · run 4 of 4')).toBeHidden();
		await page.getByRole('tab', { name: 'Timetable' }).click();
		await expectRun(page, '2026-12-10', 0, '11:00');
		await expect(page.getByText('Scheduled times · run 4 of 4')).toBeVisible();
		await page.getByRole('button', { name: 'Back to route search' }).click();
		await expect(page.getByRole('button', { name: /^41 Harbour Gate/ })).toBeVisible();
		await expect(page.getByRole('tab', { name: 'Timetable' })).toHaveAttribute(
			'aria-selected',
			'true'
		);
	});

	test('reloading keeps the empty tab after leaving a run, and going back restores the run', async ({
		page
	}) => {
		await setUp(page);
		await page.goto('/?language=en');
		await openRoute(page, '41', /^41 Harbour Gate/, 'Harbour Gate → Hill Road');
		await expectRun(page, '2026-12-10', 0, '10:00');
		const run = page.getByText('Scheduled times · run 3 of 4');

		await page.getByRole('tab', { name: 'Connections' }).click();
		await expect(page).toHaveURL((url) => !url.searchParams.has('route'));
		await page.goBack();
		await expect(run).toBeVisible();
		await expect(page.getByRole('tab', { name: 'Timetable' })).toHaveAttribute(
			'aria-selected',
			'true'
		);

		for (const tab of ['Connections', 'Departures']) {
			await page.goto(
				'/?language=en&route=test_41&direction=0&date=2026-12-10&run=' +
					tripId('test_41', '2026-12-10', 0, '10:00')
			);
			await expect(run).toBeVisible();
			await page.getByRole('tab', { name: tab }).click();
			await expect(page).toHaveURL((url) => !url.searchParams.has('route'));
			await page.reload();
			await expect(page.getByRole('tab', { name: tab })).toHaveAttribute('aria-selected', 'true');
			await expect(page.getByRole('tab', { name: 'Timetable' })).toHaveAttribute(
				'aria-selected',
				'false'
			);
			await expect(run).toBeHidden();
		}
	});

	test('returning to journey results restores their search on reload', async ({ page }) => {
		await setUp(page);
		const startTime = at('2026-12-10', '10:15');
		const endTime = at('2026-12-10', '10:35');
		await page.route('**/api/v6/plan?*', (route) =>
			route.fulfill({
				json: {
					from: harbour,
					to: hill,
					direct: [],
					itineraries: [
						{
							startTime,
							endTime,
							duration: 1200,
							transfers: 0,
							legs: [
								{
									from: harbour,
									to: hill,
									mode: 'BUS',
									displayName: '41',
									tripId: 'test_journey',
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
						}
					],
					previousPageCursor: '',
					nextPageCursor: ''
				}
			})
		);
		await page.goto('/?language=en&fromPlace=53.35,-6.27&toPlace=53.37,-6.24');
		const journey = page.getByRole('button', { name: /10:15/ });
		await expect(journey).toBeVisible();
		const search = new URL(page.url()).search;

		await openRoute(page, '41', /^41 Harbour Gate/, 'Harbour Gate → Hill Road');
		await expectRun(page, '2026-12-10', 0, '10:00');
		await page.getByRole('tab', { name: 'Connections' }).click();
		await expect(journey).toBeVisible();
		await expect(page).toHaveURL((url) => url.search === search);
		await page.reload();
		await expect(page.getByRole('tab', { name: 'Connections' })).toHaveAttribute(
			'aria-selected',
			'true'
		);
		await expect(journey).toBeVisible();
	});

	test('the route search entered from a board does not open the board on a reload, and going back shows it', async ({
		page
	}) => {
		await setUp(page);
		await page.route('**/api/v6/stoptimes?*', (route) =>
			route.fulfill({
				json: { place: cross, previousPageCursor: '', nextPageCursor: '', stopTimes: [] }
			})
		);
		const board = page.getByRole('heading', { name: 'Departures at Market Cross' });
		await page.goto(`/?language=en&stopId=${cross.stopId}`);
		await expect(board).toBeVisible();

		await page.getByRole('tab', { name: 'Timetable' }).click();
		await expect(field(page)).toBeVisible();
		await expect(page).toHaveURL((url) => !url.searchParams.has('stopId'));
		await page.goBack();
		await expect(board).toBeVisible();

		await page.getByRole('tab', { name: 'Timetable' }).click();
		await expect(page).toHaveURL((url) => !url.searchParams.has('stopId'));
		await page.reload();
		await expect(page.getByRole('tab', { name: 'Timetable' })).toHaveAttribute(
			'aria-selected',
			'true'
		);
		await expect(field(page)).toBeVisible();
		await expect(board).toBeHidden();
	});

	test('a failed route says so and retries, and a day without service in reach says so', async ({
		page
	}) => {
		await setUp(page);
		let failing = true;
		await page.route('**/api/experimental/route-timetable?*', (route) =>
			failing ? route.fulfill({ status: 500, json: { error: 'down' } }) : route.fallback()
		);
		await page.goto('/?language=en&route=test_41&direction=0&date=2026-12-11');
		await expect(page.getByRole('alert')).toHaveText(/Could not load the timetable\./);
		failing = false;
		await page.getByRole('button', { name: 'Retry' }).click();
		await expect(page.getByText(/^No service in this direction on /)).toBeVisible();
		await expect(page.getByRole('button', { name: 'First run of the day' })).toBeDisabled();
		await page.getByRole('button', { name: 'Next run' }).click();
		await expectRun(page, '2026-12-12', 0, '07:00');
	});
});

test.describe('on a phone', () => {
	test.use({ viewport: { width: 360, height: 760 } });

	test('the stepping controls stay in view below a long stop list', async ({ page }) => {
		await setUp(page);
		await page.goto('/?language=en');
		await openRoute(page, '7', /^7 Avenue Line/, 'Avenue Stop 1 → Avenue Stop 40');
		await expectRun(page, '2026-12-10', 0, '10:00', 'test_7');
		const next = page.getByRole('button', { name: 'Next run' });
		const first = page.getByRole('button', { name: 'First run of the day' });
		const last = page.getByRole('button', { name: 'Last run of the day' });
		await expect(next).toBeInViewport({ ratio: 1 });
		await expect(first).toBeInViewport({ ratio: 1 });
		await expect(last).toBeInViewport({ ratio: 1 });
		const lastStop = page.getByRole('button', { name: 'Avenue Stop 40', exact: true });
		await lastStop.scrollIntoViewIfNeeded();
		await expect(lastStop).toBeInViewport();
		await expect(next).toBeInViewport({ ratio: 1 });
	});
});
