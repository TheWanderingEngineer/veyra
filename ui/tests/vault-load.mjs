// Shared loader of tests/vault.test.mjs and tests/stash.test.mjs (not a test file itself): transpiles a TypeScript
// module and the relative modules it imports (recursively) in memory with the typescript package, and imports it from
// data: URLs. |stubs| replaces imports by the end of their specifier ('./api', '../../lib/store.svelte', '.css').
import { existsSync, readFileSync, statSync } from 'node:fs';
import { dirname, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import ts from 'typescript';

const here = dirname(fileURLToPath(import.meta.url));
const dataUrl = (code) => `data:text/javascript;base64,${Buffer.from(code).toString('base64')}`;

export async function load(path, stubs = {}) {
  const cache = new Map();
  const urlOf = (abs) => {
    if (cache.has(abs)) return cache.get(abs);
    const source = readFileSync(abs, 'utf8');
    let js = ts.transpileModule(source, { compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022 } }).outputText;
    js = js.replace(/((?:import|export)\s[^'";]*?from\s*|import\s*)(['"])(\.{1,2}\/[^'"]+)\2/g, (whole, head, q, spec) => {
      const stub = Object.entries(stubs).find(([end]) => spec.endsWith(end));
      if (stub) return `${head}${q}${dataUrl(stub[1])}${q}`;
      if (spec.endsWith('.css')) return `${head}${q}${dataUrl('')}${q}`;
      const base = resolve(dirname(abs), spec);
      const file = [base, `${base}.ts`, `${base}.js`].find((f) => existsSync(f) && statSync(f).isFile());
      if (!file) throw new Error(`cannot resolve ${spec} from ${abs}`);
      return `${head}${q}${urlOf(file)}${q}`;
    });
    const url = dataUrl(js);
    cache.set(abs, url);
    return url;
  };
  return import(urlOf(resolve(here, path)));
}
