// Editing the text of one canvas object in place (WRK-003). The object's text element becomes contenteditable;
// typing and deleting are the browser's, and after every input the DOM is read back into the model (rich.ts
// fromDom: the sanitizer). Line breaks, joining blocks, formatting, paste and undo go through the model and render
// again, with the caret put back from model positions, so the stored text never contains HTML.
import { applyFormat, type FormatOp } from './format';
import { blockLen, clampPos, cmpPos, ordered, type Marks, type Pos, type Rich } from './rich';
import {
  autoFormat, deleteRange, fromDom, fromPlain, insertFragment, insertText, joinBackward, listOnEnter, marksIn, splitBlock, type DomPoint,
} from './richops';
import { renderRich, selectRange, type RichIndex } from './richdom';

export interface TextHost {
  /** The text changed; |key| merges typing into one undo step. */
  change(rich: Rich, key: string): void;
  undo(): void;
  redo(): void;
  /** Escape. */
  exit(): void;
  /** Selection or typing marks changed (format bar). */
  selectionChanged(): void;
  /** A key the editor did not use (canvas shortcuts while editing: zoom). */
  key(e: KeyboardEvent): boolean;
}

export class TextSession {
  /** Marks for the next typed text (a format command with nothing selected). */
  pending: Marks | null = null;
  private pendingAt: Pos = { b: 0, o: 0 };
  private saved: DomPoint[] | null = null;
  private composing = false;
  /** Where the caret was when a typed "- " / "1. " became a list (undo puts the literal text and caret back). */
  private auto: Pos | null = null;
  /** The block whose list shortcut was undone: no shortcut there again until a new line. */
  private declined = -1;
  private readonly ac = new AbortController();

  constructor(
    readonly id: string,
    readonly rt: HTMLElement,
    public rich: Rich,
    public index: RichIndex,
    private readonly host: TextHost,
    readonly base: number,
  ) {
    const on = <K extends keyof HTMLElementEventMap>(t: K, f: (e: HTMLElementEventMap[K]) => void) => rt.addEventListener(t, f, { signal: this.ac.signal });
    rt.contentEditable = 'true';
    rt.spellcheck = true;
    rt.setAttribute('role', 'textbox');
    rt.setAttribute('aria-multiline', 'true');
    on('beforeinput', (e) => this.beforeInput(e));
    on('input', () => this.input());
    on('keydown', (e) => this.keydown(e));
    on('paste', (e) => this.paste(e));
    on('drop', (e) => e.preventDefault());
    on('compositionstart', () => (this.composing = true));
    on('compositionend', () => {
      this.composing = false;
      this.input();
    });
    document.addEventListener(
      'selectionchange',
      () => {
        const sel = getSelection();
        if (!sel?.rangeCount || !rt.contains(sel.anchorNode)) return;
        this.saved = [
          { node: sel.anchorNode, offset: sel.anchorOffset },
          { node: sel.focusNode, offset: sel.focusOffset },
        ];
        this.host.selectionChanged();
      },
      { signal: this.ac.signal },
    );
  }

  /** Puts the caret at a screen point, at the end, or selects everything. */
  focus(at: { x: number; y: number } | 'end' | 'all'): void {
    this.rt.focus({ preventScroll: true });
    if (at === 'all') return this.select({ b: 0, o: 0 }, this.end());
    if (at !== 'end') {
      const r = document.caretRangeFromPoint?.(at.x, at.y);
      if (r && this.rt.contains(r.startContainer)) {
        getSelection()?.setBaseAndExtent(r.startContainer, r.startOffset, r.startContainer, r.startOffset);
        return;
      }
    }
    const e = this.end();
    this.select(e, e);
  }
  private end(): Pos {
    return { b: this.rich.length - 1, o: blockLen(this.rich[this.rich.length - 1]!) };
  }
  select(s: Pos, e: Pos): void {
    selectRange(this.index, s, e);
  }

