import { expect, test, type Page } from '@playwright/test';

test.use({ viewport: { width: 390, height: 844 } });

const regionalId = 'test_3%2Cregional';
const nearby = [
	{ id: 'test_1', name: 'Bús na Cathrach' },
	{ id: 'test_2', name: 'Go-Ahead Ireland' },
	{ id: regionalId, name: 'Go-Ahead Ireland' },
	{ id: 'test_4', name: 'Tramway' }
];
const connectingOperator = { id: 'other_1', name: 'Intercity Rail' };

async function mockOperatorLookup(page: Page, extras: typeof nearby = []) {
	const catalogue = [...nearby, connectingOperator, ...extras];
	await page.route('**/api/v6/agencies**', (route) => {
		const params = new URL(route.request().url()).searchParams;
		if (params.has('ids')) {
			const ids = params.get('ids')!.split(',');
			return route.fulfill({ json: catalogue.filter(({ id }) => ids.includes(id)) });
		}
		if (params.has('fromPlace') || params.has('toPlace')) {
			return route.fulfill({ json: nearby });
		}
		const query = params.get('q')?.toLowerCase();
		if (query) {
			const matches = catalogue.filter(({ name }) => name.toLowerCase().includes(query));
			return route.fulfill({
				json: matches.slice(0, Number(params.get('limit') ?? matches.length))
			});
		}
		throw new Error('The picker requested the entire catalogue');
	});
}

test('operator selection survives searching the list, paging and reloading the journey', async ({
	page
}) => {
	const from = { name: 'Museum', lat: 53.35, lon: -6.25, tz: 'Europe/Dublin' };
	const to = { name: 'Station', lat: 53.37, lon: -6.24, tz: 'Europe/Dublin' };
	const startTime = '2026-12-09T17:03:00Z';
	const endTime = '2026-12-09T17:23:00Z';
	const leg = { mode: 'BUS', from, to, startTime, endTime, displayName: '1', duration: 1200 };
	await mockOperatorLookup(page);
	await page.route('**/api/v6/plan?*', (route) =>
		route.fulfill({
			json: {
				from,
				to,
				direct: [],
				itineraries: [{ startTime, endTime, duration: 1200, transfers: 0, legs: [leg] }],
				nextPageCursor: 'another-page'
			}
		})
	);
	const nextPlanResponse = () =>
		page.waitForResponse((response) => new URL(response.url()).pathname === '/api/v6/plan');
	const planParams = (url: string) => new URL(url).searchParams;

	const [initial] = await Promise.all([
		nextPlanResponse(),
		page.goto(
			`/?language=en&fromPlace=${from.lat},${from.lon}&toPlace=${to.lat},${to.lon}&time=${startTime}`
		)
	]);
	expect(planParams(initial.url()).get('allowedAgencies')).toBeNull();

	await page.getByRole('button', { name: 'Options', exact: true }).click();
	const dialog = page.getByRole('dialog');
	const operators = dialog.getByRole('button', { name: /^Operators/ });
	await expect(operators).toContainText('All operators');
	await operators.press('Enter');
	const filter = dialog.getByRole('searchbox', { name: 'Find an operator' });
	const regional = dialog.getByRole('checkbox', { name: `Go-Ahead Ireland ${regionalId}` });
	const otherRegional = dialog.getByRole('checkbox', { name: 'Go-Ahead Ireland test_2' });
	const city = dialog.getByRole('checkbox', { name: 'Bús na Cathrach' });
	const selectAll = dialog.getByRole('button', { name: /^Select all\b/i });
	const deselectAll = dialog.getByRole('button', { name: /^Deselect all\b/i });
	await filter.fill('bus na');
	await city.check();
	await filter.fill('go ahead');
	await selectAll.click();
	await expect(otherRegional).toBeChecked();
	await expect(regional).toBeChecked();
	await deselectAll.click();
	await expect(otherRegional).not.toBeChecked();
	await expect(regional).not.toBeChecked();
	await filter.clear();
	await expect(city).toBeChecked();
	await expect(dialog.getByRole('checkbox', { name: 'Tramway' })).not.toBeChecked();
	await filter.fill('test_3');
	await expect(selectAll).toHaveText('Select all (1)');
	await regional.press('Space');
	for (const query of ['go ahead', 'goahead', 'Go-Ahead', 'Go‑Ahead']) {
		await filter.fill(query);
		await expect(selectAll).toHaveText('Select all (2)');
		await expect(otherRegional).not.toBeChecked();
		await expect(regional).toBeChecked();
	}
	await filter.clear();
	await expect(city).toBeChecked();
	await expect(regional).toBeChecked();

	const [filtered] = await Promise.all([
		nextPlanResponse(),
		dialog.getByRole('button', { name: 'Close', exact: true }).click()
	]);
	const selection = `test_1,${regionalId}`;
	expect(planParams(filtered.url()).get('allowedAgencies')).toBe(selection);
	await expect(page).toHaveURL(/[?&]allowedAgencies=test_1%2Ctest_3%252Cregional(?:&|$)/);

	const [more] = await Promise.all([
		nextPlanResponse(),
		page.getByRole('button', { name: 'later', exact: true }).click()
	]);
	expect(planParams(more.url()).get('pageCursor')).toBe('another-page');
	expect(planParams(more.url()).get('allowedAgencies')).toBe(selection);

	const [reloaded] = await Promise.all([nextPlanResponse(), page.reload()]);
	expect(planParams(reloaded.url()).get('allowedAgencies')).toBe(selection);
	await page.getByRole('button', { name: 'Options', exact: true }).click();
	await operators.click();
	await expect(city).toBeChecked();
	await expect(regional).toBeChecked();
	await deselectAll.click();
	await expect(operators).toContainText('No operators selected');
	await page.keyboard.press('Escape');
	await expect(dialog).toBeHidden();
	await page.getByRole('button', { name: 'Options', exact: true }).click();
	await operators.click();
	await expect(city).toBeChecked();
	await expect(regional).toBeChecked();
	await dialog.getByRole('button', { name: 'Remove operator filter' }).click();
	await expect(operators).toContainText('All operators');

	const [unrestricted] = await Promise.all([
		nextPlanResponse(),
		dialog.getByRole('button', { name: 'Close', exact: true }).click()
	]);
	expect(planParams(unrestricted.url()).get('allowedAgencies')).toBeNull();
	await expect(page).not.toHaveURL(/[?&]allowedAgencies=/);
});

