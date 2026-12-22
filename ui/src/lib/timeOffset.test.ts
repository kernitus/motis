import { expect, it } from 'vitest';
import { formatOffset, isRealtime, minuteOffset, offsetStatus } from './timeOffset';

it.each([
	['2026-01-01T23:56:59Z', '−2', 'early'],
	['2026-01-01T23:58:01Z', '', 'onTime'],
	['2026-01-01T23:59:00Z', '+1', 'minorDelay'],
	['2026-01-02T00:02:59Z', '+4', 'minorDelay'],
	['2026-01-02T00:03:00Z', '+5', 'late']
])('uses the displayed minutes for the label and status at %s', (estimate, label, status) => {
	const scheduled = Date.parse('2026-01-01T23:58:30Z');
	const minutes = minuteOffset(Date.parse(estimate), scheduled);

	expect(formatOffset(minutes)).toBe(label);
	expect(offsetStatus(minutes)).toBe(status);
});

it.each([
	['2026-01-01T23:58:00Z', 'the timetable time', false],
	['2026-01-01T23:58:40Z', 'the same minute', false],
	['2026-01-01T23:59:00Z', 'a minute later', true],
	['2026-01-01T23:57:59Z', 'a minute earlier', true],
	['2026-01-02T00:21:00Z', 'the next day', true],
	['2026-01-02T01:58:00+02:00', 'the timetable time in another time zone', false],
	[undefined, 'missing', false]
])('shows an inconsistent time of %s as live only when it differs: %s', (time, _, live) => {
	for (const hasRealtime of [true, false]) {
		expect(isRealtime('INCONSISTENT_RT', hasRealtime, time, '2026-01-01T23:58:00Z')).toBe(live);
	}
});

it('shows reported times as live whether or not they differ, and unreported ones never', () => {
	const scheduled = '2026-01-01T10:00:00Z';
	for (const time of [scheduled, '2026-01-01T10:04:00Z']) {
		for (const reason of ['OBSERVED', 'PROPAGATED', 'PREDICTED'] as const) {
			expect(isRealtime(reason, false, time, scheduled)).toBe(true);
		}
		expect(isRealtime('NO_RT_DATA', true, time, scheduled)).toBe(false);
		expect(isRealtime(undefined, true, time, scheduled)).toBe(true);
		expect(isRealtime(undefined, false, time, scheduled)).toBe(false);
	}
});
