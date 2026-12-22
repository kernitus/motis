import { language } from './i18n/translation';

function dateTimeFormatter(locale: string, options: Intl.DateTimeFormatOptions) {
	const byZone = new Map<string, Intl.DateTimeFormat>();
	return (timeZone: string | undefined) => {
		// A formatter without an explicit zone captures the device's current zone.
		if (timeZone === undefined) return new Intl.DateTimeFormat(locale, options);
		const cached = byZone.get(timeZone);
		if (cached) return cached;

		const formatter = new Intl.DateTimeFormat(locale, { ...options, timeZone });
		if (byZone.size >= 16) byZone.delete(byZone.keys().next().value!);
		byZone.set(timeZone, formatter);
		return formatter;
	};
}

const offsetWithUnit = new Intl.NumberFormat(language, {
	style: 'unit',
	unit: 'minute',
	unitDisplay: 'long',
	signDisplay: 'always'
});
export const formatOffsetWithUnit = (minutes: number): string => offsetWithUnit.format(minutes);

const minutesWithUnit = new Intl.NumberFormat(language, {
	style: 'unit',
	unit: 'minute',
	unitDisplay: 'long'
});
export const formatMinutesWithUnit = (minutes: number): string => minutesWithUnit.format(minutes);

const timeFormatter = dateTimeFormatter(language, {
	hour: 'numeric',
	minute: 'numeric',
	hour12: false
});

export const formatTime = (d: Date, timeZone: string | undefined): string =>
	Number.isNaN(d.getTime()) ? 'Invalid Date' : timeFormatter(timeZone).format(d);

export const formatDate = (d: Date, timeZone: string | undefined): string => {
	return d.toLocaleDateString(language, {
		day: 'numeric',
		month: 'numeric',
		year: 'numeric',
		timeZone
	});
};

export const formatLongDate = (d: Date, timeZone: string | undefined): string => {
	return d.toLocaleDateString(language, {
		weekday: 'long',
		day: 'numeric',
		month: 'long',
		year: d.getFullYear() === new Date().getFullYear() ? undefined : 'numeric',
		timeZone
	});
};

const dayFormatter = dateTimeFormatter('en-CA', {
	year: 'numeric',
	month: 'numeric',
	day: 'numeric'
});

const dayKey = (d: Date, timeZone: string | undefined): string =>
	Number.isNaN(d.getTime()) ? 'Invalid Date' : dayFormatter(timeZone).format(d);

export const isSameDay = (a: Date, b: Date, timeZone: string | undefined): boolean =>
	dayKey(a, timeZone) === dayKey(b, timeZone);

export const formatDateTime = (d: Date, timeZone: string | undefined): string => {
	return d.toLocaleDateString(language, {
		day: 'numeric',
		month: 'numeric',
		year: 'numeric',
		hour: 'numeric',
		minute: 'numeric',
		timeZone
	});
};

const offsetFormatter = dateTimeFormatter(language, { timeZoneName: 'shortOffset' });

export const formatTimeZoneOffset = (d: Date, timeZone: string | undefined): string =>
	offsetFormatter(timeZone)
		.formatToParts(d)
		.find((part) => part.type === 'timeZoneName')!.value;

export const getTz = (d: Date, timeZone: string | undefined): string | undefined => {
	const timeZoneOffset = formatTimeZoneOffset(d, timeZone);
	return timeZone === undefined || formatTimeZoneOffset(d, undefined) === timeZoneOffset
		? undefined
		: timeZoneOffset;
};

export const formatDateTimeWithTimeZone = (d: Date, timeZone: string | undefined): string => {
	let output = formatDateTime(d, timeZone);
	const timeZoneOffset = getTz(d, timeZone);
	if (timeZoneOffset) {
		output += ' ' + timeZoneOffset;
	}
	return output;
};
