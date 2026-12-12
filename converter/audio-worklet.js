// The Web Audio graph mixes all active media into one stereo input.
class DocumentMixer extends AudioWorkletProcessor {
  constructor({processorOptions}) {
    super();
    this.clockOutput = processorOptions.clockOutput;
    this.samples = new Float32Array(1024 * 2);
    this.used = 0;
  }
  process(inputs, outputs) {
    const [left, right = left] = inputs[0];
    if (!left && !this.used) return true;
    // CEF intercepts this output. Only the worklet message reaches the SDK.
    if (this.clockOutput && left) {
      outputs[0][0].set(left);
      outputs[0][1].set(right);
    }
    const count = left?.length ?? 128;
    for (let i = 0; i < count; i++) {
      if (!this.used) this.start = currentFrame + i;
      this.samples[this.used++] = left ? left[i] : 0;
      this.samples[this.used++] = right ? right[i] : 0;
      if (this.used === this.samples.length) {
        this.port.postMessage({frame:this.start, samples:this.samples.buffer});
        this.used = 0;
      }
    }
    return true;
  }
}
registerProcessor('document-mixer', DocumentMixer);
