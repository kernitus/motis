import { expect, test, type Locator, type Page } from '@playwright/test';
import type { Itinerary, Leg, Place, VehiclePosition } from '@motis-project/motis-client';

const now = '2026-12-10T00:01:00Z';
const tz = 'Europe/Dublin';
const time = (hhmm: string, delay = 0) =>
	new Date(Date.parse(`2026-12-10T${hhmm}:00Z`) + delay * 60_000).toISOString();
const place = (name: string, lat: number): Place => ({
	name,
	stopId: `test_${name.toLowerCase()}`,
	tz,
	lat,
	lon: -6.25
});
const museum = place('Museum', 53.35);
const market = place('Market', 53.37);
const harbour = place('Harbour', 53.39);
const college = place('College', 53.41);
const station = place('Station', 53.43);
const airport = place('Airport', 53.45);

const tracked: VehiclePosition = {
	observedAt: '2026-12-09T23:59:00Z',
	lat: 53.345,
	lon: -6.25,
	stopName: 'Museum',
	status: 'IN_TRANSIT_TO',
	nearbyStopName: 'Museum Road'
};

// A bus leg whose real-time times are `delay` minutes after its timetable.
function bus(
	displayName: string,
	from: Place,
	to: Place,
	start: string,
	end: string,
	delay: number,
	vehiclePosition?: VehiclePosition
): Leg {
	return {
		tripId: `test_${displayName}`,
		displayName,
		headsign: to.name,
		mode: 'BUS',
		from,
		to,
		startTime: time(start, delay),
		endTime: time(end, delay),
		scheduledStartTime: time(start),
		scheduledEndTime: time(end),
		duration: (Date.parse(time(end)) - Date.parse(time(start))) / 1000,
		scheduled: true,
		realTime: true,
		legGeometry: { length: 0, points: '', precision: 6 },
		vehiclePosition
	};
}

// Bus 52 is tracked and late, bus 16 is late without a tracked vehicle, bus 17
// is early and bus 19 is on time. The server moved bus 25 four minutes later itself
// and marks its times as inconsistent; journeys are planned with them all the same.
const legs = [
	bus('52', museum, market, '00:05', '00:20', 22, tracked),
	bus('16', market, harbour, '00:55', '01:10', 7),
	bus('17', harbour, college, '01:20', '01:30', -2),
	bus('19', college, station, '01:35', '01:45', 0),
	bus(
		'25',
		{ ...station, departureTimestampReason: 'INCONSISTENT_RT' },
		{ ...airport, arrivalTimestampReason: 'INCONSISTENT_RT' },
		'01:50',
		'02:05',
		4
	)
];
const journey = (id: string, legs: Leg[]): Itinerary => ({
	id,
	legs,
	startTime: legs[0].startTime,
	endTime: legs.at(-1)!.endTime,
	duration: (Date.parse(legs.at(-1)!.endTime) - Date.parse(legs[0].startTime)) / 1000,
	transfers: legs.length - 1
});
const itinerary = journey('test_delays', legs);
// Longer route names wrap the badges of this journey onto a second row on a phone,
// with every leg tracked and late. The offset sits below the descenders of Galway.
const wrapping = journey('test_wrapping', [
	bus('Galway', museum, market, '00:10', '00:20', 12, tracked),
	bus('DART', market, harbour, '00:55', '01:10', 3, tracked),
	bus('41X', harbour, college, '01:20', '01:30', 1, tracked),
	bus('C1', college, station, '01:35', '01:45', 118, tracked),
	bus('7A', station, airport, '01:50', '02:05', 5, tracked)
]);

