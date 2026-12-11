import { readable } from 'svelte/store';
import { browser } from '$app/environment';

const minute = 60_000;

const wholeMinute = (t: number) => Math.floor(t / minute) * minute;

/**
 * The start of the current minute in milliseconds, moving on as each minute
 * begins. A hidden page does not follow it, so that nothing is searched again
 * in the background; the clock catches up as soon as the page is shown.
 */
export const currentMinute = readable(wholeMinute(Date.now()), (set) => {
	// Prerendering has no clock to follow.
	if (!browser) return;
	let timer: ReturnType<typeof setTimeout> | undefined;
	const update = () => {
		clearTimeout(timer);
		const now = Date.now();
		set(wholeMinute(now));
		if (!document.hidden) {
			timer = setTimeout(update, minute - (now % minute));
		}
	};
	update();
	document.addEventListener('visibilitychange', update);
	return () => {
		clearTimeout(timer);
		document.removeEventListener('visibilitychange', update);
	};
});
