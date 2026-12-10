import { expect, test, type Page } from '@playwright/test';

// Links fade between colours, so settle any running transition before reading one.
const colourAfterTransitions = (el: Element) => {
	for (const animation of el.getAnimations()) animation.finish();
	return getComputedStyle(el).color;
};

const startTime = '2026-12-10T09:00:00Z';
const endTime = '2026-12-10T09:45:00Z';
const tripId = 'progress_demo_3';
const place = (name: string, index: number, arrival: string) => ({
	name,
	lat: 53.32 + index * 0.003,
	lon: -6.25,
	stopId: `test_${index}`,
	tz: 'Europe/Dublin',
	arrival,
	departure: arrival,
	scheduledArrival: arrival,
	scheduledDeparture: arrival
});
const intermediateStops = Array.from({ length: 40 }, (_, i) =>
	place(
		`Platform ${i + 1}`,
		i + 1,
		new Date(Date.parse(startTime) + (i + 1) * 60_000).toISOString()
	)
);
const target = intermediateStops[28];
const atTarget = { lat: target.lat, lon: target.lon, observedAt: target.arrival };

type Position = { lat: number; lon: number; observedAt: string };

const stopName = (page: Page, name: string) => page.getByRole('button', { name, exact: true });
const stopRow = (page: Page, name: string) =>
	stopName(page, name).locator(
		'xpath=ancestor::div[contains(concat(" ", normalize-space(@class), " "), " relative ")][1]'
	);
const textColour = (page: Page, name: string) =>
	stopName(page, name).evaluate(colourAfterTransitions);

// Stops already passed are drawn in a muted colour, stops still to come are not.
async function expectPassedBefore(page: Page, passed: string[], upcoming: string[]) {
	const muted = await textColour(page, passed[0]);
	for (const name of passed) expect(await textColour(page, name)).toBe(muted);
	for (const name of upcoming) expect(await textColour(page, name)).not.toBe(muted);
}

async function expectNextStop(page: Page, name: string, icon: 'rss' | 'clock-3') {
	await expect(stopName(page, name)).toHaveAttribute('aria-current', 'step');
	await expect(stopRow(page, name).locator(`svg.lucide-${icon}`)).toBeVisible();
	await expect(stopName(page, name)).toHaveCSS('font-weight', '700');
	await expect(page.locator('[aria-current="step"]')).toHaveCount(1);
}

const tripResponse = (vehiclePosition?: Position) => ({
	startTime,
	endTime,
	duration: 2700,
	transfers: 0,
	legs: [
		{
			tripId,
			displayName: 'Red',
			mode: 'TRAM',
			from: place('Docks', 0, startTime),
			to: place('Terminus', 45, endTime),
			startTime,
			endTime,
			scheduledStartTime: startTime,
			scheduledEndTime: endTime,
			intermediateStops,
			duration: 2700,
			realTime: false,
			scheduled: true,
			legGeometry: { length: 0, points: '', precision: 6 },
			vehiclePosition
		}
	]
});

async function openTrip(page: Page, vehiclePosition?: Position) {
	await page.route('**/api/v6/trip?*', (route) =>
		route.fulfill({ json: tripResponse(vehiclePosition) })
	);
	await page.goto(`/?language=en&tripId=${tripId}`);
	await expect(page.getByRole('heading', { name: 'Journey Details' })).toBeVisible();
}

