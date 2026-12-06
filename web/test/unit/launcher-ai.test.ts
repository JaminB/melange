import assert from "node:assert/strict";
import { test } from "node:test";
import { aiKeyTestOf, aiStateOf } from "../../src/launcher/api";
import { aiBackendLine, aiClaudeLine, aiKeyLine } from "../../src/launcher/copy";

const wire = { backend: "auto", active: "claude-code", model: "claude-opus-5-5", apiKey: "set",
  claude: { found: true, version: "2.1.332 (Claude Code)", path: "C:\c\claude.exe" }, melangeIni: true, running: false };

test("aiStateOf: the wire shape, and garbage falls back to safe defaults", () => {
  const s = aiStateOf(wire);
  assert.equal(s.active, "claude-code");
  assert.equal(s.apiKey, "set");
  assert.equal(s.claude.version, "2.1.332 (Claude Code)");
  const g = aiStateOf(null);
  assert.equal(g.active, "none");
  assert.equal(g.apiKey, "unset");
  assert.equal(g.claude.found, false);
  assert.equal(aiStateOf({ apiKey: "banana", active: "x" }).apiKey, "unset");
  assert.equal(aiStateOf({ apiKey: "unreadable" }).apiKey, "unreadable");
});

test("aiStateOf: a refusal is kept, an empty one is dropped", () => {
  assert.equal(aiStateOf({ ...wire, refused: "busy" }).refused, "busy");
  assert.equal(aiStateOf({ ...wire, refused: "" }).refused, undefined);
});

test("aiKeyTestOf: refused, ok, and anything else is an error", () => {
  assert.equal(aiKeyTestOf({ ok: false, state: "refused", message: "Key refused by Anthropic." }).state, "refused");
  assert.equal(aiKeyTestOf({ ok: true, state: "ok", message: "The key works." }).ok, true);
  assert.equal(aiKeyTestOf({ state: "weird" }).state, "error");
  assert.equal(aiKeyTestOf(undefined).ok, false);
});

test("copy: the backend, Claude Code and key lines", () => {
  assert.match(aiBackendLine(aiStateOf(wire)), /Claude Code/);
  assert.match(aiBackendLine(aiStateOf({ ...wire, active: "api" })), /Anthropic API/);
  assert.match(aiBackendLine(aiStateOf({ ...wire, active: "none" })), /No AI backend/);
  assert.match(aiBackendLine(aiStateOf({ ...wire, backend: "off" })), /Off/);
  assert.equal(aiClaudeLine(aiStateOf(wire)), "Found: 2.1.332 (Claude Code)");
  assert.equal(aiClaudeLine(aiStateOf({ claude: { found: false } })), "Not found");
  assert.equal(aiKeyLine(aiStateOf(wire)), "Set");
  assert.equal(aiKeyLine(aiStateOf({ apiKey: "unset" })), "Not set");
  assert.match(aiKeyLine(aiStateOf({ apiKey: "unreadable" })), /another Windows account/);
});
