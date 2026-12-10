import { expect, test, type Response } from '@playwright/test';
import type { Itinerary, Leg, Place } from '@motis-project/motis-client';

const time = (hhmm: string) => `2026-12-10T${hhmm}:00Z`;
const place = (name: string, lon: number): Place => ({
	name,
	stopId: `test_${name.replaceAll(' ', '_').toLowerCase()}`,
	tz: 'Europe/Dublin',
	lat: 53.35,
	lon
});
const gate = place('Harbour Gate', -6.3);
const cross = place('Market Cross', -6.24);

function bus(displayName: string, start: string, end: string, headsign: string): Leg {
	return {
		tripId: `test_${displayName}`,
		displayName,
		headsign,
		mode: 'BUS',
		from: gate,
		to: cross,
		startTime: time(start),
		endTime: time(end),
		scheduledStartTime: time(start),
		scheduledEndTime: time(end),
		duration: 1200,
		scheduled: true,
		realTime: false,
		legGeometry: { length: 0, points: '', precision: 6 }
	};
}

function journey(headsign: string): Itinerary {
	const leg: Leg = {
		...bus('B1', '10:00', '10:20', headsign),
		alternatives: [[bus('B3', '10:10', '10:30', 'Market via Mill')]]
	};
	return {
		id: 'test_journey',
		legs: [leg],
		startTime: leg.startTime,
		endTime: leg.endTime,
		duration: leg.duration,
		transfers: 0
	};
}

const isRefresh = (r: Response) => new URL(r.url()).pathname === '/api/v6/refresh-itinerary';

// With reduced motion the map jumps instead of flying, so any camera move is immediate.
test.use({ viewport: { width: 1440, height: 900 }, contextOptions: { reducedMotion: 'reduce' } });

