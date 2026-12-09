/* The sound output: plays what sim-worker.js renders and asks it for more, keeping about
 * 40 ms in hand. Asking from here makes the audio clock the firmware's clock. */
class JtOut extends AudioWorkletProcessor {
  constructor() {
    super();
    this.q = []; this.at = 0; this.have = 0; this.asked = 0; this.link = null;
    this.port.onmessage = e => {
      this.link = e.data.port;
      this.link.onmessage = m => { this.q.push(m.data); this.have += m.data.length; this.asked -= m.data.length; };
    };
  }
  process(_inputs, outputs) {
    const o = outputs[0][0];
    let i = 0;
    while (i < o.length && this.q.length) {
      const c = this.q[0], n = Math.min(o.length - i, c.length - this.at);
      o.set(c.subarray(this.at, this.at + n), i);
      i += n; this.at += n; this.have -= n;
      if (this.at >= c.length) { this.q.shift(); this.at = 0; }
    }
    const short = 1280 - this.have - this.asked;
    if (this.link && short >= 128) {
      const blocks = Math.ceil(short / 64);
      this.asked += blocks * 64;
      this.link.postMessage(blocks);
    }
    return true;
  }
}
registerProcessor("jt-out", JtOut);
