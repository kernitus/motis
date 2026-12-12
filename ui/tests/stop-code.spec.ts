import { expect, test, type Locator, type Page, type Request } from '@playwright/test';
import type { Itinerary, Place } from '@motis-project/motis-client';

const tz = 'Europe/Dublin';
const at = (hhmm: string) => `2026-12-10T${hhmm}:00Z`;
const gate = { name: 'Harbour Gate', stopId: 'test_harbour_gate', tz, lat: 53.35, lon: -6.3 };
const cross = { name: 'Market Cross', stopId: 'test_market_cross', tz, lat: 53.35, lon: -6.24 };

test.use({ timezoneId: tz, contextOptions: { reducedMotion: 'reduce' } });

async function setUp(page: Page) {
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
}

const board = (place: Place) => ({
	place,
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
			place: { ...place, departure: at('10:00'), scheduledDeparture: at('10:00') },
			tripTo: cross
		}
	]
});

test.describe('on a wide screen', () => {
	test.use({ viewport: { width: 1440, height: 900 } });

	test('a departures board names its stop with the stop number, in its heading and its field, when the stop has one', async ({
		page
	}) => {
		await setUp(page);
		await page.route('**/api/v6/stoptimes?*', (route) => {
			const stopId = new URL(route.request().url()).searchParams.get('stopId');
			route.fulfill({
				json: board(stopId === gate.stopId ? { ...gate, stopCode: '7591' } : cross)
			});
		});
		const panel = page.getByRole('tabpanel');
		await page.goto(`/?language=en&stopId=${gate.stopId}`);
		await expect(
			page.getByRole('heading', { name: 'Departures at Harbour Gate Stop number 7591' })
		).toBeVisible();
		await expect(panel.getByTitle('Stop number 7591')).toBeVisible();
		// The field's text stays the name alone, so the number is never searched for.
		await expect(panel.getByPlaceholder('From')).toHaveValue('Harbour Gate');

		await page.goto(`/?language=en&stopId=${cross.stopId}`);
		await expect(
			page.getByRole('heading', { name: 'Departures at Market Cross', exact: true })
		).toBeVisible();
		await expect(page.getByText(/Stop number/)).toHaveCount(0);
	});

	test('stop suggestions show their numbers and can be clicked across the row', async ({
		page
	}) => {
		await setUp(page);
		const match = (stop: typeof gate, stopCode?: string) => ({
			type: 'STOP',
			id: stop.stopId,
			name: stop.name,
			lat: stop.lat,
			lon: stop.lon,
			level: 0,
			areas: [],
			tokens: [],
			score: 1,
			modes: ['BUS'],
			...(stopCode ? { stopCode } : {})
		});
		await page.route('**/api/v1/geocode?*', (route) =>
			route.fulfill({ json: [match(gate, '7591'), match(cross)] })
		);
		await page.goto('/?language=en');
		const from = page.getByRole('tabpanel').getByPlaceholder('From');
		await from.pressSequentially('Har');
		await page.clock.fastForward(150);
		const withCode = page.getByRole('option', { name: 'Harbour Gate Stop number 7591' });
		await expect(withCode).toBeVisible();
		const number = withCode.getByText('7591', { exact: true });
		await number.hover();
		await expect(number).toHaveCSS('cursor', 'pointer');
		await expect(withCode.getByText('Harbour Gate', { exact: true })).toHaveCSS(
			'cursor',
			'pointer'
		);
		await expect(withCode).toHaveCSS('cursor', 'pointer');
		await expect(withCode.getByTitle('Stop number 7591')).toHaveCount(0);
		await expect(page.getByRole('option', { name: 'Market Cross', exact: true })).toBeVisible();
		await expect(page.getByRole('option').getByText(/Stop number/)).toHaveCount(1);

		// Chosen, the stop's number shows in the field, clear of the button that
		// swaps the fields, and not in the text that would be searched for.
		await withCode.click({ position: { x: 4, y: 4 } });
		await expect(from).toHaveValue('Harbour Gate');
		const code = page.getByRole('tabpanel').getByTitle('Stop number 7591');
		await expect(code).toBeVisible();
		const swap = page.getByRole('tabpanel').getByTitle('Reverse directions');
		const [codeBox, swapBox, fieldBox] = await Promise.all([
			code.boundingBox(),
			swap.boundingBox(),
			from.boundingBox()
		]);
		expect(codeBox!.x + codeBox!.width).toBeLessThan(swapBox!.x);
		expect(codeBox!.y).toBeGreaterThanOrEqual(fieldBox!.y);
		expect(codeBox!.y + codeBox!.height).toBeLessThanOrEqual(fieldBox!.y + fieldBox!.height);
	});
});

