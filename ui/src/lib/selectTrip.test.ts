import { expect, it } from 'vitest';
import type { Itinerary, Leg } from '@motis-project/motis-client';
import { selectTrip } from './preprocessItinerary';

const harbour = { name: 'Harbour', lat: 53.1, lon: -6.1 };
const market = { name: 'Market', lat: 53.2, lon: -6.2 };
const outward: Leg = {
	mode: 'BUS',
	tripId: 'outward',
	from: harbour,
	to: market,
	startTime: '2026-01-05T08:00:00Z',
	scheduledStartTime: '2026-01-05T08:00:00Z',
	endTime: '2026-01-05T08:20:00Z',
	scheduledEndTime: '2026-01-05T08:20:00Z',
	duration: 1200,
	scheduled: true,
	realTime: false,
	legGeometry: { points: '', length: 0, precision: 6 }
};
const returning: Leg = {
	...outward,
	tripId: 'return',
	from: market,
	to: harbour,
	startTime: '2026-01-05T08:30:00Z',
	scheduledStartTime: '2026-01-05T08:30:00Z',
	endTime: '2026-01-05T08:52:00Z',
	scheduledEndTime: '2026-01-05T08:50:00Z',
	duration: 1320,
	realTime: true,
	interlineWithPreviousLeg: true
};
const block: Itinerary = {
	id: 'block',
	startTime: outward.startTime,
	endTime: returning.endTime,
	duration: 3120,
	transfers: 0,
	legs: [outward, returning]
};

it('shows only the requested departure and uses its live times for the itinerary', () => {
	expect(selectTrip(block, 'return')).toEqual({
		...block,
		startTime: returning.startTime,
		duration: returning.duration,
		legs: [{ ...returning, interlineWithPreviousLeg: false }]
	});
	expect(selectTrip(block, 'outward')?.endTime).toBe(outward.endTime);
});

it('accepts a single resolved trip with a canonical ID and rejects an ambiguous block', () => {
	expect(selectTrip({ ...block, legs: [returning] }, 'alias')?.legs[0].tripId).toBe('return');
	expect(selectTrip(block, 'alias')).toBeUndefined();
});
