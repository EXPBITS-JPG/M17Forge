// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// The tools file (flasher/apps.js): what is in it, and one that isn't its manifest's

import test from "node:test";
import assert from "node:assert/strict";
import { appNames, fetchApps } from "../static/js/flasher/apps.js";
import { crc32, sha256 } from "../static/js/flasher/bytes.js";

function app(name, len) {
	const b = new Uint8Array(Math.ceil((64 + len) / 4096) * 4096).fill(0xFF), v = new DataView(b.buffer);
	b.fill(0, 0, 64);
	b.fill(0x5A, 64, 64 + len);
	v.setUint32(0, 0x4150374D, true);
	v.setUint16(4, 1, true);
	v.setUint32(16, len, true);
	v.setUint32(28, crc32(b.subarray(64, 64 + len)), true);
	b.set(new TextEncoder().encode(name), 32);
	v.setUint32(60, crc32(b.subarray(0, 60)), true);
	return b;
}

const two = () => Uint8Array.from([...app("Weather", 5000), ...app("AIS", 100)]);

test("the names in a tools file; none when it is damaged", () => {
	assert.deepEqual(appNames(two()), ["Weather", "AIS"]);
	assert.deepEqual(appNames(new Uint8Array(8192)), []);
	const bad = two();
	bad[200] ^= 1;
	assert.deepEqual(appNames(bad), []);
});

test("a download that isn't the manifest's is refused", async () => {
	const d = two(), get = async () => new Response(d), entry = { size: d.length, sha256: await sha256(d) };
	assert.equal((await fetchApps("x", entry, get)).length, d.length);
	await assert.rejects(fetchApps("x", { ...entry, sha256: "0" }, get));
	await assert.rejects(fetchApps("x", entry, async () => new Response("", { status: 404 })));
});
