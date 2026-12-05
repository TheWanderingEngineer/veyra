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

  /** |picture| if it is a picture the browser would have accepted (a WebP, PNG or JPEG data URL), else "". */
  export function pictureSrc(picture: unknown): string {
    return typeof picture === 'string' && picture.length <= 54_639 && /^data:image\/(webp|png|jpeg);base64,[A-Za-z0-9+/]+={0,2}$/.test(picture)
      ? picture
      : '';
  }
</script>

<script lang="ts">
  // A profile's avatar circle (PRF-003): its picture, else its emoji or the initials of its name, on the profile
  // color. Decorative: the name next to it (or the surrounding control's label) carries the information. Size:
  // --avatar-size. The picture is a small data URL that arrives with the profile, so it paints in the same frame
  // as the circle (no flash, no layout shift); if it cannot be decoded, the letters show instead.
  // avatarText lives here, not in lib/profiles.ts, so the sidebar's startup bundle does not pull that module in.
  import '../../styles/profiles.css';

  /** |color|: a palette id (lib/profiles.ts COLORS); unknown ids show as indigo. |picture|: "" for none. */
  let { name, color, avatar, picture = '' }: { name: string; color: string; avatar: string; picture?: string } = $props();
  let broken = $state('');
  const src = $derived(pictureSrc(picture));
  const showPicture = $derived(src !== '' && broken !== src);
</script>

<span class="avatar" class:emoji={avatar !== '' && !showPicture} class:has-picture={showPicture} data-color={color} aria-hidden="true"
  >{#if showPicture}<img {src} alt="" draggable="false" decoding="sync" onerror={() => (broken = src)} />{:else}{avatarText(name, avatar)}{/if}</span
>
