# network bridge (UI-042)

OS internet connectivity for the sidebar's offline indicator (`ui/src/components/OfflineBadge.svelte`).
Windows: `NotifyNetworkConnectivityHintChange` (`app/platform/win/network_status_win.cc`); macOS: not
implemented yet (always reported as online, `known: false`).

| Command | Args | Reply | Callers |
|---|---|---|---|
| `network.status` | `{}` | `{online: boolean, known: boolean}` | sidebar |

| Event | Data | When |
|---|---|---|
| `network.changed` | `{online: boolean}` | the OS-reported connectivity changed |

`online` is false only when the OS reports no internet access at all (no network, or local network only);
unknown states count as online. `known` is false until the OS has reported a state.

Test builds: `--veyra-test-network-offline` reports offline whatever the OS says and starts no OS monitor
(`tests/window/footer_e2e.ps1`; macOS also has `--veyra-test-network-interface=<kind>`, docs/MAC_BUILD.md).
