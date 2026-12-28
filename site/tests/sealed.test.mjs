// SPDX-License-Identifier: MIT
// Copyright (c) 2026 M17Forge contributors
// A codeplug and its keys in a file protected by a passphrase (static/js/codeplug/sealed.js). Run with site/tests/run.sh.

import { test } from "node:test";
import assert from "node:assert/strict";
import crypto from "node:crypto";
import { seal, unseal, isSealed } from "../static/js/codeplug/sealed.js";
import { decode, encode, empty } from "../static/js/codeplug/model.js";
import { newSystem, countSecrets } from "../static/js/codeplug/channelmodes.js";
import { AES_KIND } from "../static/js/codeplug/mode_aes.js";
import { openFile, fromBytes, saveBytes } from "../static/js/editor/files.js";

const PASS = "cuatro palabras y una eñe";

test("a codeplug with keys comes back whole with its passphrase only", async () => {
	const m = empty();
	m.systems.push({ ...newSystem(m, AES_KIND, "North"), number: 1, trafficKeys: [{ id: 7, key: "5A".repeat(32) }] });
	const image = saveBytes(encode(m)), file = await seal(image, PASS);
	assert.equal((await openFile("x.rfcps", file)).kind, "sealed");
	assert.ok(!Buffer.from(file).includes(Buffer.from("5A".repeat(8), "hex")) && !Buffer.from(file).includes("North"));
	const back = await unseal(file, PASS);
	assert.deepEqual(back, new Uint8Array(image));
	const got = fromBytes(back).image;
	assert.equal(countSecrets(got.bytes), 1);
	assert.equal(decode(got).systems[0].trafficKeys[0].key, "5A".repeat(32));
	assert.equal(await unseal(file, PASS + " "), null);
	for (const at of [7, 25, 40, file.length - 1]) {	// salt, IV, body, tag
		const bad = file.slice();
		bad[at] ^= 1;
		assert.equal(await unseal(bad, PASS), null, String(at));
	}
	assert.notDeepEqual((await seal(image, PASS)).subarray(6, 34), file.subarray(6, 34));
	assert.ok(!isSealed(file.subarray(0, 50)));
	await assert.rejects(openFile("x.rfcps", file.subarray(0, 50)));
});

test("the file's layout, made and read without the module", async () => {
	const text = Buffer.from("codeplug"), head = Buffer.concat([Buffer.from("RFCPS\x01", "latin1"), crypto.randomBytes(28)]);
	const key = (h) => crypto.pbkdf2Sync(PASS, h.subarray(6, 22), 600000, 32, "sha256");
	const c = crypto.createCipheriv("aes-256-gcm", key(head), head.subarray(22, 34)).setAAD(head);
	const file = Buffer.concat([head, c.update(text), c.final(), c.getAuthTag()]);
	assert.equal(Buffer.from(await unseal(new Uint8Array(file), PASS)).toString(), "codeplug");
	const ours = Buffer.from(await seal(new Uint8Array(text), PASS)), h = ours.subarray(0, 34);
	const d = crypto.createDecipheriv("aes-256-gcm", key(h), h.subarray(22, 34)).setAAD(h).setAuthTag(ours.subarray(-16));
	assert.equal(Buffer.concat([d.update(ours.subarray(34, -16)), d.final()]).toString(), "codeplug");
});
