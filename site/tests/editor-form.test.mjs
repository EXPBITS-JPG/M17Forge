// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The Codeplug Editor's record form (views.js formDialog) against a small stand-in for the DOM: what the user picks in
// one field changes the choices another field offers before the form is saved. Run with site/tests/run.sh.

import { test } from "node:test";
import assert from "node:assert/strict";

// ---- just enough DOM for dom.js h() and formDialog
class El {
	constructor(tag) {
		this.tagName = tag.toUpperCase();
		this.children = [];
		this.attrs = {};
		this.listeners = {};
		this.className = "";
		this.hidden = false;
		this.disabled = false;
		this.checked = false;
		this.value = "";
		this.selectedIndex = -1;
		this.dataset = {};
	}
	append(...cs) { for (const c of cs) this.children.push(c instanceof El ? c : { text: String(c) }); }
	replaceChildren(...cs) { this.children = []; this.append(...cs); }
	setAttribute(k, v) {
		this.attrs[k] = v;
		if (k === "value") this.value = v;
		if (k === "id") this.id = v;
	}
	getAttribute(k) { return this.attrs[k] ?? null; }
	addEventListener(ev, f) { (this.listeners[ev] ||= []).push(f); }
	dispatch(ev) { for (const f of this.listeners[ev] || []) f({ target: this, preventDefault() {} }); }
	click() { if (!this.disabled) this.dispatch("click"); }
	showModal() { this.open = true; }
	close() { this.open = false; this.dispatch("close"); }
	remove() { document.body.children = document.body.children.filter((c) => c !== this); }
	get textContent() { return this.children.map((c) => (c instanceof El ? c.textContent : c.text)).join(""); }
	set textContent(v) { this.children = [{ text: String(v) }]; }
	// the first element below this one for which pick() holds
	find(pick) {
		for (const c of this.children) {
			if (!(c instanceof El)) continue;
			if (pick(c)) return c;
			const deeper = c.find(pick);
			if (deeper) return deeper;
		}
		return null;
	}
}
globalThis.Node = El;
globalThis.document = { createElement: (t) => new El(t), createElementNS: (ns, t) => new El(t), body: new El("body"),
	hasFocus: () => false, getElementById: () => null };

const { channelForm, formDialog } = await import("../static/js/editor/views.js");
const { decode, encode, empty, newChannel, numberAll } = await import("../static/js/codeplug/model.js");
const { newSystem, syncModes } = await import("../static/js/codeplug/channelmodes.js");

const t = (k, p) => (p ? `${k} ${JSON.stringify(p)}` : k);

// The open dialog: its inputs by field key, the choices of a select, picking one as the user does (a change event on
// the form's body), and Save
function openForm(fields, record, onSave) {
	formDialog("Channel", fields, record, t, onSave);
	const dlg = document.body.children.at(-1);
	const body = dlg.find((e) => e.tagName === "DIV" && String(e.className).startsWith("form-grid"));
	const input = (key) => {
		const el = dlg.find((e) => e.id === `f-${key}`);
		assert.ok(el, `field ${key} in the form`);
		return el;
	};
	const choices = (key) => input(key).children.map((o) => o.textContent);
	const pick = (key, label) => {
		const el = input(key);
		const i = choices(key).indexOf(label);
		assert.ok(i >= 0, `${key} offers ${label} (offers ${choices(key).join(", ")})`);
		el.selectedIndex = i;
		body.dispatch("change");
	};
	const save = () => dlg.find((e) => e.tagName === "BUTTON" && e.textContent === t("editor.save_record")).click();
	return { dlg, input, choices, pick, save };
}

test("channel form: a new DMR channel made DMR AES and given a system in the same form lists the system's keys (#1042)", () => {
	const m = empty();
	const sys = newSystem(m, 5, "Ops");
	sys.trafficKeys = [{ id: 7, key: "AB".repeat(32) }, { id: 3, key: "CD".repeat(32) }];
	m.systems.push(sys);
	const c = newChannel({ name: "Secure", mode: "dmr", rxHz: 461462500, txHz: 461462500 });
	m.channels.push(c);
	numberAll(m);

	let saved = null;
	const form = openForm(channelForm(m, t, { features: "FM,DMR,DMR_AES" }), c, (work) => (saved = work));
	assert.deepEqual(form.choices("mode"), ["FM", "DMR"], "a key makes no other mode");
	assert.deepEqual(form.choices("k5.id"), ["editor.encryption.no_key"], "no system yet: no key");
	form.pick("k5.system", "Ops");
	assert.deepEqual(form.choices("k5.id"), ["editor.encryption.no_key", "AES-256 3", "AES-256 7"], "the system's keys, without saving first");
	form.pick("k5.id", "AES-256 7");
	form.save();
	assert.ok(saved, "the form saved");

	// as app.js stores a saved channel form
	Object.assign(c, saved);
	syncModes(m);
	const back = decode(encode(m)).channels.find((x) => x.name === "Secure");
	assert.equal(back.kind, 5);
	assert.equal(back.system?.name, "Ops");
	assert.equal(back.params.id, 7);
});