test('finds a connecting operator outside the nearby list and preserves it when editing nearby choices', async ({
	page
}) => {
	await mockOperatorLookup(page);
	await page.goto('/?language=en&fromPlace=test_museum&fromName=Museum');
	await page.getByRole('button', { name: 'Options', exact: true }).click();
	const dialog = page.getByRole('dialog');
	const picker = dialog.getByRole('button', { name: /^Operators/ });
	const nearbyResponse = page.waitForResponse(
		(r) =>
			new URL(r.url()).searchParams.get('fromPlace') === 'test_museum' &&
			new URL(r.url()).pathname === '/api/v6/agencies'
	);
	await picker.click();
	await nearbyResponse;
	const local = dialog.getByRole('checkbox', { name: 'Tramway' });
	const rail = dialog.getByRole('checkbox', { name: connectingOperator.name });
	await expect(local).toBeVisible();
	await expect(rail).toHaveCount(0);
	await dialog.getByRole('button', { name: 'Search all operators' }).click();
	await dialog.getByRole('searchbox', { name: 'Find an operator' }).fill('Intercity');
	await rail.check();
	await dialog.getByRole('button', { name: 'Show nearby operators' }).click();
	await expect(dialog.getByRole('searchbox', { name: 'Find an operator' })).toHaveValue('');
	await dialog.getByRole('button', { name: 'Select all (4)', exact: true }).click();
	await expect(local).toBeChecked();
	await dialog.getByRole('button', { name: 'Deselect all (4)' }).click();
	await expect(local).not.toBeChecked();
	await expect(rail).toBeChecked();
	await dialog.getByRole('button', { name: 'Close', exact: true }).click();
	await page.getByRole('button', { name: 'Options', exact: true }).click();
	await expect(picker).toContainText(connectingOperator.name);
});

test('bounds worldwide results when searching before entering either end of the journey', async ({
	page
}) => {
	const lines = Array.from({ length: 60 }, (_v, i) => ({
		id: `test_line_${i}`,
		name: `Local Line ${i}`
	}));
	await mockOperatorLookup(page, lines);
	await page.goto('/?language=en');
	await page.getByRole('button', { name: 'Options', exact: true }).click();
	const dialog = page.getByRole('dialog');
	await dialog.getByRole('button', { name: /^Operators/ }).click();
	const filter = dialog.getByRole('searchbox', { name: 'Find an operator' });
	await filter.fill('Local Line');
	await expect(dialog.getByRole('checkbox')).toHaveCount(50);
	await expect(dialog.getByRole('button', { name: 'Select all (50)', exact: true })).toBeVisible();
	await filter.fill('Intercity');
	await expect(dialog.getByRole('checkbox', { name: connectingOperator.name })).toBeVisible();
	await expect(dialog.getByRole('checkbox')).toHaveCount(1);
});
