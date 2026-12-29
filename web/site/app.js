// app.js: the story. Six stops share one machine; each asks it to do something real and shows the answer.
import { calm, clamp, pointer } from "./fx.js";
import { Machine } from "./machine.js";
import { scene } from "./scene.js";
import { tour } from "./tour.js";

const $ = (s, from = document) => from.querySelector(s);
const $$ = (s, from = document) => [...from.querySelectorAll(s)];
const wait = (ms) => new Promise((r) => setTimeout(r, ms));
const put = (e, text) => e.textContent !== String(text) && (e.textContent = text);
const mib = (n) => `${n.toFixed(n < 10 ? 1 : 0)} MiB`;

const pc = new Machine();
const small = () => innerWidth <= 860; // there the view stays at the top, above the words
const panes = $$("[data-window]");
const bars = [$("header"), $("#pager")];
// The panes make one long column, so the view holds still while the words scroll, and leaves with the last pane.
const hold = scene($("#hold"), () => {
  if (small()) return [$("#hold").getBoundingClientRect()];
  const [from, to] = [bars[0].offsetHeight, innerHeight - bars[1].offsetHeight];
  const { left, width } = panes[0].getBoundingClientRect();
  return [{ left, width, top: Math.min(from, panes.at(-1).getBoundingClientRect().bottom - (to - from)), height: to - from }];
});
document.fonts.load("600 20px Flex").catch(() => {});

let now = { up: true, crates: [], all: [] }; // the last look at the machine
let box = null; // the visitor's own crate
let stop = "pack"; // where the page is
const MARKS = { tank: [[24, "Warning, 24 MiB"], [40, "Limit, 40 MiB"]], split: [[40, "Limit, 40 MiB"]] };
const number = (id) => running(id)?.all.find((p) => p.inner !== 1)?.pid ?? "?"; // the program, not the helper
const running = (id) => now.crates.find((c) => c.id === id && c.state === "running");

// ---- the machine
let alarmed = false;
function alarm(text) {
  alarmed = !!text;
  $("#alarm").hidden = !text;
  put($("#alarm p"), text || "");
}
const load = $("#loading");
let booting = null;
const boot = () => (booting ??= start().finally(() => (booting = null)));
async function start() {
  alarm("");
  load.hidden = false;
  put($("p", load), "Loading the machine, 8 MB");
  $("#seal button").disabled = true;
  resetTerminal();
  try {
    await pc.start((part) => {
      $("i", load).style.transform = `scaleX(${part})`;
      hold.fill(part * 0.96); // the deck is laid as the machine arrives
      if (part === 1) put($("p", load), "Starting it");
    });
    load.hidden = true;
    hold.fill(1);
    $("#seal button").disabled = false;
    if (document.hidden) pc.pause(true);
    box = null;
    await refresh();
    arrive(); // not awaited: it may itself wait for the start to finish
  } catch (e) {
    if (e.message === "restarted") return;
    put($("p", load), "The machine is not running.");
    alarm(navigator.onLine === false ? "You are offline, so the machine could not be loaded." : "The machine could not be started.");
  }
}
async function up() { // wait until commands can be run
  if (!pc.ready && booting) await booting;
  if (!pc.ready) throw Error("not ready");
}
$("#alarm button").addEventListener("click", () => boot());
pc.addEventListener("stuck", () => alarm("The machine has stopped answering."));

async function refresh() {
  now = await pc.look();
  if (!now.up && !alarmed) alarm("MicroCrate’s supervisor is not running any more.");
  hold.update(now.crates, MARKS);
  aim();
  if (stop === "views") views();
  if (stop === "fill") tank();
  if (stop === "split") halves();
}
(async function watch() { // busy stops look more often
  for (;;) {
    await wait(stop === "fill" || stop === "split" ? 160 : 600);
    if (!document.hidden && pc.ready) await refresh().catch(() => {});
  }
})();
document.addEventListener("visibilitychange", () => pc.ready && pc.pause(document.hidden));

