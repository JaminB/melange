import assert from "node:assert/strict";
import { test } from "node:test";
import type { DllInfo, GameCheck, MelangeState, SetupStatus, Verdict } from "../../src/launcher/api";
import { LauncherErrorCode, phoneStatusOf } from "../../src/launcher/api";
import { busyNotice, checkCopy, errorCopy, findCopy, guestsText, loaderChecklistLine, loaderCopy, melangeCopy, PARTY_CODE, partyFullText, planLine, vanillaFoundText, vanillaOthers, vanillaVerifyText, viewSaidText, WAYS } from "../../src/launcher/copy";

const VERDICTS: Verdict[] = ["ok", "wrongBuild", "noExe", "notFound", "unreadable"];
const check = (verdict: Verdict, extra: Partial<GameCheck> = {}): GameCheck =>
  ({ path: "C:\\Games\\WUM", verdict, store: "steam", running: false, writable: true, ...extra });

test("checkCopy: every verdict has a non-empty title and body", () => {
  for (const v of VERDICTS) {
    const c = checkCopy(check(v, v === "unreadable" ? { error: "Access is denied." } : {}));
    assert.ok(c.title.length > 0, v);
    assert.ok(c.body.length > 0, v);
  }
});

test("checkCopy: wrongBuild names the build and shows the expected hash", () => {
  const c = checkCopy(check("wrongBuild", { exe: { size: 123, timestamp: 1, sha256: "abcdef0123456789" } }));
  assert.ok(/#1077/.test(c.body.join(" ")));
  assert.ok(/041c8c/.test(c.body.join(" ")));
});

test("checkCopy: wrongBuild shows the found file's size and hash next to the expected ones", () => {
  const withHash = checkCopy(check("wrongBuild", { exe: { size: 5820224, timestamp: 1, sha256: "b".repeat(64) } }));
  const detail = withHash.body[withHash.body.length - 1];
  assert.ok(/Expected:.*size.*SHA-256/.test(detail), detail);
  assert.ok(/Found:.*5,820,224 bytes, SHA-256/.test(detail), detail);
});

test("checkCopy: wrongBuild without a computed hash still shows the found size", () => {
  // The engine skips hashing when the size alone already rules the build out (no profile matches).
  const noHash = checkCopy(check("wrongBuild", { exe: { size: 9999, timestamp: 1 } }));
  const detail = noHash.body[noHash.body.length - 1];
  assert.ok(/Found: size 9,999 bytes$/m.test(detail), detail);
  assert.ok(!/Found:.*SHA-256/.test(detail), detail);
});

test("busyNotice: names the label and shows progress when known", () => {
  assert.equal(busyNotice({ action: "recommended", step: 1, of: 2, label: "Installing Sunstone…" }), "Installing Sunstone… (1 of 2)");
  assert.equal(busyNotice({ action: "recommended", step: 0, of: 0, label: "Installing plugins…" }), "Installing plugins…");
  assert.ok(busyNotice({ action: "recommended", step: 0, of: 0, label: "" }).length > 0, "falls back to non-empty copy");
});

test("findCopy: none, one and several candidates", () => {
  assert.ok(/couldn't find/.test(findCopy([]).title));
  assert.ok(/found your game/.test(findCopy([{ path: "a", source: "steam", check: check("ok", { path: "a" }) }]).title));
  const several = findCopy([
    { path: "a", source: "steam", check: check("ok", { path: "a" }) },
    { path: "b", source: "manual", check: check("ok", { path: "b" }) },
  ]);
  assert.ok(/more than one/.test(several.title));
});

function dll(kind: DllInfo["kind"], extra: Partial<DllInfo> = {}): DllInfo {
  return { file: "dinput8.dll", sha256: "x".repeat(64), size: 139264, kind, known: true, ours: false, ...extra };
}

test("loaderCopy: none with no other loader asks to add UAL", () => {
  const c = loaderCopy({ state: "none" }, []);
  assert.ok(c.title && c.body.length);
  assert.ok(/Ultimate ASI Loader/.test(c.body[0]));
});

test("loaderCopy: none with a UAL under another name reuses it", () => {
  const c = loaderCopy({ state: "none" }, [dll("ual", { file: "version.dll" })]);
  assert.ok(/version\.dll/.test(c.body[0]));
});

test("loaderCopy: ual at dinput8.dll is reused", () => {
  const c = loaderCopy({ state: "ual", dll: dll("ual", { version: "9.7.4" }) }, []);
  assert.ok(/already installed/.test(c.body[0]));
});

test("loaderCopy: every other dll kind has a non-empty title and body", () => {
  for (const kind of ["microsoft", "reshade", "specialk", "other"] as DllInfo["kind"][]) {
    const c = loaderCopy({ state: "other", dll: dll(kind, { description: "Something 1.0" }) }, []);
    assert.ok(c.title.length > 0, kind);
    assert.ok(c.body.length > 0, kind);
  }
});

function status(partial: Partial<SetupStatus["melange"]> = {}): SetupStatus {
  return {
    game: null, running: false, melangeLoaded: false, loader: { state: "none" }, otherLoaders: [],
    melange: { state: "missing", duplicates: [], ...partial }, ini: { present: false, missingKeys: 0 }, legacy: [],
    payload: { ok: true, version: "0.4.0", missing: [], fromGameFolder: false }, backups: [],
  };
}

test("loaderChecklistLine: stays short and reflects the replace choice", () => {
  assert.ok(/Add Ultimate ASI Loader/.test(loaderChecklistLine({ state: "none" }, [], false)));
  assert.ok(/version\.dll/.test(loaderChecklistLine({ state: "none" }, [dll("ual", { file: "version.dll" })], false)));
  assert.ok(/already installed/.test(loaderChecklistLine({ state: "ual", dll: dll("ual", { version: "9.7.4" }) }, [], false)));
  const other = { state: "other" as const, dll: dll("reshade", { description: "ReShade 6.3.0" }) };
  assert.ok(/Choose what to do/.test(loaderChecklistLine(other, [], false)));
  assert.ok(/Replace ReShade 6\.3\.0/.test(loaderChecklistLine(other, [], true)));
});

test("melangeCopy: every state has a non-empty title", () => {
  const states: MelangeState[] = ["missing", "installed", "disabled", "older", "newer", "damaged"];
  for (const s of states) {
    const c = melangeCopy(status({ state: s, version: "0.3.1" }), "0.4.0");
    assert.ok(c.title.length > 0, s);
  }
});

test("errorCopy: every documented code has a non-empty title and body", () => {
  for (const code of Object.values(LauncherErrorCode)) {
    const c = errorCopy(code, { message: "detail", why: "detail", missing: ["melange.asi"], path: "dinput8.dll" });
    assert.ok(c.title.length > 0, String(code));
    assert.ok(c.body.length > 0, String(code));
  }
  const unknown = errorCopy(-99999);
  assert.ok(unknown.title.length > 0);
});

test("planLine: every op renders a readable verb", () => {
  for (const op of ["add", "replace", "remove", "backup", "merge", "keep"] as const) {
    const line = planLine({ op, path: "melange.asi", detail: "0.4.0" });
    assert.ok(/melange\.asi/.test(line));
    assert.ok(line.length > "melange.asi".length);
  }
});

test("vanillaFoundText: names frameworks, counts plugins and the rest", () => {
  const groups = [{ id: "melange", label: "Melange", files: 9 }, { id: "renewation", label: "Renewation HD 0.2A2", files: 200 },
    { id: "wumpatch", label: "WUMPatch", files: 3 }, { id: "asi", label: "ASI plugins", files: 3 }, { id: "other", label: "Other files", files: 12 }];
  assert.equal(vanillaFoundText(groups), "Melange, Renewation HD 0.2A2, WUMPatch, 3 ASI plugins and 12 other files not part of the game");
  assert.equal(vanillaFoundText([{ id: "asi", label: "ASI plugins", files: 1 }]), "1 ASI plugin");
  assert.equal(vanillaFoundText([]), "");
  assert.deepEqual(vanillaOthers(groups).map((g) => g.id), ["renewation", "wumpatch", "asi"]);
});

test("guestsText: who else is connected, by name", () => {
  assert.deepEqual(phoneStatusOf({}).guests, []);
  assert.equal(guestsText([]), null);
  assert.equal(guestsText(["Anna"]), "Also connected: Anna.");
  assert.equal(guestsText(["Anna", "Ben", "Cleo"]), "Also connected: Anna, Ben and Cleo.");
  assert.equal(guestsText([""]), "Also connected: one other player.");
  assert.equal(guestsText(["", "Anna", ""]), "Also connected: Anna and 2 more players.");
});

test("phoneStatusOf: a party's code is there only while it can be used, and only if it is a guest's", () => {
  const link = "https://app.example/#p=2&r=AAAA&h=BBBB&s=CCCC&j=DDDD&g=1", qr = ["101", "010", "111"], now = 1797556000000;
  const of = (guestCode: unknown, more = {}) => phoneStatusOf({ running: true, paired: true, phoneOnline: true, message: "", guests: ["Sam"], ...more, guestCode }, now).guestCode;
  assert.deepEqual(of({ link, qr, expiresAt: now + 1 }), { link, qr });
  assert.deepEqual(of({ link, qr }), { link, qr }, "no end given: the helper takes it away");
  assert.equal(of({ link, qr, expiresAt: now }), undefined, "run out");
  // A helper from before parties, one between two codes, and junk: no party, and nothing else is lost.
  for (const none of [undefined, null, "", 1, [], {}, { link }, { qr }, { link, qr: [] }, { link, qr: "101" }]) assert.equal(of(none), undefined, JSON.stringify(none));
  assert.deepEqual(phoneStatusOf({ paired: true, guests: ["Sam"], guestCode: 7 }).guests, ["Sam"]);
  // The owner's own code, the party's link, a lobby's, and a link that only mentions p=2 elsewhere.
  for (const p of ["p=1&r=A", "p=3&r=A", "p=4&r=A", "r=A", "p=1&x=p=2", "p=22"]) assert.equal(of({ link: `https://app.example/#${p}`, qr }), undefined, p);
  assert.equal(of({ link: "https://app.example/?p=2", qr }), undefined);
  // Not a whole code: nothing rather than one that no camera reads.
  for (const bad of [["101", "010"], ["101", "01", "111"], ["101", "0x0", "111"], ["101", 5, "111"]]) assert.equal(of({ link, qr: bad }), undefined, JSON.stringify(bad));
  // The two codes are never mixed up: the owner's stays at the top, the guest's in its own field.
  const both = phoneStatusOf({ paired: true, link: "https://app.example/#p=1&r=A", qr: ["11", "11"], guestCode: { link, qr } }, now);
  assert.equal(both.link, "https://app.example/#p=1&r=A");
  assert.deepEqual([both.qr, both.guestCode], [["11", "11"], { link, qr }]);
  assert.equal(phoneStatusOf({ paired: true, guestCode: { link, qr } }, now).link, undefined);
});

test("the two ways: both named, and a party is full with three guests", () => {
  assert.deepEqual([WAYS.party.name, WAYS.net.name], ["Phone party", "Network game"]);
  for (const s of [WAYS.party.text, WAYS.net.text, ...Object.values(PARTY_CODE)]) assert.ok(s && !/\b(local|online)\b/i.test(s), s);
  assert.equal(partyFullText(["Sam", "Alex"]), null);
  assert.match(partyFullText(["Sam", "Alex", ""]) ?? "", /full/);
});

test("viewSaidText: a No to Windows' prompt is said, with what the phone shows now", () => {
  assert.equal(phoneStatusOf({ view: "ask", viewSaid: "refused" }).viewSaid, "refused");
  for (const none of ["", "maybe", undefined]) assert.equal(phoneStatusOf({ view: "ask", viewSaid: none }).viewSaid, undefined);
  assert.match(viewSaidText("refused", "ask"), /nothing changed\. .*map/);
  assert.match(viewSaidText("refused", "allowed"), /still show the game/);
  assert.ok(viewSaidText("failed", "ask") !== viewSaidText("refused", "ask"));
});

test("vanillaVerifyText: Steam verifies, other stores are told to verify or reinstall", () => {
  assert.ok(/Steam verifies/.test(vanillaVerifyText("steam")));
  assert.ok(/Steam is verifying/.test(vanillaVerifyText("steam", true)));
  assert.ok(/Verify integrity of game files/.test(vanillaVerifyText("steam", false)));
  assert.ok(/GOG Galaxy or reinstall/.test(vanillaVerifyText("gog")));
  assert.ok(/GOG Galaxy or reinstall/.test(vanillaVerifyText("unknown", true)));
});
