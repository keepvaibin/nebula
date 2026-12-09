/**
 * Writes public/share-card.png, the 1200x630 picture link previews show: laihco's Nebula icon
 * (installer/assets/nebula-1024.png), scaled evenly and never cropped, on the site's night sky.
 * Run it again when the icon changes: node scripts/make-share-card.mjs
 */
import { resolve } from 'node:path';
import sharp from 'sharp';
import { site } from './lib/site.mjs';

const root = resolve(import.meta.dirname, '..');
const { width, height } = site.card;
const iconSize = 460;

const sky = `<svg xmlns="http://www.w3.org/2000/svg" width="${width}" height="${height}">
  <defs>
    <radialGradient id="glow" cx="50%" cy="50%" r="60%">
      <stop offset="0" stop-color="#2a2160"/>
      <stop offset="0.55" stop-color="#0d0f24"/>
      <stop offset="1" stop-color="#050609"/>
    </radialGradient>
  </defs>
  <rect width="100%" height="100%" fill="url(#glow)"/>
</svg>`;

const icon = await sharp(resolve(root, '../installer/assets/nebula-1024.png'))
  .resize(iconSize, iconSize, { fit: 'contain', background: { r: 0, g: 0, b: 0, alpha: 0 } })
  .toBuffer();

await sharp(Buffer.from(sky))
  .composite([{ input: icon, left: (width - iconSize) / 2, top: (height - iconSize) / 2 }])
  .png({ compressionLevel: 9 })
  .toFile(resolve(root, 'public', site.card.file));
console.log(`Wrote public/${site.card.file} (${width}x${height}).`);