test("channel form: the AES key list follows a change of system and keeps a key both systems have", () => {
	const m = empty();
	const a = newSystem(m, 5, "North"), b = newSystem(m, 5, "South");
	a.trafficKeys = [{ id: 1, key: "11".repeat(32) }, { id: 2, key: "22".repeat(32) }];
	b.trafficKeys = [{ id: 2, key: "33".repeat(32) }];
	m.systems.push(a, b);
	const c = newChannel({ name: "Ch", mode: "dmr" });
	m.channels.push(c);
	numberAll(m);

	let saved = null;
	const form = openForm(channelForm(m, t, { features: "FM,DMR,DMR_AES" }), c, (work) => (saved = work));
	form.pick("k5.system", "North");
	form.pick("k5.id", "AES-256 2");
	form.pick("k5.system", "South");
	assert.deepEqual(form.choices("k5.id"), ["editor.encryption.no_key", "AES-256 2"]);
	assert.equal(form.input("k5.id").selectedIndex, 1, "key 2 stays picked");
	form.save();
	assert.equal(saved.system, b);
	assert.equal(saved.params.id, 2);
});

// ---- The system form (modesview.js), opened as the Systems tab's Edit button opens it

const { systemsTab } = await import("../static/js/editor/modesview.js");
const { h, button } = await import("../static/js/flasher/dom.js");

// every element below el for which pick() holds
function all(el, pick, out = []) {
	for (const c of el.children) {
		if (!(c instanceof El)) continue;
		if (pick(c)) out.push(c);
		all(c, pick, out);
	}
	return out;
}

function openSystem(m, s) {
	let edit = null;
	const api = { model: m, t, h, change: (name, fn) => fn(), confirmDialog() {},
		button: (text, fn, opts) => {
			if (text === t("editor.modes.edit")) edit = fn;
			return button(text, fn, opts);
		} };
	systemsTab(api, null);
	assert.ok(edit, "the system's Edit button");
	edit();
	const dlg = document.body.children.at(-1);
	const body = dlg.find((e) => e.tagName === "DIV" && String(e.className).startsWith("form-grid"));
	const input = (key) => dlg.find((e) => e.id === `f-${key}`);
	const type = (key, text) => {
		input(key).value = text;
		body.dispatch("input");
	};
	const row = (key) => dlg.find((e) => String(e.className).startsWith("form-row") && e.find((x) => x.id === `f-${key}`));
	// the column headings of every entry table, and the cell of a row by its column's label
	const heads = () => all(dlg, (e) => e.tagName === "TH").map((e) => e.textContent);
	const cellOf = (name) => dlg.find((e) => e.tagName === "INPUT" && e.getAttribute("aria-label") === name);
	const typeCell = (name, text) => {
		const el = cellOf(name);
		el.value = text;
		el.dispatch("input");
		body.dispatch("input");
	};
	const note = () => all(dlg, (e) => String(e.className).startsWith("form-note") && !e.hidden).map((e) => e.textContent);
	const save = () => dlg.find((e) => e.tagName === "BUTTON" && e.textContent === t("editor.save_record")).click();
	return { dlg, input, type, row, heads, typeCell, note, save, choices: (key) => input(key).children.map((o) => o.textContent) };
}

function trunked() {
	const m = empty();
	const s = newSystem(m, 3, "County");
	Object.assign(s, { tx: true, ownId: 1234567 });
	s.fields.wacn = 0x12345;
	s.entries.push({ cls: 0, group: 0, control: true, flags: 0, iden: 0, chanNo: 0, chan: 0, rxHz: 851012500, txHz: 806012500 });
	s.entries.push({ cls: 2, group: 1, control: false, flags: 0, baseHz: 851006250, spacingHz: 6250, txOffsetHz: -45000000, bwHz: 12500, tdma: false, slots: 2 });
	m.systems.push(s);
	numberAll(m);
	return { m, s };
}

