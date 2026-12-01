// Which form of the sidebar footer's "Offline" pill fits (UI-042), part of its lazy chunk (OfflineIndicator.svelte).
// The pill sits in the footer's flexible slot between the profile button and the Stash/ambient/settings buttons
// ([lockup] [profile] [slot] … [actions], Footer.svelte); the slot gets what the fixed parts leave, so its width does
// not depend on the pill. The pill must never spill out of it over the logo, the profile button or the actions:
//   full  icon + "Offline" when the slot has room for it (measured, so it holds for every font and button set);
//   icon  the round icon pill (the word stays in the accessible name and the tooltip);
//   bare  the icon pill, and the Fold mark gives way too: at the narrowest sidebars even the icon pill has no room
//         next to the logo.
// The collapsed rail always shows the icon pill (OfflineIndicator.svelte's CSS).

export type OfflineFit = 'full' | 'icon' | 'bare';

/** The icon pill's width (OfflineIndicator.svelte: 20 x 20). */
export const ICON_PILL = 20;

/**
 * @param room  the slot's width with the logo shown (CSS px)
 * @param full  the full pill's natural width (CSS px)
 */
export function offlineFit(room: number, full: number, icon = ICON_PILL): OfflineFit {
  if (room >= full) return 'full';
  if (room >= icon) return 'icon';
  return 'bare';
}
