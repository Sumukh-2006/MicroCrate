// worker.js: runs the emulated computer on its own thread, so a busy machine cannot make the page stutter.
import { V86 } from "./vm/libv86.mjs";

let vm = null;
let paused = false;
let out = [[], [], []]; // bytes from each serial line since the last message
let due = false;
const flush = () => {
  due = false;
  out.forEach((b, line) => b.length && postMessage({ line, bytes: Uint8Array.from(b) }));
  out = [[], [], []];
};

onmessage = async ({ data: m }) => {
  if (m.boot) {
    vm = new V86({
      wasm_path: new URL("./vm/v86.wasm", import.meta.url).href,
      memory_size: 128 << 20, vga_memory_size: 2 << 20, uart1: true, uart2: true,
      bios: { buffer: m.boot.bios }, vga_bios: { buffer: m.boot.vga }, initial_state: { buffer: m.boot.state },
      autostart: true, disable_speaker: true, disable_mouse: true, disable_keyboard: true,
    });
    for (const line of [0, 1, 2])
      vm.add_listener(`serial${line}-output-byte`, (b) => {
        out[line].push(b);
        if (!due) (due = true), setTimeout(flush, 8);
      });
    vm.add_listener("emulator-started", () => postMessage({ started: true }));
  } else if (m.send) vm?.serial_send_bytes(m.line, new TextEncoder().encode(m.send));
  else if ("pause" in m && vm && m.pause !== paused) (paused = m.pause) ? vm.stop() : vm.run();
};