test("Type-C system form edits the system identifier and channel map", () => {
	const m = empty(), s = newSystem(m, 15, "FleetTalk");
	s.entries.push({ cls: 1, group: 0, siteCode: 8, rate9600: false, direct: false });
	s.entries.push({ cls: 0, group: 0, control: true, chan: 691, rxHz: 463206250, txHz: 0 });
	m.systems.push(s);
	numberAll(m);
	const form = openSystem(m, s);
	assert.equal(form.input("transmit").disabled, true);
	assert.equal(form.input("ownId").disabled, false);
	form.type("ownId", "1234");
	assert.ok(form.heads().includes("editor.nxdnc.assignment"));
	assert.ok(form.heads().includes("editor.nxdnc.control"));
	form.type("sys.systemCode", "F");
	form.typeCell("editor.nxdnc.channel_number", "733");
	form.typeCell("editor.col.rx", "463.46875");
	form.save();
	assert.equal(form.dlg.open, false);
	assert.equal(s.fields.systemCode, 15);
	assert.equal(s.ownId, 1234);
	assert.deepEqual(s.entries.find(({ cls }) => cls === 0), {
		cls: 0, group: 0, control: true, chan: 733, rxHz: 463468750, txHz: 0,
	});
});

test("system form: a blocked network ID, as it is typed, locks Transmit and hides what only a transmitter reads (#1062)", () => {
	const { m, s } = trunked();
	const form = openSystem(m, s);
	const open = ["editor.modes.tx0", "editor.modes.tx1", "editor.modes.tx2"];
	assert.deepEqual(form.choices("transmit"), open);
	assert.equal(form.row("ownId").hidden, false);
	assert.ok(form.heads().includes("editor.col.tx") && form.heads().includes("editor.p25.tx_offset"));
	assert.ok(!form.note().some((x) => x.includes("editor.p25.no_tx_")));

	form.type("sys.wacn", "bee5a");
	assert.deepEqual(form.choices("transmit"), ["editor.modes.tx0"], "one choice, listen only");
	assert.equal(form.input("transmit").disabled, true);
	assert.equal(form.row("ownId").hidden, true);
	assert.ok(form.note().includes('editor.p25.no_tx_wacn {"id":"BEE5A"}'), "one notice, naming the WACN as typed");
	assert.ok(!form.note().some((x) => x.includes("editor.p25.no_tx_sysid")));
	assert.ok(form.dlg.find((e) => e.className === "form-note notice bad" && !e.hidden), "drawn as a callout");
	// right under the identity fields that trigger it: after the NAC, before the control channel table and Transmit
	const order = all(form.dlg, (e) => e.id === "f-sys.ccNac" || e.className === "form-note notice bad" || e.tagName === "TABLE" || e.id === "f-transmit")
		.map((e) => (e.tagName === "TABLE" ? "table" : e.id || "notice"));
	assert.deepEqual(order.slice(0, 3), ["f-sys.ccNac", "notice", "table"], "the notice sits between the identity and the control channels");
	assert.ok(order.indexOf("f-transmit") > order.indexOf("notice"));
	assert.ok(!form.heads().includes("editor.col.tx") && !form.heads().includes("editor.p25.tx_offset"), "the TX columns are left out");
	assert.ok(form.heads().includes("editor.col.rx"), "receiving is all still there");

	// the identity changed back: what was chosen and entered returns
	form.type("sys.wacn", "12345");
	assert.deepEqual(form.choices("transmit"), open);
	assert.equal(form.input("transmit").selectedIndex, 1, "transmit, after registering, as before");
	assert.equal(form.input("transmit").disabled, false);
	assert.equal(form.row("ownId").hidden, false);
	assert.equal(form.input("ownId").value, "1234567");
	assert.ok(form.heads().includes("editor.col.tx") && form.heads().includes("editor.p25.tx_offset"));

	// the system ID alone blocks too
	form.type("sys.sysid", "00a");
	assert.deepEqual(form.choices("transmit"), ["editor.modes.tx0"]);
	assert.ok(form.note().includes('editor.p25.no_tx_sysid {"id":"00A"}'), "the notice names the system ID");

	// both match: the WACN is named
	form.type("sys.wacn", "beeff");
	assert.ok(form.note().includes('editor.p25.no_tx_wacn {"id":"BEEFF"}'));
});

