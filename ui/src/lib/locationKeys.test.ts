import { expect, it } from 'vitest';
import type { Location } from './Location';
import { locationKeys } from './locationKeys';

const place = (id: string, exactStop?: boolean): Location => ({
	label: 'Harbour Gate',
	match: {
		type: 'STOP',
		id,
		name: 'Harbour Gate',
		lat: 53.35,
		lon: -6.3,
		level: 0,
		areas: [],
		tokens: [],
		score: 1,
		...(exactStop ? { exactStop } : {})
	}
});

it('keys a stop found by its name apart from its pole found by its number', () => {
	const keys = locationKeys([place('test_gate'), place('test_gate', true)]);
	expect(new Set(keys).size).toBe(2);
});

it('never repeats a key, even for places with the same id or without one', () => {
	const keys = locationKeys([
		place('test_gate'),
		place('test_gate'),
		{ label: '53.35,-6.3' },
		place(''),
		place('test_cross')
	]);
	expect(new Set(keys).size).toBe(keys.length);
});
