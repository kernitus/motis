import { expect, test, type Locator, type Page, type Request } from '@playwright/test';

const tz = 'Europe/Dublin';
const museum = { name: 'Museum', stopId: 'test_museum', tz, lat: 53.35, lon: -6.25 };
const station = { name: 'Station', stopId: 'test_station', tz, lat: 53.37, lon: -6.24 };

// A bus leaving `minutes` after the time searched for, named after the version
// of the timetable that served it, such as "A0x2" for the third journey of the
// first page of version A.
function journeyAfter(time: string, displayName: string, minutes: number) {
	const startTime = new Date(Date.parse(time) + minutes * 60_000).toISOString();
	const endTime = new Date(Date.parse(time) + (minutes + 20) * 60_000).toISOString();
	const leg = {
		tripId: `test_${displayName}`,
		displayName,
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
	return {
		id: `test_${displayName}`,
		legs: [leg],
		startTime,
		endTime,
		duration: 1200,
		transfers: 0
	};
}

const isPlan = (r: Request) => new URL(r.url()).pathname === '/api/v6/plan';
const query = (r: Request) => new URL(r.url()).searchParams;

// A planner whose pages hold three journeys five minutes apart. The test can
// change the version it serves, hold its answers back or make them fail.
// Without `complete`, the page opens with a destination and no start, so that
// there is nothing to search yet. With `firstHeld`, the first search stays
// unanswered until the returned `releaseFirst` is called.
async function openSearch(
	page: Page,
	{ complete = true, firstHeld = false, pausedAt = '2026-12-10T09:50:30Z' } = {}
) {
	// Paused from the start, the page runs a timer only when the test moves it.
	await page.clock.install({ time: new Date('2026-12-10T09:50:00Z') });
	await page.clock.pauseAt(new Date(pausedAt));
	await page.route('**/api/v1/map/initial', (route) =>
		route.fulfill({ json: { lat: 53.36, lon: -6.25, zoom: 13, serverConfig: {} } })
	);
	await page.route('**/tiles/**/*.mvt', (route) => route.fulfill({ body: Buffer.alloc(0) }));
	await page.route('**/api/v1/rentals**', (route) =>
		route.fulfill({
			json: { providerGroups: [], providers: [], stations: [], vehicles: [], zones: [] }
		})
	);
	const planner = {
		version: 'A',
		failing: false,
		// Searches for these times fail whatever `failing` says.
		failingAt: new Set<string>(),
		held: undefined as Promise<void> | undefined,
		heldAt: new Map<string, Promise<void>>(),
		// Pages that are never answered, by their cursor.
		stalledPages: new Set<string>(),
		// The next request alone waits for `gate`, never fails, and calls `taken`
		// once it has reached the planner.
		first: undefined as { gate: Promise<void>; taken: () => void } | undefined,
		// Holds back every answer until the returned function is called.
		hold() {
			let release!: () => void;
			this.held = new Promise((resolve) => (release = resolve));
			return () => {
				this.held = undefined;
				release();
			};
		},
		// Holds back the answers for one time. A request can reach the planner
		// after the test has seen it, so what tells requests apart is their query.
		holdAt(time: string) {
			let release!: () => void;
			this.heldAt.set(time, new Promise((resolve) => (release = resolve)));
			return () => release();
		}
	};
	const served = new Map<string, ReturnType<typeof journeyAfter>>();
	await page.route('**/api/v6/plan?*', async (route) => {
		const q = query(route.request());
		const index = Number(q.get('pageCursor')?.replace('page', '') ?? 0);
		const itineraries = [0, 1, 2].map((i) =>
			journeyAfter(q.get('time')!, `${planner.version}${index}x${i}`, (index * 3 + i + 1) * 5)
		);
		itineraries.forEach((it) => served.set(it.id, it));
		const time = q.get('time')!;
		const cursor = q.get('pageCursor');
		if (cursor && planner.stalledPages.has(cursor)) return;
		const first = planner.first;
		planner.first = undefined;
		const failing = !first && (planner.failing || planner.failingAt.has(time));
		first?.taken();
		await (first?.gate ?? planner.heldAt.get(time) ?? planner.held);
		if (failing) {
			return route.fulfill({ status: 500, json: { error: 'Planner unavailable' } });
		}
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
	await page.route('**/api/v6/refresh-itinerary?*', (route) =>
		route.fulfill({ json: served.get(query(route.request()).get('itineraryId')!) })
	);
	const requests: Request[] = [];
	page.on('request', (r) => {
		if (isPlan(r)) requests.push(r);
	});
	if (!complete) {
		await page.goto(`/?language=en&toPlace=${station.lat},${station.lon}`);
		return { planner, requests };
	}
	if (firstHeld) {
		let releaseFirst!: () => void;
		let taken!: () => void;
		const reached = new Promise<void>((resolve) => (taken = resolve));
		planner.first = { gate: new Promise((resolve) => (releaseFirst = resolve)), taken };
		await page.goto(
			`/?language=en&fromPlace=${museum.lat},${museum.lon}&toPlace=${station.lat},${station.lon}`
		);
		await reached;
		return { planner, requests, releaseFirst };
	}
	await Promise.all([
		page.waitForRequest(isPlan),
		page.goto(
			`/?language=en&fromPlace=${museum.lat},${museum.lon}&toPlace=${station.lat},${station.lon}`
		)
	]);
	await expect(journeys(page, 'A')).toHaveCount(3);
	return { planner, requests };
}

const journeys = (page: Page, version: string) =>
	page.locator('button', { hasText: new RegExp(`${version}-?\\d+x\\d+`) });
const answered = (page: Page) => page.waitForResponse((r) => isPlan(r.request()));
const searchAgain = (page: Page) =>
	page.getByRole('tabpanel').getByRole('button', { name: 'Search again', exact: true });
const useNow = (page: Page) =>
	page.getByRole('tabpanel').getByRole('button', { name: 'Use the current time', exact: true });
const field = (page: Page) => page.getByRole('tabpanel').locator('input[type="datetime-local"]');
const box = (locator: Locator) => locator.boundingBox();
const staleNote = (page: Page) =>
	page.getByRole('status').filter({ hasText: /Not updated since|Search failed/ });
const pressFailed = 'Search failed. Journeys shown are from 09:50.';
// The tooltip a pointer resting on the middle of the control would show.
const tooltipAt = async (page: Page, locator: Locator) => {
	const { x, y, width, height } = (await locator.boundingBox())!;
	return page.evaluate(
		([x, y]) => document.elementFromPoint(x, y)?.closest('[title]')?.getAttribute('title'),
		[x + width / 2, y + height / 2]
	);
};

test.use({
	viewport: { width: 1440, height: 900 },
	timezoneId: tz,
	contextOptions: { reducedMotion: 'reduce' }
});

test('searching again from the current minute shows the press at once, keeps the list until the journeys arrive and ignores a second press', async ({
	page
}) => {
	const { planner, requests } = await openSearch(page);
	const button = searchAgain(page);
	expect(await tooltipAt(page, button)).toBe('Search again');
	await expect(useNow(page)).toHaveCount(0);
	const departure = page.getByRole('tabpanel').getByText('Departure', { exact: true });
	const idle = {
		button: await box(button),
		field: await box(field(page)),
		switch: await box(departure)
	};

	// The minute has not changed since the last search, and the press searches
	// for it again.
	planner.version = 'B';
	const release = planner.hold();
	const [searched] = await Promise.all([page.waitForRequest(isPlan), button.click()]);
	expect(query(searched).get('time')).toBe('2026-12-10T09:50:00.000Z');
	expect(query(searched).has('pageCursor')).toBe(false);
	const before = requests.length;

	// The control shows the search under way, in its own place, and the list stays.
	await expect(button).toHaveAttribute('aria-busy', 'true');
	await expect(button.locator('.animate-spin')).toBeVisible();
	await expect(page.locator('.animate-spin')).toHaveCount(1);
	await expect(journeys(page, 'A')).toHaveCount(3);
	expect(await box(button)).toEqual(idle.button);
	expect(await box(field(page))).toEqual(idle.field);
	expect(await box(departure)).toEqual(idle.switch);

	await button.click();
	release();
	await expect(journeys(page, 'B')).toHaveCount(3);
	await expect(journeys(page, 'A')).toHaveCount(0);
	await expect(button).not.toHaveAttribute('aria-busy', 'true');
	await expect(button.locator('.animate-spin')).toHaveCount(0);

	// Requests are reported in the order they are made, so one from the second
	// press would be counted by the time this one is seen.
	planner.version = 'C';
	await Promise.all([page.waitForRequest(isPlan), button.click()]);
	expect(requests.length).toBe(before + 1);
	await expect(journeys(page, 'C')).toHaveCount(3);
	expect(new URL(page.url()).searchParams.has('time')).toBe(false);
});

test('searching again with earlier journeys loaded brings the list back to the journeys from now', async ({
	page
}) => {
	const { planner, requests } = await openSearch(page);
	await Promise.all([
		answered(page),
		page.getByRole('button', { name: 'earlier', exact: true }).click()
	]);
	await expect(journeys(page, 'A')).toHaveCount(6);

	// Half a minute on, the minute changes while earlier journeys are shown, and
	// the list keeps them until the press. Requests are reported in the order
	// they are made, so a search for the new minute alone would be counted by
	// the time the press's request is seen.
	const beforeMinute = requests.length;
	await page.clock.fastForward(30_000);
	await expect(field(page)).toHaveValue('2026-12-10T09:51');
	await expect(journeys(page, 'A')).toHaveCount(6);
	planner.version = 'B';
	const [searched] = await Promise.all([page.waitForRequest(isPlan), searchAgain(page).click()]);
	expect(requests.length).toBe(beforeMinute + 1);
	expect(query(searched).get('time')).toBe('2026-12-10T09:51:00.000Z');
	expect(query(searched).has('pageCursor')).toBe(false);
	expect(query(searched).has('numItineraries')).toBe(false);
	await expect(journeys(page, 'B')).toHaveCount(3);
	await expect(journeys(page, 'A')).toHaveCount(0);

	// With no earlier journeys left, the next minute is searched for again.
	planner.version = 'C';
	const [ticked] = await Promise.all([page.waitForRequest(isPlan), page.clock.fastForward(60_000)]);
	expect(query(ticked).get('time')).toBe('2026-12-10T09:52:00.000Z');
	await expect(journeys(page, 'C')).toHaveCount(3);
});

test('searching again leaves an open journey open and refreshes the list beneath it', async ({
	page
}) => {
	const { planner } = await openSearch(page);
	await journeys(page, 'A').first().click();
	const details = page.getByRole('heading', { name: 'Journey Details' });
	await expect(details).toBeVisible();
	await expect(page).toHaveURL((url) => url.searchParams.has('itineraryId'));

	planner.version = 'B';
	await Promise.all([answered(page), searchAgain(page).click()]);
	await expect(searchAgain(page)).not.toHaveAttribute('aria-busy', 'true');
	await expect(details).toBeVisible();
	await expect(page).toHaveURL((url) => url.searchParams.has('itineraryId'));

	await page.goBack();
	await expect(journeys(page, 'B')).toHaveCount(3);
	await expect(journeys(page, 'A')).toHaveCount(0);
});

test('searching again is disabled in place until a start and a destination are chosen', async ({
	page
}) => {
	await page.context().grantPermissions(['geolocation']);
	await page.context().setGeolocation({ latitude: museum.lat, longitude: museum.lon });
	const { requests } = await openSearch(page, { complete: false });
	const button = searchAgain(page);
	await expect(button).toBeDisabled();
	expect(await tooltipAt(page, button)).toBe('Search again');
	const disabledBox = await box(button);

	// Choosing the start runs the first search, and no other has run before it.
	await Promise.all([
		page.waitForRequest(isPlan),
		page.getByTitle('My location', { exact: true }).click()
	]);
	expect(requests.length).toBe(1);
	await expect(journeys(page, 'A')).toHaveCount(3);
	await expect(button).toBeEnabled();
	expect(await box(button)).toEqual(disabledBox);
});

test('a search asked for again that fails keeps the journeys and says since when they are', async ({
	page
}) => {
	const { planner } = await openSearch(page);
	const note = staleNote(page);
	await expect(note).toHaveCount(0);
	planner.failing = true;
	await Promise.all([answered(page), searchAgain(page).click()]);
	await expect(note).toHaveText(pressFailed);
	await expect(journeys(page, 'A')).toHaveCount(3);
	await expect(searchAgain(page)).not.toHaveAttribute('aria-busy', 'true');
});

test('a search asked for again that fails with a journey open says so beside the search, and a later one clears it', async ({
	page
}) => {
	const { planner } = await openSearch(page);
	const note = staleNote(page);
	await journeys(page, 'A').first().click();
	const details = page.getByRole('heading', { name: 'Journey Details' });
	await expect(details).toBeVisible();

	planner.failing = true;
	await Promise.all([answered(page), searchAgain(page).click()]);
	await expect(note).toHaveText(pressFailed);
	await expect(note).toBeVisible();
	await expect(details).toBeVisible();

	planner.failing = false;
	planner.version = 'B';
	await Promise.all([answered(page), searchAgain(page).click()]);
	await expect(note).toHaveCount(0);
	await expect(details).toBeVisible();
	await page.goBack();
	await expect(journeys(page, 'B')).toHaveCount(3);
});

// The page logs the planner's error once it has dealt with a failed search,
// which tells the test that the spinner had its chance to stop.
const handledFailure = (page: Page) =>
	page.waitForEvent('console', async (message) => {
		if (message.type() !== 'log') return false;
		const logged = await message.args()[0]?.jsonValue();
		return logged?.error === 'Planner unavailable';
	});

test('a search asked for again keeps its spinner through a new minute, and says at once when the search for that minute fails as well', async ({
	page
}) => {
	const { planner } = await openSearch(page);
	const note = staleNote(page);
	const button = searchAgain(page);
	planner.failing = true;
	const releasePressed = planner.holdAt('2026-12-10T09:50:00.000Z');
	const releaseMinute = planner.holdAt('2026-12-10T09:51:00.000Z');
	await Promise.all([page.waitForRequest(isPlan), button.click()]);
	const [minute] = await Promise.all([page.waitForRequest(isPlan), page.clock.fastForward(30_000)]);
	expect(query(minute).get('time')).toBe('2026-12-10T09:51:00.000Z');

	await Promise.all([handledFailure(page), releasePressed()]);
	await expect(button).toHaveAttribute('aria-busy', 'true');
	await expect(note).toHaveCount(0);

	await Promise.all([handledFailure(page), releaseMinute()]);
	await expect(note).toHaveText(pressFailed);
	await expect(button).not.toHaveAttribute('aria-busy', 'true');
	await expect(journeys(page, 'A')).toHaveCount(3);
});

test("a search asked for again keeps its spinner through a new minute, and shows that minute's journeys without the earlier ones", async ({
	page
}) => {
	const { planner } = await openSearch(page);
	const note = staleNote(page);
	const button = searchAgain(page);
	await Promise.all([
		answered(page),
		page.getByRole('button', { name: 'earlier', exact: true }).click()
	]);
	await expect(journeys(page, 'A')).toHaveCount(6);

	planner.failingAt.add('2026-12-10T09:50:00.000Z');
	planner.version = 'C';
	const releasePressed = planner.holdAt('2026-12-10T09:50:00.000Z');
	const releaseMinute = planner.holdAt('2026-12-10T09:51:00.000Z');
	await Promise.all([page.waitForRequest(isPlan), button.click()]);
	const [minute] = await Promise.all([page.waitForRequest(isPlan), page.clock.fastForward(30_000)]);
	expect(query(minute).get('time')).toBe('2026-12-10T09:51:00.000Z');
	expect(query(minute).has('pageCursor')).toBe(false);

	await Promise.all([handledFailure(page), releasePressed()]);
	await expect(button).toHaveAttribute('aria-busy', 'true');
	await expect(journeys(page, 'A')).toHaveCount(6);

	await Promise.all([answered(page), releaseMinute()]);
	await expect(journeys(page, 'C')).toHaveCount(3);
	await expect(journeys(page, 'A')).toHaveCount(0);
	await expect(button).not.toHaveAttribute('aria-busy', 'true');
	await expect(note).toHaveCount(0);
});

test('a search asked for again replaces a later page loaded while it was pending', async ({
	page
}) => {
	const { planner } = await openSearch(page);
	const button = searchAgain(page);
	planner.version = 'B';
	const release = planner.hold();
	await Promise.all([page.waitForRequest(isPlan), button.click()]);
	const [later] = await Promise.all([
		page.waitForRequest(isPlan),
		page.getByRole('button', { name: 'later', exact: true }).click()
	]);
	expect(query(later).get('pageCursor')).toBe('page1');
	release();

	// The first page of version B comes only from the press. Once it is shown the
	// list no longer holds the later page, so that page cannot appear after it.
	const pressed = page.locator('button', { hasText: /B0x\d/ });
	await expect(pressed).toHaveCount(3);
	await expect(page.locator('button', { hasText: /B1x\d/ })).toHaveCount(0);
	await expect(journeys(page, 'A')).toHaveCount(0);
	await expect(button).not.toHaveAttribute('aria-busy', 'true');
});

test('pressing the control twice at once after choosing a time takes the time out of the URL', async ({
	page
}) => {
	const { requests } = await openSearch(page);
	await field(page).fill('2026-12-10T15:00');
	await Promise.all([page.waitForRequest(isPlan), page.clock.fastForward(400)]);
	await expect(page).toHaveURL((url) => url.searchParams.has('time'));
	await expect(journeys(page, 'A')).toHaveCount(3);
	const before = requests.length;

	// The second press comes before the search for the current time would start.
	await useNow(page).click();
	const [now] = await Promise.all([page.waitForRequest(isPlan), searchAgain(page).click()]);
	expect(query(now).get('time')).toBe('2026-12-10T09:50:00.000Z');
	await expect(page).toHaveURL(
		(url) => url.searchParams.has('fromPlace') && !url.searchParams.has('time')
	);
	await expect(journeys(page, 'A')).toHaveCount(3);

	// Past the wait for typing, a search left behind would be counted by the time
	// the next press's request is seen.
	await page.clock.fastForward(400);
	await Promise.all([page.waitForRequest(isPlan), searchAgain(page).click()]);
	expect(requests.length).toBe(before + 2);
});

test('with a chosen time the control goes back to the current time, and then searches again', async ({
	page
}) => {
	const { requests } = await openSearch(page);
	await field(page).fill('2026-12-10T15:00');
	const [chosen] = await Promise.all([page.waitForRequest(isPlan), page.clock.fastForward(400)]);
	expect(query(chosen).get('time')).toBe('2026-12-10T15:00:00.000Z');
	await expect(searchAgain(page)).toHaveCount(0);
	expect(await tooltipAt(page, useNow(page))).toBe('Use the current time');

	await useNow(page).click();
	await expect(field(page)).toHaveValue('2026-12-10T09:50');
	await expect(useNow(page)).toHaveCount(0);
	const [followed] = await Promise.all([page.waitForRequest(isPlan), page.clock.fastForward(400)]);
	expect(query(followed).get('time')).toBe('2026-12-10T09:50:00.000Z');
	await expect(page).toHaveURL((url) => !url.searchParams.has('time'));
	await expect(searchAgain(page)).toBeVisible();
	const before = requests.length;
	await Promise.all([page.waitForRequest(isPlan), searchAgain(page).click()]);
	expect(requests.length).toBe(before + 1);
});

test('the departures time field offers no search again, only the current time once a time is chosen', async ({
	page
}) => {
	await openSearch(page);
	await page.getByRole('tab', { name: 'Departures' }).click();
	await expect(field(page)).toBeVisible();
	await expect(searchAgain(page)).toHaveCount(0);
	await expect(useNow(page)).toHaveCount(0);
	await field(page).fill('2026-12-10T15:00');
	await expect(useNow(page)).toBeVisible();
	await expect(searchAgain(page)).toHaveCount(0);
});

test('a press while a later page is unanswered searches once that page has timed out, and the list says the page failed', async ({
	page
}) => {
	// Early in the minute, so that the time limit ends before the next minute.
	const { planner, requests } = await openSearch(page, { pausedAt: '2026-12-10T09:50:05Z' });
	planner.stalledPages.add('page1');
	await Promise.all([
		page.waitForRequest(isPlan),
		page.getByRole('button', { name: 'later', exact: true }).click()
	]);
	planner.version = 'B';
	const releasePressed = planner.holdAt('2026-12-10T09:50:00.000Z');
	const button = searchAgain(page);
	await button.click();
	await expect(button).toHaveAttribute('aria-busy', 'true');

	const before = requests.length;
	const [pressed] = await Promise.all([
		page.waitForRequest(isPlan),
		page.clock.fastForward(45_000)
	]);
	expect(requests.length).toBe(before + 1);
	expect(query(pressed).has('pageCursor')).toBe(false);
	const pageFailed = page.getByText(/timed out/);
	await expect(pageFailed).toBeVisible();
	await expect(journeys(page, 'A')).toHaveCount(3);

	releasePressed();
	await expect(journeys(page, 'B')).toHaveCount(3);
	await expect(pageFailed).toHaveCount(0);
	await expect(button).not.toHaveAttribute('aria-busy', 'true');
});

test('a failed press after a changed search has failed claims no journeys are shown', async ({
	page
}) => {
	const { planner } = await openSearch(page);
	const listError = page.getByText('Planner unavailable');
	planner.failing = true;
	await Promise.all([
		answered(page),
		page.getByRole('tabpanel').getByText('Arrival', { exact: true }).click()
	]);
	await expect(listError).toBeVisible();
	await expect(journeys(page, 'A')).toHaveCount(0);

	await Promise.all([handledFailure(page), searchAgain(page).click()]);
	await expect(staleNote(page)).toHaveCount(0);
	await expect(listError).toBeVisible();
});

test('a press that fails while the first search loads leaves later failures to name the journeys then shown', async ({
	page
}) => {
	const { planner, releaseFirst } = await openSearch(page, { firstHeld: true });
	const button = searchAgain(page);
	planner.failing = true;
	await Promise.all([handledFailure(page), button.click()]);
	await expect(staleNote(page)).toHaveCount(0);

	releaseFirst!();
	await expect(journeys(page, 'A')).toHaveCount(3);
	await Promise.all([handledFailure(page), button.click()]);
	await expect(staleNote(page)).toHaveText(pressFailed);
	await expect(journeys(page, 'A')).toHaveCount(3);
});

test.describe('in a narrow window with a mouse', () => {
	test.use({ viewport: { width: 390, height: 844 } });

	test('the time field keeps its own picker icon within reach', async ({ page }) => {
		const { requests } = await openSearch(page);
		const { x, y, width, height } = (await field(page).boundingBox())!;
		const icon = { x: x + width - 16, y: y + height / 2 };
		expect(
			await page.evaluate(
				([x, y]) => document.elementFromPoint(x, y)?.matches('input[type="datetime-local"]'),
				[icon.x, icon.y]
			)
		).toBe(true);

		const before = requests.length;
		await page.mouse.click(icon.x, icon.y);
		await page.keyboard.press('Escape');
		// A search from the click would be counted by the time the press's is seen.
		await Promise.all([page.waitForRequest(isPlan), searchAgain(page).click()]);
		expect(requests.length).toBe(before + 1);
	});
});

test.describe('on a phone', () => {
	// A touch screen, whose coarse pointer puts the control over the field.
	test.use({ viewport: { width: 390, height: 844 }, hasTouch: true });

	test('the journey time field and its neighbours stay still between following the clock, searching again and a chosen time', async ({
		page
	}) => {
		const { planner } = await openSearch(page);
		const departure = page.getByRole('tabpanel').getByText('Departure', { exact: true });
		const layout = async (button: Locator) => ({
			button: await box(button),
			field: await box(field(page)),
			switch: await box(departure)
		});
		const following = await layout(searchAgain(page));
		expect(following.switch!.y).toBeLessThan(following.field!.y + following.field!.height);

		const release = planner.hold();
		await Promise.all([page.waitForRequest(isPlan), searchAgain(page).click()]);
		await expect(searchAgain(page)).toHaveAttribute('aria-busy', 'true');
		expect(await layout(searchAgain(page))).toEqual(following);
		await Promise.all([answered(page), release()]);

		await field(page).fill('2026-12-10T15:00');
		await expect(useNow(page)).toBeVisible();
		expect(await layout(useNow(page))).toEqual(following);
	});
});
