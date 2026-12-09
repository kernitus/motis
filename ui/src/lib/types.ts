import type { Mode } from '@motis-project/motis-client';

export type Position = [number, number];
export type Trip = {
	routeColor?: string;
	mode: Mode;
	path: Float64Array;
	timestamps: Float64Array;
	currentIndx: number;
	currentSegment: number;
	segments: { endIndex: number; metadata: MetaData }[];
	headings: Float32Array;
};
export type TransferData = {
	length: number;
	positions: Float64Array;
	angles: Float32Array;
	colors: Uint8Array;
};
export type MetaData = {
	id: string;
	displayName?: string;
	departure: TripEvent;
	arrival: TripEvent;
};

export type TripEvent = {
	stopName: string;
	timeZone?: string;
	time: string;
	scheduledTime: string;
	offsetMinutes: number | undefined;
};