function aim() { // which crate the light is on
  const last = now.crates.find((c) => c.state === "running");
  const mine = running(box) ? box : null;
  const want = { fill: "tank", split: running("split") ? "split" : mine, play: last?.id }[stop] ?? mine;
  (want && hold.focus(want)) || (mine && hold.focus(mine)) || (last && hold.focus(last.id));
  hold.inside(stop === "views" && view === "inside" && !!mine);
}

// ---- 1. pack
async function seal(name) {
  await up();
  const { out, status } = await pc.run(`microcrate start ${name} /box /bin/sleep --overlay -- 99999`);
  if (status === 0) box = name;
  await refresh();
  return { out, status };
}
const WORDS = /^[A-Za-z0-9_][A-Za-z0-9_-]{0,11}$/;
$("#seal").addEventListener("submit", async (e) => {
  e.preventDefault();
  const name = $("#name").value.trim();
  const say = $("#sealed");
  const button = $("#seal button");
  if (button.disabled) return;
  say.classList.remove("bad");
  if (!WORDS.test(name)) return say.classList.add("bad"), put(say, "Use letters, digits, - or _ for the name.");
  if (MARKS[name]) return say.classList.add("bad"), put(say, "This page uses that name later on. Pick another one.");
  button.disabled = true;
  try {
    const { out, status } = await seal(name);
    if (status) say.classList.add("bad"), put(say, running(name) ? `${name} is already running. Pick another name.` : out);
    else put(say, `${name} is running. The machine knows its program as number ${number(name)}.`);
  } catch {
    put(say, "The machine did not answer.");
  } finally {
    button.disabled = !pc.ready;
  }
});
async function mine() { // later stops need a crate, even if this one was skipped or stopped
  await up();
  await refresh();
  if (running(box)) return box;
  const typed = $("#name").value.trim();
  const free = [typed, "mango", "papaya", `crate${now.crates.length + 1}`].find((n) => WORDS.test(n) && !MARKS[n] && !running(n));
  const { status, out } = await seal(free);
  if (status) throw Error(out);
  return box;
}

// ---- 2. two views
let view = "outside";
const facts = {};
function views() {
  const inner = view === "inside";
  const list = inner ? (running(box)?.all ?? []) : now.all.filter((p) => !/^(look|\/bin\/busybox sh|sh \/mc|cat \/dev)/.test(p.command) || p.crate);
  put($("#seen"), `It can see ${list.length} programs`);
  const rows = list.map((p) => [inner ? p.inner : p.pid, p.inner === 1 && p.crate ? "MicroCrate’s helper" : p.command, p.crate || "", p.crate === box]);
  const key = JSON.stringify(rows);
  if ($("#procs").dataset.key === key) return;
  $("#procs").dataset.key = key;
  $("#procs").replaceChildren(...rows.map(([n, name, crate, own]) => {
    const tr = document.createElement("tr");
    tr.className = own ? "mine" : "";
    tr.append(...[n, name, crate].map((v) => Object.assign(document.createElement("td"), { textContent: v })));
    return tr;
  }));
}
async function look(to) {
  view = to;
  $("#views").classList.toggle("in", to === "inside");
  document.body.classList.toggle("in", stop === "views" && to === "inside");
  $$("[data-view]").forEach((b) => b.setAttribute("aria-pressed", String(b.dataset.view === to)));
  try {
    const id = await mine();
    aim();
    views();
    const key = to + id;
    if (!facts[key]) {
      const at = to === "inside" ? [`microcrate exec ${id} /bin/hostname`, `microcrate exec ${id} /bin/ls -- -1p /`] : ["hostname", "ls -1p /"];
      const [name, files] = [await pc.run(at[0]), await pc.run(at[1])];
      facts[key] = [name.out, files.out.split("\n").filter((f) => f.endsWith("/")).map((f) => f.slice(0, -1)).join(", ")];
    }
    if (view !== to) return;
    put($("#f-name"), facts[key][0]);
    put($("#f-files"), facts[key][1]);
  } catch {}
}
$$("[data-view]").forEach((b) => b.addEventListener("click", () => look(b.dataset.view)));

