# taskmanager bridge

Task manager (MEM-007): `veyra://task-manager` lists Veyra's processes with memory, CPU and process id, and ends a
page's process. Opened by the command `taskmanager.open` (palette "Task manager", Shift+Esc on Windows, Window ›
Task Manager on macOS); running it again focuses the open one. Feature: `app/features/taskmanager/taskmanager_feature.cc`;
which frame runs in which process: `process_report.{h,cc}`; rows, kinds, CPU maths and the end-process check:
`core/task_model.{h,cc}` (unit tested in `tests/unit/taskmanager_test.cc`); OS sampling: `app/features/meters/
process_stats_{win.cc,mac.mm}` (`SampleProcessDetails`, `EndProcess`). UI: `ui/src/pages/task-manager/` (its own lazy
page, about 12 KB of JS). End to end: `tests/taskmanager/taskmanager_e2e.ps1`, `taskmanager_e2e_mac.sh`.

**Nothing runs while it is closed or hidden.** The page asks `taskmanager.snapshot` every 2 s while it is visible
(a `setTimeout` chain stopped on `visibilitychange`). A snapshot:
1. asks every page and UI browser's frames which process they run in (`veyra-pid-query` process messages, answered by
   the renderer with its pid; at most 64 frames per browser; waited for at most 250 ms, or 1.5 s while a page's
   process is not known yet: background tabs' renderers run at a low priority and can be slow to answer the first
   time; a renderer that answers later shows without its tab for one refresh);
2. samples the process tree on a file thread (pid, parent, start time, CPU time, memory, command line);
3. builds the rows: the browser, the GPU process, utilities (network, storage, audio, …), one row per renderer with
   its tabs (a renderer can hold several tabs of a site), subframes in other processes ("Subframe: example.com"),
   extensions, and Veyra's own pages (sidebar, palette, find bar, Quick Wheel, translation engine, ambient player).

What the numbers mean:
- **Memory**: Windows: private commit (`PrivateUsage`, Chromium's "memory footprint"). Windows Task Manager's default
  "Memory" column is the *private working set*, which is lower for processes with paged-out memory; the "Commit size"
  column matches Veyra. macOS: `ri_phys_footprint`, which is Activity Monitor's "Memory" column.
- **CPU**: Windows: a share of the whole machine (Task Manager's CPU column). macOS: a share of one core (Activity
  Monitor: a process using two cores shows 200 %). Over the time since the previous snapshot; empty for a process
  seen for the first time.

**Ending a process** (`endProcess`) samples the tree again and refuses unless the pid is a child of this browser with
the same start time as in the page (a reused pid is refused) and its row may be ended: a tab's or subframe's renderer,
an extension, a renderer with no tab yet, a utility or the GPU process (Chromium restarts those). Never the browser process, never a renderer
that holds Veyra's own UI. Windows: `TerminateProcess(exit code 1)`; macOS: `SIGKILL`. The tab then shows the crashed
page ("Page crashed - reload to try again") with Reload.

Callers: the sidebar, `veyra://task-manager`.

| Command | Args | Reply |
|---|---|---|
| `taskmanager.snapshot` | `{}` | `Snapshot` (two calls at once share one snapshot) |
| `taskmanager.endProcess` | `{pid: number, startId: string (digits)}` | `{ok: true}`; 400 bad args; 403 not allowed (the browser, Veyra's UI, not one of Veyra's processes, already gone, or a different start id); 500 the OS refused |
| `taskmanager.activate` | `{tabId: number}` | `{ok: true}` (focuses the tab and its window); 404 no such tab |

Types:

```ts
type Snapshot = {
  rows: Row[]; totalMem: number; totalCpu: number; cpuScale: 'machine' | 'core'; cores: number; systemMem: number;
  platform: 'windows' | 'mac'; waitMs: number; snapshots: number /* taken since start; tests use it */;
};
type Row = {
  pid: number; startId: string; kind: 'browser' | 'gpu' | 'network' | 'storage' | 'audio' | 'utility' | 'renderer' | 'tab' |
    'subframe' | 'extension' | 'ui' | 'crashpad' | 'helper';
  label: string; memBytes: number; cpu: number | null; canEnd: boolean; tasks: Task[];
};
type Task = { kind: 'tab' | 'subframe' | 'ui' | 'extension'; title: string; favicon: string /* data: URL or '' */;
  tabId: number; windowId: number; private: boolean; active: boolean };
```

Private windows' tabs are listed (marked `private`): their titles ("Private tab" when a page has none, never its
address) and, for subframes in other processes, the subframe's site.
