// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// What the tools keep in the radio's data flash (core/apps/app_store.h): FT8's stations and SSTV's pictures, read over the
// fast codeplug protocol, and the files made of them. No page: tests/radio-files.test.mjs

import { FastLink, FastError, BLOCK } from "./codeplug/fastlink.js";
import { concat, crc32, u16le, u32le } from "./flasher/bytes.js";

const AREA = 0x880000;		// from the image's start, what the protocol addresses
const PICS = AREA + 0x20000, SLOT = 0x5000, SLOTS = 12, PIC_MAGIC = 0x43495037, PIC_HEAD = 64;
const LOG = AREA + 0x60000, LOG_BLOCKS = 16, RECORD = 32;
const BLANK = new Uint8Array(BLOCK).fill(0xFF);

const ascii = (d) => { let s = ""; for (const c of d) { if (c < 0x20 || c > 0x7E) break; s += String.fromCharCode(c); } return s; };

// [{call, grid, hz, snr, time}] in the order they were heard. time: the radio's local time in seconds, 0 not known
export function parseLog(d) {
	const out = [];
	for (let o = 0; o + RECORD <= d.length; o += RECORD) {
		const r = d.subarray(o, o + RECORD), seq = u32le(r, 0);
		if (seq === 0xFFFFFFFF || crc32(r.subarray(0, 24)) !== u32le(r, 24)) continue;
		out.push({ seq, time: u32le(r, 4), hz: u32le(r, 8), call: ascii(r.subarray(12, 23)), snr: r[23] << 24 >> 24, grid: ascii(r.subarray(28, 32)) });
	}
	return out.sort((a, b) => a.seq - b.seq);
}

// {mode, w, h, hz, time, linesDone, lines, pixels}, or null. pixels: RGB332
export function parsePicture(d) {
	if (u32le(d, 0) !== PIC_MAGIC || crc32(d.subarray(0, 60)) !== u32le(d, 60)) return null;
	const w = u16le(d, 16), h = u16le(d, 18), pixels = d.slice(PIC_HEAD, PIC_HEAD + w * h);
	if (pixels.length !== w * h || crc32(pixels) !== u32le(d, 40)) return null;
	return { seq: u32le(d, 4), time: u32le(d, 8), hz: u32le(d, 12), w, h, linesDone: u16le(d, 20), lines: u16le(d, 22), mode: ascii(d.subarray(24, 40)), pixels };
}

async function open(link) {
	const fast = new FastLink(link);
	if (!await fast.info()) return null;
	try {
		await fast.sums(LOG, 1);
	} catch (e) {
		if (e instanceof FastError) return null;	// a radio without the tools has no such area
		throw e;
	}
	return fast;
}

// {log, pictures}, or null from a radio that keeps none
export async function readFiles(link, progress = () => {}) {
	const fast = await open(link);
	if (!fast) return null;
	const pictures = [], heads = [];
	const sums = await fast.sums(LOG, LOG_BLOCKS);
	const full = sums.filter((s) => !s.blank);
	for (let i = 0; i < SLOTS; i++) heads.push(await fast.read(PICS + i * SLOT));
	const some = heads.map((d, i) => ({ d, i })).filter(({ d }) => u32le(d, 0) === PIC_MAGIC);
	const total = full.length + some.length * (SLOT / BLOCK - 1);
	let done = 0, log = new Uint8Array(0);
	for (const s of full) {
		log = concat(log, await fast.read(s.addr));
		progress(++done, total);
	}
	for (const { d, i } of some) {
		let all = d;
		for (let o = BLOCK; o < SLOT; o += BLOCK) {
			all = concat(all, await fast.read(PICS + i * SLOT + o));
			progress(++done, total);
		}
		const p = parsePicture(all);
		if (p) pictures.push(p);
	}
	return { log: parseLog(log), pictures: pictures.sort((a, b) => a.seq - b.seq) };
}

// Everything of both off the radio
export async function clearFiles(link) {
	const fast = await open(link);
	if (!fast) return;
	const blocks = [...await fast.sums(PICS, SLOTS * SLOT / BLOCK), ...await fast.sums(LOG, LOG_BLOCKS)].filter((s) => !s.blank);
	if (!blocks.length) return;
	await fast.begin(false);
	try {
		for (const s of blocks) await fast.write(s.addr, BLANK);
		await fast.commit();
	} catch (e) {
		await fast.abort();
		throw e;
	}
}

