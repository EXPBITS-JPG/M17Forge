// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// TETRAPOL voice's tables into an image (flasher/tetrapoltables.js), with made-up tables: the document's are in no
// repository. RFOUNDRY_PAS_PDF=<the document> also checks the real one against tools/tetrapol_tables.py

import { test } from "node:test";
import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { concat, filled, le32 } from "../static/js/flasher/bytes.js";
import { BODY, bodyFrom, fromDocument, lzw, merge, pack, room, tablesStep, text, withTables } from "../static/js/flasher/tetrapoltables.js";
import { withTables as withTetra } from "../static/js/flasher/tetratables.js";

const TOOL = new URL("../../tools/tetrapol_tables.py", import.meta.url).pathname;
const empty = concat(le32(0x4C505443), le32(1), le32(BODY), le32(0xFFFFFFFF), filled(BODY));
const image = concat(filled(400, 0x11), empty, filled(100, 0x22));
const rows = (n, f) => Array.from({ length: n }, (_, i) => f(i)).join("\n");
const pages = [`Table 3. x\n${rows(10, (i) => `${i} ${i * 100 - 300} / 8192 ${i} / 8192`)}\nTable 5. y\n${rows(7, (i) => `${i} 0.${i}50 0.${i}5`)}\n7 1.25\nTable 6. z`,
	`Table 7. x\n${rows(16, (i) => `${i} ${i * 3} ${i + 16} ${i * 7 + 48}`)}\nTable 8. y`];

test("the document's streams and text", () => {
	assert.equal(String.fromCharCode(...lzw([0x80, 0x0B, 0x60, 0x50, 0x22, 0x0C, 0x0C, 0x85, 0x01])), "-----A---B");	// the PDF reference's own
	assert.throws(() => lzw([0xFF, 0xFF, 0xFF]));
	assert.equal(text("BT [(1)5(2)-4702(304)-5012(2)5(8)-4250(5678)]TJ ET BT (a) Tj ET"), "12 304 28 5678\na\n");
});

test("the tables, the same as tools/tetrapol_tables.py's", async () => {
	const block = pack(bodyFrom(pages)), v = new DataView(block.buffer);
	assert.equal(block.length, 116);
	assert.deepEqual([16, 30, 32, 34, 96, 98].map((i) => v.getInt16(i, true)), [205, 5120, 0, 3, -300, -200]);
	assert.throws(() => bodyFrom(pages.slice(1)));
	assert.throws(() => bodyFrom([pages[0].replace("7 1.25", ""), pages[1]]));
	const py = `import sys; sys.path.insert(0, sys.argv[1]); import tetrapol_tables as t
i, p, q = (open(x, "rb").read() for x in sys.argv[2:5]); open(sys.argv[5], "wb").write(t.merge(i, t.pack(t.body_from([p.decode(), q.decode()]))))`;
	const dir = mkdtempSync(join(tmpdir(), "tetrapol-"));
	try {
		writeFileSync(join(dir, "i"), image);
		pages.forEach((p, i) => writeFileSync(join(dir, `p${i}`), p));
		execFileSync("python3", ["-c", py, join(TOOL, ".."), join(dir, "i"), join(dir, "p0"), join(dir, "p1"), join(dir, "o")]);
		assert.deepEqual(new Uint8Array(readFileSync(join(dir, "o"))), merge(image, block));
		if (process.env.RFOUNDRY_PAS_PDF) {
			execFileSync("python3", [TOOL, process.env.RFOUNDRY_PAS_PDF, "-o", join(dir, "t")]);
			assert.deepEqual(await fromDocument(new Uint8Array(readFileSync(process.env.RFOUNDRY_PAS_PDF))), new Uint8Array(readFileSync(join(dir, "t"))));
		}
	} finally {
		rmSync(dir, { recursive: true });
	}
});

test("a firmware record with room for TETRA's tables too: each fills its own", async () => {
	const tetra = concat(le32(0x54545443), le32(1), le32(8960), le32(0xFFFFFFFF), filled(8960));
	const both = concat(image, tetra), block = pack(bodyFrom(pages));
	assert.deepEqual(room(both), { at: 400, filled: false });
	const first = await withTetra({ image: both }, async () => null);
	const fw = await withTables(first, async () => block);
	assert.equal(fw.tetra, "empty");
	assert.equal(fw.tetrapol, "filled");
	assert.equal(fw.plain, both);
	const other = { image: filled(1000, 0x11) };
	assert.equal(await withTables(other, async () => block), other);
	assert.equal(tablesStep(fw, () => {}), null);
});

test("another file is refused", () => assert.rejects(fromDocument(filled(100))));
