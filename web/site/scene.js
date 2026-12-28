// scene.js: the ship's hold, seen through a window in each poster. It shows the containers that are really running: a
// crate for each one, a ball for each process, and a liquid for the memory it holds. The deck is a field of dots.
import { Spring, calm, clamp, move, pointer } from "./fx.js";

const W = 2.7, H = 1.62, D = 1.7; // a crate
const PAINT = ["#ff4b2b", "#2f6bff", "#ffd21f", "#17b978", "#ff8fc7", "#ff9a1f"];
const SPOTS = [[0, 0], [1.3, -3.9], [-1.9, -4.3], [3.6, -7.4], [0.3, -7.8], [-2.9, -8], [4.6, -11], [1.5, -11.2], [-1.6, -11.4]];
export const WATER = { calm: "#19c3ff", high: "#ffab1a", over: "#ff4b2b" };
const NX = 46, NZ = 27, GAP = 0.52; // the deck
const hash = (s) => [...s].reduce((h, c) => (h * 31 + c.charCodeAt(0)) >>> 0, 7);

class Crate {
  constructor(id, taken) {
    this.id = id;
    this.paint = PAINT.map((_, i) => PAINT[(hash(id) + i) % PAINT.length]).find((p) => !taken.has(p)) ?? PAINT[hash(id) % PAINT.length];
    this.x = new Spring(0, 60, 14);
    this.z = new Spring(0, 60, 14);
    this.y = calm.matches ? 0 : 8;
    this.vy = 0;
    this.squash = new Spring(0, 260, 13);
    this.level = new Spring(0, 90, 15);
    this.wave = new Float32Array(20);
    this.speed = new Float32Array(20);
    this.balls = new Map(); // pid -> {at, r, ...}
    this.rings = []; // where a wall was hit
    this.state = "in"; // in, out, burst, gone
    this.age = 0;
    this.shards = [];
  }
  stir(at, by) {
    const n = this.wave.length;
    for (let i = 0; i < n; i++) this.speed[i] += by * Math.exp(-(((i / (n - 1) - at) * 5) ** 2));
  }
}

