// fx.js: springs, headlines made of moving letters, and buttons that lean toward the cursor.
export const calm = matchMedia("(prefers-reduced-motion: reduce)");
export const touch = matchMedia("(hover: none)");
export const clamp = (x, lo, hi) => Math.min(hi, Math.max(lo, x));

// ---- one loop for everything that moves. A mover returns false once it has settled.
const movers = new Set();
let last = 0;
let running = false;
function tick(now) {
  const dt = Math.min((now - last) / 1000, 1 / 30);
  last = now;
  for (const m of [...movers]) if (m(dt, now / 1000) === false) movers.delete(m);
  if (movers.size) requestAnimationFrame(tick);
  else running = false;
}
export function move(m) {
  movers.add(m);
  if (running) return;
  running = true;
  last = performance.now();
  requestAnimationFrame(tick);
}

export class Spring {
  constructor(value = 0, stiffness = 170, damping = 18) {
    Object.assign(this, { value, target: value, speed: 0, stiffness, damping });
  }
  step(dt) {
    if (calm.matches) this.speed = this.target - (this.value = this.target);
    this.speed += ((this.target - this.value) * this.stiffness - this.speed * this.damping) * dt;
    this.value += this.speed * dt;
    if (Math.abs(this.speed) + Math.abs(this.target - this.value) > 0.002) return true;
    this.value = this.target;
    this.speed = 0;
    return false;
  }
}

export const pointer = { x: 0, y: 0, on: false };
addEventListener("pointermove", (e) => e.pointerType !== "touch" && Object.assign(pointer, { x: e.clientX, y: e.clientY, on: true }), { passive: true });
document.documentElement.addEventListener("pointerleave", () => (pointer.on = false));

// ---- headlines that work like an accordion. Every line fills its tile; letters near the cursor take room from the rest.
// `open` runs from 0 to 1 as the headline scrolls into place.
const heads = new Set();
export function kinetic(el) {
  const words = el.textContent.trim().replace(/\s+/g, " ");
  const lines = [...el.querySelectorAll(".line")].map((l) => l.textContent.trim());
  el.textContent = "";
  el.append(Object.assign(document.createElement("span"), { className: "sr", textContent: words }));
  const rows = (lines.length ? lines : [words]).map((text) => {
    const row = Object.assign(document.createElement("span"), { className: "row-line", ariaHidden: "true" });
    const letters = [...text].map((ch) => {
      const s = Object.assign(document.createElement("span"), { className: "letter", textContent: ch === " " ? "\u00a0" : ch });
      row.append(s);
      return { s, near: new Spring(0, 150, 15), x: 0, y: 0 };
    });
    el.append(row);
    return { row, letters, fill: 1 };
  });
  let open = new Spring(calm.matches ? 1 : 0, 90, 17);
  let room = 0;
  let float = null; // (x, y) of a letter -> how far the water moves it
  const set = (l, wide, bold) => (l.s.style.fontVariationSettings = `"wdth" ${wide.toFixed(1)}, "wght" ${bold.toFixed(0)}`);

  function fit() {
    const style = getComputedStyle(el);
    room = el.clientWidth - parseFloat(style.paddingLeft) - parseFloat(style.paddingRight);
    if (room <= 0) return;
    el.style.fontSize = "100px";
    const wide = rows.map((r) => {
      r.row.style.transform = "";
      r.letters.forEach((l) => set(l, 100, 850));
      return r.row.offsetWidth;
    });
    const size = Math.min((room / Math.max(...wide)) * 100, innerHeight * (innerWidth <= 800 ? 0.105 : +(el.dataset.cap ?? 0.27)));
    el.style.fontSize = `${size}px`;
    rows.forEach((r, i) => (r.fill = Math.min(1.42, room / ((wide[i] * size) / 100)))); // how much this line may stretch
    draw();
    const from = el.getBoundingClientRect();
    for (const r of rows)
      for (const l of r.letters) {
        const b = l.s.getBoundingClientRect();
        [l.x, l.y] = [b.left - from.left + b.width / 2, b.top - from.top + b.height * 0.6];
      }
  }
  function draw() {
    const o = clamp(open.value, 0, 1.1);
    for (const r of rows) {
      const mean = r.letters.reduce((n, l) => n + l.near.value, 0) / r.letters.length;
      for (const l of r.letters) {
        const full = 100 + (r.fill - 1) * 130;
        set(l, clamp(25 + (full - 25) * o + (l.near.value - mean) * 78, 25, 151), clamp(850 - 420 * (1 - o) + (l.near.value - mean) * 330, 300, 1000));
      }
      const real = r.row.offsetWidth; // widths are close to a straight line, not exactly on one
      const k = room / real;
      r.row.style.transform = k < 1 || (o > 0.9 && k < 1.12) ? `scaleX(${k.toFixed(4)})` : "";
    }
  }
  let near = false;
  const frame = (dt) => {
    let busy = open.step(dt);
    for (const r of rows) for (const l of r.letters) busy = l.near.step(dt) || busy;
    if (busy) draw();
    return busy;
  };
  const aim = () => {
    const box = el.getBoundingClientRect();
    const was = near;
    near = !calm.matches && !touch.matches && pointer.on && pointer.x > box.left - 60 && pointer.x < box.right + 60 && pointer.y > box.top - 60 && pointer.y < box.bottom + 60;
    if (!near && !was) return;
    const R = box.height * 0.55 + 60;
    for (const r of rows)
      for (const l of r.letters) {
        const d = near ? Math.hypot(pointer.x - box.left - l.x, (pointer.y - box.top - l.y) * 0.8) : R;
        l.near.target = d < R ? Math.cos((d / R) * (Math.PI / 2)) ** 2 : 0;
      }
    move(frame);
  };
  const api = {
    fit, aim, el,
    open(v) {
      if (calm.matches) v = 1;
      if (Math.abs(open.target - v) < 0.004) return;
      open.target = v;
      move(frame);
    },
    float(f) { // called every frame while there is water
      if (!f && !float) return;
      float = f;
      for (const r of rows)
        for (const l of r.letters) {
          const m = f?.(l.x, l.y);
          l.s.style.transform = m ? `translate(${m.x.toFixed(1)}px, ${m.y.toFixed(1)}px) rotate(${m.r.toFixed(2)}deg)` : "";
        }
    },
  };
  heads.add(api);
  new ResizeObserver(() => el.clientWidth && Math.abs(el.clientWidth - api.w) > 0.5 && ((api.w = el.clientWidth), fit())).observe(el);
  api.w = 0;
  return api;
}
let due = false;
addEventListener("pointermove", () => {
  if (due) return;
  due = true;
  requestAnimationFrame(() => ((due = false), heads.forEach((h) => h.aim())));
}, { passive: true });
addEventListener("resize", () => heads.forEach((h) => h.fit()));
