// fx.js: springs, one animation loop, and where the cursor is.
export const calm = matchMedia("(prefers-reduced-motion: reduce)");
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
