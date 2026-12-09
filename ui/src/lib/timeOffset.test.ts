import { expect, it } from 'vitest';
import { formatOffset, minuteOffset, offsetStatus } from './timeOffset';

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
