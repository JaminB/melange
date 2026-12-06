// Tool group "fleet": real game instances for a test, driven from Claude Code. A thin MCP wrapper over the playtest
// harness (tools/playtest/lib/*.mjs, the `pt` CLI's own code): leases, deploys, launches, lobby flows, turns, the
// desync check and the teardown are all pt's. Nothing here is a second implementation; each tool maps its arguments
// to the lib call the matching `pt` command makes and returns the lib's own result.
//
// The lib is loaded at run time from tools/playtest next to this bundle (ERG_MCP_PT_DIR overrides), so the harness has
// one copy. State is pt's: leases live in testenv\.va (one file each), so a restarted erg-mcp finds them again with
// fleet_status, and pt's detached watchdog kills the games at the lease deadline even when this server is gone.
import { ToolError, type Schema, type Tool, type ToolOutput } from "../registry";

// ---------------------------------------------------------------- the pt lib (loaded once, untyped: it is plain .mjs)
/* eslint-disable @typescript-eslint/no-explicit-any */
type Any = any;
interface Pt { cfg: Any; L: Any; G: Any; F: Any; T: Any; D: Any; A: Any; S: Any; Gd: Any; ptMjs: string; }

function rootUrl(): string {
  const o = process.env.ERG_MCP_PT_DIR;
  if (o) {
    const p = o.split("\\").join("/").replace(/\/+$/, "");
    return `file:///${p.replace(/^\/+/, "")}/`;
  }
  return new URL("../../playtest/", import.meta.url).href;
}
const pathOf = (url: string) => decodeURIComponent(new URL(url).pathname).replace(/^\/([A-Za-z]:)/, "$1");

let loaded: Promise<Pt> | undefined;
export function pt(): Promise<Pt> {
  loaded ??= (async () => {
    const root = rootUrl();
    const imp = (f: string): Promise<Any> => import(root + "lib/" + f);
    try {
      const [C, L, G, F, T, D, A, S, Gd] = await Promise.all(["config.mjs", "lease.mjs", "game.mjs", "flows.mjs", "turns.mjs", "deploy.mjs", "assert.mjs", "sys.mjs", "guardian.mjs"].map(imp));
      return { cfg: C.loadConfig(), L, G, F, T, D, A, S: S.default, Gd, ptMjs: pathOf(root + "pt.mjs") };
    } catch (e) {
      loaded = undefined;
      throw new ToolError(`cannot load the playtest harness from ${root}lib (it lives in tools/playtest of the same checkout, or set ERG_MCP_PT_DIR): ${(e as Error).message}`);
    }
  })();
  return loaded;
}

// ---------------------------------------------------------------- helpers
const sleep = (ms: number) => new Promise((r) => setTimeout(r, ms));
const num = (v: unknown, d: number) => (typeof v === "number" && Number.isFinite(v) ? v : d);
const strs = (v: unknown): string[] => (Array.isArray(v) ? v.map(String) : []);
const sec = (v: unknown, d: number, max = 520) => Math.max(1, Math.min(max, num(v, d)));

/** A result as the model sees it: JSON, and an error result when the harness said ok:false. */
function out(o: Record<string, unknown>): ToolOutput {
  return { content: [{ type: "text", text: JSON.stringify(o, null, 1) }], ...(o.ok === false ? { isError: true } : {}) };
}

/** The lease a tool targets: the one named, else the only live lease of this server. */
function leaseOf(p: Pt, id?: unknown): Any {
  if (typeof id === "string" && id) {
    const l = p.L.findLease(p.cfg, { id });
    if (!l) throw new ToolError(`no such lease ${id} (leases end on release, deadline and kill: fleet_status lists the live ones)`);
    return l;
  }
  const mine = p.L.listLeases(p.cfg).filter((l: Any) => l.harnessPid === process.pid);
  if (mine.length === 1) return mine[0];
  throw new ToolError(mine.length ? `this server holds ${mine.length} leases (${mine.map((l: Any) => l.id).join(", ")}): pass lease` : "no lease: run fleet_prepare first, or pass lease");
}

/** One launched instance of a lease: {lease, inst, info}; refuses an instance that has not been launched. */
function target(p: Pt, leaseId: unknown, instance: unknown): { lease: Any; inst: string; info: Any } {
  const lease = leaseOf(p, leaseId);
  const t = p.G.resolveTarget(p.cfg, { lease: lease.id, inst: typeof instance === "string" ? instance : undefined });
  if (!t.info) throw new ToolError(`${t.inst} has not been launched under ${lease.id}: run fleet_launch`);
  return t;
}

