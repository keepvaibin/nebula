import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { renderPageText } from '../scripts/lib/page-text.mjs';
import { buildBlog, imageSize } from '../scripts/render-blog.mjs';

// The "ray tracing off and on" comparisons on /v2/ and in the blog's posts.

const root = resolve(import.meta.dirname, '..');
const read = (path) => readFileSync(resolve(root, path), 'utf8');
const v2 = renderPageText(
  read('templates/pages/v2.html'),
  JSON.parse(read('content/pages/v2.json')),
  null,
);
const post = buildBlog({ drafts: false }).files.get('blog/nebula-v2-0-0/index.html');
const figures = (html) => html.match(/<figure class="compare">[\s\S]*?<\/figure>/g) || [];
const attribute = (tag, name) => new RegExp(`\\s${name}="([^"]*)"`).exec(tag)?.[1];

test('the v2 page shows its closer look, with a contents link to it', () => {
  assert.match(v2, /<a href="#showcase">/);
  assert.match(v2, /<section class="content" id="showcase">/);
});

test('each comparison is two pictures of one size, off then on, with alt text and a named range', () => {
  for (const [page, html] of [
    ['v2/', v2],
    ['blog/nebula-v2-0-0/', post],
  ]) {
    const found = figures(html);
    assert.equal(found.length, 3, page);
    for (const figure of found) {
      const pictures = [...figure.matchAll(/<img\b[^>]*>/g)].map((m) => m[0]);
      assert.equal(pictures.length, 2, page);
      const names = pictures.map((tag) => attribute(tag, 'src').split('/').pop());
      assert.match(names[0], /-off\.webp$/);
      assert.equal(names[1], names[0].replace('-off', '-on'));
      for (const [i, tag] of pictures.entries()) {
        const file = readFileSync(resolve(root, 'public/compare', names[i]));
        assert.deepEqual(
          { width: Number(attribute(tag, 'width')), height: Number(attribute(tag, 'height')) },
          imageSize(file),
          names[i],
        );
        assert.ok(file.length < 450 * 1024, `${names[i]} stays small`);
        assert.ok(attribute(tag, 'alt')?.length > 20, names[i]);
        assert.equal(attribute(tag, 'loading'), 'lazy');
      }
      assert.match(figure, /Ray tracing off<\/span>[\s\S]*Ray tracing on<\/span>/);
      assert.match(figure, /<input\s[^>]*type="range"[^>]*aria-label="[^"]+"/);
      assert.doesNotMatch(figure, /\sstyle=|\son\w+=/);
    }
  }
});

test('the slider needs scripting, leaves vertical scrolling to the page and follows its input', () => {
  const css = read('player-site.css');
  assert.match(css, /\.compare input,\s*\.compare-handle \{\s*display: none;/);
  assert.match(css, /@media \(scripting: enabled\)/);
  assert.match(css, /touch-action: pan-y/);
  assert.match(read('site.js'), /'\.compare input'[\s\S]*setProperty\('--x'/);
});
