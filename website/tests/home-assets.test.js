import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync, readdirSync, existsSync, statSync } from 'node:fs';
import { resolve, relative, join, extname, basename } from 'node:path';

const root = resolve(import.meta.dirname, '..');
// Generated folders are left out: the modding docs rightly name game classes such as StarPiece.
const skipped = new Set(['node_modules', 'dist', 'modding', 'docs', 'blog', 'public/modding']);

function files(dir = root) {
  return readdirSync(dir, { withFileTypes: true }).flatMap((entry) => {
    const path = join(dir, entry.name);
    if (skipped.has(relative(root, path).replaceAll('\\', '/'))) return [];
    return entry.isDirectory() ? files(path) : [path];
  });
}

// Every string in a TrueType font's name table, decoding the UTF-16BE Windows records.
function nameStrings(font) {
  const tables = font.readUInt16BE(4);
  for (let i = 0; i < tables; i++) {
    const entry = 12 + i * 16;
    if (font.toString('ascii', entry, entry + 4) !== 'name') continue;
    const table = font.readUInt32BE(entry + 8);
    const count = font.readUInt16BE(table + 2),
      strings = table + font.readUInt16BE(table + 4);
    return Array.from({ length: count }, (_, r) => {
      const record = table + 6 + r * 12;
      const platform = font.readUInt16BE(record);
      const length = font.readUInt16BE(record + 8),
        offset = strings + font.readUInt16BE(record + 10);
      const raw = Buffer.from(font.subarray(offset, offset + length));
      return platform === 3 ? raw.swap16().toString('utf16le') : raw.toString('latin1');
    });
  }
  return [];
}

const all = files();
const text = all.filter((file) =>
  ['.html', '.css', '.js', '.mjs', '.json', '.md', '.py'].includes(extname(file)),
);

test('the site carries no 3D models or textures taken from a game', () => {
  const models = all.filter((file) =>
    ['.dae', '.glb', '.gltf', '.bmd', '.bdl'].includes(extname(file)),
  );
  assert.deepEqual(
    models.map((file) => relative(root, file)),
    [],
  );
  for (const folder of ['assets/model-sources', 'public/models', 'public/environment'])
    assert.equal(existsSync(resolve(root, folder)), false, folder);
  const ripped = /AstroDome|StarPiece|ForestHomePlanet|DiskGardenPlanet|J3D Ripoff/i;
  const named = all.filter((file) => ripped.test(basename(file)));
  assert.deepEqual(
    named.map((file) => relative(root, file)),
    [],
  );
  for (const file of text) {
    if (file.endsWith('home-assets.test.js')) continue;
    assert.doesNotMatch(readFileSync(file, 'utf8'), ripped, relative(root, file));
  }
});

test('the home page sky comes from the generator script', () => {
  for (const name of ['starfield.webp', 'nebula-clouds.webp']) {
    const file = resolve(root, 'public/sky', name);
    const bytes = readFileSync(file);
    assert.equal(bytes.toString('ascii', 0, 4), 'RIFF', name);
    assert.equal(bytes.toString('ascii', 8, 12), 'WEBP', name);
    assert.ok(statSync(file).size < 64 * 1024, `${name} stays small`);
  }
  const css = readFileSync(resolve(root, 'reference-ui.css'), 'utf8');
  assert.match(css, /url\('\/sky\/starfield\.webp'\)/);
  assert.match(css, /url\('\/sky\/nebula-clouds\.webp'\)/);
  assert.match(readFileSync(resolve(root, 'scripts/make-sky.mjs'), 'utf8'), /nebula-clouds\.webp/);
});

test('the display font is NebulaDisplay under the SIL Open Font License', () => {
  const fonts = all.filter((file) => /\.(ttf|otf|woff2?)$/i.test(file));
  assert.deepEqual(fonts.map((file) => relative(root, file)).sort(), [
    join('public', 'fonts', 'NebulaDisplay.ttf'),
    join('public', 'fonts', 'NebulaDisplay.woff2'),
  ]);
  const font = readFileSync(resolve(root, 'public/fonts/NebulaDisplay.ttf'));
  const names = nameStrings(font).join('\n');
  assert.match(names, /NebulaDisplay/);
  assert.match(names, /SIL Open Font License, Version 1\.1/);
  assert.doesNotMatch(font.toString('latin1') + names, /Nintendo|PFRA|Delfino/i);
  const license = readFileSync(resolve(root, 'public/fonts/OFL-NebulaDisplay.txt'), 'utf8');
  assert.match(license, /SIL OPEN FONT LICENSE Version 1\.1/);
  for (const file of text) {
    if (file.endsWith('home-assets.test.js')) continue;
    assert.doesNotMatch(readFileSync(file, 'utf8'), /Delfino/, relative(root, file));
  }
});
