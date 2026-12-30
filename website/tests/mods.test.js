import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync, writeFileSync, mkdtempSync, mkdirSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { catalogHtml, catalogProblems, isInstallLink, loadCatalog } from '../scripts/lib/mods.mjs';

const root = resolve(import.meta.dirname, '..');
const read = (path) => readFileSync(resolve(root, path), 'utf8');
const copy = JSON.parse(read('content/pages/mods.json'));

// A public folder of its own, and one right entry to spoil.
const dir = mkdtempSync(join(tmpdir(), 'mods-'));
mkdirSync(join(dir, 'm'));
for (const file of ['icon.webp', 'banner.webp', 'trailer.mp4'])
  writeFileSync(join(dir, 'm', file), 'x');
test.after(() => rmSync(dir, { recursive: true, force: true }));
const good = () => ({
  id: 'a-mod',
  title: 'A mod',
  author: 'someone',
  tags: ['camera'],
  description: 'What it does.',
  icon: 'm/icon.webp',
  media: { type: 'banner', src: 'm/banner.webp' },
  links: { github: 'https://github.com/someone/a-mod' },
});

test('the catalog the site ships is right and holds Nebula Free Cam', () => {
  const mods = loadCatalog();
  const cam = mods.find((mod) => mod.id === 'nebula-free-cam');
  assert.equal(cam.links.github, 'https://github.com/keepvaibin/NebulaFreeCam');
  assert.ok(mods.some((mod) => mod.id === 'lumacore-devkit'));
  // The 1-Click link and the download are the same file: phones and tablets are shown only the download.
  for (const { id, links } of mods)
    if (links.install) assert.equal(links.install, `nebula:${links.download}`, id);
  assert.deepEqual(catalogProblems([good()], dir), []);
});

test('each kind of bad entry is refused with a message that names it', () => {
  const planted = [
    [(m) => delete m.title, /mod "a-mod": is missing the field "title"/],
    [(m) => delete m.tags, /missing the field "tags"/],
    [(m) => delete m.media, /missing the field "media"/],
    [(m) => delete m.media.src, /missing the field "media\.src"/],
    [(m) => (m.media.type = 'gif'), /unknown type "gif"/],
    [(m) => (m.links.github = 'http://github.com/x'), /links\.github is not an https address/],
    [(m) => (m.links.download = 'javascript:alert(1)'), /links\.download is not an https address/],
    [(m) => (m.icon = 'http://example.com/i.png'), /icon is not an https address/],
    [
      (m) => (m.links.install = 'https://github.com/keepvaibin/a/releases/download/v1/a.luma'),
      /links\.install is not a 1-Click link/,
    ],
    [(m) => (m.links.gamebannana = 'https://gamebanana.com/'), /unknown link "gamebannana"/],
    [(m) => (m.descripton = 'x'), /unknown field "descripton"/],
    [(m) => (m.icon = 'm/nothing.webp'), /names a file that is not in website\/public/],
    [(m) => (m.media.src = 'm/Banner.webp'), /names a file that is not/],
    [(m) => (m.media.src = '../secret.png'), /must be a path inside website\/public/],
    [(m) => (m.media = { type: 'video', src: '' }), /missing the field "media\.src"/],
    [(m) => (m.media = { type: 'video', src: 'https://vimeo.com/1234567' }), /YouTube address or/],
    [(m) => (m.media = { type: 'video', src: 'm/none.mp4' }), /names a file that is not/],
    [(m) => (m.id = 'A Mod'), /lower-case letters/],
    [(m) => (m.id = 'catalog'), /already used by the page/],
  ];
  for (const [spoil, message] of planted) {
    const mod = good();
    spoil(mod);
    const problems = catalogProblems([mod], dir).join('\n');
    assert.match(problems, message, spoil.toString());
    const file = join(dir, 'mods.json');
    writeFileSync(file, JSON.stringify([mod]));
    assert.throws(() => loadCatalog(file, dir), message);
  }
  assert.match(
    catalogProblems([good(), good()], dir).join('\n'),
    /more than one entry has this id/,
  );
  writeFileSync(join(dir, 'broken.json'), '[{');
  assert.throws(() => loadCatalog(join(dir, 'broken.json'), dir), /cannot be read/);
});

test('text from the catalog is escaped, and only the links a mod has are written', () => {
  const mod = good();
  mod.title = '<img src=x onerror=alert(1)> "quoted"';
  mod.description = 'One <script>alert(1)</script>\n\nTwo';
  mod.tags = ['<b>'];
  const html = catalogHtml(copy, [mod]);
  assert.doesNotMatch(html, /<script|<img src=x|<b>/);
  assert.match(html, /&lt;script&gt;alert\(1\)&lt;\/script&gt;/);
  assert.match(html, /<p>Two<\/p>/);
  assert.equal((html.match(/data-link=/g) || []).length, 1);
  assert.match(html, /data-link="github"/);
  delete mod.links;
  assert.doesNotMatch(catalogHtml(copy, [mod]), /data-link=|class="actions"/);
  mod.links = {
    download: 'https://example.com/a.luma',
    gamebanana: 'https://gamebanana.com/mods/1',
    github: 'https://github.com/a/b',
  };
  assert.deepEqual(
    [...catalogHtml(copy, [mod]).matchAll(/data-link="(\w+)"/g)].map((m) => m[1]),
    ['download', 'github', 'gamebanana'],
  );
  assert.match(catalogHtml(copy, [mod]), /class="button primary" data-link="download"/);
  mod.links.install = 'nebula:https://gamebanana.com/mmdl/123,Mod,456';
  const buttons = catalogHtml(copy, [mod]);
  assert.deepEqual(
    [...buttons.matchAll(/class="button (\w+)" data-link="(\w+)"/g)].map((m) => `${m[2]} ${m[1]}`),
    ['install primary', 'download secondary', 'github secondary', 'gamebanana secondary'],
  );
  assert.match(buttons, />1-Click Install \(Desktop\)<\/a>/);
  assert.match(buttons, /class="mod-install-note">[^<]*Nebula 2\.1/);
});

