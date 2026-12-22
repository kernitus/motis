import type { TimestampReason } from '@motis-project/motis-client';

/**
 * Whether to show an event's time as a live one. The server moves some events
 * itself, for example to keep a vehicle's stops in order, and plans with the
 * result. No report confirms such a time, so it counts as live only where it
 * differs from the timetable on the clock.
 */
export function isRealtime(
	reason: TimestampReason | undefined,
	fallback: boolean,
	time: string | undefined,
	scheduledTime: string | undefined
): boolean {
	if (reason === 'INCONSISTENT_RT') {
		return !!minuteOffset(Date.parse(time ?? ''), Date.parse(scheduledTime ?? ''));
	}
	return reason === undefined ? fallback : reason !== 'NO_RT_DATA';
}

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
