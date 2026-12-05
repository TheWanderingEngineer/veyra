// Runs one animated background on a <canvas> (lazy chunk, loaded after the page's first paint). Costs are kept
// low on purpose:
//  - one WebGL context, one full-screen triangle, one draw per frame, no textures or buffers updated per frame;
//  - rendered at the scene's share of the display's resolution (scene scale x devicePixelRatio, capped at 2.4 Mpx:
//    1080p and a 1440p window in full, 4K upscaled by CSS); a machine that cannot keep the scene's frame rate gets
//    a lower resolution after a moment (the adaptive guard below), never a stutter;
//  - frame rate capped (30 or 60 fps) by sleeping on a timer between frames (no wake-up at every display refresh
//    of a 120-144 Hz screen), each frame started by requestAnimationFrame so it lands on a display refresh, and the
//    clock only advances while frames are drawn;
//  - stopped while the page is hidden (another tab, minimized or occluded window: Chromium reports all of these
//    as visibilityState "hidden"), and a single still frame instead of a loop when the OS asks for reduced motion
//    or the motion setting is "Still".
// Thumbnails for the Customize panel share one small offscreen context (ThumbRenderer).
import type { AnimatedBackground } from '../config';
import { PRELUDE, SCENES, VERTEX } from './shaders';

const MAX_PIXELS = 2400 * 1000;

interface Program {
  gl: WebGLRenderingContext;
  program: WebGLProgram;
  res: WebGLUniformLocation | null;
  time: WebGLUniformLocation | null;
  dark: WebGLUniformLocation | null;
}

function contextFor(canvas: HTMLCanvasElement): WebGLRenderingContext | null {
  return canvas.getContext('webgl', {
    alpha: false,
    antialias: false,
    depth: false,
    stencil: false,
    premultipliedAlpha: false,
    preserveDrawingBuffer: false,
    powerPreference: 'low-power',
  });
}

/** Sets up the full-screen triangle once per context. */
function prepare(gl: WebGLRenderingContext): void {
  const buffer = gl.createBuffer();
  gl.bindBuffer(gl.ARRAY_BUFFER, buffer);
  gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 3, -1, -1, 3]), gl.STATIC_DRAW);
}

function compile(gl: WebGLRenderingContext, id: AnimatedBackground): Program | null {
  const shader = (type: number, source: string) => {
    const s = gl.createShader(type);
    if (!s) return null;
    gl.shaderSource(s, source);
    gl.compileShader(s);
    if (!gl.getShaderParameter(s, gl.COMPILE_STATUS) && !gl.isContextLost()) {
      console.error(`[newtab] scene ${id}: ${gl.getShaderInfoLog(s) ?? 'compile failed'}`);
      return null;
    }
    return s;
  };
  const vs = shader(gl.VERTEX_SHADER, VERTEX);
  const fs = shader(gl.FRAGMENT_SHADER, PRELUDE + SCENES[id].source);
  const program = gl.createProgram();
  if (!vs || !fs || !program) return null;
  gl.attachShader(program, vs);
  gl.attachShader(program, fs);
  gl.bindAttribLocation(program, 0, 'a');
  gl.linkProgram(program);
  if (!gl.getProgramParameter(program, gl.LINK_STATUS)) return null;
  return {
    gl,
    program,
    res: gl.getUniformLocation(program, 'R'),
    time: gl.getUniformLocation(program, 'T'),
    dark: gl.getUniformLocation(program, 'D'),
  };
}

function draw(p: Program, width: number, height: number, time: number, dark: boolean): void {
  const { gl } = p;
  gl.viewport(0, 0, width, height);
  gl.useProgram(p.program);
  gl.enableVertexAttribArray(0);
  gl.vertexAttribPointer(0, 2, gl.FLOAT, false, 0, 0);
  gl.uniform2f(p.res, width, height);
  gl.uniform1f(p.time, time);
  gl.uniform1f(p.dark, dark ? 1 : 0);
  gl.drawArrays(gl.TRIANGLES, 0, 3);
}

