/// <reference lib="webworker" />trips
import polyline from '@mapbox/polyline';
import {
	client,
	trips,
	type Mode,
	type TimestampReason,
	type TripSegment
} from '@motis-project/motis-client';
import type { Trip, TransferData, MetaData } from './types';
import type { QuerySerializerOptions } from '@hey-api/client-fetch';
import { getDelayColor, hexToRgb } from './Color';
import { getModeStyle, getColor } from './modeStyle';
import { isRealtime, minuteOffset } from './timeOffset';

//MATH
const R = 6371;
const TO_RAD = Math.PI / 180;
const TO_DEG = 180 / Math.PI;

const getSpacialData = (
	path: Float64Array,
	i: number,
	segmentDistances: Float64Array,
	headings: Float32Array
) => {
	const i2 = i * 2;
	const i1 = i2 - 2;
	const lon2 = path[i2] * TO_RAD;
	const lat2 = path[i2 + 1] * TO_RAD;
	const lon1 = path[i1] * TO_RAD;
	const lat1 = path[i1 + 1] * TO_RAD;

	const dLon = lon2 - lon1;
	const dLat = lat2 - lat1;

	const cosLat1 = Math.cos(lat1);
	const cosLat2 = Math.cos(lat2);
	const sinLat1 = Math.sin(lat1);
	const sinLat2 = Math.sin(lat2);
	const cosDLon = Math.cos(dLon);

	// Haversine Distance
	const a = Math.sin(dLat / 2) ** 2 + cosLat1 * cosLat2 * Math.sin(dLon / 2) ** 2;
	const dist = 2 * Math.atan2(Math.sqrt(a), Math.sqrt(1 - a)) * R;
	segmentDistances[i - 1] = dist;

	// Bearing
	const y = Math.sin(dLon) * cosLat2;
	const x = cosLat1 * sinLat2 - sinLat1 * cosLat2 * cosDLon;
	headings[i - 1] = (-(Math.atan2(y, x) * TO_DEG + 360) % 360) + 90;
};

//PROCESSING
let status: number;
const tripsMap = new Map<string, Trip>();
type Segment = Pick<Trip, 'path' | 'timestamps' | 'headings'> & { metadata: MetaData };

const fetchData = async (query: Parameters<typeof trips>[0]) => {
	const { data, response } = await trips(query);
	status = response.status;
	if (!data) return;

	tripsMap.clear();
	const tripBuilders = new Map<
		string,
		{
			segments: Segment[];
			mode: Mode;
			routeColor?: string;
		}
	>();

	const precision = query.query.precision ?? 5;
	for (const segment of data) {
		const processed = processSegment(segment, precision);
		if (!processed.timestamps.length) continue;

		const { id } = processed.metadata;
		const trip = tripBuilders.get(id);
		if (trip) {
			trip.segments.push(processed);
		} else {
			tripBuilders.set(id, {
				segments: [processed],
				mode: segment.mode,
				routeColor: segment.routeColor
			});
		}
	}

	tripBuilders.forEach((b, id) => {
		const length = b.segments.reduce((count, segment) => count + segment.timestamps.length, 0);
		const path = new Float64Array(length * 2);
		const timestamps = new Float64Array(length);
		const headings = new Float32Array(length);

		let pointIndex = 0;
		const segments = b.segments.map((segment) => {
			path.set(segment.path, pointIndex * 2);
			timestamps.set(segment.timestamps, pointIndex);
			headings.set(segment.headings, pointIndex);
			pointIndex += segment.timestamps.length;
			return { endIndex: pointIndex - 1, metadata: segment.metadata };
		});

		tripsMap.set(id, {
			mode: b.mode,
			routeColor: b.routeColor,
			path,
			timestamps,
			headings,
			currentIndx: 0,
			currentSegment: 0,
			segments
		});
	});
};
const eventOffset = (
	reason: TimestampReason | undefined,
	hasRealtime: boolean,
	time: string,
	scheduledTime: string
): number | undefined =>
	isRealtime(reason, hasRealtime, time, scheduledTime)
		? minuteOffset(Date.parse(time), Date.parse(scheduledTime))
		: undefined;

