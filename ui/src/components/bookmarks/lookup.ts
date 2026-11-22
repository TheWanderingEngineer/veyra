// The star's reading of a bookmarks.lookup reply (BMK-001; docs/bridge/bookmarks.md). Kept out of model.ts so the
// sidebar's startup bundle does not carry the full node parser (that is the lazily loaded editor's business).
// The reply is untrusted: entries without a positive integer id are dropped.

/** What the star and its editor need of a bookmark. */
export interface Starred {
  id: number;
  parentId: number;
  title: string;
}

const isObj = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);
const isId = (v: unknown): v is number => Number.isInteger(v) && (v as number) > 0;

export function parseLookup(reply: unknown): { bookmarkable: boolean; items: Starred[] } {
  if (!isObj(reply)) return { bookmarkable: false, items: [] };
  const items = Array.isArray(reply.items)
    ? reply.items.flatMap((n: unknown) =>
        isObj(n) && isId(n.id)
          ? [{ id: n.id, parentId: isId(n.parentId) ? n.parentId : 0, title: typeof n.title === 'string' ? n.title.slice(0, 4096) : '' }]
          : [],
      )
    : [];
  return { bookmarkable: reply.bookmarkable === true, items };
}
