// Every sound is synthesised here with WebAudio: no samples, nothing to license or download.

let ctx: AudioContext | null = null;
let out: GainNode | null = null;
let noise: AudioBuffer | null = null;
let muted = false;
try { muted = localStorage.getItem("melange.muted") === "1"; } catch { /* storage off */ }

export const isMuted = () => muted;
// A suspended context does not move its clock on: what is scheduled meanwhile would all sound at once on resume.
const live = () => !muted && ctx?.state === "running";

export function setMuted(m: boolean) {
  muted = m;
  try { localStorage.setItem("melange.muted", m ? "1" : "0"); } catch { /* storage off */ }
  if (out && ctx) out.gain.setValueAtTime(m ? 0 : 0.5, ctx.currentTime);
  if (m) navigator.vibrate?.(0);
}

/** iOS only lets sound start from inside a touch: call this from one. Safe to call often. */
export function unlock() {
  try {
    if (!ctx) {
      const AC = window.AudioContext ?? (window as unknown as { webkitAudioContext?: typeof AudioContext }).webkitAudioContext;
      if (!AC) return;
      ctx = new AC();
      out = ctx.createGain();
      out.gain.value = muted ? 0 : 0.5;
      const squash = ctx.createDynamicsCompressor();
      out.connect(squash).connect(ctx.destination);
      noise = ctx.createBuffer(1, ctx.sampleRate, ctx.sampleRate);
      const d = noise.getChannelData(0);
      for (let i = 0; i < d.length; i++) d[i] = Math.random() * 2 - 1;
      const silent = ctx.createBufferSource();
      silent.buffer = ctx.createBuffer(1, 1, ctx.sampleRate);
      silent.connect(ctx.destination);
      silent.start();
    }
    if (ctx.state !== "running") void ctx.resume().catch(() => {});
  } catch {
    ctx = out = noise = null;   // no audio on this phone: the app works without it
  }
}

/** A short buzz where the phone has one (not on iPhone). Silenced with the sound. */
export function buzz(pattern: number | number[]) {
  const active = (navigator as Navigator & { userActivation?: { hasBeenActive: boolean } }).userActivation?.hasBeenActive;
  if (!muted && active) navigator.vibrate?.(pattern);
}

interface Note { at?: number; f: number; to?: number; dur: number; wave?: OscillatorType; vol?: number; wobble?: number }

function tone({ at = 0, f, to, dur, wave = "triangle", vol = 0.3, wobble }: Note) {
  if (!ctx || !out) return;
  const t = ctx.currentTime + at;
  const o = ctx.createOscillator(), g = ctx.createGain();
  o.type = wave;
  o.frequency.setValueAtTime(f, t);
  if (to) o.frequency.exponentialRampToValueAtTime(to, t + dur);
  if (wobble) {
    const l = ctx.createOscillator(), depth = ctx.createGain();
    l.frequency.value = wobble;
    depth.gain.value = f * 0.035;
    l.connect(depth).connect(o.frequency);
    l.start(t);
    l.stop(t + dur);
  }
  g.gain.setValueAtTime(0.0001, t);
  g.gain.exponentialRampToValueAtTime(vol, t + 0.015);
  g.gain.setValueAtTime(vol, t + dur * 0.6);
  g.gain.exponentialRampToValueAtTime(0.0001, t + dur);
  o.connect(g).connect(out);
  o.start(t);
  o.stop(t + dur + 0.02);
}

function hiss(at: number, dur: number, from: number, to: number, vol = 0.5) {
  if (!ctx || !out || !noise) return;
  const t = ctx.currentTime + at;
  const s = ctx.createBufferSource(), f = ctx.createBiquadFilter(), g = ctx.createGain();
  s.buffer = noise;
  s.loop = true;
  f.type = "lowpass";
  f.frequency.setValueAtTime(from, t);
  f.frequency.exponentialRampToValueAtTime(to, t + dur);
  g.gain.setValueAtTime(vol, t);
  g.gain.exponentialRampToValueAtTime(0.0001, t + dur);
  s.connect(f).connect(g).connect(out);
  s.start(t);
  s.stop(t + dur + 0.02);
}