// ---- 3. escape. `held` is what Linux says when the wall holds.
const TRIES = [
  { name: "Stop a program outside", wall: "right", run: () => `/bin/kill -- -9 ${now.all.find((p) => !p.crate && p.command === "microcrate supervisor")?.pid ?? 1}`, held: /No such process/, why: "The container has its own list of programs. The one you aimed at is not on it, so there is nothing to hit." },
  { name: "Mount another disk", wall: "left", run: () => "/bin/mount -- -t tmpfs disk /tmp", held: /denied|not permitted/, why: "MicroCrate installs a filter that turns this system call away, and the container lacks the power to use it anyway." },
  { name: "Load code into the kernel", wall: "floor", run: () => "/bin/insmod -- /microcrate_monitor.ko", held: /not permitted/, why: "One kernel serves every container, so changing it would change them all. The filter blocks the call." },
  { name: "Climb out of the folder", wall: "top", run: () => "/escape", held: /^contained$/, why: "This is the classic chroot escape: make a second root and walk up past it. Here the top folder really is the top, because the old one was unmounted." },
  { name: "Switch off the whole machine", wall: "front", run: () => "/bin/reboot -- -f", held: /not permitted/, why: "You are the root user in the container, but that user has lost most of its powers here. The filter blocks this call too." },
];
const tried = new Map();
let trying = false;
const cards = TRIES.map((t, i) => {
  const card = Object.assign(document.createElement("div"), { className: "try" });
  const b = Object.assign(document.createElement("button"), { type: "button", textContent: t.name });
  b.addEventListener("click", () => attempt(i));
  card.append(b);
  return card;
});
$("#tries").append(...cards);
let after = null;
const verdict = Object.assign(document.createElement("div"), { className: "verdict" });
async function attempt(i, thrown = false) {
  if (trying) return void (after = [i, thrown]); // it goes next
  trying = true;
  const t = TRIES[i];
  const say = (...parts) => {
    verdict.replaceChildren(...parts.map(([tag, text]) => (text instanceof Node ? text : Object.assign(document.createElement(tag), { textContent: text }))));
    cards.forEach((c, j) => c.classList.toggle("on", j === i));
    cards[i].append(verdict);
  };
  try {
    const id = await mine();
    const command = `microcrate exec ${id} ${t.run()}`;
    if (!thrown) hold.dash(id, t.wall);
    const [{ out }] = await Promise.all([pc.run(command), wait(calm.matches || thrown ? 0 : 430)]);
    const held = t.held.test(out);
    tried.set(i, held);
    const n = [...tried.values()].filter((h) => !h).length;
    const code = document.createElement("code");
    code.append(Object.assign(document.createElement("span"), { textContent: `$ ${command}\n` }), out || "(no output)");
    say(["code", code], ["p", held ? t.why : "That was not the answer I expected. Look at what Linux said above."]);
    cards[i].classList.toggle("held", held);
    cards[i].classList.toggle("out", !held);
    put($("#score"), `${tried.size} of ${TRIES.length} tried, ${n || "none"} got out.`);
    if (lid() && !document.body.classList.contains("touring")) scrollBy({ top: Math.max(0, cards[i].getBoundingClientRect().bottom - innerHeight + 74) });
  } catch {
    say(["p", "The machine did not answer. Try again in a moment."]);
  } finally {
    trying = false;
    const next = after;
    after = null;
    if (next) attempt(...next);
  }
}

// ---- 4. fill
const want = $("#want");
let said = []; // what the kernel module logged about the tank
let filling = null;
pc.addEventListener("kernel", ({ detail: l }) => {
  if (!/id=tank /.test(l)) return;
  said.push(l.replace("microcrate_monitor: ", ""));
  put($("#kernel"), said.join("\n"));
  $("#kernel").hidden = false;
});
async function newTank() {
  await up();
  said = [];
  $("#kernel").hidden = true;
  want.value = 2;
  put($("#wanted"), "2 MiB");
  await pc.run("echo 2 > /tank/want; microcrate start tank /tank /tank --soft-mib 24 --hard-mib 40 --enforcer module");
  await refresh();
}
function pour() { // only the newest wish matters
  put($("#wanted"), `${want.value} MiB`);
  if (filling) return;
  filling = (async () => {
    for (let sent; sent !== want.value && running("tank"); ) await pc.run(`echo ${(sent = want.value)} > /tank/want`);
  })().catch(() => {}).finally(() => (filling = null));
}
want.addEventListener("input", pour);
$("#refill").addEventListener("click", () => newTank().then(() => want.focus({ preventScroll: true })).catch(() => {}));
function tank() {
  const t = now.crates.find((c) => c.id === "tank");
  const say = $("#held");
  const alive = t?.state === "running";
  const burst = t?.state === "memory-limit";
  want.disabled = !alive;
  $("#refill").hidden = alive || !t;
  say.classList.toggle("bad", burst);
  if (!t) put(say, "Getting a container ready");
  else if (burst) put(say, `Stopped at ${t.peak.toFixed(1)} MiB. The kernel module looks ten times a second, so it catches this just after the line.`);
  else if (!alive) put(say, "This container has stopped.");
  else put(say, t.mem > 24 ? `Using ${mib(t.mem)}, past the warning line.` : `Using ${mib(t.mem)}`);
}

