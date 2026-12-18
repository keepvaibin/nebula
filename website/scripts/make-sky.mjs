/**
 * Draws the home page's sky into public/sky/: a tiling starfield and a glowing band of nebula
 * cloud, both from fixed seeds, so every run writes the same pictures.
 *
 *   starfield.webp      512x512, tiles in both directions; screened over the night gradient
 *   nebula-clouds.webp  512x512, a blue and violet cloud band across the middle, black elsewhere
 *
 * Run it again after changing a number here: node scripts/make-sky.mjs
 */
import { mkdir } from 'node:fs/promises';
import { resolve } from 'node:path';
import sharp from 'sharp';

const root = resolve(import.meta.dirname, '..');
const out = resolve(root, 'public/sky');
const size = 512;

function generator(seed) {
  let state = seed >>> 0;
  return () => {
    // mulberry32
    state = (state + 0x6d2b79f5) >>> 0;
    let t = state;
    t = Math.imul(t ^ (t >>> 15), t | 1);
    t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

async function save(name, pixels) {
  const bytes = Buffer.alloc(size * size * 3);
  for (let i = 0; i < bytes.length; i++)
    bytes[i] = Math.round(255 * Math.min(1, Math.max(0, pixels[i])));
  await sharp(bytes, { raw: { width: size, height: size, channels: 3 } })
    .webp({ quality: 88, effort: 6, smartSubsample: true })
    .toFile(resolve(out, name));
}

function starfield() {
  const random = generator(2026);
  const pixels = new Float32Array(size * size * 3);
  const add = (x, y, r, g, b) => {
    const i = ((((y % size) + size) % size) * size + (((x % size) + size) % size)) * 3;
    pixels[i] += r;
    pixels[i + 1] += g;
    pixels[i + 2] += b;
  };
  for (let n = 0; n < 1500; n++) {
    const x = random() * size,
      y = random() * size;
    // Most stars are faint; a few in a hundred are bright enough to glow.
    const brightness = Math.pow(random(), 2.6) * 1.0 + 0.12;
    const radius = 0.75 + brightness * 2.2;
    const warmth = random();
    const tint = warmth < 0.18 ? [1, 0.9, 0.78] : warmth < 0.6 ? [0.86, 0.92, 1] : [0.95, 0.97, 1];
    const reach = Math.ceil(radius * 3);
    for (let dy = -reach; dy <= reach; dy++)
      for (let dx = -reach; dx <= reach; dx++) {
        const px = Math.floor(x) + dx,
          py = Math.floor(y) + dy;
        const d2 = (px + 0.5 - x) ** 2 + (py + 0.5 - y) ** 2;
        const core = Math.exp(-d2 / (radius * radius * 0.35));
        const halo = 0.22 * brightness * Math.exp(-d2 / (radius * radius * 3.5));
        const value = brightness * (core + halo);
        if (value > 0.002) add(px, py, value * tint[0], value * tint[1], value * tint[2]);
      }
  }
  return pixels;
}

function valueNoise(seed, cells) {
  const random = generator(seed);
  const grid = Float32Array.from({ length: cells * cells }, random);
  const smooth = (t) => t * t * t * (t * (t * 6 - 15) + 10);
  return (x, y) => {
    // x and y in 0..1; wraps, so the noise tiles.
    const gx = x * cells,
      gy = y * cells;
    const x0 = Math.floor(gx),
      y0 = Math.floor(gy);
    const fx = smooth(gx - x0),
      fy = smooth(gy - y0);
    const at = (i, j) =>
      grid[(((j % cells) + cells) % cells) * cells + (((i % cells) + cells) % cells)];
    const top = at(x0, y0) + (at(x0 + 1, y0) - at(x0, y0)) * fx;
    const bottom = at(x0, y0 + 1) + (at(x0 + 1, y0 + 1) - at(x0, y0 + 1)) * fx;
    return top + (bottom - top) * fy;
  };
}

function fractal(seed, base, octaves) {
  const layers = Array.from({ length: octaves }, (_, i) => valueNoise(seed + i * 101, base << i));
  return (x, y) => {
    let sum = 0,
      weight = 0,
      amplitude = 1;
    for (const layer of layers) {
      sum += layer(x, y) * amplitude;
      weight += amplitude;
      amplitude *= 0.55;
    }
    return sum / weight;
  };
}

function nebula() {
  const density = fractal(7, 4, 6);
  const warp = fractal(19, 3, 4);
  const hue = fractal(31, 2, 4);
  const sparkle = fractal(43, 16, 3);
  const pixels = new Float32Array(size * size * 3);
  const mix = (a, b, t) => a.map((v, i) => v + (b[i] - v) * t);
  const deep = [0.03, 0.08, 0.38],
    blue = [0.16, 0.38, 1.0],
    violet = [0.5, 0.24, 0.95],
    cyan = [0.55, 0.95, 1.0];
  for (let y = 0; y < size; y++)
    for (let x = 0; x < size; x++) {
      const u = x / size,
        v = y / size;
      // The band wanders up and down across the width and thins out at its edges.
      const centre = 0.5 + (warp(u, 0.37) - 0.5) * 0.36;
      const spread = 0.17 + (warp(u, 0.81) - 0.5) * 0.1;
      const band = Math.exp(-(((v - centre) / spread) ** 2));
      const wx = u + (warp(u, v) - 0.5) * 0.18,
        wy = v + (warp(v, u) - 0.5) * 0.18;
      const cloud = Math.max(0, density(wx, wy) - 0.24) / 0.45;
      // A faint haze runs along the whole band, so the brighter clouds read as one stream.
      const body = Math.min(1, cloud * band * 1.3 + band * band * 0.16);
      if (body <= 0) continue;
      let colour = mix(deep, blue, Math.min(1, body * 1.8));
      colour = mix(colour, violet, Math.max(0, Math.min(1, (hue(u, v) - 0.45) * 3)) * 0.85);
      colour = mix(colour, cyan, Math.min(0.8, Math.max(0, body - 0.62) * 2));
      const glints = Math.max(0, sparkle(u, v) - 0.62) * 2.4 * body;
      const light = Math.pow(body, 1.35) * 0.92 + glints;
      const i = (y * size + x) * 3;
      pixels[i] = colour[0] * light + glints * 0.6;
      pixels[i + 1] = colour[1] * light + glints * 0.6;
      pixels[i + 2] = colour[2] * light + glints * 0.6;
    }
  return pixels;
}

await mkdir(out, { recursive: true });
await save('starfield.webp', starfield());
await save('nebula-clouds.webp', nebula());
console.log('Wrote public/sky/starfield.webp and public/sky/nebula-clouds.webp.');
