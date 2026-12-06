// Veyra Translation, page side: helpers without DOM access (tested by ui/tests/translate.test.mjs, which loads
// this file alone). Concatenated in front of content.js by tools/translate/embed_content.mjs.

// Text for Bergamot's HTML mode: &, < and > as entities.
function trnEscape(s) {
  let out = '';
  for (let i = 0; i < s.length; i++) {
    const c = s[i];
    out += c === '&' ? '&amp;' : c === '<' ? '&lt;' : c === '>' ? '&gt;' : c;
  }
  return out;
}

const TRN_ENTITIES = { amp: '&', lt: '<', gt: '>', quot: '"', apos: "'", nbsp: ' ' };

function trnDecode(s) {
  return s.replace(/&(#x[0-9a-fA-F]{1,6}|#[0-9]{1,7}|[a-z]{2,6});/g, (m, name) => {
    if (name[0] === '#') {
      const cp = name[1] === 'x' ? parseInt(name.slice(2), 16) : parseInt(name.slice(1), 10);
      return cp > 0 && cp <= 0x10ffff && (cp < 0xd800 || cp > 0xdfff) ? String.fromCodePoint(cp) : '�';
    }
    return Object.prototype.hasOwnProperty.call(TRN_ENTITIES, name) ? TRN_ENTITIES[name] : m;
  });
}

// The engine's answer for a segment: text, <span id="N">...</span> (an inline element of the page, N its index)
// and <img id="N"> (an atomic one: an image, a line break, code). Anything else is dropped. Returns a tree:
// [{text}] | [{id, children}] | [{id, atom:true}].
function trnParse(html) {
  const root = { children: [] };
  const stack = [root];
  const re = /<(\/?)([a-zA-Z]+)([^>]*)>/g;
  let last = 0;
  let m;
  const text = (s) => {
    if (s) stack[stack.length - 1].children.push({ text: trnDecode(s) });
  };
  while ((m = re.exec(html))) {
    text(html.slice(last, m.index));
    last = re.lastIndex;
    const close = m[1] === '/';
    const name = m[2].toLowerCase();
    const idm = /\bid\s*=\s*"?(\d{1,5})"?/.exec(m[3]);
    const id = idm ? Number(idm[1]) : -1;
    if (name === 'img') {
      if (!close && id >= 0) stack[stack.length - 1].children.push({ id, atom: true });
    } else if (name === 'span') {
      if (close) {
        if (stack.length > 1) stack.pop();
      } else {
        const node = { id, children: [] };
        stack[stack.length - 1].children.push(node);
        stack.push(node);
      }
    }
  }
  text(html.slice(last));
  return root.children;
}

const TRN_SENTENCE_END = /[.!?؟۔。！？।]/;

// The sentence around [start, end) of |text| (a paragraph): {before, selected, after}, at most ~300 characters
// on each side, cut at sentence ends (a full stop followed by a space or the end), never inside the selection.
function trnSentence(text, start, end) {
  const isEnd = (i) => TRN_SENTENCE_END.test(text[i]) && (i + 1 >= text.length || /\s/.test(text[i + 1]));
  let a = start;
  while (a > 0 && start - a < 300) {
    if (isEnd(a - 1)) break;
    if (text[a - 1] === '\n') break;
    a--;
  }
  let b = end;
  while (b < text.length && b - end < 300) {
    if (text[b] === '\n') break;
    b++;
    if (isEnd(b - 1)) break;
  }
  return { before: text.slice(a, start).replace(/^\s+/, ''), selected: text.slice(start, end), after: text.slice(end, b).replace(/\s+$/, '') };
}

// Letters, not only digits / punctuation / emoji.
function trnHasLetters(s) {
  return /\p{L}/u.test(s);
}
