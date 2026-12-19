// The AI tab of the Landsraad plugin as the phone's helper sees it: mod.landsraad.ai.state | ask | stop | decide, transcribed
// from melange-plugins plugins/landsraad/src/89_phone.lua, over a made-up "Claude" that never calls anyone. Change it when
// that changes.
const CHANGES = [
  { label: "Turn time", from: "60 s", to: "20 s" },
  { label: "Worm health", from: "100", to: "50" },
  { label: "Weapons turned off", to: "12", names: "Bazooka, Grenade, Homing Missile, Air Strike and 8 more" },
];

/** `jobMs`: how long a job takes. `h.canNow`: ok | setup | checking | off. */
export function fakeLandsraad({ hosting = () => true, jobMs = 2500 } = {}) {
  const h = { base: 0, canNow: "ok", prompts: [], decisions: [], rules: "standard", rev: 1, job: null, pending: null, used: null, undo: null, error: "", said: "", next: 1, jobs: 100, end: null, jobMs };
  let timers = [];
  const no = (code) => ({ ok: false, code }), yes = { ok: true, code: "ok" };
  const clear = () => { timers.forEach(clearTimeout); timers = []; };
  const shown = () => (h.pending ? [h.pending, "waiting"] : h.used && h.used.at === h.rev ? [h.used, "inuse"] : []);
  const revOf = (it, status) => `${status[0]}-${it.id}-ab12-${h.rev}`;
  const add = (p) => {
    h.pending = { id: h.next++, from: "claude", title: "Quick and punchy", summary: "Short turns and fragile worms: a match that is over before the kettle boils.", changes: CHANGES, draftRev: h.rev, ...p };
    return h.pending;
  };
  /** Another assistant, over MCP, proposes rules. */
  h.external = (p = {}) => add({ from: "assistant", title: "Crate rush", summary: "Crates every turn, and nothing but what is in them.", ...p });
  /** The host changes the rules on the PC. */
  h.edit = () => { h.rev++; };
  h.accept = () => {   // on the PC or the phone: one implementation
    const it = h.pending;
    h.undo = { rules: h.rules, id: it.id };
    h.rules = it.title;
    h.pending = null;
    h.used = { ...it, at: ++h.rev, live: true };
  };
  const gate = () => (!hosting() ? no("not_host") : h.canNow === "off" ? no("off") : h.job ? no("busy") : null);
  const methods = {
    state() {
      if (!hosting() || h.canNow === "off") return { v: 1, can: "off" };
      const out = { v: 1, can: h.canNow };
      if (h.job) return { ...out, job: { n: h.job.n, steps: h.job.steps } };
      const [it, status] = shown();
      if (it) {
        out.item = { id: it.id, rev: revOf(it, status), status, from: it.from, title: it.title, summary: it.summary, live: !!it.live };
        if (status === "waiting") Object.assign(out.item, { stale: it.draftRev !== h.rev, changes: it.changes, more: 0 });
        else out.item.undo = h.undo?.id === it.id;
      }
      if (it && it.id > h.base) return out;   // a later proposal: not what the last request was about
      if (h.error) out.error = h.error;
      if (h.said) out.said = h.said;
      return out;
    },
    ask(p) {
      const stop = gate();
      if (stop) return stop;
      if (h.canNow !== "ok") return no("setup");
      const [it, status] = shown();
      if (status === "waiting" && p.seen !== it.id) return no("changed");
      if (p.follow !== undefined && !(it && p.follow === revOf(it, status))) return no("changed");
      h.prompts.push({ text: p.text, about: p.follow === undefined ? null : it.title });
      h.error = h.said = "";
      h.base = h.next - 1;
      h.pending = null;   // a new request takes the place of a proposal that waits
      const job = (h.job = { n: ++h.jobs, steps: ["Thinking it over"] });
      ["Looking at your lobby and its rules", "Writing the new rules", "Checking that they work"].forEach((s, i) =>
        timers.push(setTimeout(() => job.steps.push(s), (h.jobMs * (i + 1)) / 5)));
      const end = h.end;
      h.end = null;
      timers.push(setTimeout(() => {
        h.job = null;
        if (end) Object.assign(h, end);
        else add(p.follow === undefined ? {} : { title: `${it.title}, take two`, summary: "The same, with what you asked for." });
      }, h.jobMs));
      return yes;
    },
    stop() {
      if (!hosting()) return no("not_host");
      clear();
      h.job = null;
      return yes;
    },
    decide(p) {
      const stop = gate();
      if (stop) return stop;
      const [it, status] = shown();
      if (!it || p.item !== it.id || p.rev !== revOf(it, status)) return no("changed");
      if (status === "waiting" && p.do === "use") {
        if (it.draftRev !== h.rev) return no("conflict");
        h.accept();
      } else if (status === "waiting" && p.do === "no") h.pending = null;
      else if (status === "inuse" && p.do === "undo" && h.undo?.id === it.id) {
        h.rules = h.undo.rules;
        h.undo = h.used = null;
        h.rev++;
      } else return no("changed");
      h.decisions.push(p.do);
      return yes;
    },
  };
  h.call = (name, p) => (Object.hasOwn(methods, name) ? methods[name](p) : null);

  // The saved matches (mod.landsraad.presets.state | use | undo). No Claude in them: `canNow` does not matter.
  // `presetsOn` false: an older Landsraad without these methods.
  Object.assign(h, { saved: [], presetsOn: true, usedPreset: null, presetLog: [] });
  const usedRev = (u) => `p-${u.id}-${u.at}`;
  const presetMethods = {
    state() {
      if (!hosting()) return { v: 1, can: "off" };
      const out = { v: 1, can: "ok", list: h.saved.map((p) => ({ ...p })), more: 0 };
      const u = h.usedPreset;
      if (u && u.at === h.rev) out.used = { id: u.id, name: u.name, rev: usedRev(u), changes: CHANGES.slice(0, 2), more: 0, live: true, undo: true };
      return out;
    },
    use(p) {
      if (!hosting()) return no("not_host");
      const s = h.saved.find((x) => x.id === p.id);
      if (!s) return no("changed");
      if (!s.ok) return no("invalid");
      h.usedPreset = { id: s.id, name: s.name, before: h.rules, at: ++h.rev };
      h.rules = s.name;
      h.presetLog.push(`use ${s.id}`);
      return yes;
    },
    undo(p) {
      if (!hosting()) return no("not_host");
      const u = h.usedPreset;
      if (!u || u.at !== h.rev || p.id !== u.id || p.rev !== usedRev(u)) return no("changed");
      h.rules = u.before;
      h.usedPreset = null;
      h.rev++;
      h.presetLog.push(`undo ${u.id}`);
      return yes;
    },
  };
  h.presetsCall = (name, p) => (h.presetsOn && Object.hasOwn(presetMethods, name) ? presetMethods[name](p) : null);
  h.stop = clear;
  return h;
}
