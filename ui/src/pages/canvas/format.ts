// Formatting commands of the canvas text (WRK-003): one function for the format bar, the keyboard shortcuts and
// whole-object formatting (objects selected, not editing). Pure.
import { blockLen, cmpPos, endPos, type Align, type BlockKind, type Marks, type MarkKey, type Pos, type Rich } from './rich';
import { indent, mapMarks, marksIn, setAlign, setKind, setMark, toggleMark } from './richops';

export type FormatOp =
  | { mark: 'b' | 'i' | 'u' | 's' }
  | { set: MarkKey; value: Marks[MarkKey] | undefined }
  | { kind: BlockKind }
  | { align: Align | undefined }
  | { indent: 1 | -1 }
  | { size: 1 | -1 };

export const SIZES = [10, 12, 14, 16, 18, 20, 24, 28, 32, 40, 48, 64, 80, 96];
/** The size of the text of a block kind in an object whose body text is |base| px. */
export const kindSize = (k: BlockKind, base: number) => Math.round(base * (k === 'h1' ? 1.9 : k === 'h2' ? 1.5 : k === 'h3' ? 1.25 : 1));

export const stepSize = (cur: number, d: 1 | -1) =>
  d > 0 ? (SIZES.find((s) => s > cur) ?? SIZES[SIZES.length - 1]!) : ([...SIZES].reverse().find((s) => s < cur) ?? SIZES[0]!);

/**
 * Applies |op| to [s, e) of |rich|. A collapsed range formats nothing for marks (the editor keeps them as typing
 * marks) but block commands still apply to the block of the caret.
 */
export function applyFormat(rich: Rich, s: Pos, e: Pos, op: FormatOp, base = 16): Rich {
  if (cmpPos(s, e) > 0) [s, e] = [e, s];
  if ('mark' in op) return toggleMark(rich, s, e, op.mark);
  if ('set' in op) return setMark(rich, s, e, op.set, op.value);
  if ('kind' in op) return setKind(rich, s.b, e.b, op.kind);
  if ('align' in op) return setAlign(rich, s.b, e.b, op.align);
  if ('indent' in op) return indent(rich, s.b, e.b, op.indent) ?? rich;
  // Size step: every run moves to the next preset from its own size.
  return mapMarks(rich, s, e, (r) => ({ ...r, sz: stepSize(r.sz ?? base, op.size) }));
}

/** The whole text of an object as a range. */
export const allRange = (rich: Rich): [Pos, Pos] => [{ b: 0, o: 0 }, endPos(rich)];

/** What the format bar shows for [s, e): shared marks, the first block's kind and alignment. */
export function formatState(rich: Rich, s: Pos, e: Pos): { marks: Marks; kind: BlockKind; align: Align | undefined } {
  if (cmpPos(s, e) > 0) [s, e] = [e, s];
  const whole = cmpPos(s, e) === 0 && s.b === 0 && s.o === 0 && rich.length === 1 && blockLen(rich[0]!) === 0;
  const b = rich[Math.min(s.b, rich.length - 1)]!;
  return { marks: whole ? {} : marksIn(rich, s, e), kind: b.k, align: b.a };
}
