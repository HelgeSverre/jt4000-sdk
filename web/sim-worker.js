/* Runs one firmware, compiled to WebAssembly from its own C source with sdk/host/host.c in
 * place of the drivers (web/build.py). The firmware's main() never returns: its
 * jt_delay_ms calls jt_web_sleep, which puts main's stack aside (WebAssembly stack
 * switching) until enough sound has been rendered. Sound is pulled by the audio output,
 * 2 ms blocks at a time, so the firmware's clock is the audio clock, as in tools/panel.py. */
"use strict";
let x = null, port = null, wake = null, sleeping = false, left = 0, dead = null;
let out = 0, px = 0, rom = 0, need = 0, pumping = false, seen = -1, seenLeds = -1, shown = 0;

const settle = async () => { while (!sleeping && !dead) await null; };

function report(force) {
  const now = performance.now();
  if (!force && now - shown < 15) return;
  const n = x.jt_host_display(px), leds = x.jt_host_leds();
  if (!force && n === seen && leds === seenLeds) return;
  seen = n; seenLeds = leds; shown = now;
  postMessage({ px: new Uint8Array(x.memory.buffer, px, 4096).slice(), leds, dead: dead ? String(dead.message || dead) : null });
}

async function pump() {
  if (pumping) return;
  pumping = true;
  try {
    while (need > 0 && !dead) {
      const n = need; need = 0;
      const buf = new Float32Array(n * 64);
      for (let b = 0; b < n; b++) {
        await settle();
        if (dead) break;
        x.jt_host_audio(out, 64);
        const s = new Int16Array(x.memory.buffer, out, 64);
        for (let i = 0; i < 64; i++) buf[b * 64 + i] = s[i] / 32768;
        if (--left <= 0) { sleeping = false; const w = wake; wake = null; w(); }
      }
      port.postMessage(buf, [buf.buffer]);
      report(false);
    }
  } catch (e) { dead = e; }
  if (dead) report(true);
  pumping = false;
}

onmessage = async e => {
  const m = e.data;
  if (m.start) {
    try {
      const sleep = new WebAssembly.Suspending(n => { left = n; sleeping = true; return new Promise(r => { wake = r; }); });
      const { instance } = await WebAssembly.instantiate(m.start, { env: { jt_web_sleep: sleep } });
      x = instance.exports; x._initialize?.();
      out = x.malloc(128); px = x.malloc(4096); rom = x.malloc(0x8000);
      if (m.eeprom) { new Uint8Array(x.memory.buffer, rom, 0x8000).set(m.eeprom); x.jt_host_eeprom(rom, 1); }
      x.jt_host_input(0, 0, 0, 4095, 0, 0);
      WebAssembly.promising(x.jt_host_start)().then(() => { dead = new Error("main() returned"); }, err => { dead = err; });
      await settle();
      port = m.port;
      port.onmessage = w => { need += w.data; pump(); };
      report(true);
    } catch (err) { postMessage({ dead: String(err.message || err) }); }
  } else if (!x) {
    return;
  } else if (m.input) {
    x.jt_host_input(...m.input);
  } else if (m.midi) {
    x.jt_host_midi(...m.midi);
  } else if (m.stop) {                     /* power off: hand back the EEPROM, as the chip keeps it */
    x.jt_host_eeprom(rom, 0);
    postMessage({ eeprom: new Uint8Array(x.memory.buffer, rom, 0x8000).slice() });
  }
};
