import * as maplibregl from 'maplibre-gl';
import type { Match } from '@motis-project/motis-client';
import { lngLatToStr } from '$lib/lngLatToStr';

const COORD_LVL_REGEX = /^([+-]?\d+(\.\d+)?)\s*,\s*([+-]?\d+(\.\d+)?)\s*,\s*([+-]?\d+(\.\d+)?)$/;
const COORD_REGEX = /^([+-]?\d+(\.\d+)?)\s*,\s*([+-]?\d+(\.\d+)?)$/;

export type Location = {
	label: string;
	match?: Match;
};

export function toPlaceString(match: Match): string {
	if (match.type === 'STOP') {
		return match.id;
	}
	const pos = lngLatToStr(match);
	return match.level ? `${pos},${match.level}` : pos;
}

export const parseCoordinatesToLocation = (str?: string): Location | undefined => {
	if (!str) {
		return undefined;
	}
	const coordinateWithLevel = str.match(COORD_LVL_REGEX);
	if (coordinateWithLevel) {
		return posToLocation(
			[Number(coordinateWithLevel[3]), Number(coordinateWithLevel[1])],
			Number(coordinateWithLevel[5])
		);
	}

	const coordinate = str.match(COORD_REGEX);
	if (coordinate) {
		return posToLocation([Number(coordinate[3]), Number(coordinate[1])]);
	}

	return undefined;
};

export function posToLocation(pos: maplibregl.LngLatLike, level?: number): Location {
	const { lat, lng } = maplibregl.LngLat.convert(pos);
	const label = level == undefined ? `${lat},${lng}` : `${lat},${lng},${level}`;
	return {
		label,
		match: {
			lat,
			lon: lng,
			level,
			id: '',
			areas: [],
			type: 'PLACE',
			name: label,
			tokens: [],
			score: 0
		}
	};
}

export const parseLocation = (
	place?: string | null | undefined,
	name?: string | null | undefined,
	pos?: string | null | undefined,
	codes?: string | null | undefined
): Location => {
	if (!place || place.trim() === '') {
		return { label: name ?? '', match: undefined };
	}

	const coord = parseCoordinatesToLocation(place);
	if (coord) {
		if (name) {
			coord.label = name;
			coord.match!.name = name;
		}
		return coord;
	}
	return parseIDToLocation(place, name, pos, codes);
};

// A stop is identified by its ID alone, which says nothing about where it is.
// The position is carried as a separate parameter so that the map can show a
// marker for it without having to resolve the ID first.
export const parseIDToLocation = (
	place: string,
	name?: string | undefined | null,
	pos?: string | undefined | null,
	codes?: string | undefined | null
): Location => {
	const coord = parseCoordinatesToLocation(pos ?? undefined);
	const stopCodes = codes?.split(',').filter((c) => c.length) ?? [];
	return {
		label: name || '',
		match: {
			lat: coord?.match?.lat ?? 0.0,
			lon: coord?.match?.lon ?? 0.0,
			level: coord?.match?.level ?? 0.0,
			id: place,
			areas: [],
			type: 'STOP',
			name: name || '',
			tokens: [],
			score: 0,
			...(stopCodes.length === 1 ? { stopCode: stopCodes[0] } : {}),
			...(stopCodes.length > 1 ? { stopCodes } : {})
		}
	};
};

// The numbers of a stop for the URL, beside its name, so that a reload or a
// shared link shows them again. Several are separated by commas.
export const toCodeString = (l: Location | undefined): string | undefined => {
	if (l?.match?.type !== 'STOP') return undefined;
	return l.match.stopCode || (l.match.stopCodes?.length ? l.match.stopCodes.join(',') : undefined);
};
