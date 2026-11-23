// Bridge for internal tab pages (veyra://newtab/, veyra://history/, ...). Same transport and envelope as the
// sidebar bridge (bridge.ts), but generic: pages call feature commands that return JSON data and validate the
// result themselves. The browser only allows each page the commands listed for its host (docs/bridge/*.md).
//
// Outside CEF (`npm run dev`) a page passes its own `devMock` so it can be developed in a normal browser; the
// mock is never used when window.cefQuery exists.
import { PROTOCOL_VERSION } from './protocol-version';
import type { CefQueryFn } from './types';

export class PageBridgeError extends Error {
  override readonly name = 'PageBridgeError';
  constructor(
    readonly cmd: string,
    readonly code: number,
    message: string,
  ) {
    super(`${cmd} failed (${code}): ${message}`);
  }
}

/** A page's stand-in for the browser during `npm run dev`: answers a command or throws. */
export type DevMock = (cmd: string, args: Record<string, unknown>) => unknown | Promise<unknown>;

export interface PageEvent {
  event: string;
  data: Record<string, unknown>;
}

export interface PageBridge {
  readonly mock: boolean;
  /** Sends a command; resolves with the parsed JSON reply (`{ok:true}` for plain acknowledgements). */
  call(cmd: string, args?: Record<string, unknown>): Promise<unknown>;
  /** Opens the persistent event subscription (feature events such as "history.changed"). Call once. */
  subscribe(onEvent: (event: PageEvent) => void): void;
}

const isObj = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);

function nativeBridge(query: CefQueryFn): PageBridge {
  const encode = (cmd: string, args: object) => JSON.stringify({ v: PROTOCOL_VERSION, cmd, args });
  return {
    mock: false,
    call(cmd, args = {}) {
      return new Promise((resolve, reject) => {
        query({
          request: encode(cmd, args),
          persistent: false,
          onSuccess: (response) => {
            try {
              resolve(JSON.parse(response) as unknown);
            } catch {
              reject(new PageBridgeError(cmd, -1, 'reply is not JSON'));
            }
          },
          onFailure: (code, message) => reject(new PageBridgeError(cmd, code, message)),
        });
      });
    },
    subscribe(onEvent) {
      query({
        request: encode('events.subscribe', {}),
        persistent: true,
        onSuccess: (response) => {
          let msg: unknown;
          try {
            msg = JSON.parse(response);
          } catch {
            return;
          }
          if (isObj(msg) && typeof msg.event === 'string' && isObj(msg.data)) {
            // Appearance changes reach every page that subscribes (lib/theme.ts listens; THM-013).
            if (msg.event === 'settings.changed') dispatchEvent(new Event('veyra:settings'));
            onEvent({ event: msg.event, data: msg.data });
          }
        },
        onFailure: (code, message) => console.error(`[veyra] page event subscription ended (${code}): ${message}`),
      });
    },
  };
}

function mockBridge(devMock: DevMock): PageBridge {
  return {
    mock: true,
    async call(cmd, args = {}) {
      return await devMock(cmd, args);
    },
    subscribe() {
      /* The dev mock has no events. */
    },
  };
}

export function connectPage(devMock?: DevMock): PageBridge {
  const native = window.cefQuery;
  if (typeof native === 'function') return nativeBridge((r) => native(r));
  console.info('[veyra] window.cefQuery not found: using the page dev mock');
  return mockBridge(devMock ?? ((cmd) => Promise.reject(new PageBridgeError(cmd, 404, 'no dev mock'))));
}