test('refreshes a selected journey every 10 seconds only while it is shown, without moving the map, alerting or undoing a chosen alternative', async ({
	page
}) => {
	await page.clock.install({ time: new Date('2026-12-10T09:50:00Z') });
	let headsign = 'Market via Quay';
	let failing = false;
	let refreshRequests = 0;
	page.on('request', (r) => {
		if (new URL(r.url()).pathname === '/api/v6/refresh-itinerary') refreshRequests++;
	});
	const dialogs: string[] = [];
	page.on('dialog', (dialog) => {
		dialogs.push(dialog.message());
		void dialog.dismiss();
	});
	// The initial view is far from the journey, so the first flight to it is recognisable.
	await page.route('**/api/v1/map/initial', (route) =>
		route.fulfill({ json: { lat: 50, lon: 0, zoom: 5, serverConfig: {} } })
	);
	await page.route('**/tiles/**/*.mvt', (route) => route.fulfill({ body: Buffer.alloc(0) }));
	await page.route('**/api/v1/rentals**', (route) =>
		route.fulfill({
			json: { providerGroups: [], providers: [], stations: [], vehicles: [], zones: [] }
		})
	);
	await page.route('**/api/v6/refresh-itinerary?*', (route) =>
		failing
			? route.fulfill({ status: 500, json: { error: 'Journey unavailable' } })
			: route.fulfill({ json: journey(headsign) })
	);
	await page.route('**/api/v6/stoptimes?*', (route) =>
		route.fulfill({
			json: { place: gate, previousPageCursor: '', nextPageCursor: '', stopTimes: [] }
		})
	);

	await page.goto('/?language=en&itineraryId=test_journey');
	await expect(page.getByRole('heading', { name: 'Journey Details' })).toBeVisible();
	await expect(page.getByText('Market via Quay', { exact: true })).toBeVisible();
	await page.waitForURL((u) => !!u.hash && !u.hash.startsWith('#5/'));

	// The refresh button is disabled while a refresh runs. Enabled again after the
	// response means the page has finished with it and the next tick can refresh.
	const refreshButton = page.getByRole('button', { name: 'Refresh journey' });
	// From here on only the test moves the clock, so each tick refreshes once. The
	// pause is at an instant the running clock cannot reach within the test
	// timeout. A refresh fired by the step forward is left to finish first.
	await page.clock.pauseAt(new Date('2026-12-10T09:51:00Z'));
	await expect(refreshButton).toBeEnabled();
	const tick = async (ok = true) => {
		await Promise.all([
			page.waitForResponse((r) => isRefresh(r) && r.ok() === ok),
			page.clock.fastForward(10_000)
		]);
		await expect(refreshButton).toBeEnabled();
	};
	headsign = 'Market via Quay and Bridge';
	await tick();
	await expect(page.getByText('Market via Quay and Bridge', { exact: true })).toBeVisible();

	// Move the map, then let a refresh bring in a changed journey. The start and
	// destination markers sit wherever the camera puts them on screen.
	const markers = page.locator('.maplibregl-marker');
	await expect(markers).toHaveCount(2);
	const markerPlaces = () => markers.evaluateAll((els) => els.map((el) => el.style.transform));
	const flownTo = await markerPlaces();
	await page.locator('.maplibregl-canvas').focus();
	await page.keyboard.press('=');
	// Camera animations run on the page clock, so moving it on finishes the zoom.
	await page.clock.fastForward(1_000);
	const movedTo = await markerPlaces();
	expect(movedTo).not.toEqual(flownTo);
	headsign = 'Market via Bridge';
	await tick();
	await expect(page.getByText('Market via Bridge', { exact: true })).toBeVisible();
	// Finish any camera animation that the refresh might have started.
	await page.clock.fastForward(1_000);
	expect(await markerPlaces()).toEqual(movedTo);

	// A failing refresh in the background stays silent and the next one recovers.
	failing = true;
	await tick(false);
	failing = false;
	headsign = 'Market via Quay';
	await tick();
	await expect(page.getByText('Market via Quay', { exact: true })).toBeVisible();
	expect(dialogs).toEqual([]);

	// Behind the departures board the journey is not refreshed. Going back to it
	// refreshes again; requests are reported in the order they are made, so by
	// the time that one is seen, a refresh from the earlier tick would have been
	// counted too.
	await page.getByRole('button', { name: 'Harbour Gate', exact: true }).click();
	await expect(page.getByRole('heading', { name: 'Departures at Harbour Gate' })).toBeVisible();
	const requestsBeforeBoard = refreshRequests;
	await page.clock.fastForward(10_000);
	await page.goBack();
	await expect(page.getByRole('heading', { name: 'Journey Details' })).toBeVisible();
	await tick();
	expect(refreshRequests).toBe(requestsBeforeBoard + 1);

	// Choosing an alternative edits the journey locally, so refreshing stops and
	// the journey says so.
	const notUpdated = 'A journey with a changed leg is not updated';
	await expect(page.getByText(notUpdated)).toHaveCount(0);
	await page
		.locator('button', { has: page.getByRole('button', { name: 'B3', exact: true }) })
		.click();
	await expect(page.getByText('Market via Mill', { exact: true })).toBeVisible();
	const changedButton = page.getByRole('button', { name: notUpdated, exact: true });
	await expect(changedButton).toBeDisabled();
	await expect(changedButton).toHaveAttribute('title', notUpdated);
	await expect(page.getByText(notUpdated, { exact: true })).toBeVisible();
	const requestsBeforeTick = refreshRequests;
	await page.clock.fastForward(10_000);
	await expect(page.getByText('Market via Mill', { exact: true })).toBeVisible();

	// Going back to the original journey refreshes again.
	await page.goBack();
	await expect(page.getByText('Market via Quay', { exact: true })).toBeVisible();
	await expect(page.getByText(notUpdated)).toHaveCount(0);
	await tick();
	expect(refreshRequests).toBe(requestsBeforeTick + 1);
	expect(dialogs).toEqual([]);
});
