// flood.js: water in the page. It stands as high as the memory the crate really holds, moves when the cursor does, and
// bends what is under it where the browser can.
import { Spring, calm, clamp, move, pointer } from "./fx.js";

const N = 72;
const bends = CSS.supports("backdrop-filter", "url(#warp)") && /Chrom(e|ium)\//.test(navigator.userAgent) && !calm.matches;

export function flood(canvas, warp) {
  const c = canvas.getContext("2d");
  const level = new Spring(0, 46, 10);
  const y = new Float32Array(N);
  const v = new Float32Array(N);
  const bits = []; // bubbles, and drops once it has burst
  let box = { w: 0, h: 0 };
  let colour = "#19c3ff";
  let seen = false;
  let on = false;
  let last = null;
  const fit = () => {
    const b = canvas.getBoundingClientRect();
    box = { w: b.width, h: b.height };
    canvas.width = Math.round(b.width);
    canvas.height = Math.round(b.height);
  };
  new ResizeObserver(fit).observe(canvas);
  const top = (x) => { // the surface, in pixels from the top of the canvas
    const i = clamp((x / box.w) * (N - 1), 0, N - 1.001);
    const k = Math.floor(i);
    return box.h * (1 - level.value) - (y[k] + (y[k + 1] - y[k]) * (i - k));
  };
  function frame(dt, t) {
    const was = level.value;
    const busy = level.step(dt);
    if (level.value < 0.004 && !level.target && !bits.length) {
      c.clearRect(0, 0, box.w, box.h);
      warp.style.visibility = "hidden";
      api.moved?.(null);
      return (on = false);
    }
    if (!seen) return true;
    if (!calm.matches) {
      const b = canvas.getBoundingClientRect();
      const [px, py] = [pointer.x - b.left, pointer.y - b.top];
      if (pointer.on && last && Math.abs(py - top(clamp(px, 0, box.w))) < 90) { // stirred by the cursor
        const i = Math.round((px / box.w) * (N - 1));
        for (let k = -3; k <= 3; k++) if (v[i + k] !== undefined) v[i + k] += clamp(last[1] - py + Math.abs(px - last[0]) * 0.35, -26, 26) * (1 - Math.abs(k) / 4) * 2.4;
      }
      last = [px, py];
      if (busy) for (let k = 0; k < 4; k++) v[Math.floor(Math.random() * N)] += (level.value - was) * box.h * 9;
      for (let r = 0; r < 2; r++) {
        for (let i = 0; i < N; i++) v[i] += (((y[i - 1] ?? y[i]) + (y[i + 1] ?? y[i]) - 2 * y[i]) * 620 - y[i] * 9 - v[i] * 1.1) * (dt / 2);
        for (let i = 0; i < N; i++) y[i] = clamp(y[i] + v[i] * (dt / 2), -70, 70);
      }
      for (let i = 0; i < N; i++) v[i] += Math.sin(t * 1.7 + i * 0.21) * 9 * dt;
      if (level.value > 0.05 && bits.length < 46 && Math.random() < dt * 14) bits.push({ x: Math.random() * box.w, y: box.h + 10, r: 3 + Math.random() ** 2 * 13, vy: -(50 + Math.random() * 90), vx: 0, up: true });
    }
    c.clearRect(0, 0, box.w, box.h);
    const line = [];
    for (let i = 0; i < N; i++) line.push([(i / (N - 1)) * box.w, box.h * (1 - level.value) - y[i]]);
    c.beginPath();
    c.moveTo(0, box.h);
    line.forEach(([x, h]) => c.lineTo(x, h));
    c.lineTo(box.w, box.h);
    c.fillStyle = colour;
    c.fill();
    c.strokeStyle = "#000";
    c.lineWidth = 3;
    c.beginPath();
    line.forEach(([x, h]) => c.lineTo(x, h));
    c.stroke();
    for (const p of bits) {
      if (p.up) {
        p.x += Math.sin(t * 3 + p.r) * 0.5;
        if (pointer.on && last && Math.hypot(p.x - last[0], p.y - last[1]) < 80) p.vx += (p.x - last[0]) * dt * 14;
      } else p.vy += 1500 * dt;
      p.vx *= 0.97;
      p.x += p.vx * dt;
      p.y += p.vy * dt;
      p.gone = p.up ? p.y - p.r < top(clamp(p.x, 0, box.w)) : p.y > box.h + 30;
      c.beginPath();
      c.arc(p.x, p.y, p.r, 0, 7);
      if (!p.up) (c.fillStyle = colour), c.fill();
      c.lineWidth = 2;
      c.stroke();
    }
    for (let i = bits.length; i--; ) if (bits[i].gone) bits.splice(i, 1);
    if (bends) {
      warp.style.visibility = level.value > 0.01 ? "visible" : "hidden";
      warp.style.clipPath = `polygon(${line.filter((_, i) => i % 3 === 0 || i === N - 1).map(([x, h]) => `${x.toFixed(0)}px ${h.toFixed(0)}px`).join()}, 100% 100%, 0 100%)`;
    }
    api.moved?.(level.value > 0.01 ? top : null, t);
    return true;
  }
  const wake = () => on || ((on = true), move(frame));
  new IntersectionObserver(([e]) => (seen = e.isIntersecting)).observe(canvas);
  const api = {
    moved: null,
    to(part, paint) {
      colour = paint;
      if (Math.abs(level.target - part) > 0.0005) (level.target = part), wake();
    },
    burst() {
      if (!calm.matches)
        for (let i = 0; i < 120; i++) bits.push({ x: Math.random() * box.w, y: top(0) + Math.random() * 60, r: 3 + Math.random() ** 2 * 20, vx: (Math.random() - 0.5) * 700, vy: -(300 + Math.random() * 900), up: false });
      for (let i = 0; i < N; i++) v[i] += (Math.random() - 0.5) * 900;
      level.target = 0;
      wake();
    },
  };
  return api;
}
