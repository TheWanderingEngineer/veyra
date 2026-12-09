// The Pomodoro page's sounds (WRK-006), all made here with WebAudio (nothing fetched; the CSP stays strict): the
// chimes (bell, chime, singing bowl, wood block, soft rise, digital), the owner's own sound file (decoded with
// decodeAudioData from the base64 in the document), a soft tick each second and the ambiences (rain, brown noise,
// waves: shaped noise). One AudioContext, made on the first use; Chromium only lets it sound after a press or key
// in the page (the autoplay policy), so `blocked` tells the page to offer "click to allow sound".
import type { Ambience, SoundId } from './model';

let ctx: AudioContext | null = null;
let master: GainNode | null = null;
let customKey = '';
let customBuffer: AudioBuffer | null = null;
let noise: AudioBuffer | null = null;
let amb: { stop: () => void; kind: Ambience } | null = null;

function audio(): { ctx: AudioContext; out: GainNode } {
  if (!ctx) {
    ctx = new AudioContext({ latencyHint: 'playback' });
    master = ctx.createGain();
    master.connect(ctx.destination);
  }
  return { ctx, out: master! };
}

/** True while the page may not play sound yet (no press or key since it loaded). */
export const blocked = () => !ctx || ctx.state !== 'running';

/** Call from a press or key: lets the sounds play from now on. */
export function unlock(): void {
  const { ctx } = audio();
  if (ctx.state !== 'running') void ctx.resume().catch(() => {});
}

export function setVolume(v: number): void {
  const { ctx, out } = audio();
  // A perceptual curve: the slider's middle is about a quarter of full power.
  out.gain.setTargetAtTime(Math.max(0, Math.min(1, v)) ** 2, ctx.currentTime, 0.03);
}

/** One decaying sine partial. */
function partial(freq: number, at: number, gain: number, decay: number, type: OscillatorType = 'sine', attack = 0.004) {
  const { ctx, out } = audio();
  const o = ctx.createOscillator();
  const g = ctx.createGain();
  o.type = type;
  o.frequency.value = freq;
  g.gain.setValueAtTime(0, at);
  g.gain.linearRampToValueAtTime(gain, at + attack);
  g.gain.exponentialRampToValueAtTime(0.0001, at + decay);
  o.connect(g).connect(out);
  o.start(at);
  o.stop(at + decay + 0.05);
}

function noiseBuffer(): AudioBuffer {
  const { ctx } = audio();
  if (noise) return noise;
  const len = ctx.sampleRate * 4;
  noise = ctx.createBuffer(2, len, ctx.sampleRate);
  for (let ch = 0; ch < 2; ch++) {
    const data = noise.getChannelData(ch);
    for (let i = 0; i < len; i++) data[i] = Math.random() * 2 - 1;
  }
  return noise;
}

const SYNTH: Record<Exclude<SoundId, 'custom' | 'none'>, (t: number) => number> = {
  // A small hand bell: inharmonic partials, a bright strike.
  bell: (t) => {
    for (const [ratio, g, d] of [[1, 0.32, 2.4], [2.76, 0.14, 1.4], [5.4, 0.07, 0.8], [8.93, 0.03, 0.4]] as const) partial(880 * ratio, t, g, d);
    return 2.5;
  },
  // Two notes of a glass chime, a fifth apart.
  chime: (t) => {
    partial(1318.5, t, 0.22, 1.6);
    partial(1318.5 * 3, t, 0.03, 0.5);
    partial(1975.5, t + 0.16, 0.2, 1.9);
    partial(1975.5 * 3, t + 0.16, 0.025, 0.5);
    return 2.1;
  },
  // A singing bowl: a low hum with slowly beating partials, a long tail.
  bowl: (t) => {
    for (const [f, g] of [[196, 0.26], [197.6, 0.2], [528, 0.1], [530.5, 0.08], [1012, 0.035]] as const) partial(f, t, g, 5.5, 'sine', 0.03);
    return 5.6;
  },
  // Two knocks on a wood block.
  wood: (t) => {
    for (const at of [t, t + 0.18]) {
      partial(820, at, 0.4, 0.12, 'sine', 0.001);
      partial(1640, at, 0.12, 0.05, 'triangle', 0.001);
    }
    return 0.5;
  },
  // A rising major arpeggio, gentle.
  soft: (t) => {
    [523.25, 659.25, 783.99, 1046.5].forEach((f, i) => partial(f, t + i * 0.11, 0.16, 1.2 + i * 0.2, 'triangle', 0.02));
    return 2;
  },
  // A classic alarm clock: three pairs of short beeps.
  digital: (t) => {
    for (let i = 0; i < 3; i++) {
      for (const k of [0, 0.14]) partial(2093, t + i * 0.5 + k, 0.09, 0.09, 'square', 0.002);
    }
    return 1.4;
  },
};

