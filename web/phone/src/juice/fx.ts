// Explosions (a flash, fire, dirt, smoke and a comic word in a burst), confetti and screen shake: one canvas over the page
// that never takes a touch, running only while there is something to draw. With reduced motion it does nothing at all.
export const calm = () => matchMedia("(prefers-reduced-motion: reduce)").matches;

interface Bit {
  x: number; y: number; vx: number; vy: number; g: number; life: number; age: number; size: number; colour: string;
  shape: "rect" | "puff" | "ring" | "smoke" | "word"; spin: number; text?: string;
}

const COLOURS = ["#ff7a1a", "#ffd92e", "#e8323c", "#5fd038", "#35a7ff", "#2f7fe8", "#ffffff"];
/** Comic words for a blast; the biggest get the biggest. */
const WORDS = ["POW!", "BONK!", "WHAM!", "BAM!", "THWACK!"];
const BIG = ["KABOOM!", "KA-BLAM!", "BOOM!"];
const FACE = "'Lilita One', 'Arial Rounded MT Bold', system-ui, sans-serif";
const INK = "#2a1a3a";
let canvas: HTMLCanvasElement | null = null;
let bits: Bit[] = [];
let frame = 0, last = 0;

const rnd = (a: number, b: number) => a + Math.random() * (b - a);

function start() {
  if (!canvas) {
    canvas = document.createElement("canvas");
    canvas.className = "fx";
    canvas.setAttribute("aria-hidden", "true");
    document.body.appendChild(canvas);
  }
  if (frame) return;
  const dpr = Math.min(devicePixelRatio || 1, 2);
  canvas.width = innerWidth * dpr;
  canvas.height = innerHeight * dpr;
  canvas.hidden = false;
  last = performance.now();
  frame = requestAnimationFrame(draw);
}

function draw(now: number) {
  const g = canvas!.getContext("2d")!;
  const dpr = canvas!.width / innerWidth;
  const dt = Math.min((now - last) / 1000, 0.05);
  last = now;
  g.setTransform(dpr, 0, 0, dpr, 0, 0);
  g.clearRect(0, 0, innerWidth, innerHeight);
  bits = bits.filter((b) => (b.age += dt) < b.life);
  for (const b of bits) {
    if (b.age < 0) continue;
    b.vy += b.g * dt;
    b.x += b.vx * dt;
    b.y += b.vy * dt;
    const t = b.age / b.life;
    g.globalAlpha = t > 0.7 ? (1 - t) / 0.3 : 1;
    g.fillStyle = b.colour;
    g.strokeStyle = INK;
    g.lineWidth = 2;
    if (b.shape === "word") word(g, b, t);
    else if (b.shape === "smoke") {
      // Grows as it rises, outlined like everything else, and fades.
      const r = b.size * (0.5 + t * 0.9);
      g.beginPath();
      g.arc(b.x, b.y, r, 0, Math.PI * 2);
      g.lineWidth = 3;
      g.globalAlpha *= 0.9;
      g.fill();
      g.stroke();
    } else if (b.shape === "rect") {
      g.save();
      g.translate(b.x, b.y);
      g.rotate(b.spin * b.age);
      g.fillRect(-b.size / 2, -b.size / 4, b.size, (b.size / 2) * Math.abs(Math.cos(b.age * 9 + b.spin)) + 2);
      g.restore();
    } else {
      g.beginPath();
      const r = b.shape === "ring" ? b.size * (0.2 + t) : b.size * (t < 0.2 ? t * 5 : 1 - (t - 0.2) * 0.6);
      g.arc(b.x, b.y, Math.max(r, 0.5), 0, Math.PI * 2);
      if (b.shape === "ring") {
        g.lineWidth = 8 * (1 - t) + 1;
        g.strokeStyle = b.colour;
        g.stroke();
      } else {
        g.fill();
        g.stroke();
      }
    }
  }
  g.globalAlpha = 1;
  if (bits.length) frame = requestAnimationFrame(draw);
  else {
    frame = 0;
    canvas!.hidden = true;
  }
}

