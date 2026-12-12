// Test clips for the live background end-to-end tests (NTP-003, NTP-006, NTP-007): a stand-in for the feed's
// backgrounds/ folder and the catalog JSON that --veyra-livebg-catalog-test reads, at the real catalog's scale (70
// clips over the 8 collections of app/features/newtab/core/live_collections.inc). Made with ffmpeg (libvpx-vp9,
// libwebp); downloads nothing. The Mac has no ffmpeg: make the folder here and copy it over (livebg_e2e_mac.sh).
//
//   node tests/newtab/livebg_fixture.mjs <out dir>
//
// Writes <out>/feed/backgrounds/<files> and <out>/catalog.json. Three clips carry the older checks:
//   test-clip      a 1280x720 VP9 loop of about 4 MB (progress, the cut-and-resume, playback),
//   test-gradient  a light 2560x1440 gradient (tone "light"),
//   bad-clip       test-clip's bytes under a wrong SHA-256 (must be refused).
// The other 67 share four small loops (each under its own file name, so every clip is its own download) and eight
// hover previews, and each has its own poster (a soft two-color gradient), so the grid looks like a real library.
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { copyFileSync, mkdirSync, readFileSync, rmSync, statSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

const out = process.argv[2];
if (!out) {
  console.error('usage: node livebg_fixture.mjs <out dir>');
  process.exit(2);
}
const feed = join(out, 'feed', 'backgrounds');
const work = join(out, 'work');
rmSync(out, { recursive: true, force: true });
mkdirSync(feed, { recursive: true });
mkdirSync(work, { recursive: true });

const ffmpeg = (...args) => execFileSync('ffmpeg', ['-hide_banner', '-loglevel', 'error', '-y', ...args], { stdio: 'inherit' });
const vp9 = ['-c:v', 'libvpx-vp9', '-b:v', '0', '-crf', '36', '-deadline', 'realtime', '-cpu-used', '8', '-row-mt', '1', '-an', '-pix_fmt', 'yuv420p'];
const sha = (path) => createHash('sha256').update(readFileSync(path)).digest('hex');
const size = (path) => statSync(path).size;

// [collection, name, tags, tone] in display order, best first within a collection.
const CLIPS = [
  ['cozy-rooms', 'Cat by the fireplace', 'cat fireplace night warm anime'],
  ['cozy-rooms', 'Book by the morning window', 'book coffee morning window sun'],
  ['cozy-rooms', 'Coffee at dusk', 'coffee dusk anime window'],
  ['cozy-rooms', 'Sunny living room', 'sun living room day plants'],
  ['cozy-rooms', 'Stone lodge fireplace', 'stone lodge fireplace fire night'],
  ['cozy-rooms', 'Reading on a rainy night', 'reading book rain night anime lamp'],
  ['cozy-rooms', 'Sunlit cafe table', 'cafe table sun morning coffee'],
  ['cozy-rooms', 'Lamp over the desk', 'lamp desk study night books'],
  ['cozy-rooms', 'Tea by the bookshelf', 'tea bookshelf books evening'],
  ['rainy-days', 'Cat at a rainy window', 'rain cat window night anime blue'],
  ['rainy-days', 'Rain on glass', 'rain glass drops blue'],
  ['rainy-days', 'Rain on a garden window', 'rain garden window green'],
  ['rainy-days', 'Rainy porch fireplace', 'rain porch fireplace night'],
  ['rainy-days', 'Rainy living room', 'rain living room evening'],
  ['rainy-days', 'Umbrella street at night', 'rain street umbrella night city'],
  ['rainy-days', 'Rain over the rooftops', 'rain roofs town grey'],
  ['rainy-days', 'Storm at the lighthouse', 'storm rain lighthouse sea night'],
  ['rainy-days', 'Drizzle at the bus stop', 'rain bus stop evening anime'],
  ['snow-winter', 'Snowy coffee shop', 'snow coffee shop night street'],
  ['snow-winter', 'Snowy cabin by the river', 'snow cabin river anime night'],
  ['snow-winter', 'Snowy cabin bedroom', 'snow cabin bedroom warm'],
  ['snow-winter', 'Frosty pine forest', 'snow pine forest frost morning'],
  ['snow-winter', 'Village under snowfall', 'snow village night lights'],
  ['snow-winter', 'Ice skating pond', 'snow ice pond skating day'],
  ['snow-winter', 'Winter train window', 'snow train window winter'],
  ['snow-winter', 'Christmas market', 'snow christmas market lights night'],
  ['night-lights', 'Night train', 'night train anime stars'],
  ['night-lights', 'Neon alley', 'neon alley city night rain pink'],
  ['night-lights', 'Tokyo crossing at night', 'tokyo city crossing night lights'],
  ['night-lights', 'Harbor lights', 'harbor boats lights night sea'],
  ['night-lights', 'Late night ramen stand', 'ramen food stand night street'],
  ['night-lights', 'Rooftop under the moon', 'rooftop moon city night anime'],
  ['night-lights', 'Fireflies over the town', 'fireflies town night summer'],
  ['night-lights', 'Ferris wheel at dusk', 'ferris wheel dusk lights'],
  ['nature-water', 'Moonlit lake', 'moon lake night water'],
  ['nature-water', 'Lake pagoda at sunset', 'lake pagoda sunset anime'],
  ['nature-water', 'Waterfall in the forest', 'waterfall forest green water'],
  ['nature-water', 'Wheat field breeze', 'field wheat wind summer day'],
  ['nature-water', 'Quiet river bend', 'river water trees morning'],
  ['nature-water', 'Waves on the shore', 'sea waves beach shore'],
  ['nature-water', 'Bamboo grove', 'bamboo forest green wind'],
  ['nature-water', 'Koi pond', 'koi fish pond water garden'],
  ['nature-water', 'Mountain stream', 'mountain stream water rocks'],
  ['sky-stars', 'Northern lights', 'aurora northern lights sky night'],
  ['sky-stars', 'Cat at sunrise', 'cat sunrise sky anime morning'],
  ['sky-stars', 'Milky way over the hills', 'milky way stars hills night'],
  ['sky-stars', 'Clouds at golden hour', 'clouds sky golden hour'],
  ['sky-stars', 'Shooting stars', 'stars meteor night sky'],
  ['sky-stars', 'Sunset over the sea', 'sunset sea sky orange'],
  ['sky-stars', 'Planet rise', 'space planet stars'],
  ['sky-stars', 'Moon through the clouds', 'moon clouds night sky'],
  ['characters', '2B in winter snow', 'nier automata 2b android snow winter'],
  ['characters', 'Girl reading by the window', 'girl reading book window anime'],
  ['characters', 'Samurai under cherry blossoms', 'samurai cherry blossom sakura spring'],
  ['characters', 'Witch in the library', 'witch library books magic night'],
  ['characters', 'Astronaut on the moon', 'astronaut moon space stars'],
  ['characters', 'Knight by the campfire', 'knight campfire night forest'],
  ['characters', 'Girl on the night train', 'girl train night anime'],
  ['characters', 'Fox spirit in the shrine', 'fox spirit shrine kitsune night'],
  ['pixel-art', 'Pixel cabin in a storm', 'pixel cabin storm rain night'],
  ['pixel-art', 'Pixel snowy cabin', 'pixel snow cabin night'],
  ['pixel-art', 'Pixel waterfall village', 'pixel waterfall village day'],
  ['pixel-art', 'Pixel sunny town', 'pixel town sun day'],
  ['pixel-art', 'Pixel night city', 'pixel city night neon'],
  ['pixel-art', 'Pixel forest shrine', 'pixel forest shrine green'],
  ['pixel-art', 'Pixel space station', 'pixel space station stars'],
  ['pixel-art', 'Pixel fishing pier', 'pixel pier sea fishing sunset'],
];
// Two colors per collection (the posters' gradients vary around them).
const TINTS = {
  'cozy-rooms': ['0x3b2418', '0xd48a4a'],
  'rainy-days': ['0x18263b', '0x5b7ea6'],
  'snow-winter': ['0x2a3442', '0xdfe8f2'],
  'night-lights': ['0x140f2e', '0xc0407a'],
  'nature-water': ['0x0f2a22', '0x5fa37a'],
  'sky-stars': ['0x0c1030', '0xe7925a'],
  characters: ['0x2a1830', '0xb48ad6'],
  'pixel-art': ['0x1d2a18', '0x9fcf62'],
};

const slug = (name) => name.toLowerCase().replace(/[^a-z0-9]+/g, '-').replace(/^-|-$/g, '').slice(0, 26);
const items = [];
const entry = (id, name, collection, tags, file, poster, preview, width, height, tone, seconds) => ({
  id, name, collection, tags,
  file, bytes: size(join(feed, file)), sha256: sha(join(feed, file)),
  poster, posterBytes: size(join(feed, poster)), posterSha256: sha(join(feed, poster)),
  ...(preview ? { preview, previewBytes: size(join(feed, preview)), previewSha256: sha(join(feed, preview)) } : {}),
  width, height, tone, seconds,
});

// The three clips of the older checks.
ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=1280x720:rate=30:duration=6', ...vp9, '-crf', '30', join(feed, 'test-clip-v1.webm'));
ffmpeg('-i', join(feed, 'test-clip-v1.webm'), '-frames:v', '1', '-c:v', 'libwebp', '-quality', '80', join(feed, 'test-clip-v1.webp'));
ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=320x180:rate=30:duration=3', ...vp9, join(feed, 'test-clip-p1.webm'));
ffmpeg('-f', 'lavfi', '-i', 'gradients=size=2560x1440:rate=15:duration=3:speed=0.05:seed=7:c0=0xf4efe6:c1=0xd9e4f5:c2=0xf7e1d0:nb_colors=3', ...vp9, join(feed, 'test-gradient-v1.webm'));
ffmpeg('-i', join(feed, 'test-gradient-v1.webm'), '-frames:v', '1', '-vf', 'scale=1280:-2', '-c:v', 'libwebp', '-quality', '80', join(feed, 'test-gradient-v1.webp'));
copyFileSync(join(feed, 'test-clip-v1.webm'), join(feed, 'bad-clip-v1.webm'));
copyFileSync(join(feed, 'test-clip-v1.webp'), join(feed, 'bad-clip-v1.webp'));
items.push(entry('test-clip', 'Test clip', 'nature-water', 'test clip bars colors', 'test-clip-v1.webm', 'test-clip-v1.webp', 'test-clip-p1.webm', 1280, 720, 'dark', 6));
items.push(entry('test-gradient', 'Test gradient', 'sky-stars', 'test gradient light', 'test-gradient-v1.webm', 'test-gradient-v1.webp', '', 2560, 1440, 'light', 3));
items.push({ ...entry('bad-clip', 'Bad clip', 'nature-water', 'bad clip', 'bad-clip-v1.webm', 'bad-clip-v1.webp', '', 1280, 720, 'dark', 6), sha256: 'ab'.repeat(32) });

// Four shared loops and a preview per collection.
const loops = [
  'mandelbrot=size=640x360:rate=24',
  'life=size=640x360:rate=24:mold=10:life_color=#a0c0ff:death_color=#202040',
  'cellauto=size=640x360:rate=24:rule=110',
  'gradients=size=640x360:rate=24:speed=0.08:seed=3',
];
loops.forEach((src, i) => ffmpeg('-f', 'lavfi', '-i', src, '-t', '2', ...vp9, join(work, `loop-${i}.webm`)));
for (const [c, [a, b]] of Object.entries(TINTS)) {
  ffmpeg('-f', 'lavfi', '-i', `gradients=size=320x180:rate=24:duration=3:speed=0.12:c0=${a}:c1=${b}:nb_colors=2`, ...vp9, join(work, `preview-${c}.webm`));
}
// Posters: one ffmpeg run per collection (each start of ffmpeg costs seconds on Windows), one frame per clip of a
// slowly turning gradient in the collection's colors, so every clip has a poster of its own.
for (const [c, [a, b]] of Object.entries(TINTS)) {
  const n = CLIPS.filter((x) => x[0] === c).length;
  ffmpeg('-f', 'lavfi', '-i', `gradients=size=640x360:rate=1:speed=0.35:seed=${c.length}:c0=${a}:c1=${b}:nb_colors=2`,
    '-frames:v', String(n), '-c:v', 'libwebp', '-quality', '75', '-start_number', '0', join(work, `poster-${c}-%02d.webp`));
}
const seen = {};
CLIPS.forEach(([collection, name, tags], i) => {
  const id = slug(name);
  const k = (seen[collection] = (seen[collection] ?? -1) + 1);
  copyFileSync(join(work, `loop-${i % 4}.webm`), join(feed, `${id}-v1.webm`));
  copyFileSync(join(work, `preview-${collection}.webm`), join(feed, `${id}-p1.webm`));
  copyFileSync(join(work, `poster-${collection}-${String(k).padStart(2, '0')}.webp`), join(feed, `${id}-v1.webp`));
  const preview = i % 9 === 8 ? '' : `${id}-p1.webm`; // a few clips without a preview
  items.push(entry(id, name, collection, tags, `${id}-v1.webm`, `${id}-v1.webp`, preview, 640, 360, 'dark', 8 + ((i * 7) % 40)));
});
rmSync(work, { recursive: true, force: true });

const ids = new Set(items.map((x) => x.id));
if (ids.size !== items.length) throw new Error('repeated id');
writeFileSync(join(out, 'catalog.json'), JSON.stringify({ items }, null, 1));
console.log(`fixture: ${items.length} clips in ${new Set(items.map((x) => x.collection)).size} collections -> ${out}`);
