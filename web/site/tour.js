// tour.js: a guide that walks the visitor round the page. A light moves from thing to thing, and a card beside it
// explains each one. The page stays usable underneath, so people can try whatever is lit.
import { Spring, calm, clamp, move } from "./fx.js";

const GAP = 18;
const val = (x) => (typeof x === "function" ? x() : x);

// Each step: {target (a selector), title, text, y?, act?: {say, run}}. target, text and say may be functions; an empty say hides the button.
// `lid` is how much of the top of the window is covered by something that does not scroll.
export function tour(steps, lid = () => 0) {
  const root = document.createElement("div");
  root.className = "tour";
  root.hidden = true;
  root.innerHTML = `<div class="hole"></div>
    <div class="card" role="dialog" aria-labelledby="tour-title" aria-describedby="tour-text" tabindex="-1">
      <div aria-live="polite"><p class="count"></p><h3 id="tour-title"></h3><p id="tour-text"></p></div>
      <button type="button" class="act"></button>
      <div class="moves"><button type="button" class="end">End tour</button><button type="button" class="back">Back</button><button type="button" class="on">Next</button></div>
    </div>`;
  document.body.append(root);
  const $ = (s) => root.querySelector(s);
  const [hole, card, count, title, words, act, end, back, on] = [".hole", ".card", ".count", "#tour-title", "#tour-text", ".act", ".end", ".back", ".on"].map($);
  const s = Object.fromEntries(["x", "y", "w", "h", "cx", "cy"].map((k) => [k, new Spring(0, 150, 23)]));
  let at = -1;
  let busy = false;
  let opener = null;
  let fresh = true;
  const target = () => document.querySelector(val(steps[at].target));
  const small = () => innerWidth <= 800;
  const put = (e, t) => e.textContent !== t && (e.textContent = t);

  function fill() { // the words may change while a step is open, for example once the power is off
    const step = steps[at];
    const say = busy ? "Working…" : (val(step.act?.say) ?? "");
    put(count, `${at + 1} of ${steps.length}`);
    put(title, step.title);
    put(words, val(step.text));
    put(act, say);
    act.hidden = !say;
    act.disabled = busy;
    back.disabled = at === 0;
    put(on, at === steps.length - 1 ? "Finish" : "Next");
  }

  function show(n) {
    at = n;
    fill();
    const r = target().getBoundingClientRect();
    const beside = !small() && Math.max(r.left, innerWidth - r.right) >= card.offsetWidth + 2 * GAP;
    const room = (beside ? innerHeight : innerHeight - card.offsetHeight - 2 * GAP) - lid();
    scrollTo({ top: (small() ? null : steps[at].y?.()) ?? r.top + scrollY - lid() - Math.max(GAP, (room - r.height) / 2) });
  }

  function frame(dt) {
    if (at < 0) return false;
    fill();
    const r = target().getBoundingClientRect();
    const [w, h] = [card.offsetWidth, card.offsetHeight];
    let x = clamp(r.left, GAP, innerWidth - w - GAP);
    let y;
    if (small()) y = innerHeight - h - 12;
    else if (innerWidth - r.right >= w + 2 * GAP) [x, y] = [r.right + GAP, r.top];
    else if (r.left >= w + 2 * GAP) [x, y] = [r.left - w - GAP, r.top];
    else y = r.bottom + GAP + h < innerHeight ? r.bottom + GAP : r.top - GAP - h >= GAP ? r.top - GAP - h : innerHeight;
    Object.entries({ x: r.left - 8, y: r.top - 8, w: r.width + 16, h: r.height + 16, cx: x, cy: clamp(y, GAP, Math.max(GAP, innerHeight - h - 12)) }).forEach(([k, v]) => {
      s[k].target = v;
      if (fresh || calm.matches) Object.assign(s[k], { value: v, speed: 0 });
      else s[k].step(dt);
    });
    fresh = false;
    hole.style.transform = `translate(${s.x.value}px, ${s.y.value}px)`;
    hole.style.width = `${Math.max(0, s.w.value)}px`;
    hole.style.height = `${Math.max(0, s.h.value)}px`;
    card.style.transform = `translate(${s.cx.value}px, ${s.cy.value}px)`;
    return true;
  }

  function start(n = 0) {
    if (at >= 0) return;
    opener = document.activeElement;
    root.hidden = false;
    document.body.classList.add("touring");
    fresh = true;
    show(clamp(n, 0, steps.length - 1));
    move(frame);
    card.focus({ preventScroll: true });
  }
  function stop() {
    if (at < 0) return;
    at = -1;
    root.hidden = true;
    document.body.classList.remove("touring");
    opener?.focus?.({ preventScroll: true });
  }
  const go = (way) => {
    if (at < 0) return;
    if (at + way >= steps.length) stop();
    else if (at + way >= 0) show(at + way);
  };
  on.addEventListener("click", () => go(1));
  back.addEventListener("click", () => go(-1));
  end.addEventListener("click", stop);
  act.addEventListener("click", async () => {
    if (busy || !steps[at]?.act) return;
    busy = true;
    try {
      await steps[at].act.run();
    } finally {
      busy = false;
      if (at >= 0 && document.activeElement === document.body) card.focus({ preventScroll: true });
    }
  });
  addEventListener("resize", () => at >= 0 && show(at));
  addEventListener(
    "keydown",
    (e) => {
      if (at < 0 || e.altKey || e.ctrlKey || e.metaKey || e.shiftKey) return;
      const way = { ArrowRight: 1, ArrowLeft: -1 }[e.key];
      if (e.key !== "Escape" && (!way || e.target.closest?.("input, textarea"))) return;
      e.preventDefault();
      e.stopImmediatePropagation();
      if (e.key === "Escape") stop();
      else if (!e.repeat) go(way);
    },
    true,
  );
  return { start, stop, steps };
}
