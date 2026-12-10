import { expect, test, type Page } from '@playwright/test';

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

async function openTrip(page: Page, observed: boolean) {
	await page.route('**/api/v6/trip?*', (route) =>
		route.fulfill({
			json: {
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
						vehiclePosition: observed
							? { lat: target.lat, lon: target.lon, observedAt: target.arrival }
							: undefined
					}
				]
			}
		})
	);
	await page.goto(`/?language=en&tripId=${tripId}`);
	await expect(page.getByRole('heading', { name: 'Journey Details' })).toBeVisible();
}

test.describe('trip progress', () => {
	test.use({ hasTouch: true, isMobile: true, viewport: { width: 390, height: 844 } });

	test('a confirmed nearby call can be revealed in a long collapsed trip', async ({ page }) => {
		await page.clock.setFixedTime(new Date('2026-12-10T09:30:00Z'));
		await openTrip(page, true);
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
	});

	test('shows estimated progress only within the stop times of a trip without GPS', async ({
		page
	}) => {
		await page.clock.install({ time: new Date('2026-12-10T08:59:00Z') });
		await openTrip(page, false);
		await expect(page.getByText('Expected to start at 09:00')).toBeVisible();
		await page.clock.fastForward(2 * 60_000);
		await expect(page.getByText('Based on stop times')).toBeVisible();
		await expect(
			page.getByRole('button', { name: /Estimated next stop .* Platform 2/ })
		).toBeVisible();
		await expect(page.getByRole('button', { name: 'Vehicle position' })).toHaveCount(0);
		await page.clock.fastForward(44 * 60_000);
		await expect(page.getByText('The expected arrival time has passed')).toBeVisible();
		await expect(page.getByRole('button', { name: /Estimated next stop/ })).toHaveCount(0);
	});

	test('distinguishes a stale GPS call from the estimated next stop', async ({ page }) => {
		await page.clock.install({ time: new Date('2026-12-10T09:30:00Z') });
		await openTrip(page, true);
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

		await page.clock.fastForward(13 * 60_000);
		await expect(page.getByText(/Stale GPS report .* 16 min/)).toBeVisible();
		await expect(page.getByText('Based on stop times')).toBeHidden();
		await expect(oldRow.locator('svg.lucide-rss')).toBeVisible();
	});
});
