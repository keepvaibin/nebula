import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { pageFile, llmsFiles, sitemapEntries, trailOf } from '../scripts/render-pages.mjs';
import { buildDocs, docPages } from '../scripts/render-docs.mjs';
import { buildBlog, blogRoutes } from '../scripts/render-blog.mjs';
import {
  site,
  sitemapXml,
  robotsTxt,
  helpTopics,
  softwareLd,
  websiteLd,
  pageUrl,
} from '../scripts/lib/site.mjs';

const root = resolve(import.meta.dirname, '..');
const routes = JSON.parse(readFileSync(resolve(root, 'content/pages.json'), 'utf8'));
const copies = new Map(
  routes.map((r) => [r.path, JSON.parse(readFileSync(resolve(root, r.copy), 'utf8'))]),
);
const rendered = new Map(
  routes.map((r) => [r.path, readFileSync(resolve(root, pageFile(r.path)), 'utf8')]),
);
const indexable = routes.filter((r) => !r.path.endsWith('.html'));
const docs = buildDocs().files;
const blog = buildBlog({ drafts: false }).files;

const ldOf = (html) =>
  [...html.matchAll(/<script type="application\/ld\+json">([\s\S]*?)<\/script>/g)].map((m) =>
    JSON.parse(m[1]),
  );
const ofType = (html, type) => ldOf(html).filter((item) => item['@type'] === type);
const RT = /ray[- ]?trac|path[- ]?trac|\bDXR\b/i;
// The only pages that describe ray tracing (beta): what it is, its settings, and what it needs.
const RT_PAGES = new Set(['v2/', 'play/graphics/', 'guide/']);
// The release's own post tells what v2 brought, ray tracing too.
const RT_POSTS = new Set(['blog/nebula-v2-0-0/index.html']);

test('the home and download pages describe the site and Nebula, crediting keepvaibin and laihco', () => {
  for (const path of ['', 'download/']) {
    const html = rendered.get(path);
    const [web] = ofType(html, 'WebSite');
    const [app] = ofType(html, 'SoftwareApplication');
    assert.ok(web && app, `${path || 'home'} has WebSite and SoftwareApplication`);
    assert.deepEqual(web.creator, {
      '@type': 'Person',
      name: 'laihco',
      url: 'https://github.com/laihco',
    });
    assert.equal(web.publisher.name, 'keepvaibin');
    assert.equal(web.publisher.url, 'https://keepvaibin.com/');
    assert.equal(app.name, 'Nebula');
    assert.deepEqual(app.alternateName, [
      'Nebula by keepvaibin',
      'Nebula Super Mario Galaxy',
      'Super Mario Galaxy PC Port',
      'Mario Galaxy Recomp',
      'SMG PC Port',
    ]);
    assert.equal(app.applicationCategory, 'GameApplication');
    assert.equal(app.softwareVersion, '2.0.2');
    assert.equal(app.license, 'https://www.gnu.org/licenses/gpl-3.0.html');
    assert.equal(app.isAccessibleForFree, true);
    assert.deepEqual(app.offers, { '@type': 'Offer', price: '0', priceCurrency: 'USD' });
    assert.equal(app.url, 'https://nebula.keepvaibin.com/');
    assert.equal(app.downloadUrl, 'https://nebula.keepvaibin.com/download/');
    assert.equal(app.codeRepository, 'https://github.com/keepvaibin/nebula');
    assert.deepEqual(app.author, {
      '@type': 'Person',
      name: 'keepvaibin',
      url: 'https://keepvaibin.com/',
      sameAs: [
        'https://github.com/keepvaibin',
        'https://github.com/keepvaibin/nebula',
        'https://keepvaibin.com/',
      ],
    });
    assert.deepEqual(app.contributor, {
      '@type': 'Person',
      name: 'laihco',
      url: 'https://github.com/laihco',
    });
    assert.deepEqual(app, softwareLd(), 'the page carries what site.mjs writes');
    assert.deepEqual(web, websiteLd());
  }
});

test('operatingSystem names only the systems with a release', () => {
  const systems = softwareLd().operatingSystem.split(', ');
  assert.deepEqual(
    systems,
    site.platforms.filter((p) => p.released).map((p) => p.name),
  );
  for (const name of ['Windows', 'Linux', 'macOS', 'Android'])
    assert.ok(systems.includes(name), name);
});

