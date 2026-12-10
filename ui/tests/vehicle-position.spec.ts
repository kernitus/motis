import { expect, test, type Page } from '@playwright/test';

const now = '2026-12-10T00:01:00Z';
const departure = '2026-12-10T00:05:00Z';
const predictedDeparture = '2026-12-10T00:09:00Z';
const arrival = '2026-12-10T00:30:00Z';
const observedAt = '2026-12-09T23:59:00Z';
const from = {
	name: 'Museum',
	stopId: 'test_museum',
	tz: 'Europe/Dublin',
	lat: 53.35,
	lon: -6.25,
	departure: predictedDeparture,
	scheduledDeparture: departure
};
const to = {
	name: 'Airport',
	stopId: 'test_airport',
	tz: 'Europe/Dublin',
	lat: 53.43,
	lon: -6.24,
	arrival,
	scheduledArrival: arrival
};
const position = {
	observedAt,
	lat: 53.35567,
	lon: -6.24567,
	stopName: 'Airport',
	status: 'IN_TRANSIT_TO',
	nearbyStopName: 'Market Street',
	nearbyStreetName: 'Museum Road'
};

async function openBoard(page: Page) {
	const predicted = {
		tripId: 'prediction-only',
		mode: 'BUS',
		displayName: '17',
		realTime: true,
		place: from,
		tripTo: to
	};
	await page.route('**/api/v6/stoptimes?*', (route) =>
		route.fulfill({
			json: {
				place: from,
				previousPageCursor: '',
				nextPageCursor: '',
				stopTimes: [
					{ ...predicted, tripId: 'tracked', displayName: '16', vehiclePosition: position },
					predicted,
					{
						...predicted,
						tripId: 'scheduled-but-tracked',
						displayName: '18',
						realTime: false,
						place: { ...from, departure },
						vehiclePosition: { ...position, nearbyStopName: undefined }
					},
					{
						...predicted,
						tripId: 'coordinates-only',
						displayName: '20',
						vehiclePosition: { ...position, nearbyStopName: undefined, nearbyStreetName: undefined }
					},
					{
						...predicted,
						tripId: 'future-observation',
						displayName: '19',
						vehiclePosition: { ...position, observedAt: arrival }
					}
				]
			}
		})
	);
	await page.goto('/?language=en&stopId=test_museum&time=' + now);
	await expect(page.getByRole('heading', { name: 'Departures at Museum' })).toBeVisible();
}

test('shows the age and place of an observation on hover and keyboard focus', async ({ page }) => {
	await page.clock.install({ time: new Date(now) });
	await openBoard(page);
	const icons = page.getByRole('button', { name: 'Vehicle position' });
	await expect(icons).toHaveCount(3);
	const tracked = icons.first();
	const street = icons.nth(1);
	await expect(tracked.locator('..')).toContainText(/(?:00|24):05/);
	await tracked.hover();
	const tooltip = page.getByRole('tooltip');
	await expect(tooltip).toContainText(/Last seen 2 min\.? ago/);
	await expect(tooltip).toContainText('Near Market Street');
	await expect(tooltip).not.toContainText('Museum Road');
	await expect(tooltip).toContainText('23:59');
	await expect(tooltip).not.toContainText('Airport');
	await tooltip.hover();
	await expect(tooltip).toBeVisible();
	await page.keyboard.press('Escape');
	await expect(tooltip).toBeHidden();

	await page.keyboard.press('Tab');
	await street.focus();
	await expect(street).toBeFocused();
	await expect(tooltip).toContainText('Near Museum Road');
	await expect(tooltip).not.toContainText('Airport');
	await icons.last().focus();
	await expect(tooltip).toContainText('53.35567, -6.24567');
	await expect(tooltip).not.toContainText('Airport');

	const icon = icons.last().locator('svg');
	const initialColour = await icon.evaluate((element) => getComputedStyle(element).stroke);
	await page.clock.fastForward(60_000);
	const stale = page.getByRole('button', { name: 'Stale GPS report' }).last();
	await expect(stale).toBeFocused();
	await expect(tooltip).toContainText(/Stale GPS report · 3 min\.? ago/);
	expect(
		await stale.locator('svg').evaluate((element) => getComputedStyle(element).stroke)
	).not.toBe(initialColour);
});

test.describe('touch', () => {
	test.use({ hasTouch: true, isMobile: true, viewport: { width: 390, height: 844 } });

	test('tapping the position toggles it without opening the journey', async ({ page }) => {
		await page.clock.setFixedTime(new Date('2026-12-10T00:07:00Z'));
		await openBoard(page);
		const tracked = page.getByRole('button', { name: 'Stale GPS report' }).first();
		const tooltip = page.getByRole('tooltip');
		await tracked.tap();
		await expect(tooltip).toContainText(/Stale GPS report · 8 min\.? ago/);
		await expect(tooltip).toContainText('Near Market Street');
		await expect(page.getByRole('heading', { name: 'Departures at Museum' })).toBeVisible();
		await tracked.tap();
		await expect(tooltip).toBeHidden();

		await page.route('**/api/v6/trip?*', (route) =>
			route.fulfill({
				json: {
					startTime: predictedDeparture,
					endTime: arrival,
					duration: 1260,
					transfers: 0,
					legs: [
						{
							tripId: 'tracked',
							displayName: '16',
							mode: 'BUS',
							from,
							to,
							startTime: predictedDeparture,
							endTime: arrival,
							scheduledStartTime: departure,
							scheduledEndTime: arrival,
							duration: 1260,
							realTime: true,
							vehiclePosition: position
						}
					]
				}
			})
		);
		await page.getByRole('button', { name: '16', exact: true }).tap();
		await expect(page.getByRole('heading', { name: 'Journey Details' })).toBeVisible();
		const summary = page.getByText('Near Market Street', { exact: true }).locator('../..');
		await expect(summary).toContainText(/Stale GPS report · 8 min\.? ago/);
		const journeyPosition = summary.getByRole('button', { name: 'Stale GPS report' });
		await journeyPosition.tap();
		await expect(tooltip).toContainText('Near Market Street');
		await page.getByRole('heading', { name: 'Journey Details' }).tap();
		await expect(tooltip).toBeHidden();
	});
});