test.describe('on a wide screen, grouped stops', () => {
	test.use({ viewport: { width: 1440, height: 900 } });

	test('a suggested stop grouping poles with different numbers shows them all in short and names each', async ({
		page
	}) => {
		await setUp(page);
		const grouped = (stop: typeof gate, stopCodes: string[]) => ({
			type: 'STOP',
			id: stop.stopId,
			name: stop.name,
			lat: stop.lat,
			lon: stop.lon,
			level: 0,
			areas: [],
			tokens: [],
			score: 1,
			modes: ['BUS'],
			stopCodes
		});
		await page.route('**/api/v1/geocode?*', (route) =>
			route.fulfill({
				json: [grouped(gate, ['17', '48']), grouped(cross, ['3', '4', '5', '6', '7'])]
			})
		);
		await page.goto('/?language=en');
		const from = page.getByRole('tabpanel').getByPlaceholder('From');
		await from.pressSequentially('Har');
		await page.clock.fastForward(150);

		const pair = page.getByRole('option', { name: 'Harbour Gate Stop numbers 17, 48' });
		await expect(pair).toBeVisible();
		await expect(pair.getByText('17 · 48', { exact: true })).toBeVisible();
		await expect(pair.getByTitle('Stop numbers 17, 48')).toHaveCount(0);

		const many = page.getByRole('option', { name: 'Market Cross Stop numbers 3, 4, 5, 6, 7' });
		await expect(many).toBeVisible();
		await expect(many.getByText('3 · 4 · 5 +2', { exact: true })).toBeVisible();
		await expect(many.getByTitle('Stop numbers 3, 4, 5, 6, 7')).toBeVisible();

		await pair.hover();
		await expect(from).toHaveAttribute('aria-activedescendant', (await pair.getAttribute('id'))!);
		await from.press('ArrowDown');
		await expect(from).toHaveAttribute('aria-activedescendant', (await many.getAttribute('id'))!);
		await from.press('Enter');
		await expect(from).toHaveValue('Market Cross');
	});
});

const suggestion = (
	stop: typeof gate,
	extra: { stopCode?: string; stopCodes?: string[]; exactStop?: boolean }
) => ({
	type: 'STOP',
	id: stop.stopId,
	name: stop.name,
	lat: stop.lat,
	lon: stop.lon,
	level: 0,
	areas: [],
	tokens: [],
	score: 1,
	modes: ['BUS'],
	...extra
});

// A departure from one pole of the Harbour Gate group.
const departureFrom = (stopCode: string, tripId: string) => ({
	tripId,
	displayName: tripId,
	routeShortName: tripId,
	headsign: 'Market Cross',
	mode: 'BUS',
	realTime: false,
	pickupDropoffType: 'NORMAL',
	cancelled: false,
	tripCancelled: false,
	place: {
		...gate,
		stopId: `${gate.stopId}_${stopCode}`,
		stopCode,
		departure: at('10:00'),
		scheduledDeparture: at('10:00')
	},
	tripTo: cross
});

const isDepartures = (r: { url: () => string }) =>
	new URL(r.url()).pathname === '/api/v6/stoptimes';

