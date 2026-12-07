// Text folding, words and light stemming for on-device search (intent search, UI-023; Smart Downloads search,
// DL-009). English and Arabic. No dictionaries, no network.

const MARKS = /[̀-ͯؐ-ًؚ-ٰٟۖ-ۭـ]/g;

/** Lowercase, without accents, Arabic diacritics or tatweel; Arabic letter variants folded; Arabic digits as 0-9. */
export function fold(s: string): string {
  return s
    .toLowerCase()
    .normalize('NFKD')
    .replace(MARKS, '')
    .replace(/[أإآٱ]/g, 'ا')
    .replace(/ة/g, 'ه')
    .replace(/ى/g, 'ي')
    .replace(/ؤ/g, 'و')
    .replace(/ئ/g, 'ي')
    .replace(/[٠-٩]/g, (c) => String(c.charCodeAt(0) - 0x660))
    .replace(/[۰-۹]/g, (c) => String(c.charCodeAt(0) - 0x6f0));
}

/** Folded words: letters and digits (Latin and Arabic), split on everything else. */
export function words(s: string): string[] {
  return fold(s).match(/[a-z0-9ء-يٮ-ۓ]+/g) ?? [];
}

const ARABIC = /[ء-ي]/;

/**
 * A light stem: English plural / -ing / -ed / final e; Arabic "ال" (the), a leading "و" (and) or "ب"/"ل" before
 * "ال", and common plural or pronoun endings. Same word, same stem; different words may share one (fine for search).
 */
export function stem(w: string): string {
  if (ARABIC.test(w)) {
    let s = w;
    if (s.length > 4 && /^(وال|بال|لل|كال|فال)/.test(s)) s = s.replace(/^(وال|بال|كال|فال|لل)/, '');
    else if (s.length > 3 && s.startsWith('ال')) s = s.slice(2);
    else if (s.length > 4 && s.startsWith('و')) s = s.slice(1);
    if (s.length > 4) s = s.replace(/(ات|ون|ين|ها|هم|كم|نا)$/, '');
    if (s.length > 3) s = s.replace(/[هي]$/, '');
    return s;
  }
  let s = w;
  if (s.length > 5 && s.endsWith('ing')) s = s.slice(0, -3);
  else if (s.length > 4 && s.endsWith('ed')) s = s.slice(0, -2);
  else if (s.length > 3 && s.endsWith('s') && !s.endsWith('ss')) s = s.slice(0, -1);
  if (s.length > 3 && /([bdfgklmnprt])\1$/.test(s)) s = s.slice(0, -1);
  if (s.length > 3 && s.endsWith('e')) s = s.slice(0, -1);
  return s;
}

/** Edit distance of |a| and |b| when it is at most 1, else 2 (enough for one typo). */
export function within1(a: string, b: string): boolean {
  if (a === b) return true;
  const la = a.length;
  const lb = b.length;
  if (Math.abs(la - lb) > 1) return false;
  let i = 0;
  while (i < la && i < lb && a[i] === b[i]) i++;
  if (la === lb) {
    // One substitution, or two neighbours swapped.
    if (a.slice(i + 1) === b.slice(i + 1)) return true;
    return a[i] === b[i + 1] && a[i + 1] === b[i] && a.slice(i + 2) === b.slice(i + 2);
  }
  return la > lb ? a.slice(i + 1) === b.slice(i) : a.slice(i) === b.slice(i + 1);
}
