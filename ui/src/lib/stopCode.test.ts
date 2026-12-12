import { expect, it } from 'vitest';
import { compactStopCodes, shownStopCode, shownStopCodes } from './stopCode';

it('shows a stop number unless there is none or the name already carries it', () => {
	expect(shownStopCode(undefined, 'Harbour Gate')).toBeUndefined();
	expect(shownStopCode(' ', 'Harbour Gate')).toBeUndefined();
	expect(shownStopCode(' 7591 ', 'Harbour Gate')).toBe('7591');
	expect(shownStopCode('7591', undefined)).toBe('7591');
	expect(shownStopCode('7591', 'Harbour Gate, stop 7591')).toBeUndefined();
	expect(shownStopCode('7591', '7591 Harbour Gate')).toBeUndefined();
	expect(shownStopCode('B', 'Harbour Gate (stop b)')).toBeUndefined();
	// Part of a longer number or word is not the stop number.
	expect(shownStopCode('7591', 'Harbour Gate 17591')).toBe('7591');
	expect(shownStopCode('B', 'Bridge Street')).toBe('B');
	expect(shownStopCode('1+2', 'Gate 1+2')).toBeUndefined();
});

it('shows the numbers of a grouped stop compactly, beyond three as a count', () => {
	expect(shownStopCodes(['17', ' 48 ', '', '17'], 'Harbour Gate')).toEqual(['17', '48']);
	expect(shownStopCodes(['17', '48'], 'Harbour Gate 17')).toEqual(['48']);
	expect(shownStopCodes(undefined, 'Harbour Gate')).toEqual([]);
	expect(compactStopCodes(['17', '48'])).toBe('17 · 48');
	expect(compactStopCodes(['17', '48', '52'])).toBe('17 · 48 · 52');
	expect(compactStopCodes(['17', '48', '52', '60', '61'])).toBe('17 · 48 · 52 +2');
});