test("system form: a blocked system saves as listen only, its transmit values kept; a TX cell left out can't refuse the save", () => {
	const { m, s } = trunked();
	const form = openSystem(m, s);
	form.typeCell("editor.col.tx", "not a frequency");
	form.save();
	assert.equal(form.dlg.open, true, "shown, the bad TX frequency refuses the save");

	form.type("sys.wacn", "bee5a");
	form.save();
	assert.equal(form.dlg.open, false, "saved");
	assert.equal(s.fields.wacn, 0xBEE5A);
	const back = decode(encode(m)).systems[0];
	assert.equal(back.tx, false, "written listen only");
	assert.equal(back.ownId, 1234567);
	assert.equal(back.entries.find((e) => e.cls === 0).txHz, 806012500, "the stored TX frequency, not the text that didn't parse");
	assert.equal(back.entries.find((e) => e.cls === 2).txOffsetHz, -45000000);
});

// ---- A pasted list of traffic keys (keypaste.js)

const { readKeyList } = await import("../static/js/editor/keypaste.js");
const { aesSystem } = await import("../static/js/codeplug/mode_aes.js");
const { p25Traffic } = await import("../static/js/codeplug/mode_p25.js");
const { tetraSystem } = await import("../static/js/codeplug/mode_tetra.js");
const { nxdnConvSystem } = await import("../static/js/codeplug/mode_nxdn.js").then((x) => ({ nxdnConvSystem: Object.values(x).find((y) => y?.traffic) }));

test("key list: separators, names and a heading; new, replaced and unchanged keys", () => {
	const A = "ab".repeat(32), rows = [{ algorithm: 0x25, id: 2, key: "CD".repeat(32), slot: 0x1905, flags: 1 },
		{ algorithm: 0x21, id: 1, key: "0102030405", slot: 0x1906, flags: 0 }, { algorithm: 0x25, _text: { id: "7", key: "typing" } }];
	const before = JSON.stringify(rows);
	const r = readKeyList(`\uFEFFKey ID, algorithm, key\r\n1, arc4, 01 02 03 04 05\r\n\r\n2;AES-256;${A}\n3\taes 256\t"${A}"\t\t\n7,AES,${A}\n`, aesSystem.traffic, rows, t);
	assert.deepEqual([r.added, r.replaced, r.same, r.errors], [1, 2, 1, []]);
	assert.deepEqual(r.rows[0], { algorithm: 0x25, id: 2, key: A.toUpperCase(), slot: 0x1905, flags: 1 }, "keeps its place and flags");
	assert.deepEqual(r.rows[2], { algorithm: 0x25, id: 7, key: A.toUpperCase() }, "a row still being typed takes the key");
	assert.deepEqual(r.rows[3], { algorithm: 0x25, id: 3, key: A.toUpperCase() });
	assert.equal(JSON.stringify(rows), before, "the table is left alone");
});

test("key list: every bad line is named, and what was in it isn't repeated", () => {
	const r = readKeyList("1,ARC4,0102030405\n1,ARC4,0102030406\n256,ARC4,0102030405\n,ARC4,0102030405\n3,DES,0102030405\n4,ARC4,DEADBEEF\n5,ARC4\n6,ARC4,", aesSystem.traffic, [], t);
	assert.equal(r.errors.length, 7);
	r.errors.forEach((e, i) => assert.ok(e.startsWith(`editor.keylist.line {"n":${i + 2},`), e));
	assert.ok(!/DEADBEEF|010203/.test(r.errors.join()));
	const many = readKeyList("1,x\n".repeat(20), aesSystem.traffic, [], t);
	assert.deepEqual([many.errors.length, many.more], [8, 12]);
});

