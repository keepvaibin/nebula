/** Modding docs: sidebar drawer, search, copy buttons and the "On this page" highlight. */
const sidebar = document.getElementById('docs-sidebar');
const openers = document.querySelectorAll('.docs-menu-toggle');
const setDrawer = (open) => {
  if (!sidebar) return;
  sidebar.classList.toggle('is-open', open);
  for (const button of openers) button.setAttribute('aria-expanded', String(open));
  document.documentElement.style.overflow = open ? 'hidden' : '';
  // Focus the close button: focusing the search box would raise a phone's keyboard.
  if (open) sidebar.querySelector('.docs-close')?.focus({ preventScroll: true });
};
for (const button of openers) button.addEventListener('click', () => setDrawer(true));
sidebar?.querySelector('.docs-close')?.addEventListener('click', () => {
  setDrawer(false);
  openers[0]?.focus();
});
document.addEventListener('click', (event) => {
  if (
    sidebar?.classList.contains('is-open') &&
    !event.target.closest('#docs-sidebar, .docs-menu-toggle')
  )
    setDrawer(false);
});
document.addEventListener('keydown', (event) => {
  if (event.key === 'Escape' && sidebar?.classList.contains('is-open')) {
    setDrawer(false);
    openers[0]?.focus();
  }
});
matchMedia('(min-width: 961px)').addEventListener('change', () => setDrawer(false));
sidebar?.addEventListener('click', (event) => {
  if (event.target.closest('a') && sidebar.classList.contains('is-open')) setDrawer(false);
});

// Keep the current page visible in a long sidebar.
const currentLink = sidebar?.querySelector('[aria-current="page"]');
if (currentLink && currentLink.offsetParent === sidebar)
  sidebar.scrollTop = currentLink.offsetTop - sidebar.clientHeight / 2;

/* Copy buttons are added here so pages without scripts show no dead controls. */
const copyLabel = 'Copy';
for (const block of document.querySelectorAll('.code-block')) {
  const button = document.createElement('button');
  button.type = 'button';
  button.className = 'copy-code';
  button.textContent = copyLabel;
  button.addEventListener('click', async () => {
    try {
      await navigator.clipboard.writeText(block.querySelector('code').textContent);
      button.textContent = 'Copied';
    } catch {
      button.textContent = 'Select and copy';
    }
    setTimeout(() => (button.textContent = copyLabel), 1600);
  });
  block.appendChild(button);
}

/* "In this article": open beside the article on wide screens, folded above it on narrow ones. */
const tocDetails = document.querySelector('.docs-toc details');
if (tocDetails) {
  const wide = matchMedia('(min-width: 1281px)');
  const fit = () => (tocDetails.open = wide.matches);
  fit();
  wide.addEventListener('change', fit);
  for (const link of tocDetails.querySelectorAll('a'))
    link.addEventListener('click', () => {
      if (!wide.matches) tocDetails.open = false;
    });
}

/* "In this article": highlight the heading being read. */
const tocLinks = new Map(
  [...document.querySelectorAll('.docs-toc a')].map((a) => [a.getAttribute('href').slice(1), a]),
);
if (tocLinks.size && 'IntersectionObserver' in window) {
  let active;
  const observer = new IntersectionObserver(
    (entries) => {
      for (const entry of entries) {
        if (!entry.isIntersecting) continue;
        active?.classList.remove('is-active');
        active = tocLinks.get(entry.target.id);
        active?.classList.add('is-active');
      }
    },
    { rootMargin: '0px 0px -75% 0px' },
  );
  for (const id of tocLinks.keys()) {
    const heading = document.getElementById(id);
    if (heading) observer.observe(heading);
  }
}

/* Search: the index loads only when someone starts searching. */
let indexPromise;
const loadIndex = (url) =>
  (indexPromise ||= fetch(url)
    .then((response) => (response.ok ? response.json() : []))
    .catch(() => {
      indexPromise = undefined;
      return [];
    }));

