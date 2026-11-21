// Transport over the CEF message router (`window.cefQuery`). When cefQuery is absent (plain browser,
// `npm run dev`), a mock implementing the same cefQuery function is lazy-loaded from a separate chunk
// that is never fetched inside CEF.
import { PROTOCOL_VERSION, parseEvent } from './protocol';
import type { BridgeEvent, CefQueryFn, CommandArgs, CommandName, Envelope } from './types';

export class BridgeError extends Error {
  override readonly name = 'BridgeError';
  constructor(
    readonly cmd: string,
    readonly code: number,
    message: string,
  ) {
    super(`${cmd} failed (${code}): ${message}`);
  }
}

export interface Bridge {
  readonly mock: boolean;
  send<K extends CommandName>(cmd: K, args: CommandArgs[K]): Promise<void>;
  /**
   * Feature commands that return data ("history.suggest", ...; see docs/bridge/*.md). Resolves with the parsed
   * JSON reply; callers validate its shape.
   */
  call(cmd: string, args?: Record<string, unknown>): Promise<unknown>;
  /**
   * Opens the persistent event subscription. Call once, before `ui.ready`. Core events go to `onEvent`; feature
   * events ("<feature>.<what>", e.g. "history.changed") go to `onFeatureEvent` with their raw data object.
   */
  subscribe(
    onEvent: (event: BridgeEvent) => void,
    onFeatureEvent?: (name: string, data: Record<string, unknown>) => void,
  ): void;
}

const isObj = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);

/** A feature event: `{"event":"<feature>.<what>","data":{...}}`. */
function parseFeatureEvent(raw: string): { name: string; data: Record<string, unknown> } | null {
  let msg: unknown;
  try {
    msg = JSON.parse(raw);
  } catch {
    return null;
  }
  if (!isObj(msg) || typeof msg.event !== 'string' || !/^[a-z]+\.[A-Za-z.]+$/.test(msg.event) || !isObj(msg.data)) {
    return null;
  }
  return { name: msg.event, data: msg.data };
}

const encode = (cmd: Envelope['cmd'], args: object): string =>
  JSON.stringify({ v: PROTOCOL_VERSION, cmd, args } satisfies Envelope);

function createBridge(query: CefQueryFn, mock: boolean): Bridge {
  return {
    mock,
    send(cmd, args) {
      return new Promise<void>((resolve, reject) => {
        query({
          request: encode(cmd, args),
          persistent: false,
          onSuccess: (response) => {
            let ok = false;
            try {
              ok = (JSON.parse(response) as { ok?: unknown })?.ok === true;
            } catch {
              /* fall through */
            }
            if (ok) resolve();
            else reject(new BridgeError(cmd, -1, `unexpected response ${response.slice(0, 200)}`));
          },
          onFailure: (code, message) => reject(new BridgeError(cmd, code, message)),
        });
      });
    },
    call(cmd, args = {}) {
      return new Promise<unknown>((resolve, reject) => {
        query({
          request: encode(cmd, args),
          persistent: false,
          onSuccess: (response) => {
            try {
              resolve(JSON.parse(response) as unknown);
            } catch {
              reject(new BridgeError(cmd, -1, 'reply is not JSON'));
            }
          },
          onFailure: (code, message) => reject(new BridgeError(cmd, code, message)),
        });
      });
    },
    subscribe(onEvent, onFeatureEvent) {
      query({
        request: encode('events.subscribe', {}),
        persistent: true,
        onSuccess: (response) => {
          const event = parseEvent(response);
          if (event) {
            onEvent(event);
            return;
          }
          const feature = parseFeatureEvent(response);
          if (feature) onFeatureEvent?.(feature.name, feature.data);
          else console.warn('[veyra] dropped malformed event', response.slice(0, 200));
        },
        onFailure: (code, message) => console.error(`[veyra] event subscription ended (${code}): ${message}`),
      });
    },
  };
}

export async function connect(): Promise<Bridge> {
  const native = window.cefQuery;
  if (typeof native === 'function') return createBridge((r) => native(r), false);
  const { createMockCefQuery } = await import('./mock');
  console.info('[veyra] window.cefQuery not found: using the mock bridge');
  return createBridge(createMockCefQuery(), true);
}