const instsOf = (lease: Any, v: unknown): string[] => {
  const want = strs(v).map((s) => s.trim().toUpperCase()).filter(Boolean);
  for (const i of want) if (!lease.insts.includes(i)) throw new ToolError(`${i} is not part of lease ${lease.id} (${lease.insts.join("+")})`);
  return want.length ? want : [...lease.insts];
};

const pidAlive = (p: Pt, info: Any) => !!info?.pid && p.S.pidExists(info.pid);

/** What the harness knows of one instance of a lease. */
function instStatus(p: Pt, lease: Any, inst: string) {
  const info = p.G.readInfo(p.cfg, lease.id, inst);
  if (!info) return { inst, launched: false };
  const probe = p.T.brief(p.F.probeLast(p.cfg, info));
  return { inst, launched: true, pid: info.pid, alive: pidAlive(p, info), ready: info.ready, oasis: p.G.oasisUrl(p.cfg, inst, info)?.source ?? null, probe };
}

/** The Oasis tool surface of one instance (mcp.tools), or null when it cannot be read. */
async function toolsOf(p: Pt, t: { inst: string; info: Any }, waitSec = 8): Promise<Any> {
  try { return (await p.G.rpc(p.cfg, t.inst, t.info, "mcp.tools", {}, { waitSec })).result; } catch { return null; }
}
const hasTool = (surface: Any, name: string) => !!surface?.available && (surface.tools || []).some((x: Any) => x.name === name && x.available !== false);

/** mcp.call on one instance; the tool's own failure comes back as isError, a transport failure throws. */
async function callTool(p: Pt, t: { inst: string; info: Any }, name: string, args: Record<string, unknown> = {}, timeoutMs = 20000): Promise<Any> {
  try {
    return (await p.G.rpc(p.cfg, t.inst, t.info, "mcp.call", { name, arguments: args }, { waitSec: 8, timeoutMs })).result;
  } catch (e) {
    throw new ToolError(`${t.inst}: mcp.call ${name}: ${(e as Error).message}`);
  }
}
const structured = (r: Any): Any => r?.structuredContent ?? (() => { try { return JSON.parse(r?.content?.find((c: Any) => c.type === "text")?.text ?? ""); } catch { return null; } })();

// ---------------------------------------------------------------- schemas
const STR = { type: "string" } as const;
const instProp: Schema = { type: "string", description: "Instance letter of the lease (A, B, C, D or W)" };
const leaseProp: Schema = { type: "string", description: "Lease id from fleet_prepare. Optional when this server holds exactly one lease." };
const instsProp: Schema = { type: "array", items: STR, description: "Instance letters; default every instance of the lease" };

// ---------------------------------------------------------------- teardown (match_end and fleet_restore)
async function teardown(leaseId: unknown, reclaim: boolean): Promise<Record<string, unknown>> {
  const p = await pt();
  let id = typeof leaseId === "string" ? leaseId : "";
  if (!id) id = leaseOf(p).id;
  if (reclaim) return { ok: true, reclaimed: p.L.reclaim(p.cfg, undefined, id) };
  const lease = p.L.findLease(p.cfg, { id });
  if (!lease) {
    const ended = p.L.readJson(`${p.L.dirs(p.cfg).ended}/${id}.json`);
    if (ended && ended !== "bad") return { ok: true, already: true, id, endReason: ended.endReason, saveTouched: !!ended.saveTouched, failed: !!ended.failed, failures: ended.failures };
    throw new ToolError(`no such lease ${id}`);
  }
  const before = lease.restore?.save?.sha256 ?? null;
  const r = p.L.endLease(p.cfg, id, "released");
  const e = r.ended;
  const left = e ? p.L.gamesOf(p.cfg, { ...e }, p.S).map((g: Any) => g.pid) : [];
  let after: string | null = null;
  try { after = p.Gd.sha256(p.cfg.steamSave); } catch { /* no save on this machine */ }
  return {
    ok: !!r.ok && !left.length && !e?.failed, id, endReason: e?.endReason ?? null, already: !!r.already, killed: e?.killed ?? [], survivors: left,
    restored: e?.restored, save: { sha256Before: before, sha256After: after, unchanged: before === null || before === after },
    saveTouched: !!e?.saveTouched, failed: !!e?.failed, failures: e?.failures,
  };
}