const escapeHtml = (value) =>
  String(value).replace(
    /[&<>"]/g,
    (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' })[c],
  );
const mark = (text, terms) => {
  let html = escapeHtml(text);
  for (const term of terms)
    html = html.replace(
      new RegExp(`(${term.replace(/[.*+?^${}()|[\]\\]/g, '\\$&')})`, 'ig'),
      '<mark>$1</mark>',
    );
  return html;
};

function search(index, query) {
  const terms = query.toLowerCase().split(/\s+/).filter(Boolean);
  const results = [];
  for (const page of index) {
    const title = (page.t + ' ' + (page.n || '')).toLowerCase();
    const description = page.d.toLowerCase();
    const keywords = page.k.toLowerCase();
    let score = 0;
    let heading;
    for (const term of terms) {
      let best = 0;
      if (title.includes(term)) best = title.startsWith(term) ? 12 : 9;
      const hit = page.h.find(([text]) => text.toLowerCase().includes(term));
      if (hit && best < 6) {
        best = 6;
        heading ||= hit;
      }
      if (best < 4 && keywords.includes(term)) best = 4;
      if (best < 3 && description.includes(term)) best = 3;
      if (best < 1 && page.s.toLowerCase().includes(term)) best = 1;
      if (!best) {
        score = 0;
        break;
      }
      score += best;
    }
    if (!score) continue;
    results.push({ page, score, heading });
  }
  return results.sort((a, b) => b.score - a.score).slice(0, 12);
}

for (const box of document.querySelectorAll('.docs-search')) {
  const input = box.querySelector('input');
  const list = box.querySelector('.docs-results');
  const empty = box.querySelector('.docs-results-empty');
  const docs = box.dataset.docs;
  let selected = -1;
  const close = () => {
    list.hidden = true;
    empty.hidden = true;
    selected = -1;
  };
  const select = (i) => {
    const links = [...list.querySelectorAll('a')];
    if (!links.length) return;
    selected = (i + links.length) % links.length;
    links.forEach((a, n) => a.setAttribute('aria-selected', String(n === selected)));
    links[selected].scrollIntoView({ block: 'nearest' });
  };
  const run = async () => {
    const query = input.value.trim();
    if (query.length < 2) return close();
    const index = await loadIndex(box.dataset.index);
    if (input.value.trim() !== query) return;
    const terms = query.split(/\s+/);
    const results = search(index, query);
    selected = -1;
    list.innerHTML = results
      .map(({ page, heading }) => {
        const href = `${docs}${page.u}${heading ? '#' + heading[1] : ''}`;
        const where = heading ? `${page.s} › ${page.t} › ${heading[0]}` : page.s;
        return `<li><a href="${href}"><strong>${mark(heading ? heading[0] : page.t, terms)}</strong><small>${escapeHtml(where)}</small><small>${mark(page.d, terms)}</small></a></li>`;
      })
      .join('');
    list.hidden = !results.length;
    empty.hidden = results.length > 0;
  };
  input.addEventListener('focus', () => loadIndex(box.dataset.index), { once: true });
  input.addEventListener('input', run);
  input.addEventListener('keydown', (event) => {
    if (event.key === 'ArrowDown') {
      event.preventDefault();
      select(selected + 1);
    } else if (event.key === 'ArrowUp') {
      event.preventDefault();
      select(selected - 1);
    } else if (event.key === 'Enter') {
      const links = list.querySelectorAll('a');
      const target = links[selected >= 0 ? selected : 0];
      if (target && !list.hidden) {
        event.preventDefault();
        location.href = target.href;
      }
    } else if (event.key === 'Escape') {
      close();
    }
  });
  document.addEventListener('click', (event) => {
    if (!box.contains(event.target)) close();
  });
}

document.addEventListener('keydown', (event) => {
  if (event.key !== '/' || event.ctrlKey || event.metaKey || event.altKey) return;
  if (event.target.closest('input, textarea, [contenteditable]')) return;
  const input = [...document.querySelectorAll('.docs-search input')].find(
    (el) => el.offsetParent !== null,
  );
  if (!input) return;
  event.preventDefault();
  input.focus();
});

/* --- Interactive learning widgets (progressive enhancement; safe with no JS and on GitHub) --- */
(() => {
  const article = document.querySelector('.docs-article');
  if (!article) return;

  const store = {
    get(key, fallback) {
      try {
        const raw = localStorage.getItem(key);
        return raw ? JSON.parse(raw) : fallback;
      } catch {
        return fallback;
      }
    },
    set(key, value) {
      try {
        localStorage.setItem(key, JSON.stringify(value));
      } catch {}
    },
  };

  /* 1. Interactive Quick Check quizzes: <ul> with A./B./C. followed by <details><summary>Check your answer</summary> */
  let quizIndex = 0;
  for (const details of article.querySelectorAll('details')) {
    const summary = details.querySelector(':scope > summary');
    if (!summary) continue;
    const label = summary.textContent.trim();
    if (/^need a hint\??$/i.test(label)) {
      details.classList.add('docs-reveal', 'docs-reveal-hint');
      continue;
    }
    if (/^show (a )?solution$/i.test(label)) {
      details.classList.add('docs-reveal', 'docs-reveal-solution');
      continue;
    }
    if (!/^check your answer$/i.test(label)) continue;

    const list = details.previousElementSibling;
    if (!list || list.tagName !== 'UL') continue;
    const items = [...list.querySelectorAll(':scope > li')];
    const choices = items
      .map((li) => {
        const strong = li.querySelector('strong');
        const m = strong && /^([A-D])\.$/.exec(strong.textContent.trim());
        return m ? { letter: m[1], li } : null;
      })
      .filter(Boolean);
    if (choices.length < 2 || choices.length !== items.length) continue;

    const answerNodes = [...details.children].filter((el) => el !== summary);
    const answerMatch = /Answer:\s*([A-D])\./i.exec(details.textContent || '');
    if (!answerMatch) continue;
    const correct = answerMatch[1].toUpperCase();
    const qId = `nebula-quiz:${location.pathname}:${quizIndex++}`;

    const wrap = document.createElement('div');
    wrap.className = 'docs-quiz';

    const grid = document.createElement('div');
    grid.className = 'docs-quiz-options';
    grid.setAttribute('role', 'group');
    grid.setAttribute('aria-label', 'Answer choices');

    const feedback = document.createElement('div');
    feedback.className = 'docs-quiz-feedback';
    feedback.setAttribute('aria-live', 'polite');
    feedback.hidden = true;

    const actions = document.createElement('div');
    actions.className = 'docs-quiz-actions';
    const revealBtn = document.createElement('button');
    revealBtn.type = 'button';
    revealBtn.className = 'docs-quiz-link';
    revealBtn.textContent = 'Show explanation';
    const resetBtn = document.createElement('button');
    resetBtn.type = 'button';
    resetBtn.className = 'docs-quiz-link';
    resetBtn.textContent = 'Try again';
    resetBtn.hidden = true;
    actions.append(revealBtn, resetBtn);

    const explainHtml = answerNodes.map((n) => n.outerHTML).join('');
    const buttons = [];

    const setState = (picked, revealOnly = false) => {
      for (const btn of buttons) {
        const isPicked = btn.dataset.letter === picked;
        const isCorrect = btn.dataset.letter === correct;
        btn.classList.remove('is-correct', 'is-wrong');
        btn.setAttribute('aria-pressed', String(isPicked));
        if (revealOnly) {
          if (isCorrect) btn.classList.add('is-correct');
        } else if (isPicked) {
          btn.classList.add(isCorrect ? 'is-correct' : 'is-wrong');
        }
      }
      feedback.hidden = false;
      if (revealOnly) {
        feedback.className = 'docs-quiz-feedback is-info';
        feedback.innerHTML = explainHtml;
        revealBtn.hidden = true;
        resetBtn.hidden = false;
      } else if (picked === correct) {
        feedback.className = 'docs-quiz-feedback is-correct';
        feedback.innerHTML = `<p class="docs-quiz-verdict">Correct!</p>${explainHtml}`;
        revealBtn.hidden = true;
        resetBtn.hidden = false;
        store.set(qId, correct);
      } else {
        feedback.className = 'docs-quiz-feedback is-wrong';
        feedback.innerHTML =
          '<p class="docs-quiz-verdict">Not quite — give another choice a try.</p>';
        resetBtn.hidden = false;
      }
    };

    for (const { letter, li } of choices) {
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'docs-quiz-option';
      btn.dataset.letter = letter;
      btn.setAttribute('aria-pressed', 'false');
      const badge = document.createElement('span');
      badge.className = 'docs-quiz-letter';
      badge.textContent = letter;
      const body = document.createElement('span');
      body.className = 'docs-quiz-text';
      body.innerHTML = li.innerHTML.replace(/^\s*<strong>[A-D]\.<\/strong>\s*/i, '');
      btn.append(badge, body);
      btn.addEventListener('click', () => setState(letter));
      buttons.push(btn);
      grid.appendChild(btn);
    }

    revealBtn.addEventListener('click', () => setState(null, true));
    resetBtn.addEventListener('click', () => {
      for (const btn of buttons) {
        btn.classList.remove('is-correct', 'is-wrong');
        btn.setAttribute('aria-pressed', 'false');
      }
      feedback.hidden = true;
      revealBtn.hidden = false;
      resetBtn.hidden = true;
      store.set(qId, null);
    });

    wrap.append(grid, feedback, actions);
    list.replaceWith(wrap);
    details.hidden = true;

    const saved = store.get(qId, null);
    if (saved === correct) setState(correct);
  }

  /* 2. Interactive language comparison switcher on Learn LumaScript */
  for (const table of article.querySelectorAll('table')) {
    const headers = [...table.querySelectorAll('thead th')].map((th) => th.textContent.trim());
    if (headers.length < 4 || headers[0] !== 'LumaScript') continue;
    const langs = headers.slice(1);
    const bar = document.createElement('div');
    bar.className = 'docs-lang-tabs';
    bar.setAttribute('role', 'tablist');
    bar.setAttribute('aria-label', 'Compare LumaScript with another language');

    const prefKey = 'nebula-docs-lang-compare';
    const applyLang = (selected) => {
      for (const pill of bar.querySelectorAll('button')) {
        const active = pill.dataset.lang === selected;
        pill.classList.toggle('is-active', active);
        pill.setAttribute('aria-selected', String(active));
      }
      const targetIdx = selected === 'All' ? -1 : headers.indexOf(selected);
      for (const row of table.querySelectorAll('tr')) {
        [...row.children].forEach((cell, idx) => {
          cell.hidden = targetIdx > 0 && idx !== 0 && idx !== targetIdx;
        });
      }
      store.set(prefKey, selected);
    };

    for (const lang of ['All', ...langs]) {
      const pill = document.createElement('button');
      pill.type = 'button';
      pill.setAttribute('role', 'tab');
      pill.className = 'docs-lang-pill';
      pill.dataset.lang = lang;
      pill.textContent = lang;
      pill.addEventListener('click', () => applyLang(lang));
      bar.appendChild(pill);
    }

    const tableWrap = table.closest('.table-wrap') || table;
    tableWrap.before(bar);
    const saved = store.get(prefKey, 'All');
    applyLang(langs.includes(saved) ? saved : 'All');
  }

  /* 3. Interactive Try-it step checklist (remembered per page) */
  const tryHeading = [...article.querySelectorAll('h2')].find((h) =>
    /^try it\b/i.test(h.textContent.replace(/#$/, '').trim()),
  );
  if (tryHeading) {
    const next = tryHeading.nextElementSibling;
    if (next && next.tagName === 'OL') {
      const steps = [...next.querySelectorAll(':scope > li')];
      if (steps.length >= 2) {
        const key = `nebula-steps:${location.pathname}`;
        const checked = new Set(store.get(key, []));
        const badge = document.createElement('span');
        badge.className = 'docs-step-progress';
        const updateBadge = () => {
          badge.textContent = `${checked.size} of ${steps.length} done`;
          badge.classList.toggle('is-done', checked.size === steps.length);
        };
        tryHeading.appendChild(badge);
        next.classList.add('docs-try-list');
        steps.forEach((li, idx) => {
          const btn = document.createElement('button');
          btn.type = 'button';
          btn.className = 'docs-step-check';
          btn.setAttribute('aria-label', `Mark step ${idx + 1} complete`);
          const sync = () => {
            const done = checked.has(idx);
            btn.setAttribute('aria-pressed', String(done));
            li.classList.toggle('is-done', done);
          };
          btn.addEventListener('click', () => {
            if (checked.has(idx)) checked.delete(idx);
            else checked.add(idx);
            store.set(key, [...checked]);
            sync();
            updateBadge();
          });
          li.prepend(btn);
          sync();
        });
        updateBadge();
      }
    }
  }
})();