test.describe('on a wide screen, boards of grouped stops', () => {
	test.use({ viewport: { width: 1440, height: 900 } });

	test('a stop found by its number opens the board of that pole alone, also after a reload', async ({
		page
	}) => {
		await setUp(page);
		await page.route('**/api/v1/geocode?*', (route) =>
			route.fulfill({ json: [suggestion(gate, { stopCode: '7591', exactStop: true })] })
		);
		await page.route('**/api/v6/stoptimes?*', (route) =>
			route.fulfill({
				json: {
					place: { ...gate, stopCode: '7591' },
					previousPageCursor: '',
					nextPageCursor: '',
					stopTimes: [departureFrom('7591', 'B1')]
				}
			})
		);
		await page.goto('/?language=en');
		await page.getByRole('tab', { name: 'Departures' }).click();
		await page.getByRole('tabpanel').getByPlaceholder('From').pressSequentially('7591');
		await page.clock.fastForward(150);
		const [request] = await Promise.all([
			page.waitForRequest(isDepartures),
			page.getByRole('option', { name: /Harbour Gate/ }).click()
		]);
		const query = new URL(request.url()).searchParams;
		expect(query.get('exactRadius')).toBe('true');
		expect(query.get('radius')).toBe('0');
		const heading = page.getByRole('heading', {
			name: 'Departures at Harbour Gate Stop number 7591'
		});
		await expect(heading).toBeVisible();
		await expect(page.getByRole('tabpanel').getByTitle('Stop number 7591')).toBeVisible();
		await expect(page).toHaveURL((url) => url.searchParams.get('exactRadius') === 'true');

		const [reloaded] = await Promise.all([page.waitForRequest(isDepartures), page.reload()]);
		expect(new URL(reloaded.url()).searchParams.get('exactRadius')).toBe('true');
		expect(new URL(reloaded.url()).searchParams.get('radius')).toBe('0');
		await expect(heading).toBeVisible();
	});

	test('a stop found by its name opens the board of all its poles, each departure naming its own', async ({
		page
	}) => {
		await setUp(page);
		await page.route('**/api/v1/geocode?*', (route) =>
			route.fulfill({ json: [suggestion(gate, { stopCodes: ['7591', '7592'] })] })
		);
		await page.route('**/api/v6/stoptimes?*', (route) =>
			route.fulfill({
				json: {
					place: { ...gate, stopCode: '7591' },
					previousPageCursor: '',
					nextPageCursor: '',
					stopTimes: [departureFrom('7591', 'B1'), departureFrom('7592', 'B2')]
				}
			})
		);
		await page.goto('/?language=en');
		await page.getByRole('tab', { name: 'Departures' }).click();
		const field = page.getByRole('tabpanel').getByPlaceholder('From');
		await field.pressSequentially('Harbour');
		await page.clock.fastForward(150);
		const [request] = await Promise.all([
			page.waitForRequest(isDepartures),
			page.getByRole('option', { name: /Harbour Gate/ }).click()
		]);
		const query = new URL(request.url()).searchParams;
		expect(query.has('exactRadius')).toBe(false);
		expect(query.has('radius')).toBe(false);

		// The heading names the group's numbers rather than the one asked for.
		await expect(
			page.getByRole('heading', { name: 'Departures at Harbour Gate Stop numbers 7591, 7592' })
		).toBeVisible();
		await expect(page.getByRole('heading', { name: /Stop number 7591$/ })).toHaveCount(0);
		const row = (trip: string) =>
			page.getByRole('button', { name: trip, exact: true }).locator('xpath=..');
		await expect(row('B1').getByTitle('Stop number 7591')).toBeVisible();
		await expect(row('B2').getByTitle('Stop number 7592')).toBeVisible();

		// The field keeps both numbers.
		await expect(field).toHaveValue('Harbour Gate');
		await expect(
			page.getByRole('tabpanel').getByText('7591 · 7592', { exact: true })
		).toBeVisible();
	});

	test("an exact board of a station names each departure's platform number, but not the station's own", async ({
		page
	}) => {
		await setUp(page);
		await page.route('**/api/v6/stoptimes?*', (route) =>
			route.fulfill({
				json: {
					place: { ...gate, stopCode: '7590' },
					previousPageCursor: '',
					nextPageCursor: '',
					stopTimes: [
						departureFrom('7591', 'B1'),
						departureFrom('7592', 'B2'),
						departureFrom('7590', 'B3')
					]
				}
			})
		);
		await page.goto(`/?language=en&stopId=${gate.stopId}&exactRadius=true`);
		await expect(
			page.getByRole('heading', { name: 'Departures at Harbour Gate Stop number 7590' })
		).toBeVisible();
		const row = (trip: string) =>
			page.getByRole('button', { name: trip, exact: true }).locator('xpath=..');
		await expect(row('B1').getByTitle('Stop number 7591')).toBeVisible();
		await expect(row('B2').getByTitle('Stop number 7592')).toBeVisible();
		await expect(row('B3')).toBeVisible();
		await expect(row('B3').getByText(/Stop number/)).toHaveCount(0);
	});

	test('a board of a stop whose departures all leave from one pole names that pole', async ({
		page
	}) => {
		await setUp(page);
		await page.route('**/api/v6/stoptimes?*', (route) =>
			route.fulfill({
				json: {
					place: { ...gate, stopCode: '7591' },
					previousPageCursor: '',
					nextPageCursor: '',
					stopTimes: [departureFrom('7592', 'B2')]
				}
			})
		);
		await page.goto(`/?language=en&stopId=${gate.stopId}`);
		await expect(
			page.getByRole('heading', { name: 'Departures at Harbour Gate Stop number 7592' })
		).toBeVisible();
	});

	test('a stop found by its name keeps all its numbers when its departures all leave from one pole', async ({
		page
	}) => {
		await setUp(page);
		await page.route('**/api/v1/geocode?*', (route) =>
			route.fulfill({ json: [suggestion(gate, { stopCodes: ['7591', '7592'] })] })
		);
		await page.route('**/api/v6/stoptimes?*', (route) =>
			route.fulfill({
				json: {
					place: { ...gate, stopCode: '7591' },
					previousPageCursor: '',
					nextPageCursor: '',
					stopTimes: [departureFrom('7591', 'B1'), departureFrom('7591', 'B3')]
				}
			})
		);
		await page.goto('/?language=en');
		await page.getByRole('tab', { name: 'Departures' }).click();
		const panel = page.getByRole('tabpanel');
		await panel.getByPlaceholder('From').pressSequentially('Harbour');
		await page.clock.fastForward(150);
		await Promise.all([
			page.waitForRequest(isDepartures),
			page.getByRole('option', { name: /Harbour Gate/ }).click()
		]);

		const row = (trip: string) =>
			page.getByRole('button', { name: trip, exact: true }).locator('xpath=..');
		const heading = page.getByRole('heading', {
			name: 'Departures at Harbour Gate Stop numbers 7591, 7592'
		});
		await expect(row('B1').getByTitle('Stop number 7591')).toBeVisible();
		await expect(row('B3').getByTitle('Stop number 7591')).toBeVisible();
		await expect(heading).toBeVisible();
		await expect(panel.getByText('7591 · 7592', { exact: true })).toBeVisible();
		await expect(page).toHaveURL((url) => url.searchParams.get('stopCodes') === '7591,7592');

		// The numbers come back from the URL after a reload.
		await Promise.all([page.waitForRequest(isDepartures), page.reload()]);
		await expect(row('B1').getByTitle('Stop number 7591')).toBeVisible();
		await expect(heading).toBeVisible();
		await expect(panel.getByText('7591 · 7592', { exact: true })).toBeVisible();
		await expect(panel.getByTitle('Stop number 7591')).toHaveCount(0);
	});

	test('a board whose departures stop sharing one pole after a refresh takes its number from the field', async ({
		page
	}) => {
		await setUp(page);
		let mixed = false;
		await page.route('**/api/v6/stoptimes?*', (route) =>
			route.fulfill({
				json: {
					place: gate,
					previousPageCursor: '',
					nextPageCursor: '',
					stopTimes: mixed
						? [departureFrom('7591', 'B1'), departureFrom('7592', 'B2')]
						: [departureFrom('7592', 'B2')]
				}
			})
		);
		const panel = page.getByRole('tabpanel');
		await page.goto(`/?language=en&stopId=${gate.stopId}`);
		await expect(
			page.getByRole('heading', { name: 'Departures at Harbour Gate Stop number 7592' })
		).toBeVisible();
		await expect(panel.getByTitle('Stop number 7592')).toBeVisible();

		mixed = true;
		await Promise.all([page.waitForRequest(isDepartures), page.clock.fastForward(10_000)]);
		const row = (trip: string) =>
			page.getByRole('button', { name: trip, exact: true }).locator('xpath=..');
		await expect(row('B1').getByTitle('Stop number 7591')).toBeVisible();
		await expect(
			page.getByRole('heading', { name: 'Departures at Harbour Gate', exact: true })
		).toBeVisible();
		await expect(panel.getByText(/Stop number/)).toHaveCount(0);
		await expect(panel.getByPlaceholder('From')).toHaveValue('Harbour Gate');
	});

	test("a pole's exact board opened from elsewhere after its group's board names the pole in the field, which shows that board again", async ({
		page
	}) => {
		await setUp(page);
		await page.route('**/api/v1/geocode?*', (route) => {
			const text = new URL(route.request().url()).searchParams.get('text') ?? '';
			route.fulfill({
				json: [
					/^\d/.test(text)
						? suggestion(gate, { stopCode: '7591', exactStop: true })
						: suggestion(gate, { stopCodes: ['7591', '7592'] })
				]
			});
		});
		await page.route('**/api/v6/stoptimes?*', (route) => {
			const exact = new URL(route.request().url()).searchParams.get('exactRadius') === 'true';
			route.fulfill({
				json: {
					place: { ...gate, stopCode: '7591' },
					previousPageCursor: '',
					nextPageCursor: '',
					stopTimes: exact
						? [departureFrom('7591', 'B1')]
						: [departureFrom('7591', 'B1'), departureFrom('7592', 'B2')]
				}
			});
		});
		const isExact = (r: Request) =>
			isDepartures(r) && new URL(r.url()).searchParams.get('exactRadius') === 'true';
		const panel = page.getByRole('tabpanel');
		const field = panel.getByPlaceholder('From');
		const choose = async (text: string) => {
			await field.fill('');
			await field.pressSequentially(text);
			await page.clock.fastForward(150);
			await Promise.all([
				page.waitForRequest(isDepartures),
				page.getByRole('option', { name: /Harbour Gate/ }).click()
			]);
		};
		const poleBoard = page.getByRole('heading', {
			name: 'Departures at Harbour Gate Stop number 7591'
		});
		const groupBoard = page.getByRole('heading', {
			name: 'Departures at Harbour Gate Stop numbers 7591, 7592'
		});

		await page.goto('/?language=en');
		await page.getByRole('tab', { name: 'Departures' }).click();
		await choose('7591');
		await expect(poleBoard).toBeVisible();
		await choose('Harbour');
		await expect(groupBoard).toBeVisible();
		await expect(panel.getByText('7591 · 7592', { exact: true })).toBeVisible();

		// The pole's board comes back from elsewhere, here the browser's history,
		// as it would from the pole's marker on the map.
		await Promise.all([page.waitForRequest(isExact), page.goBack()]);
		await expect(poleBoard).toBeVisible();
		await expect(panel.getByTitle('Stop number 7591')).toBeVisible();
		await expect(panel.getByText('7591 · 7592', { exact: true })).toHaveCount(0);

		// Closed and shown again from the field, the board is still the pole's.
		await poleBoard.locator('xpath=following-sibling::button').click();
		await expect(poleBoard).toBeHidden();
		await page.getByRole('tab', { name: 'Connections' }).click();
		await Promise.all([
			page.waitForRequest(isExact),
			page.getByRole('tab', { name: 'Departures' }).click()
		]);
		await expect(poleBoard).toBeVisible();
	});
});

