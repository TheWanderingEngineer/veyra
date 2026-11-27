<script lang="ts">
  // Icons of the Vault page, the Stash popover and the settings section (./icons.ts): stroked like
  // every Veyra icon (24-unit grid, 1.75 stroke), self-styled so it works in the sidebar and in pages alike.
  import { VAULT_ICONS, type VaultIconName } from './icons';

  let { name, size = 16 }: { name: VaultIconName; size?: number } = $props();
</script>

<svg class="vi" width={size} height={size} viewBox="0 0 24 24" aria-hidden="true" focusable="false">
  {#each VAULT_ICONS[name] as d (d)}<path {d} />{/each}
</svg>

<style>
  .vi {
    display: block;
    flex: none;
    fill: none;
    stroke: currentColor;
    stroke-width: 1.75;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
</style>