test('a 1-Click link is taken only in the forms Nebula takes', () => {
  const release = 'nebula:https://github.com/keepvaibin/a/releases/download';
  for (const link of [
    `${release}/v1.0.3/a-mod-1.0.3.luma`,
    'nebula:https://gamebanana.com/mmdl/1234567',
    'nebula:https://gamebanana.com/mmdl/1234567,Mod,766351',
  ])
    assert.ok(isInstallLink(link), link);
  for (const link of [
    `${release}/v1/a.zip`,
    `${release}/v1/.luma`,
    `${release}/v1/a..luma`,
    `${release}/../a.luma`,
    `${release}/v1/b/a.luma`,
    `${release}/v1/a.luma?x=1`,
    `${release}/v1/a.luma#x`,
    `${release}/v1/a.luma\n`,
    `${release}/v1/a%2f.luma`,
    `${release}/v1/a b.luma`,
    'nebula:https://github.com/keepvaibin//releases/download/v1/a.luma',
    'nebula:https://github.com/someone/a/releases/download/v1/a.luma',
    'nebula:https://github.com/keepvaibin/a/raw/main/a.luma',
    'nebula:https://github.com.example.com/keepvaibin/a/releases/download/v1/a.luma',
    'nebula:https://github.com:443/keepvaibin/a/releases/download/v1/a.luma',
    `${release}/v1/a.luma`.replace('https://', 'https://user@'),
    'nebula:http://github.com/keepvaibin/a/releases/download/v1/a.luma',
    'https://github.com/keepvaibin/a/releases/download/v1/a.luma',
    'nebula:https://gamebanana.com/mods/766351',
    'nebula:https://gamebanana.com/mmdl/0123',
    'nebula:https://gamebanana.com/mmdl/123,Mod',
    'nebula:https://gamebanana.com/mmdl/123,M0d,1',
    'nebula:https://evil.gamebanana.com/mmdl/123',
    'javascript:alert(1)',
    `${release}/v1/${'a'.repeat(600)}.luma`,
    undefined,
  ])
    assert.ok(!isInstallLink(link), String(link));
});

test('a trailer is a plain link until it is played, and an unrecorded one shows its poster', () => {
  const mod = good();
  mod.media = { type: 'video', src: 'https://youtu.be/abcdefghijk', poster: 'm/banner.webp' };
  assert.deepEqual(catalogProblems([mod], dir), []);
  let html = catalogHtml(copy, [mod]);
  assert.doesNotMatch(html, /<iframe|<video|ytimg/);
  assert.match(html, /data-src="https:\/\/www\.youtube-nocookie\.com\/embed\/abcdefghijk"/);
  assert.match(html, /class="mod-play[^"]*" href="https:\/\/youtu\.be\/abcdefghijk"/);
  mod.media = { type: 'video', src: 'm/trailer.mp4' };
  assert.deepEqual(catalogProblems([mod], dir), []);
  assert.match(catalogHtml(copy, [mod]), /data-kind="file" data-src="\.\.\/m\/trailer\.mp4"/);
  mod.media = { type: 'video', src: '', poster: 'm/banner.webp' };
  assert.deepEqual(catalogProblems([mod], dir), []);
  html = catalogHtml(copy, [mod]);
  assert.match(html, /src="\.\.\/m\/banner\.webp"/);
  assert.doesNotMatch(html, /mod-play|data-kind/);
});

test('every page and the blog link to Mods in the top navigation, and the page reads without scripts', () => {
  const routes = JSON.parse(read('content/pages.json'));
  for (const route of routes) {
    const nav = /<nav id="main-navigation"[\s\S]*?<\/nav>/.exec(read(route.template))[0];
    assert.match(nav, /mods\/">\{\{text\.header\.link_10\}\}/, route.template);
  }
  for (const file of ['templates/blog/index.html', 'templates/blog/post.html'])
    assert.match(read(file), /@@ROOT@@mods\/">\{\{text\.header\.link_10\}\}/, file);
  const html = read('mods/index.html').replace(/\s+/g, ' ');
  assert.match(html, /id="nebula-free-cam"/);
  assert.match(html, /href="https:\/\/github\.com\/keepvaibin\/NebulaFreeCam"/);
  assert.match(html, /pointerless play mod/);
  assert.match(html, /<div class="mod-search" hidden/);
});