test("key list: each mode's own table", () => {
	const A = "11".repeat(32);
	const p25 = readKeyList(`4660,${A}\n2,AES256,${A}`, p25Traffic, [], t);
	assert.deepEqual([p25.errors, p25.rows.map((k) => k.id)], [[], [4660, 2]]);
	assert.equal(readKeyList(`2,ARC4,${A}`, p25Traffic, [], t).errors.length, 1);
	const full = Array.from({ length: 17 }, (_, i) => `${i},${A}`).join("\n");
	assert.deepEqual(readKeyList(full, p25Traffic, [], t).errors, ['editor.keylist.full {"max":16}']);
	const tetra = readKeyList("1,0123456789ABCDEF0011\n4,0123456789ABCDEF0011", tetraSystem.traffic, [], t);
	assert.deepEqual([tetra.added, tetra.errors.length], [1, 1]);
	const nx = readKeyList(`9,scrambler,5\n9,AES,${A}\n10,Scrambler,40000`, nxdnConvSystem.traffic, [], t);
	assert.deepEqual([nx.added, nx.errors.length, nx.rows[0].seed, nx.rows[1].key], [2, 1, 5, A]);
});

test("system form: a pasted list goes into the table, and into the system on Save", () => {
	const m = empty();
	const s = Object.assign(newSystem(m, 5, "Site"), { trafficKeys: [{ id: 1, key: "AA".repeat(32), slot: 0x1900, flags: 0 }] });
	m.systems.push(s);
	numberAll(m);
	const form = openSystem(m, s);
	const btn = (text) => form.dlg.find((e) => e.tagName === "BUTTON" && e.textContent === text);
	btn("editor.keylist.open").click();
	const box = form.dlg.find((e) => e.tagName === "TEXTAREA");
	const paste = (text) => {
		box.value = text;
		box.dispatch("input");
	};
	paste("1,AES,00\n2,ARC4,0102030405");
	assert.equal(btn("editor.keylist.apply").disabled, true, "nothing goes in while a line is wrong");
	paste(`1,AES,${"BB".repeat(32)}\n2,ARC4,0102030405`);
	btn("editor.keylist.apply").click();
	assert.equal(box.value, "", "the list isn't left in view");
	assert.equal(s.trafficKeys[0].key, "AA".repeat(32), "the system waits for Save");
	form.save();
	assert.deepEqual(s.trafficKeys.map(({ id, algorithm, key, slot }) => [id, algorithm, key, slot]),
		[[1, 0x25, "BB".repeat(32), 0x1900], [2, 0x21, "0102030405", undefined]]);
});

test("channel form: a DMR channel offers its own Basic Privacy key and saves it (#21)", () => {
	const m = empty();
	const c = { ...newChannel({ name: "A", mode: "dmr" }), number: 1 };
	m.channels.push(c);
	let saved = null;
	const form = openForm(channelForm(m, t, { features: "FM,DMR" }), c, (work) => (saved = work));
	const select = form.dlg.find((e) => e.id === "f-privacy");
	assert.ok(select, "the field is there");
	const row = form.dlg.find((e) => String(e.className).startsWith("form-row") && e.find((x) => x.id === "f-privacy"));
	assert.equal(!!row.hidden, false, "shown for a DMR channel");
	assert.equal(select.children.length, 257, "the radio's key, off, and keys 1 to 255");
	select.selectedIndex = 2 + 4;	// key 5
	form.dlg.find((e) => e.tagName === "BUTTON" && e.textContent === "editor.save_record").click();
	assert.equal(saved.privacy, 5);
});

// Every way a DMR channel can be encrypted or not, the broken ones too: an AES/ARC4 channel without its system or key
// can't transmit, and must not turn into a clear one
function encryptionStates() {
	const m = empty();
	const a = newSystem(m, 5, "One"), b = newSystem(m, 5, "Two");
	a.trafficKeys = [{ id: 7, key: "AB".repeat(32) }, { id: 7, algorithm: 0x21, key: "0102030405" }];
	b.trafficKeys = [{ id: 1, key: "CD".repeat(32) }];
	m.systems.push(a, b);
	const add = (name, extra) => m.channels.push(Object.assign(newChannel({ name, mode: "dmr", rxHz: 461462500, txHz: 461462500 }), extra));
	const aes = (system, id) => ({ kind: 5, system, params: { id }, tagTx: true, rxOnly: true });
	add("Radio", {});
	add("Off", { privacy: -1 });
	add("Basic", { privacy: 5 });
	add("Rx basic", { privacy: 255, rxOnly: true });
	add("AES", aes(a, 7));
	add("ARC4", aes(b, 1));
	m.channels.at(-1).system = a;
	m.channels.at(-1).params = { id: 256 + 7 };
	add("AES rx", { ...aes(a, 7), tagTx: false });
	add("AES and basic", { ...aes(a, 7), privacy: 9 });
	add("No key", aes(a, null));
	add("Other's key", aes(b, 7));
	add("Lost system", aes(b, 1));
	add("No system", aes(null, 7));
	add("FM", { mode: "fm" });
	numberAll(m);
	syncModes(m);
	return m;
}

