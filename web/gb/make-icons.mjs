// Draws the web app's icons in public/ from the G&B logo.
//
//   node gb/make-icons.mjs
//
// brand/ holds the 512 px output of design/make-logo.ps1.
import { writeFileSync } from 'node:fs';
import { dirname, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import sharp from 'sharp';

const here = dirname(fileURLToPath(import.meta.url));
const icon = resolve(here, 'brand/gb-icon-512.png');
const out = (name) => resolve(here, '../public', name);
const VOID = '#0a0d0f'; // the icon's own background
const RED = '#ff3344';

const square = (size) => sharp(icon).resize(size, size).png().toBuffer();

// Launchers may crop a maskable icon to a circle, so keep the drawing inside 80%
const maskable = async () => sharp({ create: { width: 512, height: 512, channels: 4, background: VOID } })
  .composite([{ input: await square(408), gravity: 'centre' }])
  .png()
  .toBuffer();

const svg = (png, extra = '') => '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 64 64">'
  + `<image width="64" height="64" href="data:image/png;base64,${png.toString('base64')}"/>${extra}</svg>\n`;

// An .ico file may hold PNG images as they are
function ico(images) {
  const header = Buffer.alloc(6 + 16 * images.length);
  header.writeUInt16LE(1, 2);
  header.writeUInt16LE(images.length, 4);
  let offset = header.length;
  images.forEach(({ size, data }, i) => {
    const entry = 6 + 16 * i;
    header.writeUInt8(size, entry);
    header.writeUInt8(size, entry + 1);
    header.writeUInt16LE(1, entry + 4);
    header.writeUInt16LE(32, entry + 6);
    header.writeUInt32LE(data.length, entry + 8);
    header.writeUInt32LE(offset, entry + 12);
    offset += data.length;
  });
  return Buffer.concat([header, ...images.map(({ data }) => data)]);
}

for (const suffix of ['', '-dev']) {
  for (const size of [192, 512]) {
    const png = await square(size);
    writeFileSync(out(`icon${suffix}-${size}x${size}.png`), png);
    writeFileSync(out(`icon-square${suffix}-${size}x${size}.png`), png);
  }
  writeFileSync(out(`icon-maskable${suffix}-512x512.png`), await maskable());
  writeFileSync(out(`apple-touch-icon${suffix}.png`), await square(180));
}

const small = await square(64);
writeFileSync(out('favicon.svg'), svg(small));
writeFileSync(out('favicon-unread.svg'), svg(small, `<circle cx="50" cy="14" r="13" fill="${RED}"/>`));
writeFileSync(out('icon-maskable-dev.svg'), svg(await sharp(await maskable()).resize(64, 64).png().toBuffer()));
writeFileSync(out('favicon.ico'), ico([
  { size: 16, data: await square(16) },
  { size: 32, data: await square(32) },
  { size: 48, data: await square(48) },
]));
console.log('icons written to public/');
