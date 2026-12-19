import { describe, expect, it } from 'vitest';
import type { VehiclePosition } from '@motis-project/motis-client';
import { describeObservation } from './vehicleClock';

const report: VehiclePosition = {
	observedAt: '2026-12-10T09:00:00Z',
	lat: 53.35,
	lon: -6.25
};
const after = (seconds: number) => Date.parse(report.observedAt) + seconds * 1000;

describe('describeObservation', () => {
	it('says a report under a minute old was just seen', () => {
		expect(describeObservation(report, after(59))).toEqual({
			stale: false,
			label: 'Last seen just now'
		});
	});

	it('gives the age of a report from a minute old until it goes stale', () => {
		expect(describeObservation(report, after(60))).toEqual({
			stale: false,
			label: expect.stringMatching(/^Last seen 1 min\.? ago$/)
		});
		expect(describeObservation(report, after(179)).stale).toBe(false);
	});

	it('marks a report stale from three minutes old', () => {
		expect(describeObservation(report, after(180))).toEqual({
			stale: true,
			label: expect.stringMatching(/^Stale GPS report · 3 min\.? ago$/)
		});
	});
});
