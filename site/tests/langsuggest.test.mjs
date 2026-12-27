// SPDX-License-Identifier: MIT
// Copyright (c) 2026 M17Forge contributors
// The language of a release image, when each image has one (site/static/js/flasher/langsuggest.js)
import test from "node:test";
import assert from "node:assert/strict";
import { releaseLanguages, presetLanguage } from "../static/js/flasher/langsuggest.js";

const rel = (language, version = "v2", git = "bbbb222") => ({ language, version, git });
const NEW = [rel("pt"), rel("es"), rel("en"), rel("es")];
const ALL = [{ version: "v1", git: "aaaa111" }, ...NEW];

test("the languages of the images, English first; none to pick in images of several languages", () => {
	assert.deepEqual(releaseLanguages(NEW), ["en", "es", "pt"]);
	assert.deepEqual(releaseLanguages([rel("en")]), []);
	assert.deepEqual(releaseLanguages([{ version: "v1" }]), []);
	assert.equal(presetLanguage([{ version: "v1" }], ["es"]), null);
});

test("a first installation takes the browser's language, else English", () => {
	assert.equal(presetLanguage(NEW, ["pt-BR", "es"]), "pt");
	assert.equal(presetLanguage(NEW, ["de", "es-MX"]), "es");
	assert.equal(presetLanguage(NEW, ["de"]), "en");
	assert.equal(presetLanguage(NEW, undefined), "en");
});

test("an update keeps the radio's language", () => {
	assert.equal(presetLanguage(NEW, ["en"], { git: "bbbb222", start: "es" }, ALL), "es");
	assert.equal(presetLanguage(NEW, ["es"], { git: "bbbb222", start: "en" }, ALL), "en");	// English picked by hand
	// an image of several languages starts in English unless told: that says nothing of the user
	assert.equal(presetLanguage(NEW, ["es"], { git: "aaaa111", start: "en" }, ALL), "es");
	assert.equal(presetLanguage(NEW, ["es"], { git: "aaaa111", start: "zh" }, ALL), "es");
});