test.describe('on a wide screen, journey fields', () => {
	test.use({ viewport: { width: 1440, height: 900 } });

	test('the From, To and via fields keep their stop numbers through the URL', async ({ page }) => {
		await setUp(page);
		await page.route('**/api/v6/plan?*', (route) =>
			route.fulfill({
				json: {
					from: gate,
					to: cross,
					direct: [],
					itineraries: [],
					previousPageCursor: '',
					nextPageCursor: ''
				}
			})
		);
		const isPlan = (r: { url: () => string }) => new URL(r.url()).pathname === '/api/v6/plan';
		const panel = page.getByRole('tabpanel');
		await Promise.all([
			page.waitForRequest(isPlan),
			page.goto(
				`/?language=en&fromPlace=${gate.stopId}&fromName=Harbour%20Gate&fromCode=7591` +
					`&toPlace=${cross.stopId}&toName=Market%20Cross&toCode=17,48` +
					`&via=test_mill&viaLabel0=Mill&viaCode0=52`
			)
		]);
		await expect(panel.getByTitle('Stop number 7591')).toBeVisible();
		await expect(panel.getByTitle('Stop numbers 17, 48')).toBeVisible();
		// The search writes the numbers back beside the names; only its URL
		// carries the planner's options, such as asking for fares.
		await expect(page).toHaveURL(
			(url) =>
				url.searchParams.get('withFares') === 'true' &&
				url.searchParams.get('fromCode') === '7591' &&
				url.searchParams.get('toCode') === '17,48' &&
				url.searchParams.get('fromName') === 'Harbour Gate' &&
				url.searchParams.get('viaLabel0') === 'Mill' &&
				url.searchParams.get('viaCode0') === '52'
		);
		await Promise.all([page.waitForRequest(isPlan), page.reload()]);
		await expect(panel.getByTitle('Stop number 7591')).toBeVisible();
		await expect(panel.getByTitle('Stop numbers 17, 48')).toBeVisible();
		await panel.getByRole('button', { name: 'Options' }).click();
		const via = page.getByRole('dialog').getByPlaceholder('Via stop');
		await expect(via).toHaveValue('Mill');
		await expect(page.getByRole('dialog').getByTitle('Stop number 52')).toBeVisible();
	});
});

