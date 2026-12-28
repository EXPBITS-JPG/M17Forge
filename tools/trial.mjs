#!/usr/bin/env node
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 M17Forge contributors
// Test builds for one person, published encrypted (docs/dev/test-builds.md). DIR is a checkout of the "pruebas" branch.
//   node tools/trial.mjs add DIR --firmware DIST --title TEXT [--es FILE] [--en FILE] [--days 7]   prints the code
//   node tools/trial.mjs revoke DIR CODE
//   node tools/trial.mjs prune DIR                                       deletes the tests that are over
// DIST: tools/release.py --out, one or more images. The code is printed once and kept nowhere in DIR.
import fs from "node:fs";
import path from "node:path";
import { TRIAL_FORMAT, newCode, showCode, sealTrial, cleanCode, openTrial } from "../site/static/js/trial.js";

const [cmd, dir, ...rest] = process.argv.slice(2);
const opt = (name, dflt = null) => (rest.includes(`--${name}`) ? rest[rest.indexOf(`--${name}`) + 1] : dflt);
const fail = (text) => { console.error(text); process.exit(1); };
if (!cmd || !dir) fail("usage: trial.mjs add|revoke|prune DIR ...");
// index.json: when each file ends, for prune. Nothing else about a test is public
const INDEX = path.join(dir, "index.json");
const index = fs.existsSync(INDEX) ? JSON.parse(fs.readFileSync(INDEX, "utf8")) : {};
const save = () => fs.writeFileSync(INDEX, JSON.stringify(index, null, 1) + "\n");

if (cmd === "add") {
	const dist = opt("firmware"), title = opt("title"), days = Number(opt("days", "7"));
	if (!dist || !title || !(days > 0 && days <= 60)) fail("add needs --firmware, --title and 1 to 60 --days");
	const releases = fs.readdirSync(dist).filter((f) => /^rfoundry-.*\.json$/.test(f)).map((f) => {
		const m = JSON.parse(fs.readFileSync(path.join(dist, f), "utf8"));
		const toml = fs.readFileSync(new URL(`../boards/${m.board}/board.toml`, import.meta.url), "utf8");
		return { board: m.board, radio: toml.match(/^name\s*=\s*"(.*)"/m)?.[1] || m.board, variant: m.variant || "full", version: m.version, git: m.git,
			git_time: m.git_time, features: m.features || "", off: m.off, language: m.language, size: m.image.size, sha256: m.image.sha256,
			manifest: m, image: fs.readFileSync(path.join(dist, m.image.file)).toString("base64") };
	});
	if (!releases.length) fail(`no rfoundry-*.json in ${dist}`);
	const text = {};
	for (const lang of ["es", "en"]) if (opt(lang)) text[lang] = fs.readFileSync(opt(lang), "utf8").trim();
	const expires = Math.floor(Date.now() / 1000 + days * 86400);
	const code = newCode();
	const { id, bytes } = await sealTrial(code, { format: TRIAL_FORMAT, title, text, expires, releases });
	await openTrial(code, async () => bytes);	// what is published opens
	fs.writeFileSync(path.join(dir, `${id}.bin`), bytes);
	index[id] = expires;
	save();
	console.log(`${showCode(code)}  until ${new Date(expires * 1000).toISOString().slice(0, 10)}  ${releases.map((r) => `${r.board} ${r.language || ""}`).join(", ")}  ${bytes.length} bytes`);
} else if (cmd === "revoke") {
	const code = cleanCode(rest[0]);
	if (!code) fail("not a code");
	let name = null;
	await openTrial(code, async (n) => { name = n; return null; }).catch(() => {});
	if (!fs.existsSync(path.join(dir, name))) fail("no test with this code");
	fs.rmSync(path.join(dir, name));
	delete index[name.slice(0, -4)];
	save();
	console.log("revoked");
} else if (cmd === "prune") {
	const now = Date.now() / 1000;
	let n = 0;
	for (const f of fs.readdirSync(dir).filter((x) => /^[0-9a-f]{32}\.bin$/.test(x))) {
		if (index[f.slice(0, -4)] > now) continue;
		fs.rmSync(path.join(dir, f));
		n++;
	}
	for (const id of Object.keys(index)) if (!fs.existsSync(path.join(dir, `${id}.bin`))) delete index[id];
	save();
	console.log(`${n} deleted, ${Object.keys(index).length} left`);
} else fail(`unknown command ${cmd}`);
