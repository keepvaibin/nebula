import { videoEmbed } from './video-embed.mjs';
import { catalogHtml } from './mods.mjs';

const escapeHtml = (value) =>
  String(value)
    .replaceAll('&', '&amp;')
    .replaceAll('<', '&lt;')
    .replaceAll('>', '&gt;')
    .replaceAll('"', '&quot;');

/** Copy is plain text: layout and HTML stay in the template. */
export function renderPageText(template, copy, downloads) {
  // A block between <!--if name--> and <!--end if--> is left out while the page's JSON has no value for that name.
  const shown = template.replace(/<!--if (\w+)-->([\s\S]*?)<!--end if-->/g, (_, name, block) =>
    copy[name] ? block : '',
  );
  return shown.replace(/\{\{([\w.-]+)\}\}/g, (_, key) => {
    if (key === 'runtimeMessages') {
      const json = JSON.stringify(copy.messages || {}).replaceAll('<', '\\u003c');
      return `<script id="page-messages" type="application/json">${json}</script>`;
    }
    if (key === 'mods_catalog') return catalogHtml(copy);
    if (key === 'downloads.total')
      return downloads ? downloads.total.toLocaleString('en-US') : 'Unavailable';
    if (key === 'downloads.stars')
      return Number.isSafeInteger(downloads?.stars) ? downloads.stars.toLocaleString('en-US') : '—';
    if (key === 'trailer_player') {
      const player = videoEmbed(copy.trailer_url);
      if (!player) throw new Error(`Not the address of a video: ${copy.trailer_url}`);
      return escapeHtml(player.src);
    }
    let value = copy;
    for (const part of key.split('.')) {
      if (!value || !Object.hasOwn(value, part)) throw new Error(`Missing page text: ${key}`);
      value = value[part];
    }
    if (typeof value !== 'string') throw new Error(`Page text must be a string: ${key}`);
    return escapeHtml(value);
  });
}
