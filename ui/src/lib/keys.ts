// Key strings of the command registry ("Ctrl+Shift+T", "Shift+Cmd+P", "F6"; ChordSpec in
// app/services/commands/shortcut.h) in the pages: does a KeyboardEvent press one of a command's current keys
// (KEY-002: the user may have changed them, e.g. the palette's own Ctrl+Shift+P)? Keys are compared by keyCode, the
// Windows virtual-key code the browser process matches too, so the same physical key works on every layout.
// Pure and small (it is in the palette's main chunk); tests/commands.test.mjs.

type KeyEventLike = Pick<KeyboardEvent, 'keyCode' | 'ctrlKey' | 'altKey' | 'shiftKey' | 'metaKey'>;

// ChordSpec's names of the named keys, by virtual-key code.
const NAMES: Record<number, string> = {
  8: 'backspace', 9: 'tab', 13: 'enter', 27: 'esc', 32: 'space', 33: 'pageup', 34: 'pagedown', 35: 'end', 36: 'home',
  37: 'left', 38: 'up', 39: 'right', 40: 'down', 46: 'delete', 96: 'numpad0', 107: 'numpadplus', 109: 'numpadminus',
  187: '=', 188: ',', 189: '-', 190: '.', 191: '/', 219: '[', 221: ']',
};

/** The key string of |e| in ChordSpec's form, lowercase ("ctrl+shift+t"; "" for keys no shortcut uses). */
export function eventSpec(e: KeyEventLike): string {
  const k = e.keyCode;
  const key = (k > 47 && k < 58) || (k > 64 && k < 91) ? String.fromCharCode(k).toLowerCase() : k > 111 && k < 136 ? `f${k - 111}` : NAMES[k];
  return key ? [e.ctrlKey && 'ctrl', e.altKey && 'alt', e.shiftKey && 'shift', e.metaKey && 'cmd', key].filter(Boolean).join('+') : '';
}

/** True if |e| is exactly one of |specs| (key strings as the registry gives them: modifiers Ctrl, Alt, Shift, Cmd in
 *  that order, then the key). No extra modifiers. */
export function matchesAny(e: KeyEventLike, specs: readonly string[]): boolean {
  const s = eventSpec(e);
  return !!s && specs.some((x) => x.toLowerCase() === s);
}