// ---------------------------------------------------------------- match_play helpers
const sha = async (s: string) => {
  const b = new TextEncoder().encode(s);
  const h = await crypto.subtle.digest("SHA-256", b);
  return Array.from(new Uint8Array(h)).map((x) => x.toString(16).padStart(2, "0")).join("").slice(0, 16);
};

/** One peer's digest of the state at the start of turn `turn`: test_state's latched digest, else the probe's health and alive. */
async function digestOf(p: Pt, t: { inst: string; info: Any }, drv: Any, useState: boolean, turn: number): Promise<{ digest: string | null; source: string }> {
  if (useState) {
    const r = structured(await callTool(p, t, "test_state"));
    const d = (r?.turnDigests || []).find((x: Any) => x.turn === turn);
    return { digest: d ? String(d.digest) : null, source: "test_state" };
  }
  const b = p.T.brief(drv.probe());
  if (!b || b.turn !== turn) return { digest: null, source: "probe" };
  return { digest: await sha(JSON.stringify({ h: b.health, a: b.alive })), source: "probe" };
}

// ---------------------------------------------------------------- the tools
export const tools: Tool[] = [
  {
    name: "fleet_prepare",
    description:
      "Leases test instances and deploys a build and plugin set onto them (the harness's `pt lease` and `pt deploy`). The lease arms a watchdog that kills " +
      "the games at its deadline, backs up the real Steam save, the replays and the instance inis, and restores them when it ends (match_end / fleet_restore). " +
      "mode pair = a LocalNet pair (A+B or C+D), solo = one offline instance (W), inst = the instances you name. The deploy writes the test profile " +
      "(Automation, Oasis AutoStart on a per-instance port, LocalNet for pairs, isolated save, replays and logs) and [Testing] Enabled=1. " +
      "build is a `pt build --out va-<name>` folder (never dist\\: it lacks the private modules). Waits up to waitSec for a free pool. " +
      "Rules: never drive a game without a lease; at most 4 games at once; a match must never be played to its end.",
    inputSchema: {
      type: "object",
      properties: {
        mode: { type: "string", enum: ["pair", "solo", "inst"], description: "default pair, or inst when instances is given" },
        instances: instsProp,
        build: { type: "string", description: "A built dist folder with melange.asi (dist-va-<name>)" },
        worktree: { type: "string", description: "The worktree the build came from (its CMakeLists version is checked against the asi)" },
        mods: { type: "array", items: STR, description: "Plugins to install, each 'id=<folder with spice.json, or a worktree>'" },
        only: { type: "array", items: STR, description: "Turn every other plugin off; the listed ids stay on" },
        exempt: { type: "array", items: STR, description: "Plugin ids left out of the pair's equal-content check (probes, kits)" },
        ini: { type: "array", items: STR, description: "Extra ini keys, each 'Section.Key=Value'" },
        profile: { type: "string", enum: ["net", "solo"], description: "default net for pairs, solo for a solo lease" },
        guards: { type: "string", description: "Guard options, as pt --guards: 'on', 'on,matchStarted', 'allowKills,allowWater=60,stopOnDesync'" },
        maxMinutes: { type: "integer", minimum: 1, maximum: 45, description: "Lease length (default 20)" },
        waitSec: { type: "integer", minimum: 0, maximum: 480, description: "How long to wait for a free pool (default 0)" },
        allowSix: { type: "boolean", description: "Let this lease use up to 6 game slots (load-insensitive checks only)" },
        agent: STR, purpose: STR,
      },
      additionalProperties: false,
    },
    async handler(_s, a: Any) {
      const p = await pt();
      const mode = a.mode ?? (a.instances ? "inst" : "pair");
      const parseGuards = (await import(rootUrl() + "lib/guards.mjs")).parseGuardSpec as (s?: string) => Any;
      const req = {
        mode, insts: strs(a.instances).map((x) => x.trim().toUpperCase()), agent: a.agent ?? "erg-mcp fleet", purpose: a.purpose ?? "",
        maxMinutes: a.maxMinutes, hooks: [], guards: parseGuards(a.guards), allowSix: !!a.allowSix,
      };
      const r = await p.L.acquire(p.cfg, req, { waitSec: sec(a.waitSec ?? 0, 0, 480) });
      if (!r.ok) return out({ ok: false, error: r.error, reasons: r.reasons });
      const id: string = r.lease.id;
      p.L.startWatchdog(p.cfg, id, p.ptMjs);
      const ini = strs(a.ini);
      if (!ini.some((x) => /^Testing\.Enabled=/i.test(x))) ini.push("Testing.Enabled=1");
      let d: Any;
      try {
        d = p.D.deploy(p.cfg, {
          lease: id, build: a.build, worktree: a.worktree, mods: p.D.parseMods(strs(a.mods).join(",")), only: a.only ? strs(a.only) : null,
          exempt: a.exempt ? strs(a.exempt) : undefined, ini, profile: a.profile,
        });
      } catch (e) { d = { ok: false, error: String((e as Error).message || e) }; }
      if (!d.ok) {
        p.L.endLease(p.cfg, id, "released");
        return out({ ok: false, error: `deploy failed (the lease was released): ${d.error}`, deploy: d });
      }
      const l = p.L.readJson(p.L.leaseFile(p.cfg, id));
      return out({
        ok: true, lease: id, mode: l.mode, insts: l.insts, pool: l.pool, deadline: l.deadline, ports: l.ports, guards: l.guards,
        saveSha256: l.restore?.save?.sha256 ?? null, deploy: { profile: d.profile, build: d.build, insts: d.insts }, runDir: l.restore?.run,
      });
    },
  },
  {
    name: "fleet_launch",
    description:
      "Starts the leased instances' games (`pt launch`): each is found by its folder, then waits for the overlay and the instance's own Oasis URL. " +
      "Takes about 30 to 120 s. Afterwards use lobby_host / lobby_join / lobby_ready (a pair) or match_start_local (solo), and game_tools / game_tool to " +
      "reach an instance's MCP tools.",
    inputSchema: { type: "object", properties: { lease: leaseProp, instances: instsProp, size: { type: "string", description: "Window size, default 1280x720" }, readySec: { type: "integer", minimum: 10, maximum: 300 } }, additionalProperties: false },
    async handler(_s, a: Any) {
      const p = await pt();
      const lease = leaseOf(p, a.lease);
      const insts = instsOf(lease, a.instances);
      const rs = await Promise.all(insts.map(async (inst) => {
        try {
          const info = await p.G.launch(p.cfg, { lease: lease.id, inst, size: a.size ?? "1280x720", ptMjs: p.ptMjs, readySec: sec(a.readySec ?? 120, 120, 300) });
          return { inst, ok: true, pid: info.pid, ready: info.ready, readyMs: info.readyMs, oasis: p.G.oasisUrl(p.cfg, inst, info)?.source ?? null, sessionDir: info.sessionDir };
        } catch (e) { return { inst, ok: false, error: String((e as Error).message || e) }; }
      }));
      return out({ ok: rs.every((r) => r.ok), lease: lease.id, games: rs });
    },
  },
  {
    name: "fleet_status",
    description: "Live leases of the harness (this server's and others'), with each instance's game: pid, alive, Oasis source, and the latest probe status (scene, turn, phase, whose turn).",
    inputSchema: { type: "object", properties: { lease: leaseProp }, additionalProperties: false },
    async handler(_s, a: Any) {
      const p = await pt();
      const all = a.lease ? [leaseOf(p, a.lease)] : p.L.listLeases(p.cfg);
      return {
        ok: true, now: new Date().toISOString(),
        leases: all.map((l: Any) => ({
          id: l.id, mode: l.mode, insts: l.insts, agent: l.agent, purpose: l.purpose, deadline: l.deadline, mine: l.harnessPid === process.pid, stale: !!l.stale, guards: l.guards, guardFired: l.guardFired,
          games: l.insts.map((i: string) => instStatus(p, l, i)),
        })),
      };
    },
  },
  {
    name: "fleet_restore",
    description:
      "Ends a lease and puts everything back (the same teardown as match_end): kills the lease's games by pid, restores the instances' ini, local.cfg and plugin sets, " +
      "checks that the real Steam save, the replays and Documents are unchanged, and frees the instances. Idempotent. reclaim:true restores a stale lease whose harness and watchdog are both dead.",
    inputSchema: { type: "object", properties: { lease: leaseProp, reclaim: { type: "boolean" } }, additionalProperties: false },
    async handler(_s, a: Any) { return out(await teardown(a.lease, !!a.reclaim)); },
  },
  {
    name: "game_tools",
    description:
      "Lists the MCP tools one running instance offers (its Oasis mcp.tools): the same surface Claude Code sees through Melange.exe, including the test_* tools when [Testing] Enabled=1 " +
      "and a mod's tools. Each row has name, mutating, available and why not. full:true adds descriptions and input schemas.",
    inputSchema: { type: "object", properties: { lease: leaseProp, instance: instProp, full: { type: "boolean" } }, required: ["instance"], additionalProperties: false },
    async handler(_s, a: Any) {
      const p = await pt();
      const t = target(p, a.lease, a.instance);
      const r = (await p.G.rpc(p.cfg, t.inst, t.info, "mcp.tools", {}, { waitSec: 10 })).result;
      if (a.full) return r;
      return { available: r.available, phase: r.phase, rev: r.rev, tools: (r.tools || []).map((x: Any) => ({ name: x.name, mod: x.mod, mutating: x.mutating, available: x.available, why: x.why })) };
    },
  },
  {
    name: "game_tool",
    description:
      "Calls one MCP tool of one running instance (Oasis mcp.call) and returns its result as the game gave it (text, structured content, images). Mutating tools are refused while the instance " +
      "is read-only. Use game_tools for the names and schemas.",
    inputSchema: {
      type: "object",
      properties: { lease: leaseProp, instance: instProp, name: { type: "string", description: "Tool name as game_tools lists it, e.g. test_state" }, arguments: { type: "object", description: "The tool's arguments" } },
      required: ["instance", "name"], additionalProperties: false,
    },
    async handler(_s, a: Any) {
      const p = await pt();
      const t = target(p, a.lease, a.instance);
      const r = await callTool(p, t, a.name, a.arguments ?? {});
      const content = Array.isArray(r.content) ? r.content : [];
      if (!content.length) return out({ ok: !r.isError, result: r });
      return { content, ...(r.isError ? { isError: true } : {}) } as ToolOutput;
    },
  },
  {
    name: "lobby_boot",
    description:
      "Boots every launched instance of a pair to the Network Game menu with its team picked, all at the same time (`pt flow boot` and `net-boot` in parallel). Do this before " +
      "lobby_host and lobby_join: the main menu starts a CPU demo match after about a minute idle, which an instance waiting there for the other one's lobby would fall into. " +
      "Then call lobby_host and lobby_join with skipBoot:true. About 50 s.",
    inputSchema: { type: "object", properties: { lease: leaseProp, instances: instsProp }, additionalProperties: false },
    async handler(_s, a: Any) {
      const p = await pt();
      const lease = leaseOf(p, a.lease);
      const insts = instsOf(lease, a.instances);
      const run = `fb${Date.now().toString(36)}`;
      const rs = await Promise.all(insts.map(async (inst) => {
        const t = target(p, lease.id, inst);
        const ctx = p.F.makeCtx(p.cfg, inst, t.info, { runId: run });
        const b = await p.F.boot(ctx);
        return b.ok ? p.F.netBoot(ctx, inst) : b;
      }));
      return out({ ok: rs.every((r: Any) => r.ok), lease: lease.id, flows: rs });
    },
  },
  {
    name: "lobby_host",
    description:
      "Walks one launched instance of a pair from its title screen to a hosted LocalNet lobby (Create Match): boots to the main menu, picks the instance's team, hosts " +
      "(`pt flow boot`, `net-boot`, `net-host`). Every step is verified by a log line; a failure names the step and saves a screenshot. About 60 s. Run it before lobby_join. For a pair call lobby_boot first and pass skipBoot:true here.",
    inputSchema: { type: "object", properties: { lease: leaseProp, instance: instProp, skipBoot: { type: "boolean", description: "lobby_boot already booted this instance to the Network Game menu with its team picked" } }, required: ["instance"], additionalProperties: false },
    async handler(_s, a: Any) {
      const p = await pt();
      const t = target(p, a.lease, a.instance);
      const ctx = p.F.makeCtx(p.cfg, t.inst, t.info, { runId: `fh${Date.now().toString(36)}` });
      const steps: Any[] = [];
      if (!a.skipBoot) for (const f of [() => p.F.boot(ctx), () => p.F.netBoot(ctx, t.inst)]) { const r = await f(); steps.push(r); if (!r.ok) return out({ ...r, flows: steps }); }
      const r = await p.F.netHost(ctx);
      return out({ ...r, lease: t.lease.id, flows: [...steps, r] });
    },
  },
  {
    name: "lobby_join",
    description: "Walks one launched instance of a pair to the host's lobby (Custom Match, first result): boots, picks its team, joins (`pt flow boot`, `net-boot`, `net-join`). Run after lobby_host succeeded. About 60 s.",
    inputSchema: { type: "object", properties: { lease: leaseProp, instance: instProp, skipBoot: { type: "boolean" } }, required: ["instance"], additionalProperties: false },
    async handler(_s, a: Any) {
      const p = await pt();
      const t = target(p, a.lease, a.instance);
      const ctx = p.F.makeCtx(p.cfg, t.inst, t.info, { runId: `fj${Date.now().toString(36)}` });
      const steps: Any[] = [];
      if (!a.skipBoot) for (const f of [() => p.F.boot(ctx), () => p.F.netBoot(ctx, t.inst)]) { const r = await f(); steps.push(r); if (!r.ok) return out({ ...r, flows: steps }); }
      await sleep(3000);
      const r = await p.F.netJoin(ctx);
      return out({ ...r, lease: t.lease.id, flows: [...steps, r] });
    },
  },
  {
    name: "lobby_ready",
    description:
      "Readies the lobby's peers (joiner first, then the host, whose ready starts the countdown) and waits until match 1 is in progress on every one of them, " +
      "then checks that no foreign LocalNet peer joined (`pt flow ready`). Peers listed in instances are readied in that order.",
    inputSchema: { type: "object", properties: { lease: leaseProp, instances: instsProp, startSec: { type: "integer", minimum: 20, maximum: 400, description: "How long to wait for the match to start (default 150)" } }, additionalProperties: false },
    async handler(_s, a: Any) {
      const p = await pt();
      const lease = leaseOf(p, a.lease);
      const order: string[] = strs(a.instances).length ? instsOf(lease, a.instances) : [...lease.insts].reverse();
      const ctxs = order.map((inst) => {
        const t = target(p, lease.id, inst);
        return p.F.makeCtx(p.cfg, inst, t.info, { runId: `fr${Date.now().toString(36)}` });
      });
      const flows: Any[] = [];
      for (const c of ctxs) { const r = await p.F.readyUp(c); flows.push(r); if (!r.ok) return out({ ...r, lease: lease.id, flows }); }
      const started = await p.F.until(() => ctxs.every((c: Any) => p.F.matchStarted(c)), sec(a.startSec ?? 150, 150, 400));
      const names = lease.insts.map((i: string) => p.cfg.instances?.[i]?.name).filter(Boolean);
      const isolation = Object.fromEntries(ctxs.map((c: Any) => { c.pump(); return [c.inst, p.F.lobbyIsolation(c.all, names)]; }));
      if (!started) return out({ ok: false, error: `match 1 did not start on every peer (${order.join(", ")})`, flows, isolation });
      if (Object.values(isolation).some((x: Any) => !x.ok)) return out({ ok: false, error: "a foreign LocalNet peer or lobby was seen", isolation, flows });
      return out({ ok: true, lease: lease.id, matchStarted: true, order, isolation, flows });
    },
  },
  {
    name: "match_start_local",
    description:
      "Starts a local (offline) match on one launched instance, normally the solo W: boots to the main menu, then Local Game > Quick Game (4 human teams) or, with mode custom, Versus " +
      "with 2 human teams (`pt flow boot`, `quick` / `custom`). Verified by the probe's scene and the team count.",
    inputSchema: {
      type: "object",
      properties: { lease: leaseProp, instance: instProp, mode: { type: "string", enum: ["quick", "custom"], description: "default quick" }, humans: { type: "integer", minimum: 2, maximum: 4 }, skipBoot: { type: "boolean" } },
      additionalProperties: false,
    },
    async handler(_s, a: Any) {
      const p = await pt();
      const t = target(p, a.lease, a.instance);
      const ctx = p.F.makeCtx(p.cfg, t.inst, t.info, { runId: `fm${Date.now().toString(36)}` });
      const steps: Any[] = [];
      if (!a.skipBoot) { const r = await p.F.boot(ctx); steps.push(r); if (!r.ok) return out({ ...r, flows: steps }); }
      const custom = a.mode === "custom";
      const r = custom ? await p.F.customMatch(ctx, { humans: num(a.humans, 2) }) : await p.F.quickMatch(ctx, { humans: num(a.humans, 4) });
      return out({ ...r, lease: t.lease.id, flows: [...steps, r] });
    },
  },
  {
    name: "match_play",
    description:
      "Plays turns on the leased instances and compares the peers every turn. Per turn: waits for the next turn in play, then on the machine whose turn it is does the action " +
      "(skip: test_skip_turn when the build has it, else the kit or match end-turn; fire: picks the weapon through the va-kit on pairs or the weapon panel offline, then fires " +
      "with va.press or input.drive, one shot), waits for the turn to end on every peer, then compares each peer's digest of the next turn's start: test_state's latched " +
      "digest when the build has it, else a hash of the probe's health and alive lists. A mismatch stops the run and runs the desync check. Stops at once when a peer dies, " +
      "the water rises (test_state) or a turn does not come. The caller must still run match_end: a match must never reach its end.",
    inputSchema: {
      type: "object",
      properties: {
        lease: leaseProp, instances: instsProp,
        turns: { type: "integer", minimum: 1, maximum: 12 },
        action: { type: "string", enum: ["skip", "fire"], description: "default fire" },
        weapon: { type: "string", description: "fire: the weapon to pick (default bazooka)" },
        aim: { type: "string", description: "fire: 'down:<ms>' or 'up:<ms>' (default down:1200)" },
        power: { type: "integer", minimum: 50, maximum: 3000, description: "fire: ms to hold the fire key (default 400)" },
        compare: { type: "boolean", description: "Compare the peers' digests every turn (default true)" },
        desync: { type: "boolean", description: "Also run the Wormsign desync check at the end (needs a pair)" },
        waitSec: { type: "integer", minimum: 10, maximum: 200, description: "How long to wait for each turn (default 100)" },
      },
      required: ["turns"], additionalProperties: false,
    },
    async handler(_s, a: Any) {
      const p = await pt();
      const lease = leaseOf(p, a.lease);
      const insts = instsOf(lease, a.instances);
      const ts = insts.map((i) => target(p, lease.id, i));
      const drvs = ts.map((t) => p.T.realDrv(p.cfg, t.inst, t.info));
      const drvOf = (i: string) => drvs[insts.indexOf(i)];
      const tOf = (i: string) => ts[insts.indexOf(i)];
      const action = a.action ?? "fire";
      const compare = a.compare !== false;
      const waitSec = sec(a.waitSec ?? 100, 100, 200);
      const surfaces = await Promise.all(ts.map((t) => toolsOf(p, t)));
      const useState = surfaces.every((s) => hasTool(s, "test_state"));
      const skipTool = (i: string) => hasTool(surfaces[insts.indexOf(i)], "test_skip_turn");
      const rows: Any[] = [];
      const t0 = Date.now();
      const stop = async (why: string, extra: Record<string, unknown> = {}) => out({ ok: false, error: why, digestSource: useState ? "test_state" : "probe", turns: rows, ...extra });

      let water0: number | null = null;
      let after: number | null = null;
      const first = p.T.brief(drvs[0].probe());
      if (first && typeof first.turn === "number") after = first.turn - 1; // the turn already in play is the first one
      for (let n = 0; n < a.turns; n++) {
        if (Date.now() - t0 > 480000) return stop("match_play ran for 8 minutes: call it again for the remaining turns (the lease and the match are still up)");
        const w = await p.T.waitTurn(drvs, { after, sec: waitSec });
        if (!w.ok) return stop(w.why, { byInst: w.byInst });
        const turn: number = w.turn, local: string = w.local;
        const row: Any = { turn, team: w.team, local };
        rows.push(row);
        const lt = tOf(local), drv = drvOf(local);
        // water guard (test_state only): a match must never reach its end
        if (useState) {
          const st = structured(await callTool(p, lt, "test_state"));
          if (typeof st?.water === "number") { const w0: number = (water0 ??= st.water as number); if (st.water > w0 + 0.01) return stop(`the water is rising (${water0} -> ${st.water}): stop and call match_end`, { water: st.water }); }
        }
        if (action === "skip") {
          if (skipTool(local)) {
            const r = await callTool(p, lt, "test_skip_turn");
            row.action = { via: "test_skip_turn", ok: !r.isError, ...(r.isError ? { why: r.content?.[0]?.text } : {}) };
            if (r.isError) return stop(`${local}: test_skip_turn failed: ${r.content?.[0]?.text}`);
          } else {
            const r = await p.T.endTurn(drv, { via: "auto" });
            row.action = { via: `end:${r.via}`, ok: r.ok, ...(r.ok ? {} : { why: r.why }) };
            if (!r.ok) return stop(`${local}: ${r.why}`);
          }
        } else {
          const online = !!w.online;
          const sel = await p.T.select(drv, { weapon: a.weapon ?? "bazooka", via: online ? "kit" : "panel" });
          if (!sel.ok) { row.action = { select: sel }; return stop(`${local}: weapon select failed: ${sel.why}`); }
          const f = await p.T.fire(drv, { via: online ? "press" : "drive", aim: p.T.parseAim(a.aim ?? "down:1200"), power: num(a.power, 400), maxShots: 1 });
          row.action = { via: f.via, weapon: a.weapon ?? "bazooka", ok: f.ok, ...(f.ok ? {} : { why: f.why }) };
          if (!f.ok) return stop(`${local}: fire failed: ${f.why}`);
        }
        for (const d of drvs) {
          const s = await p.T.settle(d, { turn, sec: 60 });
          if (!s.ok) { row.settle = { [d.inst]: s.why }; return stop(`${d.inst}: ${s.why}`); }
        }
        after = turn;
        // a peer down to no worms of a side, or a dead game: stop here
        for (const d of drvs) if (!d.alive()) return stop(`${d.inst}'s game exited`);
        if (!compare) continue;
        const next = turn + 1;
        let digests: Record<string, string | null> = {};
        let src = useState ? "test_state" : "probe";
        const gotAll = await p.F.until(async () => {
          const ds = await Promise.all(drvs.map((d: Any) => digestOf(p, tOf(d.inst), d, useState, next)));
          digests = Object.fromEntries(ds.map((x, i) => [drvs[i].inst, x.digest]));
          src = ds[0].source;
          return ds.every((x) => x.digest !== null);
        }, 45, 1000);
        row.digests = digests; row.digestSource = src; row.digestTurn = next;
        if (!gotAll) return stop(`turn ${next} did not start on every peer within 45 s: no digest to compare`);
        const vals = Object.values(digests);
        row.equal = vals.every((v) => v === vals[0]);
        if (!row.equal) {
          let ds: Any = null;
          if (insts.length === 2) { try { ds = await p.A.desyncCheck(p.cfg, { lease: lease.id, minTicks: 1, waitSec: 20 }); } catch { /* a diagnostic only */ } }
          return stop(`DIGEST MISMATCH after turn ${turn}: ${JSON.stringify(digests)}`, { mismatch: true, desync: ds && { pass: ds.pass, checks: (ds.checks || []).filter((c: Any) => !c.pass) } });
        }
      }
      let desync: Any;
      if (a.desync && insts.length === 2) {
        const r = await p.A.desyncCheck(p.cfg, { lease: lease.id, waitSec: 25 });
        desync = { ok: r.ok, pass: !!r.pass, checks: (r.checks || []).filter((c: Any) => !c.pass), diverged: r.diverged };
      }
      const probes = Object.fromEntries(insts.map((i) => [i, p.T.brief(drvOf(i).probe())]));
      return out({ ok: !desync || desync.pass, played: rows.length, digestSource: useState ? "test_state" : "probe", allEqual: compare ? rows.every((r) => r.equal) : null, turns: rows, desync, probes, note: "call match_end now: a match must never reach its end" });
    },
  },
  {
    name: "match_end",
    description:
      "Ends the test: kills every peer of the lease by pid (never a Quit: it would write the results and the real Steam save), then restores everything (`pt release`): inis, plugin sets, " +
      "the save, the replays. Reports the killed pids, any survivor, whether the save sha256 equals the backup, and the guardian's findings. Always call it, even after a failure.",
    inputSchema: { type: "object", properties: { lease: leaseProp }, additionalProperties: false },
    async handler(_s, a: Any) { return out(await teardown(a.lease, false)); },
  },
];
