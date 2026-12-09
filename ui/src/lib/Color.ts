import { offsetStatus } from './timeOffset';

export type RGBA = [number, number, number, number];
export function hexToRgb(hex: string): RGBA {
	const result = /^#?([a-f\d]{2})([a-f\d]{2})([a-f\d]{2})$/i.exec(hex);
	if (!result) {
		throw `${hex} is not a hex color #RRGGBB`;
	}
	return [parseInt(result[1], 16), parseInt(result[2], 16), parseInt(result[3], 16), 255];
}

const timetableColor: RGBA = [107, 114, 128, 255];
const delayColors: Record<ReturnType<typeof offsetStatus>, RGBA> = {
	early: [5, 150, 105, 255],
	onTime: [156, 163, 175, 255],
	minorDelay: [245, 158, 11, 255],
	late: [220, 38, 38, 255]
};

export const getDelayColor = (offset: number | undefined): RGBA =>
	offset === undefined ? timetableColor : delayColors[offsetStatus(offset)];