test.describe('on a wide screen, the history of chosen stops', () => {
	test.use({ viewport: { width: 1440, height: 900 } });

	test('a stop chosen by its name and its pole chosen by its number are both listed, and the page keeps working', async ({
		page
	}) => {
		const errors: string[] = [];
		page.on('pageerror', (e) => errors.push(String(e)));
		await setUp(page);
		await page.route('**/api/v1/geocode?*', (route) => {
			const text = new URL(route.request().url()).searchParams.get('text') ?? '';
			route.fulfill({
				json: [
					/^\d/.test(text)
						? suggestion(gate, { stopCode: '7591', exactStop: true })
						: suggestion(gate, { stopCodes: ['7591', '7592'] })
				]
			});
		});
		const group = page.getByRole('option', {
			name: 'Harbour Gate Stop numbers 7591, 7592',
			exact: true
		});
		const pole = page.getByRole('option', { name: 'Harbour Gate Stop number 7591', exact: true });
		await page.goto('/?language=en');
		const from = page.getByRole('tabpanel').getByPlaceholder('From');
		await from.pressSequentially('Harbour');
		await page.clock.fastForward(150);
		await group.click();
		await from.fill('');
		await from.pressSequentially('7591');
		await page.clock.fastForward(150);
		await pole.click();

		// Each field lists the history when it opens empty.
		await page.reload();
		await page.getByRole('tabpanel').getByPlaceholder('To').click();
		await expect(page.getByText('History')).toBeVisible();
		await expect(group).toBeVisible();
		await expect(pole).toBeVisible();

		await page.getByRole('tab', { name: 'Departures' }).click();
		await expect(page.getByRole('tab', { name: 'Departures' })).toHaveAttribute(
			'aria-selected',
			'true'
		);
		expect(errors).toEqual([]);
	});
});