// --- Files ---

const two = (n) => String(n).padStart(2, "0");

// The radio's local time as text
export function localText(time) {
	if (!time) return "";
	const d = new Date(time * 1000);
	return `${d.getUTCFullYear()}-${two(d.getUTCMonth() + 1)}-${two(d.getUTCDate())} ${two(d.getUTCHours())}:${two(d.getUTCMinutes())}`;
}

// UTC, taking the radio's clock to be in this computer's time zone
function utc(time) {
	const d = new Date(time * 1000);
	return new Date(d.getUTCFullYear(), d.getUTCMonth(), d.getUTCDate(), d.getUTCHours(), d.getUTCMinutes(), d.getUTCSeconds());
}

const BANDS = [[14e6, 14.35e6, "20m"], [18.068e6, 18.168e6, "17m"], [21e6, 21.45e6, "15m"], [24.89e6, 24.99e6, "12m"], [28e6, 29.7e6, "10m"],
	[50e6, 54e6, "6m"], [70e6, 71e6, "4m"], [144e6, 148e6, "2m"], [430e6, 440e6, "70cm"]];
export const band = (hz) => BANDS.find(([a, b]) => hz >= a && hz <= b)?.[2] ?? "";

const GRID = /^[A-R]{2}[0-9]{2}$/;
const center = (g) => [(g.charCodeAt(1) - 65) * 10 + Number(g[3]) - 89.5, (g.charCodeAt(0) - 65) * 20 + Number(g[2]) * 2 - 179];

// Between two locators' middles, or null
export function km(a, b) {
	if (!GRID.test(a) || !GRID.test(b)) return null;
	const [[p, l], [q, m]] = [center(a), center(b)].map((c) => c.map((v) => v * Math.PI / 180));
	const s = Math.sin((q - p) / 2) ** 2 + Math.cos(p) * Math.cos(q) * Math.sin((m - l) / 2) ** 2;
	return Math.round(2 * 6371 * Math.asin(Math.min(1, Math.sqrt(s))));
}

export function csv(log, home = "") {
	const rows = log.map((r) => [localText(r.time), r.call, r.grid, km(home, r.grid) ?? "", (r.hz / 1e6).toFixed(3), band(r.hz), "FT8", r.snr]);
	return [["local_time", "call", "locator", "km", "mhz", "band", "mode", "snr_db"], ...rows].map((r) => r.join(",")).join("\r\n") + "\r\n";
}

// Stations heard, not contacts: SWL says so
export function adif(log) {
	const f = (name, v) => (v === "" ? "" : `<${name}:${String(v).length}>${v} `);
	const head = `Stations heard with M17Forge, not contacts\n${f("ADIF_VER", "3.1.4")}${f("PROGRAMID", "M17Forge")}<EOH>\n`;
	return head + log.map((r) => {
		const iso = r.time ? utc(r.time).toISOString() : "";
		return f("CALL", r.call) + f("GRIDSQUARE", r.grid) + f("QSO_DATE", iso.slice(0, 10).replaceAll("-", "")) + f("TIME_ON", iso.slice(11, 19).replaceAll(":", "")) +
			f("FREQ", (r.hz / 1e6).toFixed(3)) + f("BAND", band(r.hz)) + f("MODE", "FT8") + f("RST_RCVD", (r.snr < 0 ? "-" : "+") + two(Math.abs(r.snr))) +
			f("SWL", "Y") + f("COMMENT", "Heard with M17Forge") + "<EOR>\n";
	}).join("");
}

// The farthest, a station once: [{...record, km}]
export function farthest(log, home, n) {
	const seen = new Map();
	for (const r of log) {
		const d = km(home, r.grid);
		if (d !== null && !(seen.get(r.call)?.km >= d)) seen.set(r.call, { ...r, km: d });
	}
	return [...seen.values()].sort((a, b) => b.km - a.km).slice(0, n);
}

// RGBA of a picture, for a canvas
export function rgba(p) {
	const out = new Uint8ClampedArray(p.w * p.h * 4);
	p.pixels.forEach((v, i) => out.set([(v >> 5) * 255 / 7, (v >> 2 & 7) * 255 / 7, (v & 3) * 85, 255], i * 4));
	return out;
}
