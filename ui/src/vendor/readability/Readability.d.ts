// Types for the vendored Mozilla Readability 0.6.0 (Readability.js next to this file; Apache-2.0, see LICENSE.md and
// THIRD_PARTY_NOTICES.md). The JavaScript file is the npm package's Readability.js byte for byte, plus one appended
// line `export default Readability;` so Vite can bundle it as an ES module. TypeScript reads these declarations
// instead of type-checking the library itself.

export interface ReadabilityOptions {
  debug?: boolean;
  maxElemsToParse?: number;
  nbTopCandidates?: number;
  charThreshold?: number;
  classesToPreserve?: string[];
  keepClasses?: boolean;
  disableJSONLD?: boolean;
  serializer?: (el: Node) => unknown;
  allowedVideoRegex?: RegExp;
  linkDensityModifier?: number;
}

export interface ReadabilityArticle {
  title: string | null | undefined;
  content: string | null | undefined;
  textContent: string | null | undefined;
  length: number | null | undefined;
  excerpt: string | null | undefined;
  byline: string | null | undefined;
  dir: string | null | undefined;
  siteName: string | null | undefined;
  lang: string | null | undefined;
  publishedTime: string | null | undefined;
}

export default class Readability {
  constructor(document: Document, options?: ReadabilityOptions);
  parse(): ReadabilityArticle | null;
}