test.describe('trip progress', () => {
	test.use({ hasTouch: true, isMobile: true, viewport: { width: 390, height: 844 } });

	test('a confirmed nearby call can be revealed in a long collapsed trip', async ({ page }) => {
		await page.clock.setFixedTime(new Date('2026-12-10T09:30:00Z'));
		await openTrip(page, atTarget);
		const nearby = page.getByRole('button', { name: 'Near Platform 29', exact: true });
		await expect(nearby).toBeVisible();
		await expect(page.getByText(/Last seen 1 min\.? ago/)).toBeVisible();
		const stop = page.getByRole('button', { name: 'Platform 29', exact: true });
		await expect(stop).toBeHidden();

		const viewportScroll = await page.evaluate(() => window.scrollY);
		await nearby.tap();
		await expect(stop).toBeInViewport();
		const markedRow = page.locator(`[id="${await nearby.getAttribute('aria-controls')}"]`);
		await expect(markedRow).toBeFocused();
		await expect(markedRow.locator('svg.lucide-rss')).toBeVisible();
		expect(await page.evaluate(() => window.scrollY)).toBe(viewportScroll);
		await expectNextStop(page, 'Platform 29', 'rss');
		await expectPassedBefore(
			page,
			['Docks', 'Platform 1', 'Platform 28'],
			['Platform 30', 'Terminus']
		);
		await expect(page.getByText(/^Next stop/)).toHaveCount(0);
	});

	test('names and marks the next stop when a fresh GPS report lies between two stops', async ({
		page
	}) => {
		await page.clock.setFixedTime(new Date('2026-12-10T09:30:00Z'));
		await openTrip(page, {
			lat: (target.lat + intermediateStops[29].lat) / 2,
			lon: target.lon,
			observedAt: '2026-12-10T09:29:40Z'
		});
		await expect(page.getByText('Last seen just now')).toBeVisible();
		await expect(page.getByRole('button', { name: /^Near / })).toHaveCount(0);
		const next = page.getByRole('button', { name: 'Next stop · Platform 30', exact: true });
		await next.tap();
		await expect(stopName(page, 'Platform 30')).toBeInViewport();
		await expect(stopRow(page, 'Platform 30')).toBeFocused();
		await expectNextStop(page, 'Platform 30', 'rss');
		await expectPassedBefore(page, ['Docks', 'Platform 29'], ['Platform 31', 'Terminus']);
		await expect(page.getByText('Based on stop times')).toBeHidden();
	});

	test('shows a report delivered by a refresh at once, before the next clock tick', async ({
		page
	}) => {
		// A paused clock keeps the page's progress clock at its first reading.
		await page.clock.install({ time: new Date('2026-12-10T09:29:00Z') });
		await page.clock.pauseAt(new Date('2026-12-10T09:30:00Z'));
		await openTrip(page);
		await expect(page.getByText('Based on stop times')).toBeVisible();

		// Observed after that reading, and delivered by the next 10-second refresh.
		const report = { ...atTarget, observedAt: '2026-12-10T09:30:05Z' };
		await page.route('**/api/v6/trip?*', (route) => route.fulfill({ json: tripResponse(report) }));
		await Promise.all([
			page.waitForResponse((r) => new URL(r.url()).pathname === '/api/v6/trip'),
			page.clock.fastForward(10_000)
		]);
		await expect(page.getByText('Last seen just now')).toBeVisible();
		await expect(page.getByRole('button', { name: 'Near Platform 29', exact: true })).toBeVisible();
	});

	test('keeps the stop list where it was scrolled when a refresh arrives before the scroll has ended', async ({
		page
	}) => {
		await page.clock.install({ time: new Date('2026-12-10T09:29:00Z') });
		await page.clock.pauseAt(new Date('2026-12-10T09:30:00Z'));
		await openTrip(page, atTarget);
		await page.locator('summary').filter({ hasText: '40 intermediate stops' }).tap();
		await expect(stopName(page, 'Platform 40')).toBeAttached();

		// As in a browser without scrollend, or while a finger is still down, the
		// panel sees the scroll but never its end.
		await page.evaluate(() =>
			window.addEventListener('scrollend', (event) => event.stopPropagation(), true)
		);
		const panel = page.locator('div.overflow-auto', {
			has: page.getByRole('heading', { name: 'Journey Details' })
		});
		const scrolledTo = await panel.evaluate(
			(el) =>
				new Promise<number>((resolve) => {
					el.addEventListener('scroll', () => resolve(el.scrollTop), { once: true });
					el.scrollTop = 600;
				})
		);
		expect(scrolledTo).toBeGreaterThan(0);

		// The refresh button is disabled while a refresh runs; enabled again after
		// the response means the page has applied it.
		await Promise.all([
			page.waitForResponse((r) => new URL(r.url()).pathname === '/api/v6/trip'),
			page.clock.fastForward(10_000)
		]);
		await expect(page.getByRole('button', { name: 'Refresh journey' })).toBeEnabled();
		expect(await panel.evaluate((el) => el.scrollTop)).toBe(scrolledTo);
	});

	test('shows estimated progress only within the stop times of a trip without GPS', async ({
		page
	}) => {
		await page.clock.install({ time: new Date('2026-12-10T08:59:00Z') });
		await openTrip(page);
		await expect(page.getByText('Expected to start at 09:00')).toBeVisible();
		await page.clock.fastForward(2 * 60_000);
		await expect(page.getByText('Based on stop times')).toBeVisible();
		const estimated = page.getByRole('button', { name: /Estimated next stop .* Platform 2$/ });
		await estimated.tap();
		await expectNextStop(page, 'Platform 2', 'clock-3');
		await expectPassedBefore(page, ['Docks', 'Platform 1'], ['Platform 3', 'Terminus']);
		await expect(page.getByRole('button', { name: 'Vehicle position' })).toHaveCount(0);
		await page.clock.fastForward(44 * 60_000);
		await expect(page.getByText('The expected arrival time has passed')).toBeVisible();
		await expect(page.getByRole('button', { name: /Estimated next stop/ })).toHaveCount(0);
	});

	test('distinguishes a stale GPS call from the estimated next stop', async ({ page }) => {
		await page.clock.install({ time: new Date('2026-12-10T09:30:00Z') });
		await openTrip(page, atTarget);
		const oldCall = page.getByRole('button', { name: 'Near Platform 29', exact: true });
		await expect(oldCall).toBeVisible();
		await expect(page.getByText('Based on stop times')).toBeHidden();

		await page.clock.fastForward(2 * 60_000);
		await expect(page.getByText(/Stale GPS report .* 3 min/)).toBeVisible();
		await expect(page.getByText('Based on stop times')).toBeVisible();
		const estimatedCall = page.getByRole('button', { name: /Estimated next stop .* Platform 33/ });
		await expect(estimatedCall).toBeVisible();

		const oldRow = page.locator(`[id="${await oldCall.getAttribute('aria-controls')}"]`);
		const estimatedRow = page.locator(
			`[id="${await estimatedCall.getAttribute('aria-controls')}"]`
		);
		await estimatedCall.tap();
		await expect(estimatedRow).toBeFocused();
		await expect(estimatedRow.locator('svg.lucide-clock-3')).toBeVisible();
		await expect(oldRow.locator('svg.lucide-rss')).toBeVisible();
		await expectNextStop(page, 'Platform 33', 'clock-3');
		await expectPassedBefore(page, ['Platform 29', 'Platform 32'], ['Platform 34']);

		await page.clock.fastForward(13 * 60_000);
		await expect(page.getByText(/Stale GPS report .* 16 min/)).toBeVisible();
		await expect(page.getByText('Based on stop times')).toBeHidden();
		await expect(oldRow.locator('svg.lucide-rss')).toBeVisible();
	});
});