test('the help page is a FAQ of exactly the questions it shows, the three about Nebula first', () => {
  const html = rendered.get('help/');
  const [faq] = ofType(html, 'FAQPage');
  const shown = helpTopics(html);
  assert.equal(faq.mainEntity.length, (html.match(/<details class="help-topic">/g) || []).length);
  assert.deepEqual(
    faq.mainEntity.map((q) => [q.name, q.acceptedAnswer.text]),
    shown,
  );
  assert.deepEqual(
    faq.mainEntity.slice(0, 3).map((q) => q.name),
    [
      'Is Nebula an emulator or a native PC port?',
      'What changed from Nebula v1 to Nebula v2?',
      'Which platforms does Nebula support?',
    ],
  );
  for (const q of faq.mainEntity) {
    assert.ok(q.name && q.acceptedAnswer.text, 'no empty question or answer');
    assert.doesNotMatch(q.acceptedAnswer.text, /<|\{\{/, 'answers are plain text');
  }
  assert.match(faq.mainEntity[0].acceptedAnswer.text, /not an emulator/);
  assert.match(faq.mainEntity[2].acceptedAnswer.text, /Steam Deck/);
});

test('inner pages carry their breadcrumb, and the guide and the modding docs are articles', () => {
  for (const route of indexable.filter((r) => r.path)) {
    const [crumbs] = ofType(rendered.get(route.path), 'BreadcrumbList');
    assert.ok(crumbs, route.path);
    const items = crumbs.itemListElement;
    assert.equal(items[0].item, site.url);
    assert.equal(items.at(-1).item, pageUrl(route.path));
    assert.deepEqual(
      items.map((i) => i.position),
      items.map((_, n) => n + 1),
    );
  }
  assert.deepEqual(
    trailOf('help/error-codes/', routes, copies).map(([, p]) => p),
    ['', 'help/', 'help/error-codes/'],
  );
  assert.equal(ofType(rendered.get('guide/'), 'TechArticle').length, 1);
  const hub = docs.get('modding/docs/index.html');
  assert.equal(ofType(hub, 'TechArticle').length, 1);
  for (const [path, html] of docs) {
    if (html.includes('http-equiv="refresh"')) continue;
    const [crumbs] = ofType(html, 'BreadcrumbList');
    assert.ok(crumbs, path);
    assert.equal(crumbs.itemListElement[1].item, pageUrl('modding/docs/'));
  }
});

test('every indexable page has its robots, author, canonical and share tags; the 404 page stays out', () => {
  const pages = [
    ...indexable.map((r) => [r.path, rendered.get(r.path)]),
    ...[...docs].filter(([, h]) => !h.includes('http-equiv="refresh"')),
    ...blog,
  ];
  for (const [path, html] of pages) {
    assert.match(html, /<meta name="robots" content="index, follow"/, path);
    assert.match(html, /<meta name="author" content="keepvaibin"/, path);
    assert.match(html, /<link rel="canonical" href="https:\/\/nebula\.keepvaibin\.com\//, path);
    for (const tag of ['twitter:card', 'twitter:title', 'twitter:description', 'twitter:image'])
      assert.match(html, new RegExp(`name="${tag}"\\s+content="[^"]+"`), `${path} ${tag}`);
    assert.match(html, /property="og:image"\s+content="https:/, path);
  }
  const missing = rendered.get('404.html');
  assert.match(missing, /content="noindex"/);
  assert.doesNotMatch(missing, /index, follow|application\/ld\+json|rel="canonical"/);
  assert.match(
    rendered.get(''),
    /<title>Nebula — Super Mario Galaxy Native PC Port by keepvaibin<\/title>/,
  );
});

test('every page has one h1, headings in order and images with their size and alt text', () => {
  const pages = [
    ...routes.map((r) => [r.path, rendered.get(r.path)]),
    ...[...docs].filter(([, h]) => !h.includes('http-equiv="refresh"')),
    ...blog,
  ];
  for (const [path, html] of pages) {
    const body = html.replace(/<script[\s\S]*?<\/script>/g, '');
    assert.equal((body.match(/<h1\b/g) || []).length, 1, `${path} has one h1`);
    let level = 1;
    for (const [, n] of body.matchAll(/<h([1-6])\b/g)) {
      assert.ok(Number(n) <= level + 1, `${path}: h${n} after h${level}`);
      level = Number(n);
    }
    for (const [img] of body.matchAll(/<img\b[^>]*>/g)) {
      assert.match(img, /\salt="[^"]*"/, `${path}: ${img}`);
      assert.match(img, /\swidth="\d+"/, `${path}: ${img}`);
      assert.match(img, /\sheight="\d+"/, `${path}: ${img}`);
    }
  }
});

test('every page credits laihco for the website and artwork, and keepvaibin with keepvaibin.com', () => {
  const pages = [...rendered, ...docs, ...blog].filter(
    ([, h]) => !h.includes('http-equiv="refresh"'),
  );
  for (const [path, html] of pages) {
    const text = html.replace(/\s+/g, ' ');
    assert.match(text, /href="https:\/\/github\.com\/laihco"\s*>\s*laihco\s*<\/a\s*>/, path);
    assert.match(text, /Website and artwork by/, path);
    assert.match(text, /href="https:\/\/keepvaibin\.com\/"\s*>\s*keepvaibin\s*<\/a\s*>/, path);
  }
  const credits = copies.get('credits/');
  assert.equal(credits.text.contents.link_4, 'ART & WEBSITE');
});

test('llms.txt and llms-full.txt name Nebula 2.0.2, keepvaibin, laihco and every page', () => {
  const { short, full } = llmsFiles(routes, copies);
  for (const text of [short, full]) {
    assert.match(text, /^# Nebula\n/);
    assert.match(text, /Nebula 2\.0\.2 is made by keepvaibin \(https:\/\/keepvaibin\.com\/\)/);
    assert.match(text, /website and artwork are by laihco \(https:\/\/github\.com\/laihco\)/);
    assert.match(text, /static recompilation/);
    assert.match(text, /Petari/);
    assert.match(text, /doesn’t need an emulator/);
    assert.match(text, /LumaLink/);
    assert.match(text, /https:\/\/nebula\.keepvaibin\.com\/modding\/docs\//);
    for (const route of indexable) assert.ok(text.includes(`(${pageUrl(route.path)})`), route.path);
    assert.doesNotMatch(text, /\{\{|undefined|\[object/);
  }
  assert.ok(full.length > short.length * 3, 'the full file holds the pages’ text');
});

test('sitemap.xml lists every page with its date, and robots.txt lets every crawler in', () => {
  const dates = {
    'website/content/pages/home.json': '2026-12-01',
    'docs/modding/index.md': '2026-11-30',
  };
  const entries = sitemapEntries(routes, dates, '2026-12-08');
  const paths = entries.map(([path]) => path);
  assert.deepEqual(
    new Set(paths),
    new Set([...indexable.map((r) => r.path), ...docPages(), ...blogRoutes()]),
  );
  assert.equal(new Set(paths).size, paths.length, 'no address twice');
  assert.equal(Object.fromEntries(entries)[''], '2026-12-01');
  assert.equal(Object.fromEntries(entries)['modding/docs/'], '2026-11-30');
  assert.equal(Object.fromEntries(entries)['play/'], '2026-12-08', 'today when git cannot say');
  const xml = sitemapXml(entries);
  const urls = [
    ...xml.matchAll(/<url><loc>([^<]+)<\/loc><lastmod>(\d{4}-\d{2}-\d{2})<\/lastmod><\/url>/g),
  ];
  assert.equal(urls.length, entries.length);
  assert.ok(!paths.includes('404.html'));
  assert.equal(
    robotsTxt(),
    'User-agent: *\nAllow: /\n\nSitemap: https://nebula.keepvaibin.com/sitemap.xml\n',
  );
});

// Ray tracing is described on three player pages, v2, graphics and setup, with the settings the game shows; no other
// player page and no blog post mentions it. The modding docs describe it for mods (the editorial pass, owner-approved
// 12-18), and their how-to (how-tos/customizing-ray-tracing.md) names the tables of surfaces, lamps, water and skies a
// layer merges, as crates/luma-validate/src/tables.rs reads them.
test('ray tracing is described on v2, graphics and setup among the player pages, and the modding how-to names its tables', () => {
  const howToPath = 'how-tos/customizing-ray-tracing/index.html';
  for (const [path, html] of blog) if (!RT_POSTS.has(path)) assert.doesNotMatch(html, RT, path);
  const howTo = [...docs].find(([path]) => path.endsWith(howToPath));
  assert.ok(howTo, 'the ray tracing how-to is rendered');
  for (const table of [
    'NebulaData/Materials.tsv',
    'NebulaData/Glow.tsv',
    'NebulaData/Water.tsv',
    'NebulaData/Celestial.tsv',
  ])
    assert.ok(howTo[1].includes(table), table);
  for (const route of routes) {
    const copy = JSON.stringify(copies.get(route.path));
    if (RT_PAGES.has(route.path)) assert.match(copy, RT, route.copy);
    else {
      assert.doesNotMatch(rendered.get(route.path), RT, route.path);
      assert.doesNotMatch(copy, RT, route.copy);
    }
  }
  // The names and choices of the game's GRAPHICS page (runtime/src/ui/settings_graphics_page.cpp, NebulaText.tsv's English).
  const v2 = JSON.stringify(copies.get('v2/'));
  for (const name of [
    'Low, Medium, High, Ultra and Custom',
    'Sun shadows',
    'Local and emissive lights',
    'Sky and indirect lighting',
    'Reflections',
    'Water, glass and crystals',
    'Volumetrics',
    'DLSS Ray Reconstruction',
    'Off, Airborne',
    'RAY TRACING PRESET',
  ])
    assert.ok(v2.includes(name), name);
  // v2 has four presets and Custom: no Off preset and no path traced one.
  assert.doesNotMatch(v2, /Off, Low|[Pp]ath[ -]traced/);
  const graphics = JSON.stringify(copies.get('play/graphics/'));
  for (const name of [
    'Ray tracing preset',
    'Denoiser',
    'Landing shadow',
    'Off, Airborne or Classic',
  ])
    assert.ok(graphics.includes(name), name);
  assert.match(JSON.stringify(copies.get('guide/')), /DXR 1\.1.*Vulkan 1\.2 with ray queries/);
});
