/**
 * A signal that aborts a request still unanswered after `ms` milliseconds, so
 * that a stalled request fails like any other. AbortSignal.timeout would do
 * the same on the browser's internal timer, which a page's own clock, such as
 * a test's fake one, does not move; setTimeout follows that clock.
 */
export const timeoutSignal = (ms: number): AbortSignal => {
	const controller = new AbortController();
	setTimeout(() => controller.abort(new DOMException('The request timed out', 'TimeoutError')), ms);
	return controller.signal;
};

/**
 * How long a journey search may stay unanswered before it has failed. It is
 * shorter than the minute between searches that follow the clock, so that a
 * stalled planner makes the journeys stale after the same two minutes as a
 * failing one. Earlier and later pages have the same limit, because a search
 * the user asks for waits for the pages still loading.
 */
export const journeySearchTimeout = 45_000;
