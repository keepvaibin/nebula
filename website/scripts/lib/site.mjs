/**
 * The site's name and public address (content/site.json), and what every page carries in its head: the canonical
 * link, the link-preview tags and the structured data (JSON-LD) search engines read.
 * Change the address there if the site moves; every canonical link, share card, the sitemap and llms.txt follow it.
 */
import { readFileSync } from 'node:fs';

export const site = JSON.parse(
  readFileSync(new URL('../../content/site.json', import.meta.url), 'utf8'),
);

const escape = (value) =>
  String(value).replace(
    /[&<>"]/g,
    (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' })[c],
  );

/** The full address of a page, from its path relative to the site root ("" is the home page). */
export const pageUrl = (path = '') => new URL(path, site.url).href;

/** The systems Nebula has a release for, as schema.org's operatingSystem reads them. */
export const releasedSystems = () => site.platforms.filter((p) => p.released).map((p) => p.name);

/**
 * Canonical link, robots, author, Open Graph and Twitter tags for a page that search engines may index.
 * `image` is a path from the site root or a full address; without one the site's share card is used.
 */
export function shareTags(path, { type = 'website', image, title, description } = {}) {
  const card = image ? null : site.card;
  const imageUrl = new URL(image || card.file, site.url).href;
  const tags = [
    `<link rel="canonical" href="${escape(pageUrl(path))}" />`,
    `<meta name="robots" content="index, follow" />`,
    `<meta name="author" content="${escape(site.author.name)}" />`,
    `<meta property="og:site_name" content="${escape(site.name)}" />`,
    `<meta property="og:type" content="${escape(type)}" />`,
    `<meta property="og:url" content="${escape(pageUrl(path))}" />`,
    `<meta property="og:image" content="${escape(imageUrl)}" />`,
  ];
  if (card)
    tags.push(
      `<meta property="og:image:width" content="${card.width}" />`,
      `<meta property="og:image:height" content="${card.height}" />`,
      `<meta property="og:image:alt" content="${escape(card.alt)}" />`,
    );
  tags.push(`<meta name="twitter:card" content="summary_large_image" />`);
  if (title) tags.push(`<meta name="twitter:title" content="${escape(title)}" />`);
  if (description)
    tags.push(`<meta name="twitter:description" content="${escape(description)}" />`);
  tags.push(`<meta name="twitter:image" content="${escape(imageUrl)}" />`);
  return tags.join('\n');
}

const person = ({ name, url, sameAs }) => ({
  '@type': 'Person',
  name,
  url,
  ...(sameAs ? { sameAs } : {}),
});

/** schema.org WebSite: the site, made by laihco, published by keepvaibin. */
export const websiteLd = () => ({
  '@context': 'https://schema.org',
  '@type': 'WebSite',
  name: site.name,
  url: site.url,
  description: site.description,
  inLanguage: 'en',
  creator: person(site.artist),
  publisher: person(site.author),
});

/** schema.org SoftwareApplication: Nebula itself. */
export const softwareLd = () => ({
  '@context': 'https://schema.org',
  '@type': 'SoftwareApplication',
  name: site.name,
  alternateName: site.alternateNames,
  description: site.description,
  applicationCategory: 'GameApplication',
  operatingSystem: releasedSystems().join(', '),
  softwareVersion: site.version,
  license: site.license,
  isAccessibleForFree: true,
  offers: { '@type': 'Offer', price: '0', priceCurrency: 'USD' },
  url: site.url,
  downloadUrl: pageUrl('download/'),
  codeRepository: site.repository,
  image: pageUrl(site.card.file),
  author: person(site.author),
  contributor: person(site.artist),
});

/** schema.org BreadcrumbList from [name, path] pairs, the home page first. */
export const breadcrumbLd = (trail) => ({
  '@context': 'https://schema.org',
  '@type': 'BreadcrumbList',
  itemListElement: trail.map(([name, path], i) => ({
    '@type': 'ListItem',
    position: i + 1,
    name,
    item: pageUrl(path),
  })),
});

/** schema.org FAQPage from [question, answer] pairs of plain text. */
export const faqLd = (pairs) => ({
  '@context': 'https://schema.org',
  '@type': 'FAQPage',
  mainEntity: pairs.map(([name, text]) => ({
    '@type': 'Question',
    name,
    acceptedAnswer: { '@type': 'Answer', text },
  })),
});

/** schema.org TechArticle for a guide page. */
export const techArticleLd = ({ path, title, description }) => ({
  '@context': 'https://schema.org',
  '@type': 'TechArticle',
  headline: title,
  description,
  url: pageUrl(path),
  inLanguage: 'en',
  author: person(site.author),
  publisher: person(site.author),
  about: { '@type': 'SoftwareApplication', name: site.name, url: site.url },
});

/** The script tags for structured data. `<` is written as \u003c, so no text in it can end the script. */
export const jsonLdTags = (...items) =>
  items
    .map(
      (item) =>
        `<script type="application/ld+json">${JSON.stringify(item).replaceAll('<', '\\u003c')}</script>`,
    )
    .join('\n');

/** Text of an HTML fragment: tags dropped, the five entities read, white space made single. */
export function htmlText(html) {
  return String(html)
    .replace(/<[^>]*>/g, ' ')
    .replace(
      /&(amp|lt|gt|quot|#39);/g,
      (_, e) => ({ amp: '&', lt: '<', gt: '>', quot: '"', '#39': "'" })[e],
    )
    .replace(/\s+/g, ' ')
    .replace(/\s+([.,;:!?)])/g, '$1')
    .trim();
}

/** The questions and answers of a rendered help page: each `<details class="help-topic">`. */
export function helpTopics(html) {
  return [
    ...html.matchAll(
      /<details class="help-topic">\s*<summary>([\s\S]*?)<\/summary>([\s\S]*?)<\/details>/g,
    ),
  ].map((m) => [htmlText(m[1]), htmlText(m[2])]);
}

/** sitemap.xml from [path, lastmod] pairs (lastmod a YYYY-MM-DD date, or empty). */
export const sitemapXml = (entries) =>
  `<?xml version="1.0" encoding="UTF-8"?>\n<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">\n${entries
    .map(
      ([path, lastmod]) =>
        `  <url><loc>${escape(pageUrl(path))}</loc>${lastmod ? `<lastmod>${lastmod}</lastmod>` : ''}</url>`,
    )
    .join('\n')}\n</urlset>\n`;

export const robotsTxt = () => `User-agent: *\nAllow: /\n\nSitemap: ${pageUrl('sitemap.xml')}\n`;