test.describe('on a wide screen, stops found by number', () => {
	test.use({ viewport: { width: 1440, height: 900 } });

	test('two suggested stops sharing a name and a number are told apart by their area and each opens its own board', async ({
		page
	}) => {
		await setUp(page);
		const sibling = (id: string, area: string) => ({
			type: 'STOP',
			id,
			name: 'Harbour Gate',
			stopCode: '7591',
			lat: gate.lat,
			lon: gate.lon,
			level: 0,
			areas: [{ name: area, adminLevel: 8, matched: false, default: true }],
			tokens: [],
			score: 1,
			modes: ['BUS']
		});
		await page.route('**/api/v1/geocode?*', (route) =>
			route.fulfill({
				json: [sibling('test_gate_north', 'Northside'), sibling('test_gate_south', 'Southside')]
			})
		);
		await page.route('**/api/v6/stoptimes?*', (route) =>
			route.fulfill({ json: board({ ...gate, stopCode: '7591' }) })
		);
		await page.goto('/?language=en');
		await page.getByRole('tab', { name: 'Departures' }).click();
		await page.getByRole('tabpanel').getByPlaceholder('From').pressSequentially('7591');
		await page.clock.fastForward(150);
		const north = page.getByRole('option', { name: 'Harbour Gate Stop number 7591 Northside' });
		const south = page.getByRole('option', { name: 'Harbour Gate Stop number 7591 Southside' });
		await expect(north).toBeVisible();
		await expect(south).toBeVisible();
		await expect(page.getByRole('option')).toHaveCount(2);

		const [request] = await Promise.all([
			page.waitForRequest((r) => new URL(r.url()).pathname === '/api/v6/stoptimes'),
			south.click()
		]);
		expect(new URL(request.url()).searchParams.get('stopId')).toBe('test_gate_south');
	});
});

