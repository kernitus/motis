import { expect, it } from 'vitest';
import type { Location } from './Location';
import { isSamePlace } from './history';

const stop = (extra: { stopCode?: string; stopCodes?: string[]; exactStop?: boolean }) => ({
	label: 'Harbour Gate',
	match: {
		type: 'STOP' as const,
		id: 'test_harbour_gate',
		name: 'Harbour Gate',
		lat: 53.35,
		lon: -6.3,
		level: 0,
		areas: [],
		tokens: [],
		score: 1,
		...extra
	}
});

it('keeps a stop found by its name apart from its first pole found by its number', () => {
	const group: Location = stop({ stopCodes: ['7591', '7592'] });
	const pole: Location = stop({ stopCode: '7591', exactStop: true });
	expect(isSamePlace(group, pole)).toBe(false);
	expect(isSamePlace(pole, group)).toBe(false);
	expect(isSamePlace(group, stop({ stopCodes: ['7591', '7592'] }))).toBe(true);
	expect(isSamePlace(pole, stop({ stopCode: '7591', exactStop: true }))).toBe(true);
});