  /** The selection as model positions [anchor, focus] (the last one inside the editor when focus moved away). */
  selection(): [Pos, Pos] {
    const sel = getSelection();
    const pts: DomPoint[] | null =
      sel?.rangeCount && this.rt.contains(sel.anchorNode) && this.rt.contains(sel.focusNode)
        ? [
            { node: sel.anchorNode, offset: sel.anchorOffset },
            { node: sel.focusNode, offset: sel.focusOffset },
          ]
        : this.saved;
    if (!pts) {
      const e = this.end();
      return [e, e];
    }
    const r = fromDom(this.rt, { points: pts });
    this.rich = r.rich;
    return [r.pos[0]!, r.pos[1]!];
  }

  /** Replaces the text (undo, another tab) and puts the caret at |caret| (default: the end). */
  setRich(rich: Rich, caret?: Pos): void {
    let c = caret;
    if (!c && this.auto && rich[this.auto.b]?.k === 'p') {
      // The list shortcut undone: the typed marker is back, the caret after it, and the shortcut stays off there.
      c = this.auto;
      this.declined = this.auto.b;
    } else if (!c && document.activeElement === this.rt) c = this.selection()[1];
    this.auto = null;
    this.rich = rich;
    this.index = renderRich(this.rt, rich);
    c = c ? clampPos(rich, c) : this.end();
    if (document.activeElement === this.rt) this.select(c, c);
  }

  private commit(rich: Rich, s: Pos, e: Pos, key: string): void {
    this.auto = null;
    if (key === 'enter') this.declined = -1;
    this.rich = rich;
    this.index = renderRich(this.rt, rich);
    this.select(s, e);
    this.host.change(rich, key);
  }

  /** A format command: on the selection, or as typing marks when nothing is selected. */
  format(op: FormatOp): void {
    const [a, f] = this.selection();
    const [s, e] = ordered(a, f);
    const collapsed = cmpPos(s, e) === 0;
    if (collapsed && ('mark' in op || 'set' in op || 'size' in op)) {
      const m: Marks = { ...marksIn(this.rich, s, e), ...this.pending };
      if ('mark' in op) {
        if (m[op.mark]) delete m[op.mark];
        else m[op.mark] = true;
      } else if ('set' in op) {
        if (op.value === undefined) delete m[op.set];
        else (m as Record<string, unknown>)[op.set] = op.value;
      } else m.sz = applyFormat([{ k: 'p', r: [{ ...m, t: 'x' }] }], { b: 0, o: 0 }, { b: 0, o: 1 }, op, this.base)[0]!.r[0]!.sz!;
      this.pending = m;
      this.pendingAt = s;
      this.host.selectionChanged();
      return;
    }
    this.commit(applyFormat(this.rich, s, e, op, this.base), a, f, 'format');
  }

  private beforeInput(e: InputEvent): void {
    switch (e.inputType) {
      case 'historyUndo':
        e.preventDefault();
        return this.host.undo();
      case 'historyRedo':
        e.preventDefault();
        return this.host.redo();
      case 'insertParagraph':
      case 'insertLineBreak': {
        e.preventDefault();
        const [a, f] = this.selection();
        const [s, en] = ordered(a, f);
        const del = deleteRange(this.rich, s, en);
        // "1- milk" + Enter: a list item, and the new line the next one.
        const list = cmpPos(s, en) === 0 && s.b !== this.declined ? listOnEnter(del.rich, del.pos) : null;
        const r = list ?? splitBlock(del.rich, del.pos);
        return this.commit(r.rich, r.pos, r.pos, 'enter');
      }
      case 'deleteContentBackward': {
        const [a, f] = this.selection();
        if (cmpPos(a, f) !== 0 || a.o !== 0) return;
        const b = this.rich[a.b]!;
        if (a.b === 0 && b.k === 'p') return e.preventDefault();
        e.preventDefault();
        const r = joinBackward(this.rich, a.b);
        return this.commit(r.rich, r.pos, r.pos, `type:${this.id}`);
      }
      case 'insertText': {
        if (!this.pending || !e.data) return;
        const [a, f] = this.selection();
        if (cmpPos(a, this.pendingAt) !== 0 || cmpPos(a, f) !== 0) {
          this.pending = null;
          return;
        }
        e.preventDefault();
        const [s, en] = ordered(a, f);
        const del = deleteRange(this.rich, s, en);
        const r = insertText(del.rich, del.pos, e.data, this.pending);
        this.pendingAt = r.pos;
        return this.commit(r.rich, r.pos, r.pos, `type:${this.id}`);
      }
      case 'formatBold':
      case 'formatItalic':
      case 'formatUnderline':
      case 'formatStrikeThrough':
        e.preventDefault();
        return this.format({ mark: ({ formatBold: 'b', formatItalic: 'i', formatUnderline: 'u' } as const)[e.inputType as 'formatBold'] ?? 's' });
      case 'insertFromDrop':
      case 'insertFromPaste':
        e.preventDefault();
        return;
      default:
        if (e.inputType.startsWith('format')) e.preventDefault();
    }
  }

