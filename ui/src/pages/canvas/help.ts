// The keyboard shortcuts sheet of the canvas (WRK-003, lazy chunk; "?" or the menu).
const mac = /Mac/.test(navigator.platform);
const M = mac ? '⌘' : 'Ctrl';

const GROUPS: [string, [string, string][]][] = [
  ['Tools', [['Select', 'V'], ['Hand (or hold Space)', 'H'], ['Text', 'T'], ['Sticky note', 'N'], ['Rectangle / Ellipse / Diamond', 'R / O / D'], ['Arrow / Line', 'A / L'], ['Pen / Eraser', 'P / E']]],
  ['Canvas', [['Zoom in / out', `${M} + / ${M} −`], ['Zoom to 100 %', `${M} 0`], ['Zoom to fit / to selection', 'Shift 1 / Shift 2'], ['Pan', 'Space + drag, scroll'], ['Next object', 'Tab']]],
  ['Objects', [['Edit text', 'Enter'], ['Duplicate', `${M} D`], ['Group / Ungroup', `${M} G / ${M} Shift G`], ['Forward / to front', `${M} ] / ${M} Shift ]`], ['Backward / to back', `${M} [ / ${M} Shift [`], ['Nudge', 'Arrows (Shift: 10)'], ['Undo / Redo', `${M} Z / ${M} Shift Z`]]],
  ['Text', [['Bold / Italic / Underline', `${M} B / I / U`], ['Strikethrough', `${M} Shift X`], ['Heading 1-3 / Text', `${M} ${mac ? '⌥' : 'Alt'} 1-3 / 0`], ['Bullets / Numbers', `${M} Shift 8 / 7`], ['Bigger / smaller', `${M} Shift . / ,`], ['Center / end / start', `${M} E / R / L`], ['Indent a list', 'Tab / Shift Tab'], ['Lists and headings as you type', '- , 1. , #']]],
];

export function showHelp(): void {
  const d = document.createElement('dialog');
  d.className = 'ui help';
  d.setAttribute('aria-label', 'Keyboard shortcuts');
  const h = document.createElement('h2');
  h.textContent = 'Keyboard shortcuts';
  const close = document.createElement('button');
  close.className = 'close';
  close.textContent = 'Done';
  close.onclick = () => d.close();
  const grid = document.createElement('div');
  grid.className = 'cols';
  for (const [title, rows] of GROUPS) {
    const sec = document.createElement('section');
    const t = document.createElement('h3');
    t.textContent = title;
    const dl = document.createElement('dl');
    for (const [what, keys] of rows) {
      const dt = document.createElement('dt');
      dt.textContent = what;
      const dd = document.createElement('dd');
      dd.textContent = keys;
      dl.append(dt, dd);
    }
    sec.append(t, dl);
    grid.append(sec);
  }
  d.append(h, grid, close);
  d.addEventListener('close', () => d.remove());
  d.addEventListener('click', (e) => e.target === d && d.close());
  document.body.append(d);
  d.showModal();
}
