// Bridge protocol version (ui/BRIDGE.md). Its own module so internal pages (page-bridge.ts) do not pull
// the sidebar's event parsing (protocol.ts) into the chunk every page loads.
export const PROTOCOL_VERSION = 1;
