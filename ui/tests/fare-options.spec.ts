import { expect, test } from '@playwright/test';
import type { FareProduct, Itinerary, Leg, Place } from '@motis-project/motis-client';

const time = (minute: number) => `2026-12-10T09:${String(minute).padStart(2, '0')}:00Z`;
const makePlace = (name: string, index: number): Place => ({
	name,
	lat: 53.35,
	lon: -6.31 + index * 0.01,
	stopId: `test_${index}`,
	tz: 'Europe/Dublin'
});

const places = [
	makePlace('Canal Square', 0),
	makePlace('Market Gate', 1),
	makePlace('Library', 2),
	makePlace('Harbour Bridge', 3),
	makePlace('Station', 4)
];

function leg(
	index: number,
	mode: Leg['mode'],
	fareTransferIndex: number,
	effectiveFareLegIndex: number
): Leg {
	return {
		from: places[index],
		to: places[index + 1],
		mode,
		tripId: `trip_${index}`,
		displayName: `Line ${index + 1}`,
		duration: 420,
		startTime: time(index * 10),
		endTime: time(index * 10 + 7),
		scheduledStartTime: time(index * 10),
		scheduledEndTime: time(index * 10 + 7),
		scheduled: true,
		realTime: false,
		legGeometry: { length: 0, points: '', precision: 6 },
		fareTransferIndex,
		effectiveFareLegIndex
	};
}

const product = (rider: string, amount: number): FareProduct => ({
	name: 'City 90-minute fare',
	amount,
	currency: 'EUR',
	media: { fareMediaName: 'City travel card', fareMediaType: 'TRANSIT_CARD' },
	riderCategory: { riderCategoryName: rider, isDefaultFareCategory: rider === 'Adult' }
});
const cityFares = [
	product('Young Adult or Student', 1),
	product('Adult', 2),
	product('Child', 0.65),
	product('Young child with concession card', 0)
];
const cashFare: FareProduct = {
	name: 'Cash single',
	amount: 2.6,
	currency: 'EUR',
	media: { fareMediaName: 'Paper ticket', fareMediaType: 'PAPER_TICKET' }
};

test('shows the default fare, rider options, included transfers and unpriced legs', async ({
	page
}) => {
	const itinerary: Itinerary = {
		id: 'test_fares',
		startTime: time(0),
		endTime: time(37),
		duration: 2220,
		transfers: 3,
		legs: [
			leg(0, 'BUS', 0, 0),
			leg(1, 'TRAM', 0, 1),
			{ ...leg(2, 'BUS', 1, 0), agencyFareUrl: 'https://example.test/tickets' },
			leg(3, 'BUS', 1, 0)
		],
		fareTransfers: [
			{ rule: 'A_AB', effectiveFareLegProducts: [[cityFares], [cityFares]] },
			{ effectiveFareLegProducts: [[]] }
		]
	};

	await page.route('**/api/v6/refresh-itinerary?*', (route) => route.fulfill({ json: itinerary }));
	await page.goto('/?language=en&itineraryId=test_fares&withFares=true');
	await expect(page.getByRole('heading', { name: 'Journey Details' })).toBeVisible();

	const productSummary = page.locator('summary').filter({ hasText: 'City 90-minute fare' });
	await expect(productSummary).toContainText('Adult · City travel card');
	await expect(productSummary).toContainText('€2.00');
	const options = page.getByRole('group', { name: 'Ticket Options' });
	await expect(options).toBeHidden();
	await productSummary.press('Enter');
	await expect(options).toBeVisible();
	await expect(options.getByText('City 90-minute fare', { exact: true })).toHaveCount(0);
	await expect(options.getByText('€1.00')).toBeVisible();
	await expect(options.getByText('€0.65')).toBeVisible();
	await expect(options.getByText('€0.00')).toBeVisible();
	await expect(page.getByText('Included in ticket', { exact: true })).toHaveCount(1);
	await expect(page.getByText('Fare unavailable for this leg', { exact: true })).toHaveCount(2);
	await expect(page.getByRole('link', { name: 'Tickets', exact: true })).toHaveAttribute(
		'href',
		'https://example.test/tickets'
	);
});

test('presents the transfer product once when it pays for both legs', async ({ page }) => {
	const itinerary: Itinerary = {
		id: 'test_paid_transfer',
		startTime: time(0),
		endTime: time(27),
		duration: 1620,
		transfers: 2,
		legs: [leg(0, 'BUS', 0, 0), leg(1, 'BUS', 1, 0), leg(2, 'TRAM', 1, 1)],
		fareTransfers: [
			{ effectiveFareLegProducts: [[cityFares, [cashFare]]] },
			{
				rule: 'AB',
				transferProducts: [cashFare],
				effectiveFareLegProducts: [[cityFares], [cityFares]]
			}
		]
	};

	await page.route('**/api/v6/refresh-itinerary?*', (route) => route.fulfill({ json: itinerary }));
	await page.goto('/?language=en&itineraryId=test_paid_transfer&withFares=true');
	await expect(page.getByRole('heading', { name: 'Journey Details' })).toBeVisible();
	await expect(
		page.getByText('Cash single', { exact: true }).filter({ visible: true })
	).toHaveCount(1);
	await expect(page.getByText('Included in ticket', { exact: true })).toHaveCount(1);
	await expect(page.getByText('City 90-minute fare', { exact: true })).toHaveCount(1);

	await page.locator('summary').filter({ hasText: 'City 90-minute fare' }).click();
	const options = page.getByRole('group', { name: 'Ticket Options' });
	await expect(options.getByText('Cash single', { exact: true })).toBeVisible();
	await expect(options.getByText('Paper ticket', { exact: true })).toBeVisible();
	await expect(options.getByText('€2.60', { exact: true })).toBeVisible();
});