const brass = (at: number, f: number, dur: number, vol = 0.14) => {
  tone({ at, f, dur, wave: "sawtooth", vol });
  tone({ at, f: f * 1.006, dur, wave: "square", vol: vol * 0.5 });
};

export type Sound = "pop" | "boing" | "horn" | "boom" | "splat" | "yay" | "ouch" | "trombone" | "fanfare" | "coinless" | "whistle" | "tick" | "nope" | "ding";

const SOUNDS: Record<Sound, () => void> = {
  pop: () => tone({ f: 320, to: 720, dur: 0.08, wave: "sine", vol: 0.25 }),
  boing: () => tone({ f: 140, to: 520, dur: 0.3, wave: "sine", wobble: 22 }),
  horn: () => { brass(0, 392, 0.13); brass(0.15, 523, 0.3); },
  boom: () => { hiss(0, 0.7, 2200, 60, 0.8); tone({ f: 130, to: 35, dur: 0.55, wave: "sine", vol: 0.7 }); },
  splat: () => { hiss(0, 0.18, 3000, 300, 0.4); tone({ f: 260, to: 90, dur: 0.2, wave: "square", vol: 0.12 }); },
  yay: () => [523, 659, 784, 1047].forEach((f, i) => tone({ at: i * 0.08, f, dur: 0.16, vol: 0.25 })),
  ouch: () => tone({ f: 600, to: 180, dur: 0.32, wave: "square", vol: 0.14 }),
  trombone: () => {
    [[294, 0], [277, 0.34], [262, 0.68]].forEach(([f, at]) => tone({ at, f, to: f * 0.94, dur: 0.3, wave: "sawtooth", vol: 0.2 }));
    tone({ at: 1.02, f: 247, to: 196, dur: 1.0, wave: "sawtooth", vol: 0.22, wobble: 6 });
  },
  fanfare: () => {
    [[523, 0, 0.14], [523, 0.16, 0.14], [523, 0.32, 0.14], [698, 0.48, 0.42], [622, 0.94, 0.2], [698, 1.16, 0.2], [1047, 1.4, 1.0]]
      .forEach(([f, at, dur]) => { brass(at, f, dur); brass(at, f * 1.26, dur, 0.07); brass(at, f / 2, dur, 0.09); });
    hiss(1.4, 0.9, 9000, 3000, 0.25);
    for (let i = 0; i < 10; i++) tone({ at: 1.45 + i * 0.07, f: 1568 + 180 * (i % 5), dur: 0.12, wave: "sine", vol: 0.12 });
  },
  coinless: () => { tone({ f: 988, dur: 0.09, wave: "sine" }); tone({ at: 0.09, f: 1319, dur: 0.3, wave: "sine" }); },
  whistle: () => tone({ f: 500, to: 1800, dur: 0.45, wave: "sine", vol: 0.18, wobble: 14 }),
  tick: () => tone({ f: 900, dur: 0.035, wave: "square", vol: 0.1 }),
  nope: () => { tone({ f: 196, dur: 0.12, wave: "square", vol: 0.14 }); tone({ at: 0.14, f: 147, dur: 0.2, wave: "square", vol: 0.14 }); },
  // The high-striker's bell: a bright strike and its ring.
  ding: () => { [1568, 2093, 3136].forEach((f, i) => tone({ f, dur: 1.4 - i * 0.3, wave: "sine", vol: 0.22 / (i + 1) })); hiss(0, 0.05, 9000, 4000, 0.3); },
};

/** The build-up of a reveal: `steps` rising ticks, `gap` seconds apart. */
export function riser(steps: number, gap: number) {
  if (!live()) return;
  for (let i = 0; i < steps; i++) {
    tone({ at: i * gap, f: 262 * 2 ** (i * 0.25), dur: gap * 0.8, wave: "square", vol: 0.14 });
    hiss(i * gap, 0.04, 6000, 2000, 0.15);
  }
}

export function play(sound: Sound) {
  if (live()) SOUNDS[sound]();
}