// `windows` gives the tiles the hold is seen through, as [rect, ...] in window coordinates.
export function scene(canvas, windows) {
  const c = canvas.getContext("2d");
  const crates = new Map();
  const cam = { yaw: new Spring(0, 40, 11), pitch: new Spring(0, 40, 11), dist: new Spring(9.6, 40, 12), inside: new Spring(0, 60, 14), shake: 0 };
  const deck = { h: new Float32Array(NX * NZ), v: new Float32Array(NX * NZ), still: false };
  let focus = null;
  let wantInside = false;
  let numbers = "outside"; // which number to show on each ball
  let filled = 0; // how much of the machine has arrived
  let shown = 0;
  let held = null; // the ball in the visitor's hand
  let size = { w: 0, h: 0, k: 1, x: 0, y: 0 };
  let view = null;

  function fit() {
    const b = canvas.getBoundingClientRect();
    const k = Math.min(devicePixelRatio || 1, 2);
    canvas.width = Math.max(1, Math.round(b.width * k));
    canvas.height = Math.max(1, Math.round(b.height * k));
    size = { w: b.width, h: b.height, k, x: b.left, y: b.top };
  }

  // ---- camera. It looks through whichever windows are on screen, so the crate glides from one to the next.
  function look() {
    const all = windows().map((r) => ({ x: r.left - size.x, y: r.top - size.y, w: r.width, h: r.height })).filter((r) => r.y < size.h && r.y + r.h > 0 && r.w > 0);
    if (!all.length) return null;
    let [sum, cx, cy, f] = [0, 0, 0, 0];
    for (const r of all) {
      const seen = (Math.min(size.h, r.y + r.h) - Math.max(0, r.y)) / r.h;
      const share = seen ** 3 + 1e-6;
      sum += share;
      cx += share * (r.x + r.w / 2);
      cy += share * (r.y + r.h * 0.53);
      f += share * Math.min(r.w * 2.15, r.h * 2.5);
    }
    return { all, cx: cx / sum, cy: cy / sum, f: f / sum };
  }
  let sy = 0, cyaw = 1, sp = 0, cp = 1, dist = 10;
  function p3(x, y, z) {
    const X = x * cyaw - z * sy;
    const Z = x * sy + z * cyaw;
    const Y = y - 0.75;
    const s = view.f / Math.max(0.6, dist - (Z * cp + Y * sp));
    return [view.cx + X * s, view.cy - (Y * cp - Z * sp) * s, s];
  }
  function onDeck(px, py) { // the spot on the deck under a point of the screen
    const Y = -0.75;
    const v = view.cy - py;
    const under = view.f * sp - v * cp;
    if (under < 1) return null;
    const Z = (view.f * Y * cp - v * dist + v * Y * sp) / under;
    const depth = dist - (Z * cp + Y * sp);
    if (depth < 0.6 || Z < -16) return null;
    const X = ((px - view.cx) * depth) / view.f;
    return [X * cyaw + Z * sy, Z * cyaw - X * sy];
  }
  const path = (pts) => {
    c.beginPath();
    pts.forEach((p, i) => (i ? c.lineTo(p[0], p[1]) : c.moveTo(p[0], p[1])));
  };
  const shape = (pts, fill, line, width = 2) => {
    path(pts);
    c.closePath();
    if (fill) (c.fillStyle = fill), c.fill();
    if (line) (c.strokeStyle = line), (c.lineWidth = width), c.stroke();
  };
  const disc = (x, y, r, fill, line, width = 2.5) => {
    c.beginPath();
    c.arc(x, y, Math.max(0, r), 0, 7);
    if (fill) (c.fillStyle = fill), c.fill();
    if (line) (c.strokeStyle = line), (c.lineWidth = width), c.stroke();
  };

  // ---- the deck: dots joined by springs, so anything heavy sends a ripple through them
  function hit(x, z, by, wide = 1.2) {
    if (calm.matches) return;
    for (let j = 0; j < NZ; j++)
      for (let i = 0; i < NX; i++) {
        const d = ((i - NX / 2) * GAP - x) ** 2 + (3.2 - j * GAP - z) ** 2;
        if (d < wide * wide * 6) deck.v[j * NX + i] += by * Math.exp(-d / (wide * wide));
      }
    deck.still = false;
  }
  function ripple(dt) {
    if (deck.still) return;
    const { h, v } = deck;
    let most = 0;
    for (let j = 0; j < NZ; j++)
      for (let i = 0; i < NX; i++) {
        const k = j * NX + i;
        const u = h[k];
        const near = (i ? h[k - 1] : u) + (i < NX - 1 ? h[k + 1] : u) + (j ? h[k - NX] : u) + (j < NZ - 1 ? h[k + NX] : u);
        v[k] += ((near - 4 * u) * 62 - u * 7 - v[k] * 1.5) * dt;
      }
    for (let k = 0; k < h.length; k++) {
      h[k] = clamp(h[k] + v[k] * dt, -0.8, 1.3);
      most = Math.max(most, Math.abs(h[k]) + Math.abs(v[k]) * 0.2);
    }
    if (most < 0.002) (deck.still = true), h.fill(0), v.fill(0);
  }
  function dots(ink, hide) {
    c.fillStyle = ink;
    const out = 1 + hide * 5; // stepping inside blows the rest of the ship away
    const live = [...crates.values()].filter((k) => k.state === "in");
    for (let j = 0; j < NZ; j++)
      for (let i = 0; i < NX; i++) {
        const k = j * NX + i;
        if (((k * 7919) % (NX * NZ)) / (NX * NZ) > shown) continue;
        const [x, z] = [(i - NX / 2) * GAP, 3.2 - j * GAP];
        const h = deck.h[k];
        const q = p3(x * out, Math.max(-0.6, h) + hide * ((k * 37) % 23) * 0.3, z * (hide ? out : 1));
        if (q[0] < -20 || q[0] > size.w + 20 || q[1] > size.h + 20) continue;
        let shade = 0; // darker around a crate, as in a printed photograph
        for (const o of live) {
          const d = Math.hypot(Math.max(0, Math.abs(x - o.x.value - 0.25) - W / 2), Math.max(0, Math.abs(z - o.z.value) - D / 2));
          shade = Math.max(shade, clamp(1 - d / 1.5, 0, 1) * clamp(1 - o.y / 5, 0, 1));
        }
        const r = (0.05 + 0.075 * shade + clamp(h, -0.05, 0.4) * 0.16) * q[2] * (1 - hide);
        if (r > 0.3) c.fillRect(q[0] - r, q[1] - r * 0.7, r * 2, r * 1.4);
      }
  }

  // ---- one crate
  function step(k, dt, t) {
    k.age += dt;
    for (const s of [k.x, k.z, k.squash]) s.step(dt);
    if (k.state === "in" && (k.y > 0 || k.vy)) {
      k.vy -= 30 * dt;
      k.y += k.vy * dt;
      if (k.y <= 0) {
        const hard = -k.vy;
        k.y = 0;
        k.vy = hard > 2 ? hard * 0.2 : 0;
        if (hard > 3) (cam.shake = Math.min(1, hard / 11)), (k.squash.speed = -hard * 0.32), k.stir(0.3, -hard * 0.12), hit(k.x.value, k.z.value, -hard * 0.75, 1.5);
      }
    }
    if (k.state === "out") {
      k.vy += 11 * dt;
      k.y += k.vy * dt;
      if (k.y > 9 || calm.matches) k.state = "gone";
    }
    if (k.state === "burst" && k.age > (calm.matches ? 0.2 : 2.2)) k.state = "gone";
    const was = k.level.value;
    k.level.step(dt);
    if (Math.abs(k.level.value - was) > 0.0005) k.stir(0.75, (k.level.value - was) * 9);
    const n = k.wave.length;
    const [w, v] = [k.wave, k.speed];
    for (let r = 0; r < 2; r++) {
      for (let i = 0; i < n; i++) v[i] += (((w[i - 1] ?? w[i]) + (w[i + 1] ?? w[i]) - 2 * w[i]) * 230 - w[i] * 14 - v[i] * 1.7) * (dt / 2);
      for (let i = 0; i < n; i++) w[i] = clamp(w[i] + v[i] * (dt / 2), -0.22, 0.22);
    }
    const all = [...k.balls.values()].sort((a, b) => a.inner - b.inner);
    all.forEach((l, i) => {
      l.shown = clamp(l.shown + (l.gone ? -dt : dt) * 3.5, 0, 1);
      if (l.gone && !l.shown) return k.balls.delete(l.pid);
      const tx = all.length === 1 ? 0 : -W * 0.33 + (W * 0.66 * i) / (all.length - 1);
      const ty = clamp(Math.max(0.4 + (i % 2) * 0.34, k.level.value - 0.02), 0.2, H - 0.34) + (calm.matches ? 0 : Math.sin(t * 1.4 + i * 2) * 0.05);
      let to = [tx, ty, 0];
      if (l.dash) { // a run at one of the walls
        l.dash.t += dt * 2.6;
        const u = l.dash.t;
        if (u >= 1 && !l.dash.hit) {
          l.dash.hit = true;
          bump(k, l.dash.wall);
        }
        const far = u < 1 ? u * u * u : Math.max(0, 1 - (u - 1) * 1.2);
        const aim = { front: [0, 0.8, D / 2 - 0.12], top: [0, H - 0.12, 0], floor: [0, 0.12, 0], right: [W / 2 - 0.12, 0.8, 0], left: [-W / 2 + 0.12, 0.8, 0] }[l.dash.wall];
        to = to.map((o, j) => o + (aim[j] - o) * far);
        if (u > 1.9) l.dash = null;
        l.at = to.slice();
      }
      l.at ??= [tx, 0.3, 0];
      const before = l.at;
      if (l === held?.ball) l.at = held.at.slice();
      else {
        const pull = calm.matches ? 1 : 1 - Math.exp(-dt * 7);
        l.at = l.at.map((o, j) => o + (to[j] - o) * pull);
      }
      l.vx = (l.at[0] - before[0]) / Math.max(dt, 0.001);
      l.vy = (l.at[1] - before[1]) / Math.max(dt, 0.001);
      l.r += (clamp(0.13 + Math.sqrt(l.mib) * 0.034, 0.12, 0.38) - l.r) * (calm.matches ? 1 : 1 - Math.exp(-dt * 6));
    });
    k.rings = k.rings.filter((r) => (r.t += dt) < 0.9);
    for (const s of k.shards) {
      s.v[1] -= 10 * dt;
      s.p = s.p.map((o, i) => o + s.v[i] * dt);
      if (s.p[1] < 0) {
        if (s.v[1] < -2.5) hit(k.x.value + s.p[0], k.z.value + s.p[2], -0.5, 0.45);
        s.p[1] = 0;
        s.v = [s.v[0] * 0.6, -s.v[1] * 0.25, s.v[2] * 0.6];
      }
    }
  }
  function bump(k, wall) {
    k.rings.push({ wall, t: 0 });
    cam.shake = 0.55;
    k.squash.speed += wall === "top" ? 1.6 : -1.2;
    k.stir(0.5, 0.8);
    hit(k.x.value + (wall === "right" ? 1.6 : wall === "left" ? -1.6 : 0), k.z.value + (wall === "front" ? 1.2 : 0), 3.2, 0.9);
  }

  const water = (k) => (k.info.mem > k.info.limit * 0.97 ? WATER.over : k.info.mem > (k.info.soft ?? k.info.limit * 0.62) ? WATER.high : WATER.calm);

  function draw(k, hide, ink) {
    const a = k === focus ? 1 : 1 - hide;
    if (a <= 0.02) return;
    const inn = k === focus ? cam.inside.value : 0;
    const tall = clamp(1 + k.squash.value, 0.6, 1.3);
    const broad = 1 + (1 - tall) * 0.45;
    const [ox, oy, oz] = [k.x.value, k.y, k.z.value];
    const at = (x, y, z) => p3(ox + x * broad, oy + y * tall, oz + z * broad);
    const [w, d] = [W / 2, D / 2];
    const thick = clamp(0.02 * p3(ox, 0.8, oz)[2], 1.4, 3.4);
    c.lineJoin = "round";
    c.globalAlpha = a;
    if (k.state === "burst") return rubble(k, ox, oz, ink, thick);
    const up = clamp(1 - k.y / 7, 0, 1); // the shadow is hard, and slides away as the crate rises
    const off = 0.34 + k.y * 0.35;
    if (up && inn < 0.5) shape([[-w, -d], [w, -d], [w, d], [-w, d]].map(([x, z]) => p3(ox + x * up + off, 0, oz + z * up - off * 0.35)), "#000");
    if (k.state === "out" || k.y > 0.05) { // the crane
      c.strokeStyle = ink;
      c.lineWidth = thick;
      for (const [x, z] of [[-w, -d], [w, -d], [w, d], [-w, d]]) path([at(x, H, z), at(0, H + 1.5, 0)]), c.stroke();
      path([at(0, H + 1.5, 0), at(0, H + 14, 0)]), c.stroke();
    }
    const wall = inn > 0.5 ? "#000" : "#fff";
    shape([at(-w, 0, -d), at(w, 0, -d), at(w, 0, d), at(-w, 0, d)], inn > 0.5 ? "#000" : "#dfe3e6");
    shape([at(-w, 0, -d), at(w, 0, -d), at(w, H, -d), at(-w, H, -d)], wall);
    shape([at(-w, 0, -d), at(-w, 0, d), at(-w, H, d), at(-w, H, -d)], inn > 0.5 ? "#000" : "#eceff1");
    c.strokeStyle = inn > 0.5 ? "#fff" : "#000"; // corrugated steel
    c.lineWidth = Math.max(0.6, thick * 0.32);
    for (let i = 1; i < 16; i++) path([at(-w + (W * i) / 16, 0, -d), at(-w + (W * i) / 16, H, -d)]), c.stroke();
    for (let i = 1; i < 10; i++) path([at(-w, 0, -d + (D * i) / 10), at(-w, H, -d + (D * i) / 10)]), c.stroke();
    const beams = (list, wide) => {
      for (const [col, extra] of [["#000", thick * 2], [k.paint, 0]]) {
        c.strokeStyle = col;
        c.lineWidth = wide + extra;
        c.lineCap = "square";
        for (const [p, q] of list) path([p, q]), c.stroke();
      }
    };
    const post = Math.max(3, 0.085 * at(0, 0, d)[2]);
    const [A, B, C, E] = [[-w, d], [w, d], [w, -d], [-w, -d]].map(([x, z]) => [at(x, 0, z), at(x, H, z)]);
    beams([[E[0], E[1]], [E[0], C[0]], [E[0], A[0]]], post * 0.6);
    // memory
    const level = k.level.value;
    if (level > 0.015) {
      const n = k.wave.length;
      const e = 0.03;
      const row = (z, lag) => Array.from(k.wave, (v, i) => at(-w + e + ((W - 2 * e) * i) / (n - 1), clamp(level + v * Math.min(1, level * 4) * lag, 0.01, H - 0.02), z));
      const [back, front] = [row(-d + e, 0.6), row(d - e, 1)];
      const col = water(k);
      c.globalAlpha = a * 0.82;
      shape([...front, at(w - e, 0.02, d - e), at(-w + e, 0.02, d - e)], col);
      shape([front[n - 1], back[n - 1], at(w - e, 0.02, -d + e), at(w - e, 0.02, d - e)], col);
      c.globalAlpha = a;
      shape([...front, ...back.slice().reverse()], "#fff");
      c.globalAlpha = a * 0.55;
      shape([...front, ...back.slice().reverse()], col);
      c.globalAlpha = a;
      c.strokeStyle = "#000";
      c.lineWidth = thick;
      path(front), c.stroke();
      path(back), c.stroke();
    }
    // processes: flat balls that stretch as they fly
    for (const l of k.balls.values()) {
      const q = at(...l.at);
      const speed = Math.min(0.5, Math.hypot(l.vx, l.vy) * 0.05);
      c.save();
      c.translate(q[0], q[1]);
      c.rotate(Math.atan2(-l.vy, l.vx));
      c.scale(1 + speed, 1 - speed * 0.6);
      const r = l.r * q[2] * l.shown;
      disc(0, 0, r, l.inner === 1 ? (inn > 0.5 ? "#fff" : "#000") : "#ffd21f", inn > 0.5 ? "#fff" : "#000", thick * 1.1);
      c.restore();
    }
    // the glass: two flat stripes that slide as you move
    if (inn < 0.9) {
      const s = clamp(-0.55 + (cam.yaw.value - 0.46) * 2.6, -1, 0.6);
      c.globalAlpha = a * 0.5 * (1 - inn);
      for (const [from, wide] of [[s, 0.34], [s + 0.46, 0.12]]) {
        const x = (v) => clamp(v, -w, w);
        shape([at(x(from), 0, d), at(x(from + wide), 0, d), at(x(from + wide + 0.6), H, d), at(x(from + 0.6), H, d)], "#fff");
      }
      c.globalAlpha = a;
    }
    for (const r of k.rings) { // a wall that was hit
      for (const lag of [0, 0.13, 0.26]) {
        const u = r.t - lag;
        if (u < 0) continue;
        const R = u * 1.9;
        const pts = Array.from({ length: 36 }, (_, i) => {
          const [ca, sa] = [Math.cos((i / 36) * 2 * Math.PI) * R, Math.sin((i / 36) * 2 * Math.PI) * R];
          const y = clamp(0.8 + sa, 0, H);
          if (r.wall === "top" || r.wall === "floor") return at(clamp(ca, -w, w), r.wall === "top" ? H : 0, clamp(sa, -d, d));
          if (r.wall === "right" || r.wall === "left") return at(r.wall === "right" ? w : -w, y, clamp(ca, -d, d));
          return at(clamp(ca, -w, w), y, d);
        });
        shape(pts, lag === 0 && u < 0.1 ? "#fff" : null, inn > 0.5 ? "#fff" : "#000", thick * clamp(2.4 - u * 2.4, 0.2, 3));
      }
    }
    beams([[E[1], C[1]], [E[1], A[1]], [C[1], C[0]], [B[0], C[0]], [B[1], C[1]]], post * 0.8);
    beams([[A[0], A[1]], [B[0], B[1]], [A[0], B[0]], [A[1], B[1]]], post);
    // the name, stencilled on a plate
    const [p, q, r] = [at(-w + 0.12, H - 0.12, d), at(w, H - 0.12, d), at(-w + 0.12, 0, d)];
    const u = W - 0.12;
    c.save();
    c.transform((q[0] - p[0]) / (u * 100), (q[1] - p[1]) / (u * 100), (r[0] - p[0]) / ((H - 0.12) * 100), (r[1] - p[1]) / ((H - 0.12) * 100), p[0], p[1]);
    c.font = "900 22px Flex, sans-serif";
    c.textBaseline = "middle";
    c.fillStyle = "#000";
    c.fillRect(0, 0, c.measureText(k.id).width + 14, 28);
    c.fillStyle = "#fff";
    c.fillText(k.id, 7, 15);
    c.restore();
    if (k.marks) marks(k, at, w, d, thick);
    if (k === focus && k.y < 0.1) tags(k, at);
    c.globalAlpha = 1;
  }

  function rubble(k, ox, oz, ink, thick) {
    const u = k.age;
    const fade = clamp((2.2 - u) / 0.5, 0, 1);
    const f = p3(ox, 0.01, oz); // what was in it spreads over the deck
    const R = (1 - (1 - Math.min(1, u * 1.7)) ** 3) * 2.1 * fade * f[2];
    c.beginPath(), c.ellipse(f[0], f[1], R, R * 0.33, 0.08, 0, 7);
    (c.fillStyle = WATER.over), c.fill(), (c.strokeStyle = "#000"), (c.lineWidth = thick), c.stroke();
    for (const s of k.shards) {
      const q = p3(ox + s.p[0], s.p[1], oz + s.p[2]);
      const r = s.r * q[2] * fade;
      if (s.wet) disc(q[0], q[1], r, WATER.over, "#000", thick * 0.7);
      else {
        const spin = s.spin + (s.p[1] > 0.01 ? u * 7 : 0);
        shape([0, 1.7, 3.2, 4.6].map((o) => [q[0] + Math.cos(o + spin) * r * 2.6, q[1] + Math.sin(o + spin) * r * 1.6]), s.c, "#000", thick * 0.8);
      }
    }
    c.globalAlpha = 1;
  }

  function plate(x, y, say, back, front) {
    const wide = c.measureText(say).width + 14;
    c.fillStyle = back;
    c.fillRect(x, y - 12, wide, 24);
    c.strokeStyle = "#000";
    c.lineWidth = 2;
    c.strokeRect(x, y - 12, wide, 24);
    c.fillStyle = front;
    c.fillText(say, x + 7, y + 1);
  }
  function marks(k, at, w, d, thick) { // the memory limits
    c.font = `800 ${view.f < 800 ? 11 : 14}px Flex, sans-serif`;
    c.textBaseline = "middle";
    for (const [mib, say] of k.marks) {
      const y = height(k, mib);
      const [p, q] = [at(-w, y, d + 0.01), at(w, y, d + 0.01)];
      c.setLineDash([8, 6]);
      c.strokeStyle = "#000";
      c.lineWidth = thick;
      path([p, q]), c.stroke();
      c.setLineDash([]);
      plate(q[0] + 8, q[1], say, "#000", "#fff");
    }
  }
  function tags(k, at) { // which process is which
    c.font = `800 ${view.f < 800 ? 12 : 14}px Flex, sans-serif`;
    c.textBaseline = "middle";
    const all = [...k.balls.values()].sort((a, b) => a.at[0] - b.at[0]);
    let [end, row] = [-1e9, 0];
    for (const l of all.length <= 5 ? all : []) {
      const m = at(...l.at);
      const say = `${numbers === "inside" ? l.inner : l.pid} ${l.name}`;
      const wide = c.measureText(say).width + 14;
      row = m[0] - wide / 2 < end + 4 ? row + 1 : 0; // step up when it would cover the one before
      end = Math.max(end, m[0] + wide / 2);
      if (l.shown > 0.5) plate(m[0] - wide / 2, m[1] - l.r * m[2] - 18 - row * 28, say, "#fff", "#000");
    }
  }
  const height = (k, mib) => clamp((mib / (k.info.limit * 1.12)) * (H - 0.28), 0, H - 0.1);

  function place() {
    if ([...crates.values()].some((k) => k.state === "burst")) return; // nothing moves in until the mess is gone
    const live = [...crates.values()].filter((k) => k.state === "in");
    live.sort((a, b) => (b === focus) - (a === focus));
    live.forEach((k, i) => {
      const [x, z] = SPOTS[i] ?? [20, -20];
      k.x.target = x;
      k.z.target = z;
      if (!k.placed) (k.x.value = x), (k.z.value = z), (k.placed = true);
    });
  }

  let spot = null;
  function frame(dt, t) {
    view = size.w ? look() : null;
    if (!view) return true;
    cam.inside.target = wantInside && focus?.state === "in" ? 1 : 0;
    const inn = clamp(cam.inside.value, 0, 1);
    const lean = pointer.on && !calm.matches ? [(pointer.x / innerWidth - 0.5) * 0.4, (pointer.y / innerHeight - 0.5) * 0.14] : [0, 0];
    cam.yaw.target = 0.46 * (1 - inn * 0.8) + lean[0];
    cam.pitch.target = 0.3 * (1 - inn * 0.6) + lean[1];
    cam.dist.target = 9.6 - 2.1 * inn;
    for (const s of [cam.yaw, cam.pitch, cam.dist, cam.inside]) s.step(dt);
    cam.shake *= Math.exp(-dt * 7);
    [sy, cyaw, sp, cp] = [Math.sin(cam.yaw.value), Math.cos(cam.yaw.value), Math.sin(cam.pitch.value), Math.cos(cam.pitch.value)];
    dist = cam.dist.value;
    shown += (filled - shown) * (calm.matches ? 1 : 1 - Math.exp(-dt * 5));
    if (filled === 1 && shown > 0.999) shown = 1;
    for (const k of [...crates.values()]) {
      step(k, dt, t);
      if (k.state === "gone") crates.delete(k.key), focus === k && (focus = null);
    }
    if (pointer.on && !held) { // the cursor drags a swell across the deck
      const now = onDeck(pointer.x - size.x, pointer.y - size.y);
      if (now && spot && view.all.some((r) => pointer.x - size.x > r.x && pointer.x - size.x < r.x + r.w && pointer.y - size.y > r.y && pointer.y - size.y < r.y + r.h)) {
        const fast = Math.min(3, Math.hypot(now[0] - spot[0], now[1] - spot[1]) / Math.max(dt, 0.004) / 6);
        if (fast > 0.05) hit(now[0], now[1], fast * 0.9, 0.7);
      }
      spot = now;
    }
    ripple(dt);
    c.setTransform(size.k, 0, 0, size.k, 0, 0);
    c.clearRect(0, 0, size.w, size.h);
    c.save();
    c.beginPath();
    for (const r of view.all) c.rect(r.x, r.y, r.w, r.h);
    c.clip();
    if (!calm.matches) c.translate(0, Math.sin(t * 70) * cam.shake * 6);
    const ink = inn > 0.5 ? "#fff" : "#000";
    if (inn < 0.98) dots(ink, inn);
    for (const k of [...crates.values()].sort((a, b) => a.z.value - b.z.value)) draw(k, inn, ink);
    c.restore();
    return true;
  }

  fit();
  new ResizeObserver(fit).observe(canvas);
  addEventListener("resize", fit);
  move(frame);
  let made = 0;
  const live = (id) => [...crates.values()].find((k) => k.id === id && k.state === "in");
  const runner = (k) => [...(k?.balls.values() ?? [])].find((l) => l.inner !== 1 && !l.gone);

  return {
    // What is running now. `limits` adds marks: {id: [[MiB, words]]}.
    update(list, limits = {}) {
      for (const info of list) {
        let k = live(info.id);
        if (k && k.info.pid !== info.pid) (k.state = "out"), (k = null); // the same name, but a new container
        if (info.state === "running" && !k) {
          k = new Crate(info.id, new Set([...crates.values()].map((o) => o.paint)));
          k.key = ++made;
          crates.set(k.key, k);
        }
        if (!k) continue;
        k.info = { ...info, soft: limits[info.id]?.length > 1 ? limits[info.id][0][0] : undefined };
        k.marks = limits[info.id];
        if (info.state !== "running") {
          k.age = k.vy = 0;
          k.state = info.state === "memory-limit" ? "burst" : "out";
          if (k.state === "burst") {
            cam.shake = 1.2;
            hit(k.x.value, k.z.value, 6, 1.5);
            k.shards = Array.from({ length: 130 }, (_, i) => {
              const p = [(Math.random() - 0.5) * W, Math.random() * H, (Math.random() - 0.5) * D];
              return { p, v: [p[0] * 2.8, 1.5 + Math.random() * 4.5, p[2] * 3 + 1], r: 0.025 + Math.random() ** 2 * 0.1, wet: i % 5 !== 0, c: i % 10 ? k.paint : "#fff", spin: Math.random() * 9 };
            });
          }
          continue;
        }
        const seen = new Set();
        for (const p of info.all) {
          seen.add(p.pid);
          const l = k.balls.get(p.pid) ?? { r: 0.05, shown: 0, vx: 0, vy: 0 };
          const name = p.inner === 1 && p.command.startsWith("microcrate") ? "helper" : p.command.split(" ")[0].split("/").pop();
          k.balls.set(p.pid, Object.assign(l, { pid: p.pid, inner: p.inner, mib: p.mib, name, gone: false }));
        }
        for (const l of k.balls.values()) if (!seen.has(l.pid)) l.gone = true;
        k.level.target = height(k, info.mem);
      }
      const known = new Set(list.map((i) => i.id));
      for (const k of crates.values()) if (k.state === "in" && !known.has(k.id)) k.state = "out"; // the machine was restarted
      place();
    },
    fill: (part) => (filled = part), // the deck is laid while the machine loads
    focus(id) {
      const k = live(id);
      if (k && k !== focus && focus?.state !== "burst") (focus = k), place();
      return !!k;
    },
    inside(on) {
      wantInside = on;
      numbers = on ? "inside" : "outside";
    },
    dash(id, wall) {
      const l = runner(live(id));
      if (l && !l.dash) l.dash = { wall, t: calm.matches ? 1 : 0 };
    },
    // Pick up the program near this point, then carry it. `carry` returns a wall once it is thrown against one.
    grab(x, y) {
      const l = focus?.state === "in" && view ? runner(focus) : null;
      if (!l?.at) return false;
      const q = p3(focus.x.value + l.at[0], l.at[1], focus.z.value + l.at[2]);
      if (Math.hypot(x - size.x - q[0], y - size.y - q[1]) > Math.max(56, l.r * q[2] * 2.2)) return false; // a wider reach than the hint: it drifts
      l.dash = null;
      held = { ball: l, at: l.at.slice(), from: l.at.slice(), x, y, s: q[2] };
      return true;
    },
    carry(x, y) {
      if (!held) return null;
      const [dx, dy] = [(x - held.x) / held.s / cyaw, (held.y - y) / held.s];
      const [nx, ny] = [held.from[0] + dx, held.from[1] + dy];
      const e = held.ball.r;
      held.at = [clamp(nx, -W / 2 + e, W / 2 - e), clamp(ny, e, H - e), 0];
      const wall = nx > W / 2 ? "right" : nx < -W / 2 ? "left" : ny > H + 0.1 ? "top" : ny < -0.1 ? "floor" : null;
      if (!wall) return null;
      held = null;
      if (focus) bump(focus, wall);
      return wall;
    },
    drop: () => (held = null),
    near(x, y) { // what is under the cursor: "ball", a crate's name, or nothing
      if (!view) return null;
      const l = focus?.state === "in" ? runner(focus) : null;
      if (l?.at) {
        const q = p3(focus.x.value + l.at[0], l.at[1], focus.z.value);
        if (Math.hypot(x - size.x - q[0], y - size.y - q[1]) < Math.max(34, l.r * q[2] * 1.6)) return { ball: true, id: focus.id };
      }
      let best = null;
      for (const k of crates.values()) {
        const q = p3(k.x.value, H / 2, k.z.value);
        if (k.state === "in" && Math.abs(x - size.x - q[0]) < (W / 2) * q[2] * 1.15 && Math.abs(y - size.y - q[1]) < (H / 2) * q[2] * 1.2 && (!best || k.z.value > best.z.value)) best = k;
      }
      return best && { id: best.id };
    },
    knock(id) {
      const k = live(id);
      if (k) bump(k, "front");
    },
    crates,
  };
}