const darkQuery = () => matchMedia('(prefers-color-scheme: dark)');
const reducedQuery = () => matchMedia('(prefers-reduced-motion: reduce)');

export interface SceneHandle {
  /** 1 = normal, 0.5 = slow, 0 = a still frame. */
  setSpeed(speed: number): void;
  destroy(): void;
}

/**
 * Starts |id| on |canvas|. |onFirstFrame| runs once the first frame is drawn (the page fades the canvas in then).
 * Returns null when WebGL is unavailable: the static poster stays.
 */
export function startScene(
  canvas: HTMLCanvasElement,
  id: AnimatedBackground,
  speed: number,
  onFirstFrame: () => void,
): SceneHandle | null {
  const scene = SCENES[id];
  let gl = contextFor(canvas);
  if (!gl) return null;
  let program: Program | null = null;
  const init = () => {
    if (!gl) return false;
    prepare(gl);
    program = compile(gl, id);
    return !!program;
  };
  if (!init()) return null;

  let time = scene.t0; // Scene clock: only advances while frames are drawn, so pausing never jumps.
  let last = 0;
  let raf = 0;
  let firstDone = false;
  let dark = darkQuery().matches;
  const reduced = reducedQuery();
  const interval = 1000 / scene.fps;

  // The adaptive guard: 1 = the scene's own resolution; lowered in steps while frames arrive late.
  let quality = 1;
  let late = 0;
  const size = () => {
    const ratio = Math.min(window.devicePixelRatio || 1, 2) * scene.scale * quality;
    let w = Math.max(1, Math.round(canvas.clientWidth * ratio));
    let h = Math.max(1, Math.round(canvas.clientHeight * ratio));
    const over = Math.sqrt((w * h) / MAX_PIXELS);
    if (over > 1) {
      w = Math.round(w / over);
      h = Math.round(h / over);
    }
    if (canvas.width !== w || canvas.height !== h) {
      canvas.width = w;
      canvas.height = h;
    }
  };

  const render = () => {
    if (!program || gl?.isContextLost()) return;
    draw(program, canvas.width, canvas.height, time, dark);
    if (!firstDone) {
      firstDone = true;
      onFirstFrame();
    }
  };

  const moving = () => speed > 0 && !reduced.matches && document.visibilityState === 'visible';

  // Between frames the page sleeps on a timer and asks for one animation frame shortly before the next one is
  // due, instead of waking at every display refresh (60-144 Hz) only to skip most of them.
  let timer = 0;
  const schedule = () => {
    const wait = last ? interval - (performance.now() - last) - 6 : 0;
    timer = window.setTimeout(() => {
      timer = 0;
      raf = requestAnimationFrame(frame);
    }, Math.max(0, wait));
  };
  const stop = () => {
    if (raf) cancelAnimationFrame(raf);
    if (timer) clearTimeout(timer);
    raf = timer = 0;
  };

  const frame = (now: number) => {
    raf = 0;
    if (!moving()) return;
    // The timer wakes the page a little early, and Chromium then starts an animation frame at once with the time
    // of the display refresh that just passed (measured on a 120 Hz display: "30 fps" scenes drew 40 frames a
    // second, "60 fps" would draw 120). A frame that comes more than 3 ms early is skipped: the next refresh is it.
    if (last !== 0 && now - last < interval - 3) {
      raf = requestAnimationFrame(frame);
      return;
    }
    if (last !== 0) {
      // A long gap (debugger, busy machine) advances the scene by 100 ms at most.
      time += (Math.min(now - last, 100) / 1000) * speed;
      // Frames that keep arriving more than half an interval late: draw fewer pixels (down to 45 %).
      late = Math.max(0, late + (now - last > interval * 1.5 ? 1 : -0.25));
      if (late > 24 && quality > 0.45) {
        quality = Math.max(0.45, quality * 0.8);
        late = 0;
        size();
      }
      render();
    }
    last = now;
    schedule();
  };

  // (Re)starts the loop, or draws one still frame when not moving (reduced motion, "Still", hidden).
  const update = () => {
    if (moving()) {
      if (!raf && !timer) {
        last = 0;
        raf = requestAnimationFrame(frame);
      }
    } else {
      stop();
      if (document.visibilityState === 'visible') requestAnimationFrame(render);
    }
  };

  const resize = new ResizeObserver(() => {
    size();
    if (!moving()) requestAnimationFrame(render);
  });
  resize.observe(canvas);
  size();

  const onTheme = (e: MediaQueryListEvent) => {
    dark = e.matches;
    if (!moving()) requestAnimationFrame(render);
  };
  const themeQuery = darkQuery();
  themeQuery.addEventListener('change', onTheme);
  reduced.addEventListener('change', update);
  document.addEventListener('visibilitychange', update);

  const lost = (e: Event) => {
    e.preventDefault(); // Allows a restore.
    stop();
    program = null;
  };
  const restored = () => {
    gl = contextFor(canvas);
    if (init()) update();
  };
  canvas.addEventListener('webglcontextlost', lost);
  canvas.addEventListener('webglcontextrestored', restored);

  // The first frame is always drawn, so a still scene shows its picture and a hidden tab is ready when shown.
  requestAnimationFrame(() => {
    render();
    update();
  });

  return {
    setSpeed(next) {
      speed = next;
      update();
    },
    destroy() {
      stop();
      resize.disconnect();
      themeQuery.removeEventListener('change', onTheme);
      reduced.removeEventListener('change', update);
      document.removeEventListener('visibilitychange', update);
      canvas.removeEventListener('webglcontextlost', lost);
      canvas.removeEventListener('webglcontextrestored', restored);
      gl?.getExtension('WEBGL_lose_context')?.loseContext();
      gl = null;
      program = null;
    },
  };
}

