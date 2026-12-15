import { defineConfig, devices } from '@playwright/test';

const baseURL = 'http://127.0.0.1:4174';

export default defineConfig({
	testDir: '.',
	outputDir: '../test-results/bench',
	workers: 1,
	retries: 0,
	reporter: 'list',
	use: {
		baseURL,
		locale: 'en-GB',
		timezoneId: 'Europe/Dublin',
		contextOptions: { reducedMotion: 'reduce' },
		serviceWorkers: 'block',
		launchOptions: { args: ['--enable-unsafe-swiftshader'] }
	},
	projects: [
		{ name: 'desktop', use: { browserName: 'chromium', viewport: { width: 1440, height: 900 } } },
		{
			name: 'mobile',
			use: { ...devices['Pixel 7'], viewport: { width: 412, height: 900 } }
		}
	],
	webServer: {
		command: 'pnpm --dir .. preview --host 127.0.0.1 --port 4174 --strictPort',
		url: baseURL
	}
});
