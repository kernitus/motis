import { expect, test, type Locator } from '@playwright/test';
import type { TimestampReason } from '@motis-project/motis-client';

const tz = 'Europe/Dublin';
const at = (hhmm: string) => `2026-12-10T${hhmm}:00Z`;
const gate = { name: 'Harbour Gate', stopId: 'test_harbour_gate', tz, lat: 53.35, lon: -6.3 };
const cross = { name: 'Market Cross', stopId: 'test_market_cross', tz, lat: 53.35, lon: -6.24 };

// A bus timetabled for 10:00 that is expected at the given time.
const departure = (line: string, expected: string, reason?: TimestampReason) => ({
	tripId: `test_${line}`,
	displayName: line,
	routeShortName: line,
	headsign: 'Market Cross',
	mode: 'BUS',
	realTime: reason === undefined,
	pickupDropoffType: 'NORMAL',
	cancelled: false,
	tripCancelled: false,
	place: {
		...gate,
		departure: at(expected),
		scheduledDeparture: at('10:00'),
		departureTimestampReason: reason
	},
	tripTo: cross
});

// Whether the element is drawn higher than the text around it.
const raised = (el: Locator) =>
	el.evaluate((sup) => {
		const centre = (r: DOMRect) => (r.top + r.bottom) / 2;
		return centre(sup.getBoundingClientRect()) < centre(sup.parentElement!.getBoundingClientRect());
	});

test.use({ viewport: { width: 1440, height: 900 }, timezoneId: tz });

test('a live time that differs from the timetable strikes the timetable time through and raises its offset', async ({
	page
}) => {
	await page.clock.install({ time: new Date(at('09:30')) });
	await page.clock.pauseAt(new Date('2026-12-10T09:30:30Z'));
	await page.route('**/api/v1/map/initial', (route) =>
		route.fulfill({ json: { lat: 53.35, lon: -6.27, zoom: 14, serverConfig: {} } })
	);
	await page.route('**/tiles/**/*.mvt', (route) => route.fulfill({ body: Buffer.alloc(0) }));
	await page.route('**/api/v1/rentals**', (route) =>
		route.fulfill({
			json: { providerGroups: [], providers: [], stations: [], vehicles: [], zones: [] }
		})
	);
	await page.route('**/api/v6/stoptimes?*', (route) =>
		route.fulfill({
			json: {
				place: gate,
				previousPageCursor: '',
				nextPageCursor: '',
				stopTimes: [
					departure('L1', '09:59'),
					departure('L0', '10:00'),
					departure('L2', '10:00', 'INCONSISTENT_RT'),
					departure('L3', '10:00', 'NO_RT_DATA'),
					departure('L6', '10:06'),
					departure('L7', '10:07', 'INCONSISTENT_RT')
				]
			}
		})
	);
	await page.goto('/?language=en&stopId=test_harbour_gate');
	await expect(page.getByRole('heading', { name: 'Departures at Harbour Gate' })).toBeVisible();
	const row = (line: string) =>
		page
			.locator('div.grid.border-b')
			.filter({ has: page.getByRole('button', { name: line, exact: true }) });

	// On time: the timetable time stands as it is, with no offset.
	const onTime = row('L0');
	await expect(onTime).toContainText('10:00');
	await expect(onTime.locator('s')).toHaveCount(0);
	await expect(onTime.locator('sup')).toHaveCount(0);
	await expect(onTime.getByText('10:00')).toHaveCount(2);

	// Nothing confirms these as on time, so only the timetable time is shown.
	for (const line of ['L2', 'L3']) {
		await expect(row(line).getByText('10:00')).toHaveCount(1);
		await expect(row(line).locator('s, sup')).toHaveCount(0);
	}

	// Late and early: the timetable time is struck through and the offset sits
	// raised beside the live time, in the colour for its lateness, also where the
	// server moved the time itself. Assistive
	// technology reads which time was timetabled and how far off the live one is.
	for (const [line, live, offset, description, colour] of [
		['L6', '10:06', '+6', '+6 minutes', 'rgb(185, 28, 28)'],
		['L7', '10:07', '+7', '+7 minutes', 'rgb(185, 28, 28)'],
		['L1', '09:59', '−1', '-1 minute', 'rgb(21, 128, 61)']
	]) {
		const changed = row(line);
		const replaced = changed.locator('s');
		await expect(replaced).toHaveText('Scheduled 10:00');
		await expect(replaced).toHaveCSS('text-decoration-line', 'line-through');
		const sup = changed.locator('sup');
		await expect(sup).toHaveText(offset);
		await expect(sup).toHaveAttribute('aria-hidden', 'true');
		expect(await raised(sup)).toBe(true);
		await expect(sup.locator('..')).toHaveText(`${live}${offset} ${description}`);
		await expect(sup.locator('..')).toHaveCSS('color', colour);
	}
});

test('a journey shows its live times with raised offsets and no timetable time beside them', async ({
	page
}) => {
	await page.clock.install({ time: new Date(at('09:30')) });
	await page.clock.pauseAt(new Date('2026-12-10T09:30:30Z'));
	await page.route('**/api/v1/map/initial', (route) =>
		route.fulfill({ json: { lat: 53.35, lon: -6.27, zoom: 14, serverConfig: {} } })
	);
	await page.route('**/tiles/**/*.mvt', (route) => route.fulfill({ body: Buffer.alloc(0) }));
	await page.route('**/api/v1/rentals**', (route) =>
		route.fulfill({
			json: { providerGroups: [], providers: [], stations: [], vehicles: [], zones: [] }
		})
	);
	const leg = {
		tripId: 'test_L6',
		displayName: 'L6',
		headsign: 'Market Cross',
		mode: 'BUS',
		from: gate,
		to: cross,
		startTime: at('10:06'),
		endTime: at('10:25'),
		scheduledStartTime: at('10:00'),
		scheduledEndTime: at('10:20'),
		duration: 1140,
		scheduled: true,
		realTime: true,
		legGeometry: { length: 0, points: '', precision: 6 }
	};
	await page.route('**/api/v6/plan?*', (route) =>
		route.fulfill({
			json: {
				from: gate,
				to: cross,
				direct: [],
				itineraries: [
					{
						id: 'test_L6',
						legs: [leg],
						startTime: leg.startTime,
						endTime: leg.endTime,
						duration: 1140,
						transfers: 0
					}
				],
				previousPageCursor: '',
				nextPageCursor: ''
			}
		})
	);
	await page.goto(
		`/?language=en&fromPlace=${gate.lat},${gate.lon}&toPlace=${cross.lat},${cross.lon}`
	);
	const card = page.locator('button', { hasText: 'L6' });
	await expect(card.locator('sup')).toHaveText(['+6', '+5']);
	expect(await raised(card.locator('sup').first())).toBe(true);
	await expect(card.locator('s')).toHaveCount(0);
	await expect(card).not.toContainText('10:00');
	await expect(card).not.toContainText('10:20');
	await expect(card).toContainText('10:06+6 +6 minutes');
});