for (const features of [null, "FM,DMR,DMR_AES", "FM,DMR"]) {
	test(`channel form: opening and saving a DMR channel changes nothing, features ${features}`, () => {
		const m = encryptionStates();
		const lost = m.channels.find((c) => c.name === "Lost system");
		lost.system = 9;	// a system the codeplug doesn't have
		const seen = [];
		for (const c of m.channels) {
			const before = { ...c, params: c.params && { ...c.params } };
			let saved = null;
			openForm(channelForm(m, t, { features }), c, (work) => (saved = work)).save();
			assert.ok(saved, `${c.name} saved`);
			for (const k of ["kind", "mode", "system", "tagTx", "rxOnly", "params"]) assert.deepEqual(saved[k], before[k], `${c.name}: ${k}`);
			assert.equal(saved.privacy ?? 0, before.privacy ?? 0, c.name);
			seen.push(c.name);
		}
		assert.equal(seen.length, 13);
	});
}

test("channel form: a codeplug whose channels are only opened and saved is the same byte for byte", () => {
	const m = encryptionStates();
	m.channels = m.channels.filter((c) => c.system !== null || c.kind !== 5);	// one with no system can't be written
	const bytes = encode(m).bytes;
	const back = decode(encode(m));
	for (const c of back.channels) {
		openForm(channelForm(back, t, { features: "FM,DMR,DMR_AES" }), c, (work) => Object.assign(c, work)).save();
		syncModes(back);
	}
	assert.equal(back.channels.filter((c) => c.kind === 5).length, 7);
	assert.deepEqual(encode(back).bytes, bytes);
});

test("channel form: a system that is missing shows as missing, and None says what the channel becomes", () => {
	const m = encryptionStates();
	const form = (name) => {
		const c = m.channels.find((x) => x.name === name);
		let saved = null;
		const f = openForm(channelForm(m, t, { features: "FM,DMR,DMR_AES" }), c, (work) => (saved = work));
		const shown = () => f.choices("k5.system")[f.input("k5.system").selectedIndex];
		const note = () => f.dlg.find((e) => String(e.className).startsWith("form-note") && !e.hidden && e.textContent.startsWith("editor.encryption"))?.textContent ?? "";
		return { ...f, shown, note, saved: () => (f.save(), saved) };
	};
	const none = form("No system");
	assert.equal(none.shown(), "editor.encryption.no_system");
	assert.equal(none.note(), "editor.encryption.no_tx");
	none.pick("k5.system", "Two");
	none.pick("k5.system", "editor.encryption.no_system");
	assert.deepEqual([none.saved().kind, none.saved().system], [5, null]);
	assert.equal(form("No key").note(), "editor.encryption.no_tx");

	const clear = form("AES");
	assert.equal(clear.note(), "");
	clear.pick("k5.system", "editor.none");
	assert.match(clear.note(), /^editor\.encryption\.now_radio/);
	clear.pick("privacy", "editor.privacy.off");
	assert.match(clear.note(), /^editor\.encryption\.now_clear/);
	clear.pick("privacy", 'editor.privacy.key {"n":5}');
	assert.match(clear.note(), /^editor\.encryption\.now_basic/);
	const s = clear.saved();
	assert.deepEqual([s.kind, s.mode, s.system, s.rxOnly, s.privacy], [0, "dmr", null, false, 5]);

	// back and forth through another mode: the missing system isn't lost
	const lost = form("No system");
	lost.pick("mode", "FM");
	lost.pick("mode", "DMR");
	assert.equal(lost.saved().kind, 5);
});

test("channel form: without the mode in the radio there is no System; without a system it says where to add one", () => {
	const m = empty(), c = newChannel({ name: "A", mode: "dmr" });
	m.channels.push(c);
	numberAll(m);
	const old = openForm(channelForm(m, t, { features: "FM,DMR" }), c, () => {});
	assert.equal(old.dlg.find((e) => e.id === "f-k5.system"), null);
	assert.ok(old.input("privacy"));
	const f = openForm(channelForm(m, t, { features: "FM,DMR,DMR_AES" }), c, () => {});
	assert.ok(f.dlg.find((e) => !e.hidden && e.textContent === "editor.encryption.add_system"));
});