// ---- 5. split
const part = {}; // what each program was last seen using
const meter = (id, v) => {
  part[id] = v;
  put($(`#n-${id}`), v < 10 && v ? v.toFixed(1) : Math.round(v));
  const bar = $(`#b-${id}`);
  if (bar) bar.style.width = `${clamp(v / 50, 0, 1) * 100}%`;
};
let halving = false;
async function twoHalves() {
  if (halving) return;
  halving = true;
  $("#halves").disabled = true;
  try {
    await up();
    ["1", "2", "old", "sum"].forEach((i) => meter(i, 0));
    $("#b-3").style.width = 0;
    put($("#caught"), "Both programs are filling up.");
    const { out, status } = await pc.run("microcrate start split /box /bin/sh --overlay --hard-mib 40 --enforcer module -- -c '/memory_hog 1 140 24 & /memory_hog 1 140 24 & wait'");
    if (status) return put($("#caught"), out);
    for (let i = 0; i < 60 && (await refresh(), running("split")); i++) await wait(90);
  } catch {
    put($("#caught"), "The machine did not answer.");
  } finally {
    halving = false;
    $("#halves").disabled = false;
  }
}
function total(v) { // the grey part is whatever the two programs do not explain, so the bar always adds up to the number
  meter("sum", v);
  $("#b-3").style.width = `${clamp((v - part[1] - part[2]) / 50, 0, 1) * 100}%`;
}
function halves() {
  const s = now.crates.find((c) => c.id === "split");
  if (!s) return;
  const hogs = (s.all ?? []).filter((p) => p.command.startsWith("/memory_hog"));
  if (s.state === "running") {
    hogs.slice(0, 2).forEach((p, i) => meter(i + 1, p.mib));
    total(s.mem);
    const first = s.all.find((p) => p.inner === 1); // missing if it was stopped during this very look
    if (first) meter("old", first.mib);
  } else if (s.state === "memory-limit") {
    total(s.peak);
    put($("#caught"), `Caught at ${s.peak.toFixed(1)} MiB. MicroCrate now adds up every program in the container, so it stopped the whole container.`);
    put($("#halves"), "Do it again");
  }
}
$("#halves").addEventListener("click", twoHalves);

