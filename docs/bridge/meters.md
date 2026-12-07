# meters bridge

Live usage meters (MEM-008): Veyra's own CPU, memory and network down / up, all its processes together, with the
machine's memory and core count for context. Shown in Settings → Memory ("Veyra's usage right now") and, when turned
on in Customize ("Usage meters", off by default), on the new tab page. Feature: `app/features/meters/meters_feature.cc`;
sampling `process_stats_win.cc` / `process_stats_mac.mm`; math `core/meters_math.cc` (unit tested in
`tests/unit/meters_test.cc`). UI: `ui/src/components/meters/` (lazy in both pages).

**Nothing runs in the background.** A page that shows the meters asks `meters.sample` once a second while it is
visible (`startSampler`: no calls while the page is hidden or closed). Each answer samples the process tree on a file
thread and compares it with the previous sample; answers within 400 ms of the last sample reuse it (two pages at once).

What is measured:
- **CPU**: kernel + user time of Veyra's process and its children (two levels: the Chromium helpers and what they
  start), as a share of the whole machine (100 % = every core busy). Processes that appear or end between two samples
  count from their next sample.
- **Memory**: Windows: private commit (`PrivateUsage`, what Chromium's task manager calls the memory footprint);
  macOS: `ri_phys_footprint` (what Activity Monitor shows as Memory).
- **Network**: bytes of completed requests of normal windows (response body bytes received and upload body bytes,
  counted in `CefResourceRequestHandler::OnResourceLoadComplete`) plus download progress. No permission and no OS
  counters: WebSocket / WebRTC traffic, requests still in progress and private windows are not counted (KNOWN_GAPS).

Callers: `veyra://settings`, `veyra://newtab`.

| Command | Args | Reply | Notes |
|---|---|---|---|
| `meters.sample` | `{}` | `Reading` | |

```ts
type Reading = {
  hasRates: boolean;  // false for the first sample, or when the previous one is more than 5 s old: cpu, down and up are 0
  cpu: number;        // % of the whole machine, 0..100
  mem: number;        // bytes, all of Veyra's processes
  down: number;       // bytes per second
  up: number;
  processes: number;  // processes counted
  totalMem: number;   // bytes of physical memory of the machine
  cores: number;      // logical cores
};
```