/** A spiky burst with a word on it: it pops up big, settles, and fades. */
function word(g: CanvasRenderingContext2D, b: Bit, t: number) {
  const pop = t < 0.15 ? 0.3 + (t / 0.15) * 0.95 : t < 0.25 ? 1.25 - ((t - 0.15) / 0.1) * 0.25 : 1;
  const s = b.size * pop;
  g.save();
  g.translate(b.x, b.y);
  g.rotate(b.spin);
  const spikes = (ro: number, ri: number, n: number) => {
    g.beginPath();
    for (let i = 0; i < n * 2; i++) {
      const a = (Math.PI * i) / n - Math.PI / 2, r = i % 2 ? ri : ro * (0.84 + ((i * 7) % 5) * 0.045);
      g.lineTo(Math.cos(a) * r * 1.35, Math.sin(a) * r);
    }
    g.closePath();
  };
  g.lineJoin = "round";
  spikes(s, s * 0.62, 12);
  g.fillStyle = b.colour;
  g.strokeStyle = INK;
  g.lineWidth = 3;
  g.fill();
  g.stroke();
  spikes(s * 0.72, s * 0.48, 10);
  g.fillStyle = "#ffd92e";
  g.fill();
  const text = b.text ?? "POW!";
  g.font = `${Math.round(Math.min(s * 0.62, (s * 2.1) / (text.length * 0.56)))}px ${FACE}`;
  g.textAlign = "center";
  g.textBaseline = "middle";
  g.lineWidth = Math.max(3, s * 0.1);
  g.strokeStyle = INK;
  g.strokeText(text, 0, s * 0.04);
  g.fillStyle = "#fff";
  g.fillText(text, 0, s * 0.04);
  g.restore();
}

/** A cartoon blast at a point of the screen; `power` about 0.5 to 2. `text`: the comic word (a random one otherwise). */
export function explode(x: number, y: number, power = 1, text?: string) {
  if (calm()) return;
  const add = (b: Partial<Bit>) => bits.push({ x, y, vx: 0, vy: 0, g: 0, life: 0.7, age: 0, size: 10, colour: "#fff", shape: "puff", spin: 0, ...b });
  add({ shape: "ring", size: 60 * power, colour: "#fff", life: 0.45 });
  for (const [colour, n, speed, size] of [["#e8323c", 8, 130, 17], ["#ff7a1a", 10, 90, 15], ["#ffd92e", 8, 45, 13]] as const)
    for (let i = 0; i < n; i++) {
      const a = rnd(0, Math.PI * 2), v = rnd(0.4, 1) * speed * power;
      add({ x: x + rnd(-6, 6), y: y + rnd(-6, 6), vx: Math.cos(a) * v, vy: Math.sin(a) * v, size: size * power * rnd(0.6, 1.1), colour, life: rnd(0.45, 0.8) });
    }
  for (let i = 0; i < 14 * power; i++) {
    const a = rnd(Math.PI, Math.PI * 2), v = rnd(160, 420) * power;
    add({ shape: "rect", vx: Math.cos(a) * v, vy: Math.sin(a) * v, g: 900, size: rnd(6, 11), colour: i % 3 ? "#a9672f" : "#5fd038", spin: rnd(-12, 12), life: rnd(0.6, 1) });
  }
  // Smoke after the fire: grey puffs that drift up and grow.
  for (let i = 0; i < 5 + 3 * power; i++)
    add({ shape: "smoke", x: x + rnd(-20, 20) * power, y: y + rnd(-8, 8), vx: rnd(-25, 25), vy: rnd(-70, -35), g: -10, size: rnd(9, 15) * power,
      colour: i % 2 ? "#f4f1fa" : "#cfc6dd", life: rnd(0.9, 1.4), age: -rnd(0.12, 0.3) });
  // The word, above the blast and kept on the screen.
  const pick = (l: string[]) => l[Math.floor(Math.random() * l.length)]!;
  const size = 26 + 12 * Math.min(power, 1.5);
  add({ shape: "word", text: text ?? (power >= 1.2 ? pick(BIG) : pick(WORDS)), size, colour: power >= 1.2 ? "#e8323c" : "#ff7a1a",
    x: Math.max(size * 1.4, Math.min(innerWidth - size * 1.4, x)), y: Math.max(size + 8, y - size * 1.3), spin: rnd(-0.18, 0.18), life: 1.1 });
  start();
}

export function confetti(amount = 80) {
  if (calm()) return;
  for (let i = 0; i < amount; i++)
    bits.push({
      x: rnd(0, innerWidth), y: rnd(-60, -10), vx: rnd(-50, 50), vy: rnd(120, 380), g: 120, life: rnd(1.3, 2.2), age: -rnd(0, 0.3),
      size: rnd(8, 15), colour: COLOURS[i % COLOURS.length], shape: "rect", spin: rnd(-8, 8),
    });
  start();
}

/** A wobble of the whole page. Small, so a finger on its way to a button still lands on it. */
export function shake(power = 1) {
  if (calm()) return;
  const d = Math.min(8, 5 * power);
  document.getElementById("app")?.animate(
    [0, 1, -0.9, 0.7, -0.5, 0.25, 0].map((k) => ({ transform: `translate(${k * d}px, ${(-k * d) / 2}px)` })),
    { duration: 380, easing: "linear" },
  );
}