// A journey whose boarding stop has a number, whose alighting stop has none and
// whose long-named intermediate stop has one.
const stop = (name: string, hhmm: string, lat: number, stopCode?: string): Place => ({
	name,
	stopId: `test_${name.replaceAll(' ', '_').toLowerCase()}`,
	stopCode,
	tz,
	lat,
	lon: -6.25,
	arrival: at(hhmm),
	departure: at(hhmm),
	scheduledArrival: at(hhmm),
	scheduledDeparture: at(hhmm)
});
const quay = stop('Quay', '10:00', 53.3, '7591');
const hospital = stop('Saint Columba Hospital Gate Northbound Entrance', '10:05', 53.31, '4521');
const mill = stop('Mill', '10:10', 53.32);
const journey: Itinerary = {
	id: 'test_journey',
	startTime: at('10:00'),
	endTime: at('10:10'),
	duration: 600,
	transfers: 0,
	legs: [
		{
			tripId: 'test_B1',
			displayName: 'B1',
			headsign: 'Mill',
			mode: 'BUS',
			from: quay,
			to: mill,
			intermediateStops: [hospital],
			startTime: at('10:00'),
			endTime: at('10:10'),
			scheduledStartTime: at('10:00'),
			scheduledEndTime: at('10:10'),
			duration: 600,
			scheduled: true,
			realTime: false,
			legGeometry: { length: 0, points: '', precision: 6 }
		}
	]
};

async function openJourney(page: Page) {
	await setUp(page);
	await page.route('**/api/v6/refresh-itinerary?*', (route) => route.fulfill({ json: journey }));
	await page.goto('/?language=en&itineraryId=test_journey');
	await expect(page.getByRole('heading', { name: 'Journey Details' })).toBeVisible();
	await page.locator('summary').filter({ hasText: '1 intermediate stop' }).click();
}

// A stop's name, which opens its board, ends with its number if it has one.
const stopName = (page: Page, name: string) =>
	page.getByRole('button', { name: new RegExp(`^${name}( Stop number \\d+)?$`) });
// The row of a stop: its times, then its name and number.
const stopRow = (page: Page, name: string) =>
	stopName(page, name).locator(
		'xpath=ancestor::div[contains(concat(" ", normalize-space(@class), " "), " items-baseline ")][1]'
	);
const box = async (locator: Locator) => (await locator.boundingBox())!;

test.describe('on a wide screen,', () => {
	test.use({ viewport: { width: 1440, height: 900 } });

	test('a journey lists the stop number beside each stop that has one', async ({ page }) => {
		await openJourney(page);
		await expect(
			page.getByRole('button', { name: 'Quay Stop number 7591', exact: true })
		).toBeVisible();
		await expect(page.getByRole('button', { name: 'Mill', exact: true })).toBeVisible();
		await expect(stopRow(page, 'Quay').getByTitle('Stop number 7591')).toBeVisible();
		await expect(stopRow(page, 'Quay').getByText('7591', { exact: true })).toBeVisible();
		await expect(stopRow(page, hospital.name).getByTitle('Stop number 4521')).toBeVisible();
		await expect(stopRow(page, 'Mill').getByText(/Stop number/)).toHaveCount(0);
	});
});

