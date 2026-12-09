import type { TimestampReason } from '@motis-project/motis-client';

export const isRealtime = (reason: TimestampReason | undefined, fallback: boolean): boolean =>
	reason === undefined ? fallback : reason !== 'NO_RT_DATA' && reason !== 'INCONSISTENT_RT';

// Compare the minute boundaries shown on the clock, even when the feed supplies seconds.
export function minuteOffset(actualMs: number, scheduledMs: number): number {
	return Math.floor(actualMs / 60000) - Math.floor(scheduledMs / 60000);
}

export function offsetStatus(minutes: number) {
	if (minutes >= 5) return 'late';
	if (minutes > 0) return 'minorDelay';
	if (minutes < 0) return 'early';
	return 'onTime';
}

const textClasses = {
	early: 'text-green-700 dark:text-green-400',
	onTime: '',
	minorDelay: 'text-amber-700 dark:text-amber-400',
	late: 'text-red-700 dark:text-red-400'
};

export function offsetTextClass(minutes: number): string {
	return textClasses[offsetStatus(minutes)];
}

export function formatOffset(minutes: number): string {
	return minutes ? `${minutes > 0 ? '+' : '−'}${Math.abs(minutes)}` : '';
}
