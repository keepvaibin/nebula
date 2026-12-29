import { pageMessage } from './page-copy.js';
// The Mods page: search, and each mod's details in a dialog that has its own address (#id).
// Without scripting the cards stand as a list with everything written out.
const grid = document.querySelector('.mod-grid');
const dialog = document.querySelector('.mod-dialog');
const items = [...grid.querySelectorAll('.mod-item')];
const body = dialog.querySelector('.mod-dialog-body');
const title = dialog.querySelector('#mod-dialog-title');
let shown = null;

grid.classList.add('is-enhanced');
for (const item of items) item.querySelector('.mod-card').setAttribute('aria-haspopup', 'dialog');

const input = document.querySelector('#mod-search');
const count = document.querySelector('#mod-count');
const empty = document.querySelector('.search-empty');
function filter() {
  const words = input.value.toLowerCase().split(/\s+/).filter(Boolean);
  let found = 0;
  for (const item of items) {
    item.hidden = !words.every((word) => item.dataset.search.includes(word));
    if (!item.hidden) found++;
  }
  empty.hidden = found > 0;
  count.textContent =
    found === 1 ? pageMessage('modsCountOne') : pageMessage('modsCount', { count: found });
}
input.closest('.mod-search').hidden = false;
input.addEventListener('input', filter);
filter();

function play(media, link) {
  const youtube = media.dataset.kind === 'youtube';
  const player = document.createElement(youtube ? 'iframe' : 'video');
  if (youtube) {
    const src = new URL(media.dataset.src);
    src.searchParams.set('autoplay', '1');
    player.allow = 'autoplay; encrypted-media; picture-in-picture; fullscreen';
    player.referrerPolicy = 'strict-origin-when-cross-origin';
    player.allowFullscreen = true;
    player.title = media.dataset.title;
    player.src = src.href;
  } else {
    player.controls = true;
    player.autoplay = true;
    player.playsInline = true;
    player.setAttribute('aria-label', media.dataset.title);
    player.src = media.dataset.src;
  }
  media.replaceChildren(player);
  link.remove();
  player.focus();
}

// The drawn pointer lives in the page; a modal dialog is above the page, so it moves in and out with it.
const pointer = () => document.querySelector('.star-cursor');

const modFromAddress = () => items.find((item) => `#${item.id}` === location.hash);

function open(item) {
  shown = item;
  title.textContent = item.querySelector('h3').textContent;
  const detail = item.querySelector('.mod-detail').cloneNode(true);
  for (const image of detail.querySelectorAll('img')) image.loading = 'eager';
  body.replaceChildren(detail);
  const link = detail.querySelector('.mod-play');
  link?.addEventListener('click', (event) => {
    if (event.button || event.ctrlKey || event.metaKey || event.shiftKey) return;
    event.preventDefault();
    play(link.parentElement, link);
  });
  if (!dialog.open) dialog.showModal();
  dialog.scrollTop = 0;
  const cursor = pointer();
  if (cursor) dialog.append(cursor);
}

/** Puts the page back after the dialog closed; emptying it stops a playing trailer. */
function closed() {
  if (!shown) return;
  const item = shown;
  shown = null;
  body.replaceChildren();
  const cursor = pointer();
  if (cursor) document.body.append(cursor);
  item.querySelector('.mod-card').focus({ preventScroll: true });
}

function close() {
  if (dialog.open) dialog.close();
  closed();
}

/** The person closed the dialog: take the mod out of the address too. */
function leave() {
  const item = shown;
  close();
  if (!item || location.hash !== `#${item.id}`) return;
  // Opened from a card: go back to the entry before it. Opened by its address: stay on the page.
  if (history.state?.mod === item.id) history.back();
  else history.replaceState(null, '', location.pathname + location.search);
}

function follow() {
  const item = modFromAddress();
  if (!item) close();
  else if (item !== shown) {
    close();
    open(item);
  }
}

grid.addEventListener('click', (event) => {
  const card = event.target.closest('.mod-card');
  if (!card || event.button || event.ctrlKey || event.metaKey || event.shiftKey) return;
  event.preventDefault();
  const item = card.closest('.mod-item');
  if (location.hash !== `#${item.id}`) history.pushState({ mod: item.id }, '', `#${item.id}`);
  open(item);
});

dialog.querySelector('.mod-close').addEventListener('click', (event) => {
  event.preventDefault();
  leave();
});
dialog.addEventListener('cancel', (event) => {
  event.preventDefault();
  leave();
});
// A browser may close a dialog by itself (a second Escape); the address follows then too.
dialog.addEventListener('close', () => {
  if (!dialog.open && shown) leave();
});
// The dialog's box is filled by its contents, so a click on the dialog itself is a click beside it.
let pressedOutside = false;
dialog.addEventListener('pointerdown', (event) => {
  pressedOutside = event.target === dialog;
});
dialog.addEventListener('click', (event) => {
  if (pressedOutside && event.target === dialog) leave();
});

window.addEventListener('popstate', follow);
window.addEventListener('hashchange', follow);
follow();
// Opened by its address: the browser moves to the #id after loading and takes the focus along.
window.addEventListener('load', () =>
  setTimeout(() => dialog.open && dialog.querySelector('.mod-close').focus()),
);