// ---- 6. play
const [log, cmd, screen] = [$("#log"), $("#cmd"), $("#screen")];
const past = [];
let back = 0;
let idle = false; // the shell is waiting for a command
let half = ""; // the start of a mark or colour code whose end has not arrived
function resetTerminal() {
  idle = false;
  half = "";
  log.replaceChildren();
  put($("#cwd"), "…");
  $("#stop").disabled = true;
}
function print(text, kind) {
  if (!text) return;
  const end = screen.scrollHeight - screen.scrollTop - screen.clientHeight < 40;
  const last = log.lastChild;
  if (!kind && last?.nodeType === 3 && last.length < 4000) last.appendData(text);
  else log.append(kind ? Object.assign(document.createElement("span"), { className: kind, textContent: text }) : text);
  while (log.childNodes.length > 60) log.firstChild.remove();
  if (end) screen.scrollTop = screen.scrollHeight;
}
pc.addEventListener("terminal", ({ detail }) => {
  let text = half + detail;
  half = /(\x01[^\x02]*|\x1b(\[[\d;?]*)?|\r)$/.exec(text)?.[0] ?? "";
  if (half.length > 4096) half = "";
  text = text.slice(0, text.length - half.length).replace(/\x1b\[[\d;?]*[A-Za-z]|\x1b[()][A-Z0-9]|\x07/g, "").replace(/\r\n/g, "\n").replace(/[^\n]*\r(?!\n)/g, "");
  for (const [i, part] of text.split(/\x01([^\x02]*)\x02/).entries()) {
    if (i % 2 === 0) print(part);
    else ready(part);
  }
});
function ready(folder) {
  idle = true;
  if (log.textContent && !log.textContent.endsWith("\n")) print("\n");
  put($("#cwd"), `${folder} #`);
  $("#stop").disabled = true;
  if (stop === "play" && pc.ready) refresh().catch(() => {});
}
function enter(line) {
  if (!pc.ready) return;
  print(`${idle ? `${$("#cwd").textContent} ` : ""}${line}\n`, "in");
  screen.scrollTop = screen.scrollHeight;
  if (line.trim() && past.at(-1) !== line) past.push(line);
  back = past.length;
  if (idle && /^\s*clear\s*$/.test(line)) return log.replaceChildren();
  if (idle) {
    idle = false;
    put($("#cwd"), "");
    $("#stop").disabled = false;
  }
  pc.type(line.slice(0, 3500));
}
$("#prompt").addEventListener("submit", (e) => {
  e.preventDefault();
  enter(cmd.value);
  cmd.value = "";
});
cmd.addEventListener("keydown", (e) => {
  if (e.key === "c" && e.ctrlKey && cmd.selectionStart === cmd.selectionEnd) return e.preventDefault(), pc.interrupt();
  const way = { ArrowUp: -1, ArrowDown: 1 }[e.key];
  if (!way) return;
  e.preventDefault();
  back = clamp(back + way, 0, past.length);
  cmd.value = past[back] ?? "";
});
screen.addEventListener("click", () => getSelection().isCollapsed && cmd.focus({ preventScroll: true }));
$("#stop").addEventListener("click", () => pc.interrupt());
$("#clear").addEventListener("click", () => (log.replaceChildren(), cmd.focus({ preventScroll: true })));
$("#restart").addEventListener("click", () => boot());
const CHIPS = [
  ["List containers", () => "microcrate ps"],
  ["Start one", () => `microcrate start ${["kiwi", "plum", "fig", "lime", "pear", "date"].find((n) => !running(n)) ?? "kiwi"} /box /bin/sh --overlay -- -c 'while :; do sleep 1; done'`],
  ["Look inside", () => `microcrate exec ${running(box) ? box : (now.crates.find((c) => c.state === "running")?.id ?? "mango")} /bin/ps`],
  ["Say hello", () => "microcrate run hello /box /bin/sh --overlay -- -c 'echo hello from $(hostname)'"],
  ["Stop one", () => `microcrate stop ${now.crates.find((c) => c.state === "running" && c.id !== box)?.id ?? box ?? "mango"}`],
  ["Read the kernel log", () => "dmesg | grep limit"],
  ["All options", () => "microcrate"],
];
$("#chips").append(...CHIPS.map(([name, line]) => {
  const b = Object.assign(document.createElement("button"), { type: "button", textContent: name });
  b.addEventListener("click", () => idle && enter(line()));
  return b;
}));

// ---- getting around
const stops = $$("[data-stop]");
const links = $$("nav a");
const names = new Map(links.map((a) => [a.hash.slice(1), a.textContent]));
let aimed = null; // where a jump is heading, so quick presses add up
let timer = 0;
const lid = (at = stop) => (!small() ? 0 : at === "play" ? bars[0].offsetHeight : $("#hold").getBoundingClientRect().bottom); // what covers the top of a phone
const top = (s) => Math.min(document.documentElement.scrollHeight - innerHeight, Math.max(0, Math.round(s.getBoundingClientRect().top + scrollY - lid(s.id))));
function here() {
  const line = lid() + (innerHeight - lid()) * 0.45;
  return stops.findLast((s) => s.getBoundingClientRect().top <= line) ?? stops[0];
}
function go(s, push = true) {
  if (!s) return;
  aimed = s;
  clearTimeout(timer);
  timer = setTimeout(settle, 1400);
  scrollTo({ top: top(s) });
  if (push) history.replaceState(null, "", `#${s.id}`);
  mark();
}
const beside = (way) => stops[stops.indexOf(aimed ?? here()) + way];
function jump(way) {
  go(beside(way));
  const b = $(way > 0 ? "#next" : "#prev");
  b.classList.add("hit");
  setTimeout(() => b.classList.remove("hit"), 160);
}
function settle() {
  clearTimeout(timer);
  aimed = null;
  mark();
}
function mark() {
  const s = aimed ?? here();
  links.forEach((a) => (a.hash === `#${s.id}` ? a.setAttribute("aria-current", "true") : a.removeAttribute("aria-current")));
  for (const [id, way, word] of [["#prev", -1, "Back"], ["#next", 1, "Next"]]) {
    const to = beside(way);
    const b = $(id);
    put($("span", b), to && (way > 0 || innerWidth > 520) ? `${word}: ${names.get(to.id)}` : word);
    b.title = to ? `${word}: ${names.get(to.id)}` : way > 0 ? "This is the last section" : "This is the first section";
    b.setAttribute("aria-label", b.title);
    b.setAttribute("aria-disabled", String(!to));
  }
  put($("#where"), `${stops.indexOf(s) + 1} of ${stops.length}`);
  if (stop === s.id) return;
  stop = s.id;
  document.body.classList.toggle("in", stop === "views" && view === "inside");
  document.body.classList.toggle("last", stop === "play");
  aim();
  arrive();
}
async function arrive() { // get ready what this stop needs
  if (!pc.ready) return;
  const at = stop;
  try {
    if (at === "views") await look(view);
    if (at === "escape") await mine();
    if (at === "fill" && !now.crates.some((c) => c.id === "tank")) await newTank();
  } catch {}
}
$("#prev").addEventListener("click", () => jump(-1));
$("#next").addEventListener("click", () => jump(1));
$$("nav a, .brand, .skip").forEach((a) => a.addEventListener("click", (e) => {
  e.preventDefault();
  go($(a.hash));
  if (a.className === "skip") cmd.focus({ preventScroll: true });
}));
addEventListener("keydown", (e) => {
  const way = { ArrowRight: 1, ArrowLeft: -1 }[e.key];
  if (!way || e.defaultPrevented || e.altKey || e.ctrlKey || e.metaKey || e.shiftKey) return;
  if (e.target.closest?.("input, textarea")) return; // there the arrows move the cursor or the slider
  e.preventDefault();
  if (!e.repeat) jump(way);
});
addEventListener("scroll", mark, { passive: true });
addEventListener("scrollend", settle);
for (const e of ["wheel", "touchstart"]) addEventListener(e, () => aimed && settle(), { passive: true });
addEventListener("resize", mark);
addEventListener("hashchange", () => go($(location.hash || "#pack"), false));

// ---- the cursor in the view: throw the program at a wall, or knock on a container
const tag = $("#tag");
let drag = false; // the program is in the visitor's hand
const over = (e) => (small() ? e.clientY < lid() : !!e.target.closest?.("[data-window]"));
function hint(e) {
  const k = pointer.on && over(e) ? hold.near(e.clientX, e.clientY) : null;
  const can = k?.ball && stop === "escape";
  const say = drag ? "Throw it at a wall" : can ? "Drag me" : "";
  document.documentElement.classList.toggle("grab", !!can);
  document.documentElement.classList.toggle("grabbing", drag);
  tag.hidden = !say;
  if (!say) return;
  put(tag, say);
  tag.style.transform = `translate(${clamp(e.clientX + 18, 6, innerWidth - tag.offsetWidth - 6)}px, ${clamp(e.clientY + 20, 6, innerHeight - 110)}px)`;
}
addEventListener("pointerdown", (e) => {
  if (e.button || !over(e)) return;
  if (stop === "escape" && hold.grab(e.clientX, e.clientY)) drag = true;
  else {
    const k = hold.near(e.clientX, e.clientY);
    if (k) hold.knock(k.id);
  }
  if (drag) e.preventDefault();
  hint(e);
});
addEventListener("pointermove", (e) => {
  if (drag) {
    const wall = hold.carry(e.clientX, e.clientY);
    if (wall) (drag = false), attempt(TRIES.findIndex((t) => t.wall === wall), true);
  }
  hint(e);
});
for (const e of ["pointerup", "pointercancel", "blur"]) addEventListener(e, () => ((drag = false), hold.drop(), document.documentElement.classList.remove("grabbing")));
$("#hold").addEventListener("touchmove", (e) => drag && e.preventDefault(), { passive: false });

// ---- the tour
const at = (id) => () => top($(`#${id}`));
const guide = tour([
  { target: "#seal", title: "Start your first container", text: () => (running(box) ? `${box} is running. The balls inside it are its programs, and the liquid is the memory they use.` : "A container is a normal program that Linux keeps apart from the rest. Give it a name and start it."), y: at("pack"), act: { say: () => (running(box) ? "" : "Start it"), run: () => mine().then((id) => put($("#sealed"), `${id} is running. The machine knows its program as number ${number(id)}.`)) } },
  { target: ".scroll", title: "Seen from the machine", text: "Your container’s two programs are highlighted, with the numbers the machine gave them. The helper belongs to MicroCrate and looks after the container.", y: at("views"), act: { say: () => (view === "inside" ? "" : "Look inside"), run: () => look("inside") } },
  { target: "#views .switch", title: "Seen from inside", text: () => (view === "inside" ? "The rest of the machine is gone. The numbers start again from 1, and the place has its own name and folders." : "Look inside to see what your program sees."), act: { say: () => (view === "inside" ? "Go back to the machine" : "Look inside"), run: () => look(view === "inside" ? "outside" : "inside") } },
  { target: "#tries", title: "Try to get out", text: () => (tried.size ? `${tried.size} tried so far. Watch the program hit the wall.` : "These are real commands, run inside your container. You can also drag the yellow program into a wall."), y: at("escape"), act: { say: () => (tried.size < TRIES.length ? "Try the next way" : ""), run: () => attempt(TRIES.findIndex((_, i) => !tried.has(i))) } },
  { target: () => (tried.size ? ".try.on" : "#tries"), title: "What Linux said", text: "The grey line is the command. Below it is Linux’s own answer, and then what stopped it." },
  { target: "#want", title: "Go past the limit", text: () => { const t = now.crates.find((c) => c.id === "tank"); return t?.state === "memory-limit" ? "It went over 40 MiB, so the kernel module stopped it. Its two log lines are below." : "Drag the slider, or let me do it. At 24 MiB there is a warning. Above 40 MiB the container is stopped."; }, y: at("fill"), act: { say: () => (now.crates.find((c) => c.id === "tank")?.state === "memory-limit" ? "Start a new container" : "Fill it up"), run: async () => {
    if (!running("tank")) return newTank();
    for (let v = +want.value; v <= 48 && running("tank"); v += 3) (want.value = v), pour(), await wait(150);
    for (let i = 0; i < 20 && running("tank"); i++) await wait(120);
  } } },
  { target: "#split .sum", title: "A sneakier way", text: "Two programs share the memory between them. The red line in the bar is the limit. Compare it with what my first version counted.", y: at("split"), act: { say: () => "Start both programs", run: twoHalves } },
  { target: () => (small() ? "#screen" : ".term"), title: "The machine is yours", text: "This is a real shell on the machine. Use the buttons above it or type your own commands. If you break something, restart the machine.", y: at("play"), act: { say: () => "List containers", run: async () => { await up(); if (idle) enter("microcrate ps"); await wait(400); } } },
], lid);
$("#tour").addEventListener("click", () => guide.start(0));
const FROM = { pack: 0, views: 1, escape: 3, fill: 5, split: 6, play: 7 };
$("#tour-here").addEventListener("click", () => guide.start(FROM[stop]));

mark();
if (location.hash && $(location.hash)?.dataset.stop !== undefined) requestAnimationFrame(() => go($(location.hash), false));
boot().then(() => (document.body.dataset.ready = pc.ready));
