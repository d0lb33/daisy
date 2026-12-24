/* Reads the ring runtime/wasm/web_host.c fills: write, read and live counters, one spare word, then stereo floats. */
class Ring extends AudioWorkletProcessor {
  constructor(o) {
    super(); const { memory, at, frames } = o.processorOptions;
    this.n = new Uint32Array(memory.buffer, at, 3); this.s = new Float32Array(memory.buffer, at + 16, frames * 2); this.mask = frames - 1;
  }
  process(_, out) {
    const l = out[0][0], r = out[0][1], want = l.length, at = Atomics.load(this.n, 1), have = (Atomics.load(this.n, 0) - at) >>> 0, take = Math.min(have, want);
    for (let i = 0; i < take; i++) { const k = ((at + i) & this.mask) * 2; l[i] = this.s[k]; r[i] = this.s[k + 1]; }
    Atomics.compareExchange(this.n, 1, at | 0, (at + take) | 0); Atomics.add(this.n, 2, 1);
    return true;
  }
}
registerProcessor("ring", Ring);