// Opens the search results with the clock held at `now`, so that the vehicle
// report has a known age.
async function search(page: Page) {
	await page.clock.install({ time: new Date(Date.parse(now) - 1_000) });
	await page.clock.pauseAt(new Date(now));
	await page.route('**/api/v1/map/initial', (route) =>
		route.fulfill({ json: { lat: 53.39, lon: -6.25, zoom: 11, serverConfig: {} } })
	);
	await page.route('**/tiles/**/*.mvt', (route) => route.fulfill({ body: Buffer.alloc(0) }));
	await page.route('**/api/v6/plan?*', (route) =>
		route.fulfill({
			json: {
				from: museum,
				to: airport,
				direct: [],
				itineraries: [itinerary, wrapping],
				previousPageCursor: '',
				nextPageCursor: ''
			}
		})
	);
	await page.goto(
		`/?language=en&time=${now}&fromPlace=${museum.lat},${museum.lon}&toPlace=${airport.lat},${airport.lon}`
	);
	await expect(chip(page, '25')).toBeVisible();
	await expect(chip(page, '7A')).toBeVisible();
}

// A leg chip shows the route name and, when the leg runs early or late, its offset.
const chip = (page: Page, name: string) =>
	page.locator('div').filter({
		hasText: new RegExp(`^\\s*${name}\\s*([+−]\\d+)?\\s*$`),
		hasNot: page.locator('div')
	});
const delay = (scope: Locator) => scope.getByRole('img', { name: / (late|early) at / });
const marker = (scope: Locator) => scope.getByRole('img', { name: /^Last seen/ });

const overlaps = (a: DOMRect | null, b: DOMRect | null) =>
	!!a &&
	!!b &&
	a.x < b.x + b.width &&
	b.x < a.x + a.width &&
	a.y < b.y + b.height &&
	b.y < a.y + a.height;

test.use({ timezoneId: tz });

for (const viewport of [
	{ width: 1440, height: 900 },
	{ width: 390, height: 844 }
]) {
	test(`shows each leg's offset where it is boarded at ${viewport.width} px`, async ({ page }) => {
		await page.setViewportSize(viewport);
		await search(page);

		const live = chip(page, '52');
		await expect(marker(live)).toHaveAccessibleName(/^Last seen 2 min\.? ago$/);
		await expect(delay(live)).toHaveText('+22');
		await expect(delay(live)).toHaveAccessibleName('22 minutes late at Museum');
		await expect(delay(live)).toHaveAttribute('title', '22 minutes late at Museum');

		const untracked = chip(page, '16');
		await expect(marker(untracked)).toHaveCount(0);
		await expect(delay(untracked)).toHaveText('+7');
		await expect(delay(untracked)).toHaveAccessibleName('7 minutes late at Market');

		await expect(delay(chip(page, '17'))).toHaveText('−2');
		await expect(delay(chip(page, '17'))).toHaveAccessibleName('2 minutes early at Harbour');

		await expect(delay(chip(page, '19'))).toHaveCount(0);

		const moved = chip(page, '25');
		await expect(delay(moved)).toHaveText('+4');
		await expect(delay(moved)).toHaveAccessibleName('4 minutes late at Station');

		// The result read as a button names each offset after its leg.
		await expect(
			page.getByRole('button', {
				name: /52 Last seen 2 min\.? ago 22 minutes late at Museum 16 7 minutes late at Market 17 2 minutes early at Harbour 19 25 4 minutes late at Station/
			})
		).toBeVisible();

		// Every offset clears the live marker of its own leg, and of any badge on the
		// row below, wherever the badges wrap.
		const box = (scope: Locator) =>
			scope.evaluateAll((elements) => elements.map((e) => e.getBoundingClientRect().toJSON()));
		const offsets: DOMRect[] = await box(page.getByRole('img', { name: / (late|early) at / }));
		const markers: DOMRect[] = await box(page.getByRole('img', { name: /^Last seen/ }));
		expect(offsets).toHaveLength(9);
		expect(markers).toHaveLength(6);
		for (const offset of offsets) {
			for (const live of markers) {
				expect(overlaps(offset, live)).toBe(false);
				if (live.top > offset.top) expect(offset.bottom).toBeLessThanOrEqual(live.top);
			}
		}
	});
}
