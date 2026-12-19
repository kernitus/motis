import { expect, test, type Locator } from '@playwright/test';

test.use({
	viewport: { width: 412, height: 900 },
	// A touch screen, whose coarse pointer puts the control over the field.
	hasTouch: true,
	timezoneId: 'Europe/Dublin',
	contextOptions: { reducedMotion: 'reduce' }
});

const sameRow = async (a: Locator, b: Locator) => {
	const [boxA, boxB] = [(await a.boundingBox())!, (await b.boundingBox())!];
	return boxA.y < boxB.y + boxB.height && boxB.y < boxA.y + boxA.height;
};

for (const tab of ['Connections', 'Departures']) {
	test(`on a phone the ${tab.toLowerCase()} time field keeps the departure and arrival switch on its row, with or without a chosen time`, async ({
		page
	}) => {
		await page.clock.install({ time: new Date('2026-12-10T09:50:00Z') });
		await page.clock.pauseAt(new Date('2026-12-10T09:50:30Z'));
		await page.route('**/api/v1/map/initial', (route) =>
			route.fulfill({ json: { lat: 53.35, lon: -6.27, zoom: 14, serverConfig: {} } })
		);
		await page.route('**/tiles/**/*.mvt', (route) => route.fulfill({ body: Buffer.alloc(0) }));
		await page.goto('/?language=en');
		await page.getByRole('tab', { name: tab }).click();
		const panel = page.getByRole('tabpanel');
		const field = panel.locator('input[type="datetime-local"]');
		const departure = panel.getByText('Departure', { exact: true });
		const useNow = panel.getByRole('button', { name: 'Use the current time' });

		await expect(useNow).toBeHidden();
		expect(await sameRow(field, departure)).toBe(true);
		const fieldBox = await field.boundingBox();

		await field.fill('2026-12-10T15:00');
		await expect(useNow).toBeVisible();
		expect(await sameRow(field, departure)).toBe(true);
		expect(await field.boundingBox()).toEqual(fieldBox);
	});
}