const processSegment = (s: TripSegment, precision: number): Segment => {
	const departure = new Date(s.departure).getTime();
	const arrival = new Date(s.arrival).getTime();
	const totalDuration = arrival - departure;

	const decoded = polyline.decode(s.polyline, precision);
	const count = decoded.length;

	const path = new Float64Array(count * 2);
	const timestamps = new Float64Array(count);
	const headings = new Float32Array(count);
	const segmentDistances = new Float64Array(count);

	let totalDistance = 0;

	for (let i = 0; i < count; i++) {
		const p = decoded[i];
		const lon = p[1];
		const lat = p[0];
		path[i * 2] = lon;
		path[i * 2 + 1] = lat;

		if (i > 0) {
			getSpacialData(path, i, segmentDistances, headings);
			totalDistance += segmentDistances[i - 1];
		}
	}

	if (count > 1) headings[count - 1] = headings[count - 2];

	const invTotalDist = totalDistance === 0 ? 0 : 1 / totalDistance;
	let cumulativeDist = 0;
	for (let i = 0; i < count; i++) {
		timestamps[i] = departure + cumulativeDist * invTotalDist * totalDuration;
		cumulativeDist += segmentDistances[i];
	}

	return {
		path,
		timestamps,
		headings,
		metadata: {
			id: s.trips[0].tripId,
			displayName: s.trips[0].displayName,
			departure: {
				stopName: s.from.name,
				timeZone: s.from.tz,
				time: s.departure,
				scheduledTime: s.scheduledDeparture,
				offsetMinutes: eventOffset(
					s.from.departureTimestampReason,
					s.realTime,
					s.departure,
					s.scheduledDeparture
				)
			},
			arrival: {
				stopName: s.to.name,
				timeZone: s.to.tz,
				time: s.arrival,
				scheduledTime: s.scheduledArrival,
				offsetMinutes: eventOffset(
					s.to.arrivalTimestampReason,
					s.realTime,
					s.arrival,
					s.scheduledArrival
				)
			}
		}
	};
};

//STATE UPDATE
function updateState(data: TransferData, colorMode: string, hoverIndex: number) {
	let posIndex = 0;
	let colorIndex = 0;
	let angleIndex = 0;
	const time = Date.now();
	let hoverMetadata: MetaData | undefined;
	let color;
	tripsMap.forEach((t) => {
		const stamps = t.timestamps;
		const path = t.path;
		const headings = t.headings;
		const len = stamps.length;

		let curr = t.currentIndx;
		while (curr < len - 1 && stamps[curr] < time) {
			curr++;
		}
		t.currentIndx = curr;

		while (curr > t.segments[t.currentSegment].endIndex) {
			t.currentSegment++;
		}
		const { metadata } = t.segments[t.currentSegment];
		if (angleIndex === hoverIndex) hoverMetadata = metadata;

		switch (colorMode) {
			case 'rt':
				color = getDelayColor(metadata.departure.offsetMinutes);
				break;
			case 'mode':
				color = hexToRgb(getModeStyle(t)[1]);
				break;
			case 'route':
				color = hexToRgb(getColor(t)[0]);
				break;
			case 'none':
				color = hexToRgb(getColor(t)[0]);
				break;
		}
		data.colors[colorIndex] = color![0];
		data.colors[colorIndex + 1] = color![1];
		data.colors[colorIndex + 2] = color![2];

		const last = stamps[len - 1];

		if (curr === 0) {
			data.positions[posIndex] = path[0];
			data.positions[posIndex + 1] = path[1];
			data.angles[angleIndex] = headings[0];
		} else if (curr === len - 1 && time >= last) {
			const idx = 2 * (len - 1);
			data.positions[posIndex] = path[idx];
			data.positions[posIndex + 1] = path[idx + 1];
			data.angles[angleIndex] = headings[len - 1];
		} else if (last > time) {
			const t0 = stamps[curr - 1];
			const t1 = stamps[curr];

			const r = (time - t0) / (t1 - t0);

			const prevIdx = 2 * (curr - 1);
			const nextIdx = 2 * curr;

			const x0 = path[prevIdx];
			const y0 = path[prevIdx + 1];

			const x1 = path[nextIdx];
			const y1 = path[nextIdx + 1];

			data.positions[posIndex] = x0 + (x1 - x0) * r;
			data.positions[posIndex + 1] = y0 + (y1 - y0) * r;
			data.angles[angleIndex] = headings[curr - 1];
		}

		colorIndex += 3;
		angleIndex++;
		posIndex += 2;
	});

	data.length = angleIndex;
	return hoverMetadata;
}

//MESSAGING
self.onmessage = async (e) => {
	switch (e.data.type) {
		case 'init': {
			const querySerializer = { array: { explode: false } } as QuerySerializerOptions;
			client.setConfig({ baseUrl: e.data.baseUrl, querySerializer });
			break;
		}
		case 'fetch':
			await fetchData({ query: e.data.query });
			postMessage({ type: 'fetch-complete', status });
			break;
		case 'update': {
			const positions = new Float64Array(e.data.positions.buffer);
			const angles = new Float32Array(e.data.angles.buffer);
			const colors = new Uint8Array(e.data.colors.buffer);
			const hovIndex = e.data.index;
			const data = {
				colors,
				positions,
				angles,
				length: 0
			};
			const hoverMetadata = updateState(data, e.data.colorMode, hovIndex);
			postMessage(
				{
					angles: data.angles,
					positions: data.positions,
					colors: data.colors,
					length: data.length,
					metadata: hoverMetadata,
					metadataIndex: hovIndex
				},
				[data.angles.buffer, data.positions.buffer, data.colors.buffer]
			);
			break;
		}
	}
};

export {};
