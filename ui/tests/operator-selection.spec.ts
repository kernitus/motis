import { expect, test } from '@playwright/test';

test.use({ viewport: { width: 390, height: 844 } });

test('operator selection survives searching the list, paging and reloading the journey', async ({
	page
}) => {
	const from = { name: 'Museum', lat: 53.35, lon: -6.25, tz: 'Europe/Dublin' };
	const to = { name: 'Station', lat: 53.37, lon: -6.24, tz: 'Europe/Dublin' };
	const startTime = '2026-12-09T17:03:00Z';
	const endTime = '2026-12-09T17:23:00Z';
	const leg = { mode: 'BUS', from, to, startTime, endTime, displayName: '1', duration: 1200 };
	const regionalId = 'test_3%2Cregional';
	await page.route('**/api/v6/agencies?*', (route) =>
		route.fulfill({
			json: [
				{ id: 'test_1', name: 'Bús na Cathrach' },
				{ id: 'test_2', name: 'Go-Ahead Ireland' },
				{ id: regionalId, name: 'Go-Ahead Ireland' }
			]
		})
	);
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
	await filter.fill('bus na');
	await dialog.getByRole('checkbox', { name: 'Bús na Cathrach' }).check();
	await filter.fill('test_3');
	await expect(dialog.getByRole('checkbox')).toHaveCount(1);
	await regional.press('Space');
	for (const query of ['go ahead', 'goahead', 'Go-Ahead', 'Go‑Ahead']) {
		await filter.fill(query);
		await expect(dialog.getByRole('checkbox')).toHaveCount(2);
		await expect(
			dialog.getByRole('checkbox', { name: 'Go-Ahead Ireland test_2' })
		).not.toBeChecked();
		await expect(regional).toBeChecked();
	}
	await filter.clear();
	await expect(dialog.getByRole('checkbox', { name: 'Bús na Cathrach' })).toBeChecked();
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
	await expect(dialog.getByRole('checkbox', { name: 'Bús na Cathrach' })).toBeChecked();
	await expect(regional).toBeChecked();
	await dialog.getByRole('button', { name: 'Use all operators' }).click();
	await expect(operators).toContainText('All operators');

	const [unrestricted] = await Promise.all([
		nextPlanResponse(),
		dialog.getByRole('button', { name: 'Close', exact: true }).click()
	]);
	expect(planParams(unrestricted.url()).get('allowedAgencies')).toBeNull();
	await expect(page).not.toHaveURL(/[?&]allowedAgencies=/);
});