/**
 * Still frames (and one hover animation at a time) for the Customize panel's thumbnails, drawn by one small
 * offscreen WebGL context and copied into each thumbnail's 2D canvas.
 */
export class ThumbRenderer {
  private readonly canvas = document.createElement('canvas');
  private readonly gl = contextFor(this.canvas);
  private readonly programs = new Map<AnimatedBackground, Program | null>();
  private raf = 0;
  private timer = 0;

  constructor() {
    if (this.gl) prepare(this.gl);
  }

  get ok(): boolean {
    return !!this.gl;
  }

  private paint(target: HTMLCanvasElement, id: AnimatedBackground, time: number): boolean {
    const gl = this.gl;
    if (!gl) return false;
    let program = this.programs.get(id);
    if (program === undefined) {
      program = compile(gl, id);
      this.programs.set(id, program);
    }
    if (!program) return false;
    const w = target.width;
    const h = target.height;
    if (this.canvas.width !== w || this.canvas.height !== h) {
      this.canvas.width = w;
      this.canvas.height = h;
    }
    draw(program, w, h, time, darkQuery().matches);
    const ctx = target.getContext('2d');
    ctx?.drawImage(this.canvas, 0, 0);
    return true;
  }

  /** Draws the scene's still frame into |target| (sized by the caller). */
  still(target: HTMLCanvasElement, id: AnimatedBackground): boolean {
    return this.paint(target, id, SCENES[id].t0);
  }

  /** Animates |target| until stop() (or another animate()); keeps the frame rate of the scene. */
  animate(target: HTMLCanvasElement, id: AnimatedBackground): void {
    this.stop();
    if (reducedQuery().matches) return;
    let time = SCENES[id].t0;
    let last = 0;
    const tick = (now: number) => {
      time += last ? Math.min(now - last, 100) / 1000 : 0;
      last = now;
      this.paint(target, id, time);
      this.timer = window.setTimeout(() => (this.raf = requestAnimationFrame(tick)), 1000 / SCENES[id].fps - 6);
    };
    this.raf = requestAnimationFrame(tick);
  }

  stop(): void {
    if (this.raf) cancelAnimationFrame(this.raf);
    clearTimeout(this.timer);
    this.raf = this.timer = 0;
  }

  destroy(): void {
    this.stop();
    this.gl?.getExtension('WEBGL_lose_context')?.loseContext();
  }
}
