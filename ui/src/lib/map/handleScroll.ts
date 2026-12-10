import { page } from '$app/state';
import { replaceState } from '$app/navigation';

export const restoreScroll = (container: HTMLElement) => {
	// Keep the position in the current state while scrolling, so that a refresh
	// copying the state before the scroll has ended (or in a browser without
	// scrollend) does not reset the panel to the top.
	const recordScroll = () => {
		page.state.scrollY = container.scrollTop;
	};
	const saveScroll = () => {
		page.state.scrollY = container.scrollTop;
		replaceState('', page.state);
	};

	const handlePopState = (event: PopStateEvent) => {
		requestAnimationFrame(() => {
			container.scrollTop = event.state?.['sveltekit:states']?.scrollY ?? 0;
		});
	};

	container.addEventListener('scroll', recordScroll);
	container.addEventListener('scrollend', saveScroll);
	window.addEventListener('popstate', handlePopState);

	return () => {
		container.removeEventListener('scroll', recordScroll);
		container.removeEventListener('scrollend', saveScroll);
		window.removeEventListener('popstate', handlePopState);
	};
};

export const resetScroll = (container: HTMLElement) => {
	if (page.state.scrollY == undefined) {
		container.scrollTop = 0;
	}
};