  private input(): void {
    if (this.composing) return;
    const sel = getSelection();
    const pts: DomPoint[] = sel?.rangeCount ? [{ node: sel.focusNode, offset: sel.focusOffset }] : [];
    const r = fromDom(this.rt, { points: pts });
    const caret = r.pos[0] ?? this.end();
    const auto = caret.b !== this.declined ? autoFormat(r.rich, caret) : null;
    this.rich = r.rich;
    this.pending = null;
    this.auto = null;
    // The typing first (its own step), then the list shortcut as a step of its own: one undo takes the shortcut back.
    this.host.change(r.rich, `type:${this.id}`);
    if (auto) {
      this.commit(auto.rich, auto.pos, auto.pos, 'auto');
      this.auto = caret;
    }
  }

  private keydown(e: KeyboardEvent): void {
    const mod = e.ctrlKey || e.metaKey;
    const k = e.key.toLowerCase();
    let op: FormatOp | null = null;
    if (e.key === 'Escape') {
      e.preventDefault();
      e.stopPropagation();
      return this.host.exit();
    }
    if (e.key === 'Tab') {
      e.preventDefault();
      op = { indent: e.shiftKey ? -1 : 1 };
    } else if (mod && !e.altKey) {
      if (k === 'z' || k === 'y') {
        e.preventDefault();
        return k === 'y' || e.shiftKey ? this.host.redo() : this.host.undo();
      }
      if (!e.shiftKey && (k === 'b' || k === 'i' || k === 'u')) op = { mark: k };
      else if (e.shiftKey && k === 'x') op = { mark: 's' };
      else if (e.shiftKey && (e.code === 'Digit7' || e.code === 'Digit8')) op = { kind: e.code === 'Digit7' ? 'ol' : 'ul' };
      else if (e.shiftKey && (e.code === 'Period' || e.code === 'Comma')) op = { size: e.code === 'Period' ? 1 : -1 };
      else if (!e.shiftKey && (k === 'e' || k === 'l' || k === 'r')) op = { align: k === 'e' ? 'c' : k === 'r' ? 'e' : undefined };
    } else if (mod && e.altKey && /^Digit[0-3]$/.test(e.code)) op = { kind: e.code === 'Digit0' ? 'p' : (`h${e.code.slice(5)}` as 'h1') };
    if (op) {
      e.preventDefault();
      e.stopPropagation();
      return this.format(op);
    }
    if (this.host.key(e)) e.preventDefault();
    e.stopPropagation();
  }

  private paste(e: ClipboardEvent): void {
    e.preventDefault();
    e.stopPropagation();
    const cd = e.clipboardData;
    if (!cd) return;
    const html = cd.getData('text/html');
    let frag: Rich;
    if (html) frag = fromDom(new DOMParser().parseFromString(html, 'text/html').body, { external: true }).rich;
    else {
      const text = cd.getData('text/plain');
      if (!text) return;
      const [a] = this.selection();
      frag = fromPlain(text, this.pending ?? marksIn(this.rich, a, a));
    }
    const [a, f] = this.selection();
    const [s, en] = ordered(a, f);
    const del = deleteRange(this.rich, s, en);
    const r = insertFragment(del.rich, del.pos, frag);
    this.commit(r.rich, r.pos, r.pos, 'paste');
  }

  stop(): void {
    this.ac.abort();
    this.rt.removeAttribute('contenteditable');
    this.rt.removeAttribute('role');
    this.rt.removeAttribute('aria-multiline');
    this.rt.blur();
  }
}
