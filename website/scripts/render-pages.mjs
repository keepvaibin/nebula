import { mkdir, readFile, writeFile } from 'node:fs/promises';
import { execFileSync } from 'node:child_process';
import {
  shareTags,
  pageUrl,
  site,
  releasedSystems,
  jsonLdTags,
  websiteLd,
  softwareLd,
  breadcrumbLd,
  faqLd,
  techArticleLd,
  helpTopics,
  sitemapXml,
  robotsTxt,
} from './lib/site.mjs';

/** A page's file: its folder's index.html, or the file it names (404.html). */
export const pageFile = (path) => (path.endsWith('.html') ? path : `${path}index.html`);
import { dirname, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { format } from 'prettier';
import { fetchDownloadStats, fetchRepoStars } from '../download-stats.js';
import { renderPageText } from './lib/page-text.mjs';
import { renderDocs, docSources } from './render-docs.mjs';
import { renderBlog, blogRoutes } from './render-blog.mjs';

const root = resolve(import.meta.dirname, '..');

/** The page's place: the home page, then each page above it that is a route, then the page. */
export function trailOf(path, routes, copies) {
  const name = (p) => (p === '' ? site.name : copies.get(p).text.page.title_1);
  const trail = [['', name('')]];
  const parts = path.split('/').filter(Boolean);
  for (let i = 1; i <= parts.length; i++) {
    const p = parts.slice(0, i).join('/') + '/';
    if (routes.some((r) => r.path === p)) trail.push([p, name(p)]);
  }
  return trail.map(([p, n]) => [n, p]);
}

/** Structured data for a page: the site and Nebula on the home and download pages, a FAQ on help, a guide's article. */
export function pageLd(route, html, routes, copies) {
  const copy = copies.get(route.path);
  const items = [];
  if (route.path === '' || route.path === 'download/') items.push(websiteLd(), softwareLd());
  if (route.path === 'help/') items.push(faqLd(helpTopics(html)));
  if (route.path === 'guide/')
    items.push(
      techArticleLd({
        path: route.path,
        title: copy.metadata.title,
        description: copy.metadata.description,
      }),
    );
  if (route.path !== '') items.push(breadcrumbLd(trailOf(route.path, routes, copies)));
  return items;
}

export async function renderPages({ refreshDownloads = true } = {}) {
  const routes = JSON.parse(await readFile(resolve(root, 'content/pages.json'), 'utf8'));
  const formatOptions = JSON.parse(await readFile(resolve(root, '.prettierrc.json'), 'utf8'));
  let downloads = null;
  try {
    downloads = JSON.parse(await readFile(resolve(root, 'content/downloads.json'), 'utf8'));
  } catch {
    /* A missing cache should not prevent content edits. */
  }
  if (refreshDownloads) {
    try {
      const stars = await fetchRepoStars().catch(() => downloads?.stars);
      downloads = { ...(await fetchDownloadStats()), ...(stars === undefined ? {} : { stars }) };
      await writeFile(
        resolve(root, 'content/downloads.json'),
        JSON.stringify(downloads, null, 2) + '\n',
      );
    } catch {
      console.warn('GitHub downloads unavailable; using the saved count.');
    }
  }
  const copies = new Map();
  for (const route of routes)
    copies.set(route.path, JSON.parse(await readFile(resolve(root, route.copy), 'utf8')));
  for (const route of routes) {
    const copy = copies.get(route.path);
    const template = await readFile(resolve(root, route.template), 'utf8');
    let html = renderPageText(template, copy, downloads);
    // Pages kept out of search (the 404 page) get no canonical link, share card or structured data.
    if (!html.includes('content="noindex"')) {
      const { title, description } = copy.metadata;
      const head = [
        shareTags(route.path, { title, description }),
        jsonLdTags(...pageLd(route, html, routes, copies)),
      ].join('\n');
      html = html.replace('</head>', `${head}\n</head>`);
    }
    await mkdir(dirname(resolve(root, pageFile(route.path))), { recursive: true });
    await writeFile(
      resolve(root, pageFile(route.path)),
      await format(html, { ...formatOptions, parser: 'html' }),
    );
  }
  console.log(`Rendered ${routes.length} player pages from their text JSON files.`);
  await renderDocs();
  await renderBlog();
  await writeSiteFiles(routes, copies);
}

/** The newest commit date (YYYY-MM-DD) of each file under the given folders, from one git log; {} without git. */
export function commitDates(folders) {
  try {
    const out = execFileSync(
      'git',
      ['log', '--format=@%cs', '--name-only', '--no-renames', '--', ...folders],
      {
        cwd: resolve(root, '..'),
        encoding: 'utf8',
        maxBuffer: 256 * 1024 * 1024,
        stdio: ['ignore', 'pipe', 'ignore'],
      },
    );
    const dates = {};
    let date = '';
    for (const line of out.split('\n')) {
      if (line.startsWith('@')) date = line.slice(1).trim();
      else if (line.trim() && !(line.trim() in dates)) dates[line.trim()] = date;
    }
    return dates;
  } catch {
    return {};
  }
}

/** Each address with the date its newest source changed, or today's date when git cannot say. */
export function sitemapEntries(routes, dates, today = new Date().toISOString().slice(0, 10)) {
  const newest = (files) =>
    files
      .map((f) => dates[f])
      .filter(Boolean)
      .sort()
      .pop() || today;
  const pages = routes
    .filter((route) => !route.path.endsWith('.html'))
    .map((route) => [
      route.path,
      newest([route.copy, route.template, route.data].filter(Boolean).map((f) => `website/${f}`)),
    ]);
  const docs = docSources().map(([path, files]) => [path, newest(files)]);
  const blog = blogRoutes().map((path) => {
    const folder = path === 'blog/' ? '' : path.slice('blog/'.length);
    const prefix = `website/content/blog/${folder}`;
    return [path, newest(Object.keys(dates).filter((f) => f.startsWith(prefix)))];
  });
  return [...pages, ...docs, ...blog];
}

/** The text of a page's copy, section by section, for llms-full.txt: navigation, footer and labels left out. */
function copyText(copy) {
  const skip = new Set(['general', 'header', 'footer', 'contents']);
  const lines = [];
  for (const [section, fields] of Object.entries(copy.text)) {
    if (skip.has(section) || typeof fields !== 'object') continue;
    for (const [key, value] of Object.entries(fields)) {
      if (typeof value !== 'string' || /^(aria_label|label|placeholder|div)_/.test(key)) continue;
      if (/^[\s.,;:✦→↗·|/-]*$/.test(value)) continue;
      lines.push(/^(heading|subheading|question|title)_/.test(key) ? `\n### ${value}` : value);
    }
  }
  return lines
    .join('\n')
    .replace(/\n{3,}/g, '\n\n')
    .trim();
}

/** llms.txt and llms-full.txt: what Nebula is, who makes it, where it runs and where each page is. */
export function llmsFiles(routes, copies) {
  const v2 = copies.get('v2/');
  const download = copies.get('download/');
  const features = Object.entries(v2.text.comforts)
    .filter(([key]) => key.startsWith('item_'))
    .map(([, value]) => value);
  const platforms = download.text.platforms;
  const systems = [1, 2, 3, 4, 5]
    .filter((n) => platforms[`subheading_${n}`])
    .map((n) => `- ${platforms[`subheading_${n}`]}: ${platforms[`paragraph_${n}`]}`);
  const pages = routes
    .filter((route) => !route.path.endsWith('.html'))
    .map((route) => {
      const { title, description } = copies.get(route.path).metadata;
      return `- [${title}](${pageUrl(route.path)}): ${description}`;
    });
  const head = [
    `# ${site.name}`,
    '',
    `> ${site.description}`,
    '',
    `Nebula ${site.version} is made by ${site.author.name} (${site.author.url}). The website and artwork are by ${site.artist.name} (${site.artist.url}).`,
    `It is free software under the GNU GPL v3 (${site.license}). Source: ${site.repository}`,
    '',
    v2.text.overview.paragraph_1,
    v2.text.overview.paragraph_2,
    '',
    '## Platforms and requirements',
    '',
    ...systems,
    `- Releases: ${releasedSystems().join(', ')}.`,
    `- ${download.text.before.paragraph_1}`,
    '',
    '## Features',
    '',
    ...features.map((f) => `- ${f}`),
    `- ${v2.text.achievements.heading_1}. ${v2.text.achievements.paragraph_1}`,
    '',
    '## LumaLink and modding',
    '',
    `- Mods are .luma files. LumaLink makes, checks, builds and packs them: https://github.com/keepvaibin/lumalink`,
    `- Modding docs: ${pageUrl('modding/docs/')}`,
    `- ${copies.get('play/mods/').text.supported.paragraph_1}`,
    '',
    '## Pages',
    '',
    ...pages,
    `- [Modding docs](${pageUrl('modding/docs/')}): LumaScript, LumaKit, LumaCore services and LumaLink.`,
    `- [Developer blog](${pageUrl('blog/')})`,
    '',
  ];
  const full = [...head, '## Page text', ''];
  for (const route of routes) {
    if (route.path.endsWith('.html')) continue;
    const copy = copies.get(route.path);
    full.push(
      `## ${copy.metadata.title}`,
      '',
      `URL: ${pageUrl(route.path)}`,
      '',
      copyText(copy),
      '',
    );
  }
  return { short: head.join('\n'), full: full.join('\n') };
}

/** The sitemap, robots.txt, llms.txt and the custom-domain file, from content/site.json and the pages. */
async function writeSiteFiles(routes, copies) {
  const dates = commitDates(['website/content', 'website/templates', 'docs/modding']);
  await writeFile(resolve(root, 'public/sitemap.xml'), sitemapXml(sitemapEntries(routes, dates)));
  await writeFile(resolve(root, 'public/robots.txt'), robotsTxt());
  const { short, full } = llmsFiles(routes, copies);
  await writeFile(resolve(root, 'public/llms.txt'), short);
  await writeFile(resolve(root, 'public/llms-full.txt'), full);
  // GitHub Pages reads the custom domain from this file when the site is deployed from a branch.
  await writeFile(resolve(root, 'public/CNAME'), `${new URL(site.url).hostname}\n`);
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  await renderPages();
}
