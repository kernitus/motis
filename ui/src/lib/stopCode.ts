import type { ExpressionSpecification } from 'maplibre-gl';

const escapeRegExp = (s: string) => s.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');

/**
 * The stop number (GTFS stop_code, the number on the stop's pole) to show
 * beside `name`: none when the stop has none, or when the name already
 * contains it as a word of its own.
 */
export function shownStopCode(
	code: string | undefined | null,
	name: string | undefined | null
): string | undefined {
	const trimmed = code?.trim();
	if (!trimmed) return undefined;
	// Most map labels omit the number. Avoid compiling a Unicode expression
	// for each distinct numeric code when it cannot match.
	if (!name || (/^\d+$/.test(trimmed) && !name.includes(trimmed))) return trimmed;
	const inName = new RegExp(`(^|[^\\p{L}\\p{N}])${escapeRegExp(trimmed)}($|[^\\p{L}\\p{N}])`, 'iu');
	return inName.test(name) ? undefined : trimmed;
}

/**
 * The numbers of a stop that groups several poles to show beside `name`,
 * leaving out any the name already contains.
 */
export function shownStopCodes(
	codes: string[] | undefined | null,
	name: string | undefined | null
): string[] {
	return [
		...new Set(
			(codes ?? []).map((code) => shownStopCode(code, name)).filter((c): c is string => !!c)
		)
	];
}

/** Up to `max` numbers, then how many more there are, as in `17 · 48 · 52 +2`. */
export const compactStopCodes = (codes: string[], max = 3): string =>
	codes.slice(0, max).join(' · ') + (codes.length > max ? ` +${codes.length - max}` : '');

/**
 * A map label of the feature property `label`, followed by the stop number in
 * the feature property `stopCode`, if any, smaller and in `codeColour`. The
 * property holds what shownStopCode returned for the stop's name, and is left
 * out of the properties when that is nothing.
 */
export const stopLabelExpression = (codeColour: string): ExpressionSpecification => [
	'case',
	['has', 'stopCode'],
	[
		'format',
		['get', 'label'],
		{},
		'  ',
		{},
		['get', 'stopCode'],
		{ 'font-scale': 0.85, 'text-color': codeColour }
	],
	['get', 'label']
];
