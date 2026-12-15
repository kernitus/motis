import { expect, it, vi } from 'vitest';
import { formatTime, formatTimeZoneOffset, getTz, isSameDay } from './toDateTime';

it('formats both occurrences of a repeated hour with their own offset', () => {
	const summer = new Date('2026-10-25T00:30:00Z');
	const winter = new Date('2026-10-25T01:30:00Z');
	const dublin = 'Europe/Dublin';
	expect(formatTime(summer, dublin)).toBe('01:30');
	expect(formatTime(winter, dublin)).toBe('01:30');
	expect(formatTimeZoneOffset(summer, dublin)).toBe('GMT+1');
	expect(formatTimeZoneOffset(winter, dublin)).toBe(formatTimeZoneOffset(winter, 'UTC'));
});

it('uses the service zone to tell when the board crosses midnight', () => {
	const before = new Date('2026-07-06T22:30:00Z');
	const after = new Date('2026-07-06T23:30:00Z');
	expect(isSameDay(before, after, 'Europe/Dublin')).toBe(false);
	expect(isSameDay(before, after, 'UTC')).toBe(true);
	expect(formatTime(after, 'Europe/Dublin')).not.toBe(formatTime(after, 'UTC'));
});

it('uses the current device zone after it changes', () => {
	const date = new Date('2026-07-06T23:30:00Z');
	const earlier = new Date('2026-07-06T22:30:00Z');
	try {
		vi.stubEnv('TZ', 'UTC');
		expect(formatTime(date, undefined)).toBe(formatTime(date, 'UTC'));
		expect(isSameDay(earlier, date, undefined)).toBe(true);
		expect(getTz(date, 'Europe/Dublin')).toBe('GMT+1');

		vi.stubEnv('TZ', 'Europe/Dublin');
		expect(formatTime(date, undefined)).toBe(formatTime(date, 'Europe/Dublin'));
		expect(isSameDay(earlier, date, undefined)).toBe(false);
		expect(getTz(date, 'Europe/Dublin')).toBeUndefined();
		expect(getTz(date, 'UTC')).toBe(formatTimeZoneOffset(date, 'UTC'));
	} finally {
		vi.unstubAllEnvs();
	}
});

it('preserves invalid dates in time labels and day comparisons', () => {
	const invalid = new Date(NaN);
	expect(formatTime(invalid, 'Europe/Dublin')).toBe('Invalid Date');
	expect(isSameDay(invalid, new Date(NaN), 'Europe/Dublin')).toBe(true);
	expect(isSameDay(invalid, new Date(0), 'Europe/Dublin')).toBe(false);
});