test.describe('on a phone', () => {
	test.use({ viewport: { width: 360, height: 800 } });

	test('a stop number keeps the times and names in line and stays whole beside a long name', async ({
		page
	}) => {
		await openJourney(page);
		const longRow = stopRow(page, hospital.name);
		await longRow.scrollIntoViewIfNeeded();
		const code = longRow.getByTitle('Stop number 4521');
		await expect(code).toBeVisible();

		// Times and names start where they do in a row without a number.
		const times = (name: string) => stopRow(page, name).locator('xpath=./div[1]');
		expect((await box(times(hospital.name))).x).toBe((await box(times('Mill'))).x);
		expect((await box(stopName(page, hospital.name))).x).toBe(
			(await box(stopName(page, 'Mill'))).x
		);

		// The number is whole on one line, within the row and the screen, after the
		// name, which wraps to make room for it.
		const [codeBox, rowBox] = await Promise.all([box(code), box(longRow)]);
		expect(codeBox.x + codeBox.width).toBeLessThanOrEqual(rowBox.x + rowBox.width);
		expect(codeBox.x + codeBox.width).toBeLessThanOrEqual(360);
		expect(codeBox.height).toBeLessThan(20);
		expect(await code.evaluate((el) => el.scrollWidth <= el.clientWidth)).toBe(true);
		const nameLines = await stopName(page, hospital.name).evaluate((button) => {
			const text = [...button.childNodes].find(
				(n) => n.nodeType === Node.TEXT_NODE && n.textContent?.trim()
			);
			const range = document.createRange();
			range.selectNodeContents(text!);
			return [...range.getClientRects()].map((r) => ({
				left: r.left,
				right: r.right,
				top: r.top,
				bottom: r.bottom
			}));
		});
		expect(nameLines.length).toBeGreaterThan(1);
		for (const line of nameLines) {
			const apart =
				line.right <= codeBox.x ||
				line.left >= codeBox.x + codeBox.width ||
				line.bottom <= codeBox.y ||
				line.top >= codeBox.y + codeBox.height;
			expect(apart).toBe(true);
		}
	});
});

test.describe('on a phone, grouped stops', () => {
	test.use({ viewport: { width: 360, height: 800 } });

	test('single and grouped stop numbers sit between the name and area on a phone', async ({
		page
	}) => {
		await setUp(page);
		const name = 'Saint Columba Hospital Gate Northbound Entrance';
		const area = { name: 'Northside', adminLevel: 8, matched: false, default: true };
		await page.route('**/api/v1/geocode?*', (route) =>
			route.fulfill({
				json: [
					{
						...suggestion({ ...gate, name }, { stopCodes: ['431027', '431028', '431029'] }),
						areas: [area],
						modes: ['RAIL', 'TRAM']
					},
					{ ...suggestion(cross, { stopCode: '431030' }), areas: [area] }
				]
			})
		);
		await page.goto('/?language=en');
		await page.getByRole('tabpanel').getByPlaceholder('From').pressSequentially('Saint');
		await page.clock.fastForward(150);
		const list = page.getByRole('listbox');
		await expect(list).toBeVisible();
		const listBox = await box(list);
		for (const { label, accessibleNumbers, visibleNumbers } of [
			{
				label: name,
				accessibleNumbers: 'Stop numbers 431027, 431028, 431029',
				visibleNumbers: '431027 · 431028 · 431029'
			},
			{
				label: cross.name,
				accessibleNumbers: 'Stop number 431030',
				visibleNumbers: '431030'
			}
		]) {
			const option = list.getByRole('option', {
				name: `${label} ${accessibleNumbers} ${area.name}`,
				exact: true
			});
			const codes = option.getByText(visibleNumbers, { exact: true });
			await expect(codes).toBeVisible();
			const [nameBox, codesBox, areaBox] = await Promise.all([
				box(option.getByText(label, { exact: true })),
				box(codes),
				box(option.getByText(area.name, { exact: true }))
			]);
			expect(codesBox.y).toBeGreaterThanOrEqual(nameBox.y + nameBox.height);
			expect(areaBox.y).toBeGreaterThanOrEqual(codesBox.y + codesBox.height);
			expect(codesBox.x + codesBox.width).toBeLessThanOrEqual(listBox.x + listBox.width);
			if (label === name) expect(nameBox.width).toBeGreaterThan(listBox.width * 0.5);
		}
	});
});