function b64ToBytes(b64: string): ArrayBuffer {
  const bin = atob(b64);
  const bytes = new Uint8Array(bin.length);
  for (let i = 0; i < bin.length; i++) bytes[i] = bin.charCodeAt(i);
  return bytes.buffer;
}

/** Decodes the owner's sound (cached by its content); rejects when the file is not audio the browser can play. */
export async function loadCustom(b64: string): Promise<AudioBuffer> {
  const key = `${b64.length}:${b64.slice(0, 64)}:${b64.slice(-64)}`;
  if (customBuffer && customKey === key) return customBuffer;
  const buffer = await audio().ctx.decodeAudioData(b64ToBytes(b64));
  customKey = key;
  customBuffer = buffer;
  return buffer;
}

/** Plays a sound now; resolves with its length in seconds (0 for none or when it cannot play). */
export async function play(id: SoundId, custom?: string): Promise<number> {
  if (id === 'none') return 0;
  const { ctx, out } = audio();
  if (ctx.state !== 'running') await ctx.resume().catch(() => {});
  const t = ctx.currentTime + 0.02;
  if (id === 'custom') {
    if (!custom) return 0;
    try {
      const buffer = await loadCustom(custom);
      const src = ctx.createBufferSource();
      src.buffer = buffer;
      src.connect(out);
      src.start(t);
      return buffer.duration;
    } catch {
      return SYNTH.bell(t);
    }
  }
  return SYNTH[id](t);
}

/** A quiet clock tick. */
export function tick(): void {
  if (blocked()) return;
  const { ctx } = audio();
  partial(1900, ctx.currentTime + 0.005, 0.035, 0.03, 'triangle', 0.001);
}

/** Starts (or switches) the background ambience; 'off' stops it. Fades in and out. */
export function ambience(kind: Ambience): void {
  if (amb?.kind === kind) return;
  amb?.stop();
  amb = null;
  if (kind === 'off') return;
  const { ctx, out } = audio();
  const src = ctx.createBufferSource();
  src.buffer = noiseBuffer();
  src.loop = true;
  const level = ctx.createGain();
  const t = ctx.currentTime;
  level.gain.setValueAtTime(0, t);
  level.gain.linearRampToValueAtTime(1, t + 1.5);
  const stops: ((at: number) => void)[] = [];
  let node: AudioNode = src;
  const filter = (type: BiquadFilterType, freq: number, q = 0.7) => {
    const f = ctx.createBiquadFilter();
    f.type = type;
    f.frequency.value = freq;
    f.Q.value = q;
    node.connect(f);
    node = f;
    return f;
  };
  const lfo = (param: AudioParam, rate: number, depth: number) => {
    const o = ctx.createOscillator();
    const g = ctx.createGain();
    o.frequency.value = rate;
    g.gain.value = depth;
    o.connect(g).connect(param);
    o.start();
    stops.push((at) => o.stop(at));
  };
  const gain = (v: number) => {
    const g = ctx.createGain();
    g.gain.value = v;
    node.connect(g);
    node = g;
    return g;
  };
  if (kind === 'brown') {
    // Deep, steady: noise through two low passes.
    filter('lowpass', 420);
    filter('lowpass', 900);
    gain(0.55);
  } else if (kind === 'rain') {
    // Soft hiss of rain: band-limited noise, a slow swell.
    filter('highpass', 900);
    filter('lowpass', 6500);
    const g = gain(0.12);
    lfo(g.gain, 0.13, 0.025);
  } else {
    // Waves: low noise whose loudness and brightness rise and fall every ~9 s.
    const lp = filter('lowpass', 700);
    const g = gain(0.2);
    lfo(g.gain, 0.11, 0.16);
    lfo(lp.frequency, 0.11, 420);
  }
  node.connect(level).connect(out);
  src.start();
  amb = {
    kind,
    stop: () => {
      const now = ctx.currentTime;
      level.gain.cancelScheduledValues(now);
      level.gain.setValueAtTime(level.gain.value, now);
      level.gain.linearRampToValueAtTime(0, now + 0.8);
      src.stop(now + 0.85);
      for (const s of stops) s(now + 0.85);
    },
  };
}
