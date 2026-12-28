// machine.js: the page's side of the emulated computer. Line 0 is the visitor's terminal, line 1 is the page's own
// (one command at a time, see web/image/agent), and line 2 is the kernel log.
const files = {};
async function get(name, progress) {
  if (files[name]) return files[name];
  const r = await fetch(`vm/${name}`);
  if (!r.ok) throw Error(`${name}: ${r.status}`);
  const size = +r.headers.get("content-length");
  const parts = [];
  let have = 0;
  for (const from = r.body.getReader(); ; ) {
    const { done, value } = await from.read();
    if (done) break;
    parts.push(value);
    progress?.(size ? Math.min(1, (have += value.length) / size) : 0);
  }
  return (files[name] = await new Blob(parts).arrayBuffer());
}

export class Machine extends EventTarget {
  #worker = null;
  #waiting = new Map(); // number -> {resolve, reject, timer}
  #n = 0;
  #last = Promise.resolve();
  #text = "";
  #kernel = "";
  #decoders = [];
  #age = 0;
  #paused = false;
  ready = false;

  #tell(type, detail) {
    this.dispatchEvent(new CustomEvent(type, { detail }));
  }

  async start(progress) {
    this.halt();
    const age = ++this.#age;
    const [state, bios, vga] = await Promise.all([get("machine.bin.zst", progress), get("seabios.bin"), get("vgabios.bin")]);
    if (age !== this.#age) return;
    this.#decoders = [0, 1, 2].map(() => new TextDecoder());
    this.#text = this.#kernel = "";
    const worker = (this.#worker = new Worker(new URL("./worker.js", import.meta.url), { type: "module" }));
    await new Promise((resolve, reject) => {
      const late = setTimeout(() => reject(Error("The machine did not start.")), 30000);
      worker.onerror = (e) => (clearTimeout(late), reject(Error(e.message || "The machine could not be loaded.")));
      worker.onmessage = ({ data }) => {
        if (data.started) return clearTimeout(late), resolve();
        this.#hear(data.line, this.#decoders[data.line].decode(data.bytes, { stream: true }));
      };
      worker.postMessage({ boot: { state, bios, vga } }); // copied, so a restart needs no second download
    });
    // Its clock still says when it was saved.
    await this.run(`date -s @${Math.floor(Date.now() / 1000)} >/dev/null`);
    this.ready = true;
    this.#send(0, "\n"); // asks the terminal for a fresh prompt
  }

  halt() {
    this.#worker?.terminate();
    this.#worker = null;
    this.ready = this.#paused = false;
    for (const w of this.#waiting.values()) clearTimeout(w.timer), w.reject(Error("restarted"));
    this.#waiting.clear();
    this.#last = Promise.resolve();
  }

  #send = (line, text) => this.#worker?.postMessage({ line, send: text });
  type = (line) => this.#send(0, line + "\n");
  interrupt = () => this.#send(0, "\x03");
  pause = (on) => ((this.#paused = on), this.#worker?.postMessage({ pause: on }));

  #hear(line, text) {
    if (line === 0) return this.#tell("terminal", text);
    if (line === 2) {
      const lines = (this.#kernel += text).split("\n");
      this.#kernel = lines.pop();
      for (const l of lines) this.#tell("kernel", l.replace(/^[^;]*;/, "").trim());
      return;
    }
    this.#text += text;
    for (let m; (m = /\x01(\d+) (\d+)\x02/.exec(this.#text)); ) {
      const said = this.#text.slice(0, m.index).replace(/\r/g, "").trimEnd();
      this.#text = this.#text.slice(m.index + m[0].length);
      const w = this.#waiting.get(+m[1]);
      if (!w) continue;
      this.#waiting.delete(+m[1]);
      clearTimeout(w.timer);
      w.resolve({ out: said, status: +m[2] });
    }
  }

  // Run a command as root on the machine, outside every container. Commands wait for the one before.
  run(command, patience = 12000) {
    const go = () =>
      new Promise((resolve, reject) => {
        const n = ++this.#n;
        const w = { resolve, reject };
        const late = () => {
          if (this.#paused) return (w.timer = setTimeout(late, patience)); // it cannot answer while it is stopped
          this.#waiting.delete(n);
          reject(Error("no answer"));
          this.#tell("stuck");
        };
        w.timer = setTimeout(late, patience);
        this.#waiting.set(n, w);
        this.#send(1, `${n} ${command}\n`);
      });
    const mine = this.#last.then(go);
    this.#last = mine.catch(() => {});
    return mine;
  }

  // Everything the page draws: what MicroCrate says about its containers, and every process on the machine.
  async look() {
    const { out } = await this.run("microcrate ps; echo ---; look");
    const [table, list] = out.split("---\n");
    const up = table.startsWith("ID ");
    const crates = !up ? [] : table.trim().split("\n").slice(1).map((l) => {
      const [id, pid, state, code, , mem, peak, limit, enforcer] = l.trim().split(/\s+/);
      return { id, pid: +pid, state, code, mem: parseFloat(mem), peak: parseFloat(peak), limit: parseFloat(limit), enforcer };
    });
    const all = JSON.parse(list || "[]").map(([pid, inner, kib, crate, command]) => ({ pid, inner, mib: kib / 1024, crate, command }));
    for (const c of crates) c.all = all.filter((p) => p.crate === c.id && c.state === "running").sort((a, b) => a.inner - b.inner);
    return { up, crates, all };
  }
}
