import type { Location } from './Location';

/**
 * Keys for a list of places that never repeat, as a repeated key stops the
 * list from rendering. A place is keyed by its id and whether it is the exact
 * stop, since a stop found by its name and its pole found by its number can
 * share an id. A place without an id, or one whose key is already taken,
 * falls back to its position in the list.
 */
export const locationKeys = (items: Location[]): string[] => {
	const taken = new Set<string>();
	return items.map((item, i) => {
		const id = item.match?.id;
		const key = id ? `${id}|${item.match?.exactStop ? 'exact' : 'any'}` : undefined;
		if (!key || taken.has(key)) return `#${i}`;
		taken.add(key);
		return key;
	});
};
