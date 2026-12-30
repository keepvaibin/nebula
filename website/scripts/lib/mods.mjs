/**
 * The curated mod catalog (content/mods/mods.json): read, checked and written as the cards of the Mods page.
 * Every value from the file is escaped. A wrong entry stops the render with all its problems listed.
 */
import { readFileSync, readdirSync, statSync } from 'node:fs';
import { resolve } from 'node:path';
import { videoEmbed } from './video-embed.mjs';

const root = resolve(import.meta.dirname, '../..');
export const catalogFile = resolve(root, 'content/mods/mods.json');
export const publicDir = resolve(root, 'public');

const FIELDS = ['id', 'title', 'author', 'tags', 'description', 'icon', 'media', 'links'];
const LINKS = ['github', 'gamebanana', 'download', 'install'];
// Ids the page itself uses.
const TAKEN = ['main-content', 'main-navigation', 'catalog', 'mod-search', 'mod-dialog-title'];

const escapeHtml = (value) =>
  String(value).replace(
    /[&<>"]/g,
    (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' })[c],
  );

const isText = (value) => typeof value === 'string' && value.trim() !== '';
const isObject = (value) => !!value && typeof value === 'object' && !Array.isArray(value);
const hasScheme = (value) => /^[a-z][a-z0-9+.-]*:/i.test(value);

const isHttps = (value) => {
  try {
    return new URL(value).protocol === 'https:';
  } catch {
    return false;
  }
};

// A part of a GitHub address as Nebula takes it: no "..", begun by a letter or digit.
const PART = String.raw`(?!\S*\.\.)[A-Za-z0-9][A-Za-z0-9._+-]{0,127}`;
const INSTALLS = [
  new RegExp(
    `^nebula:https://github\\.com/keepvaibin/${PART}/releases/download/${PART}/${PART}(?<=.\\.luma)$`,
  ),
  /^nebula:https:\/\/gamebanana\.com\/mmdl\/[1-9]\d{0,11}(,[A-Za-z]{1,32},[1-9]\d{0,11})?$/,
];

/** Whether Nebula takes this 1-Click link: the rules of runtime/include/galaxy/mod_link.h, written in small letters only. */
export const isInstallLink = (value) =>
  typeof value === 'string' && value.length <= 512 && INSTALLS.some((form) => form.test(value));

/** Whether the file is there under exactly this name: the web server tells capitals apart, Windows does not. */
function fileExists(dir, path) {
  let at = dir;
  for (const part of path.split('/')) {
    try {
      if (!readdirSync(at).includes(part)) return false;
    } catch {
      return false;
    }
    at = resolve(at, part);
  }
  return statSync(at).isFile();
}

/** What is wrong with a picture or video address: an https address, or a file under public/. */
function addressProblem(value, dir) {
  if (hasScheme(value)) return isHttps(value) ? '' : `is not an https address: ${value}`;
  if (/^\/|\\|(^|\/)\.\.?(\/|$)|[?#]/.test(value))
    return `must be a path inside website/public/, like mod-media/my-mod/icon.webp: ${value}`;
  return fileExists(dir, value) ? '' : `names a file that is not in website/public/: ${value}`;
}

/** Every problem of the catalog, as sentences that name the entry; an empty list when it is right. */
export function catalogProblems(mods, dir = publicDir) {
  if (!Array.isArray(mods)) return ['the catalog must be a list of mods: [ {…}, {…} ]'];
  const problems = [];
  const ids = new Set();
  mods.forEach((mod, index) => {
    const name = isText(mod?.id) ? `"${mod.id}"` : `number ${index + 1}`;
    const say = (problem) => problems.push(`mod ${name}: ${problem}`);
    if (!isObject(mod)) return say('is not an object');
    for (const key of Object.keys(mod))
      if (!FIELDS.includes(key)) say(`has an unknown field "${key}"`);
    for (const key of ['id', 'title', 'author', 'description', 'icon'])
      if (!isText(mod[key])) say(`is missing the field "${key}"`);
    if (isText(mod.id)) {
      if (!/^[a-z0-9]+(-[a-z0-9]+)*$/.test(mod.id))
        say('the id may hold only lower-case letters, digits and dashes');
      if (TAKEN.includes(mod.id)) say('the id is already used by the page itself');
      if (ids.has(mod.id)) say('more than one entry has this id');
      ids.add(mod.id);
    }
    if (!Array.isArray(mod.tags) || !mod.tags.every(isText))
      say('is missing the field "tags" (a list of words, which may be empty)');
    const check = (field, value) => {
      const problem = addressProblem(value, dir);
      if (problem) say(`${field} ${problem}`);
    };
    if (isText(mod.icon)) check('icon', mod.icon);

    const media = mod.media;
    if (!isObject(media)) say('is missing the field "media"');
    else if (media.type !== 'banner' && media.type !== 'video')
      say(`media has an unknown type "${media.type}" (use "banner" or "video")`);
    else {
      for (const key of Object.keys(media))
        if (!['type', 'src', 'poster'].includes(key)) say(`media has an unknown field "${key}"`);
      if (media.poster !== undefined) {
        if (!isText(media.poster)) say('media.poster must be a picture or be left out');
        else check('media.poster', media.poster);
      }
      // A trailer not recorded yet: an empty src, with the poster shown in its place.
      const waiting = media.type === 'video' && media.src === '' && isText(media.poster);
      if (!waiting && !isText(media.src)) say('is missing the field "media.src"');
      else if (!waiting && media.type === 'banner') check('media.src', media.src);
      else if (!waiting && videoEmbed(media.src)?.provider === 'YouTube') {
        if (!isHttps(media.src)) say(`media.src is not an https address: ${media.src}`);
      } else if (!waiting) {
        if (!/\.mp4$/i.test(media.src))
          say(`media.src must be a YouTube address or an .mp4 file: ${media.src}`);
        else check('media.src', media.src);
      }
    }

    if (mod.links !== undefined) {
      if (!isObject(mod.links)) say('links must be an object');
      else
        for (const [key, value] of Object.entries(mod.links)) {
          if (!LINKS.includes(key)) say(`has an unknown link "${key}" (use ${LINKS.join(', ')})`);
          else if (key === 'install') {
            if (!isInstallLink(value))
              say(`links.install is not a 1-Click link that Nebula takes: ${value}`);
          } else if (!isText(value) || !isHttps(value))
            say(`links.${key} is not an https address: ${value}`);
        }
    }
  });
  return problems;
}

/** The checked catalog. */
export function loadCatalog(file = catalogFile, dir = publicDir) {
  let mods;
  try {
    mods = JSON.parse(readFileSync(file, 'utf8'));
  } catch (error) {
    throw new Error(`content/mods/mods.json cannot be read: ${error.message}`);
  }
  const problems = catalogProblems(mods, dir);
  if (problems.length) throw new Error(`content/mods/mods.json:\n  ${problems.join('\n  ')}`);
  return mods;
}

// The Mods page is one folder below the site root.
const address = (value) => escapeHtml(hasScheme(value) ? value : `../${value}`);

const picture = (src, alt, width, height, extra = '') =>
  `<img src="${address(src)}" alt="${escapeHtml(alt)}" width="${width}" height="${height}" decoding="async"${extra} />`;

function mediaHtml(mod, text) {
  const { type, src, poster } = mod.media;
  if (type === 'banner' || src === '')
    return `<div class="mod-media">${picture(type === 'banner' ? src : poster, '', 1280, 720, ' loading="lazy"')}</div>`;
  const youtube = videoEmbed(src);
  // A plain link to the video until scripts make it a player; nothing is loaded from YouTube before that.
  return `<div class="mod-media" data-kind="${youtube ? 'youtube' : 'file'}" data-src="${youtube ? escapeHtml(youtube.src) : address(src)}" data-title="${escapeHtml(`${mod.title}: ${text.label_video}`)}">
${poster ? picture(poster, '', 1280, 720, ' loading="lazy"') : ''}<a class="mod-play button primary" href="${youtube ? escapeHtml(src) : address(src)}">${escapeHtml(text.label_play)}</a>
</div>`;
}

// The buttons as they stand: the way in first. Only the first of the two downloads is the primary button.
const BUTTONS = ['install', 'download', 'github', 'gamebanana'];

function linksHtml(mod, text) {
  const shown = BUTTONS.filter((key) => mod.links?.[key]);
  const links = shown.map((key, at) => {
    const primary = at === 0 && (key === 'install' || key === 'download');
    const note = key === 'install' ? ` title="${escapeHtml(text.note_install)}"` : '';
    return `<a class="button ${primary ? 'primary' : 'secondary'}" data-link="${key}" href="${escapeHtml(mod.links[key])}" rel="noopener"${note}>${escapeHtml(text[`label_${key}`])}</a>`;
  });
  if (!links.length) return '';
  const note = mod.links.install
    ? `<p class="mod-install-note">${escapeHtml(text.note_install)}</p>`
    : '';
  return `<div class="actions">${links.join('')}</div>${note}`;
}

function modHtml(mod, text) {
  const search = [mod.title, mod.author, ...mod.tags, mod.description].join(' ').toLowerCase();
  const paragraphs = mod.description
    .trim()
    .split(/\n\s*\n/)
    .map((paragraph) => `<p>${escapeHtml(paragraph.trim())}</p>`)
    .join('');
  const tags = mod.tags.length
    ? `<ul class="mod-tags">${mod.tags.map((tag) => `<li>${escapeHtml(tag)}</li>`).join('')}</ul>`
    : '';
  return `<li class="mod-item" id="${escapeHtml(mod.id)}" data-search="${escapeHtml(search)}">
<a class="mod-card" href="#${escapeHtml(mod.id)}">${picture(mod.icon, '', 96, 96)}<h2>${escapeHtml(mod.title)}</h2></a>
<div class="mod-detail">
${mediaHtml(mod, text)}
<p class="mod-author">${escapeHtml(text.label_author)} ${escapeHtml(mod.author)}</p>
<div class="mod-description">${paragraphs}</div>
${tags}${linksHtml(mod, text)}
</div>
</li>`;
}

/** The grid of the Mods page, with the page's own words for its labels. */
export function catalogHtml(copy, mods = loadCatalog()) {
  return `<ul class="mod-grid">\n${mods.map((mod) => modHtml(mod, copy.text.catalog)).join('\n')}\n</ul>`;
}
