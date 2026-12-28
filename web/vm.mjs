// Boots the web page's machine in Node.
//   node web/vm.mjs save   writes it to web/build/machine.bin once it is ready
//   node web/vm.mjs test   runs tests/integration.sh inside it
import fs from "node:fs";
import { V86 } from "./site/vm/libv86.mjs";

const mode = process.argv[2];
const file = (f) => ({ buffer: Uint8Array.from(fs.readFileSync(new URL(f, import.meta.url))).buffer });
const vm = new V86({
  wasm_path: new URL("site/vm/v86.wasm", import.meta.url).pathname,
  bios: file("site/vm/seabios.bin"), vga_bios: file("site/vm/vgabios.bin"),
  bzimage: file("build/bzImage"), initrd: file("build/initrd.gz"),
  cmdline: `console=ttyS0 loglevel=1 panic=-1 tsc=reliable mode=${mode}`,
  memory_size: (mode === "test" ? 256 : 128) << 20, vga_memory_size: 2 << 20, // the page must use the same sizes
  uart1: true, uart2: true, disable_speaker: true, disable_mouse: true, disable_keyboard: true, autostart: true,
});
setTimeout(() => (console.error("the machine took too long"), process.exit(1)), mode === "test" ? 400000 : 90000);
let line = "";
vm.add_listener("serial0-output-byte", (b) => {
  if (b === 13) return;
  if (b !== 10) return void (line += String.fromCharCode(b));
  if (mode === "test") console.log(line);
  if (/Kernel panic/.test(line)) process.exit(1);
  const result = /^RESULT=(\d+)/.exec(line);
  if (result) process.exit(+result[1]);
  line = "";
});
let kernel = "";
vm.add_listener("serial2-output-byte", async (b) => {
  if (mode !== "save" || !(kernel += String.fromCharCode(b)).endsWith("READY")) return;
  await new Promise((r) => setTimeout(r, 2500)); // let it go quiet
  await vm.stop();
  fs.writeFileSync(new URL("build/machine.bin", import.meta.url), new Uint8Array(await vm.save_state()));
  process.exit(0);
});
