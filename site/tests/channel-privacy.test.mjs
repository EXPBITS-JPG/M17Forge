// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// A stored channel's own DMR Basic Privacy key (docs/spec/open-firmware-cps.md 7.3.3, issues #18 and #21).

import { test } from "node:test";
import assert from "node:assert/strict";

import { decode, encode, empty, newChannel } from "../static/js/codeplug/model.js";
import { channelAddr, VFO } from "../static/js/codeplug/records.js";

function one(privacy) {
	const m = empty();
	m.channels.push({ ...newChannel(m), number: 1, name: "A", mode: "dmr", privacy });
	return m;
}
const bytes = (img, at) => [...img.bytes.subarray(at + 0x34, at + 0x37)];

test("a channel's own key, privacy off and the radio's key round-trip", () => {
	for (const [privacy, raw] of [[0, [0, 0, 0]], [1, [0xA6, 0x5A, 1]], [255, [0xA6, 0x5A, 255]], [-1, [0xA8, 0x5A, 0]]]) {
		const img = encode(one(privacy));
		assert.deepEqual(bytes(img, channelAddr(1)), raw, `privacy ${privacy}`);
		assert.equal(decode(img).channels[0].privacy, privacy);
	}
});

test("changing back to the radio's key clears the marker", () => {
	const m = decode(encode(one(7)));
	m.channels[0].privacy = 0;
	assert.deepEqual(bytes(encode(m), channelAddr(1)), [0, 0, 0]);
});

test("bytes that are no marker are kept", () => {
	const img = encode(one(0));
	img.bytes.set([0x12, 0x34, 0x56], channelAddr(1) + 0x34);
	const m = decode(img);
	assert.equal(m.channels[0].privacy, 0);
	assert.deepEqual(bytes(encode(m), channelAddr(1)), [0x12, 0x34, 0x56]);
});

test("the key follows a channel to another slot", () => {
	const m = decode(encode(one(9)));
	m.channels[0].number = 5;
	assert.deepEqual(bytes(encode(m), channelAddr(5)), [0xA6, 0x5A, 9]);
});

test("a VFO's offset bytes are never read or written as a key", () => {
	const m = one(3);
	m.vfo[0] = { ...newChannel(m), mode: "dmr", privacy: 3 };
	const img = encode(m);
	assert.deepEqual(bytes(img, VFO[0]), [0, 0, 0]);
	img.bytes.set([0xA6, 0x5A, 3], VFO[0] + 0x34);
	const back = decode(img);
	assert.equal(back.vfo[0].privacy, undefined);
	assert.deepEqual(bytes(encode(back), VFO[0]), [0xA6, 0x5A, 3]);
});
