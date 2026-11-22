<script lang="ts" module>
  /** The text of an avatar circle: the emoji, else the first letter of up to two words of the name, uppercase. */
  export function avatarText(name: string, avatar: string): string {
    if (avatar) return avatar;
    const letters = name
      .trim()
      .split(/\s+/)
      .slice(0, 2)
      .map((w) => [...w][0] ?? '')
      .join('')
      .toUpperCase();
    return letters || '?';
  }
</script>

<script lang="ts">
  // A profile's avatar circle (PRF-003): its emoji, or the initials of its name, on the profile color. Decorative:
  // the name next to it (or the surrounding control's label) carries the information. Size: --avatar-size.
  // avatarText lives here, not in lib/profiles.ts, so the sidebar's startup bundle does not pull that module in.
  import '../../styles/profiles.css';

  /** |color|: a palette id (lib/profiles.ts COLORS); unknown ids show as indigo. */
  let { name, color, avatar }: { name: string; color: string; avatar: string } = $props();
</script>

<span class="avatar" class:emoji={avatar !== ''} data-color={color} aria-hidden="true">{avatarText(name, avatar)}</span>
