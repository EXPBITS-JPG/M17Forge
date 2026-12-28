// SPDX-License-Identifier: MIT
// Copyright (c) 2026 M17Forge contributors
// Test builds opened with a code (static/js/trial.js) and the tool that makes them (tools/trial.mjs). Run with site/tests/run.sh.

import { test } from "node:test";
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { TRIAL_FORMAT, cleanCode, newCode, showCode, sealTrial, openTrial, trialText, fromBase64 } from "../static/js/trial.js";

const why = (w) => (e) => e.why === w;
const a = { format: TRIAL_FORMAT, title: "Secret name", text: { en: "Try it" }, expires: 2000, releases: [{ board: "md9600" }] };

test("a code is read however it is typed", () => {
	const code = newCode();
	assert.equal(cleanCode(showCode(code)), code);
	assert.equal(cleanCode(` ${showCode(code).toLowerCase()} `), code);
	assert.equal(cleanCode("OIL0-0000-0000-0000"), "0110000000000000");
	for (const bad of ["", null, "0000", "U000-0000-0000-0000", "0".repeat(17)]) assert.equal(cleanCode(bad), null);
});

test("a test opens with its code only, until its day", async () => {
	const code = newCode(), { id, bytes } = await sealTrial(code, a);
	const file = async (name) => (name === `${id}.bin` ? bytes : null);
	assert.deepEqual(await openTrial(showCode(code), file, 1999), a);
	await assert.rejects(openTrial(code, file, 2000), why("expired"));
	await assert.rejects(openTrial(newCode(), file, 0), why("gone"));
	await assert.rejects(openTrial("hello", file, 0), why("code"));
	// another code's file, a damaged one and one that isn't a test
	await assert.rejects(openTrial(newCode(), async () => bytes, 0), why("gone"));
	const bad = bytes.slice();
	bad[40] ^= 1;
	await assert.rejects(openTrial(code, async () => bad, 0), why("gone"));
	const other = await sealTrial(code, { ...a, format: "x" });
	await assert.rejects(openTrial(code, async () => other.bytes, 0), why("gone"));
	assert.ok(!Buffer.from(bytes).includes("Secret"));
});

test("the text in the page's language, else in English", () => {
	assert.equal(trialText({ text: { en: "a", es: "b" } }, "es"), "b");
	assert.equal(trialText({ text: { en: "a", es: "b" } }, "zh"), "a");
	assert.equal(trialText({ text: { es: "b" } }, "zh"), "b");
	assert.equal(trialText({}, "en"), "");
});

test("tools/trial.mjs adds, revokes and prunes", async () => {
	const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "trial-")), dir = path.join(tmp, "out"), dist = path.join(tmp, "dist");
	fs.mkdirSync(dir);
	fs.mkdirSync(dist);
	const run = (...args) => spawnSync(process.execPath, [new URL("../../tools/trial.mjs", import.meta.url).pathname, ...args], { encoding: "utf8" });
	const bins = () => fs.readdirSync(dir).filter((f) => f.endsWith(".bin"));
	try {
		fs.writeFileSync(path.join(dist, "rfoundry-md9600-t.bin"), "image");
		fs.writeFileSync(path.join(dist, "rfoundry-md9600-t.json"), JSON.stringify({ board: "md9600", version: "t", git: "0", git_time: 1,
			image: { file: "rfoundry-md9600-t.bin", size: 5, sha256: "" } }));
		const add = () => run("add", dir, "--firmware", dist, "--title", "T").stdout.split(" ")[0];
		const one = add(), two = add();
		assert.equal(bins().length, 2);
		const got = await openTrial(one, async (n) => new Uint8Array(fs.readFileSync(path.join(dir, n))));
		assert.equal(got.releases[0].radio, "TYT MD-9600");
		assert.equal(Buffer.from(fromBase64(got.releases[0].image)).toString(), "image");
		assert.equal(run("revoke", dir, one).status, 0);
		assert.equal(run("revoke", dir, one).status, 1);
		assert.equal(bins().length, 1);
		assert.equal(run("prune", dir).stdout, "0 deleted, 1 left\n");
		const index = path.join(dir, "index.json");
		assert.ok(!fs.readFileSync(index, "utf8").includes(two));
		fs.writeFileSync(index, JSON.stringify({ [bins()[0].slice(0, -4)]: 1 }));
		assert.equal(run("prune", dir).stdout, "1 deleted, 0 left\n");
		assert.equal(bins().length, 0);
	} finally {
		fs.rmSync(tmp, { recursive: true });
	}
});
