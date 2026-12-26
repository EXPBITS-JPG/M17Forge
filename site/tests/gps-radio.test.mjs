// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors

import assert from "node:assert/strict";
import test from "node:test";

import { gpsGiven, keepPayload, parseOrbits, placePayload, putPieces, startGps } from "../static/js/gps-radio.js";

const NOW = Date.UTC(2026, 11, 26, 16, 30, 5);
const place = { lat: 48.2217, lon: -2.1258, alt: NaN };

const GPS = NOW / 1000 - 315964800 + 18;

// A file of sets for these times, seconds from now
function file(...offsets) {
	const b = new Uint8Array(8 + 72 * offsets.length), v = new DataView(b.buffer);
	b.set(new TextEncoder().encode("GPE1"));
	offsets.forEach((off, i) => {
		v.setUint16(8 + 72 * i + 48, Math.floor(((GPS + off) % 604800) / 16), true);
		v.setUint16(8 + 72 * i + 50, Math.floor((GPS + off) / 604800), true);
	});
	return b;
}

class FakeLink {
	constructor(flags, given = 32) { this.flags = flags; this.given = given; this.sent = []; }
	async request(cmd, p) {
		assert.equal(cmd, 0x29);
		assert.ok(p.length <= 64);
		this.sent.push(p);
		return p[0] === 0 ? Uint8Array.from([2, this.flags, 11, 0, this.given]) : new Uint8Array(0);
	}
}

test("the orbits file: the sets that hold or will, refused when damaged", () => {
	const { orbits, until } = parseOrbits(file(-9000, -7000, 0, 90000), NOW / 1000);
	assert.equal(orbits.length, 3);
	assert.ok(Math.abs(until - (NOW / 1000 + 98100)) <= 16);
	assert.equal(parseOrbits(file(-9000), NOW / 1000).orbits.length, 0);
	assert.throws(() => parseOrbits(file(0).subarray(0, 50)), { translationKey: "tools.gps.status.bad_file" });
	assert.throws(() => parseOrbits(new Uint8Array(80)));
});

test("the place: degrees, no height, UTC date and time", () => {
	const v = new DataView(placePayload(place, new Date(NOW)).buffer);
	assert.deepEqual([v.getInt32(1, true), v.getInt32(5, true), v.getInt32(9, true), v.getUint32(13, true), v.getUint32(17, true)],
		[482217000, -21258000, -(2 ** 31), 261226, 163005]);
});

test("the orbits in pieces, in order, and their sum", () => {
	const { pieces, total, crc } = putPieces([new Uint8Array(72).fill(1), new Uint8Array(72).fill(2)]);
	assert.equal(total, 144);
	assert.deepEqual(pieces.map((p) => [p[0], p[1], p[3], p.length]), [[2, 144, 0, 61], [2, 144, 56, 61], [2, 144, 112, 37]]);
	assert.equal(pieces[1][5 + 16], 2);
	const v = new DataView(keepPayload(total, crc, new Date(NOW)).buffer);
	assert.deepEqual([v.getUint16(1, true), v.getUint32(3, true), v.getUint32(7, true)], [144, crc, NOW / 1000]);
	assert.equal(v.getInt16(11, true), -new Date(NOW).getTimezoneOffset());
});

test("everything in order, and what stops it", async () => {
	const orbits = [new Uint8Array(72), new Uint8Array(72)], at = () => new Date(NOW);
	const link = new FakeLink(7);
	assert.equal((await startGps(link, place, orbits, () => {}, at)).sent, 2);
	assert.deepEqual(link.sent.map((p) => p[0]), [0, 1, 2, 2, 2, 3]);
	await assert.rejects(startGps(new FakeLink(0), place, orbits), { translationKey: "tools.gps.status.no_gps" });
	assert.equal((await startGps(new FakeLink(5), place, orbits)).info.running, false);
	assert.equal((await startGps(new FakeLink(3), place, orbits)).sent, 0);
	await assert.rejects(startGps({ request: async () => { throw new Error("x"); } }, place, orbits),
		{ translationKey: "tools.gps.status.unsupported" });
	assert.equal((await gpsGiven(link, async () => {})).given, 32);
	assert.equal(await gpsGiven(new FakeLink(7, 0xFF), async () => {}, 3), null);
});
