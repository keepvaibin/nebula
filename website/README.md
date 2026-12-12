# Nebula website

The source of [nebula.keepvaibin.com](https://nebula.keepvaibin.com/): the player site (home page, v2, download,
setup guide, player guide, help, credits, legal), the developer blog at `/blog/` and the modding documentation
at `/modding/docs/`. It is a static site built with [Vite](https://vite.dev/); nothing runs on a server.

## Run it locally

You need Node.js 22 or later. From this folder:

```sh
npm install
npm run dev
```

Open the address Vite prints. Saving a page's text, a template, a blog post or a modding docs page regenerates
the preview. Other commands:

| Command               | What it does                                            |
| --------------------- | ------------------------------------------------------- |
| `npm test`            | Checks every page, link, docs page, blog post and asset |
| `npm run build`       | Builds the finished site into `dist/`                   |
| `npm run preview`     | Serves `dist/` to check a build                         |
| `npm run blog:drafts` | Previews blog posts marked `draft: true`                |
| `npm run format`      | Formats the source with Prettier                        |

## Where things are

| Path                                                                       | What it holds                                                              |
| -------------------------------------------------------------------------- | -------------------------------------------------------------------------- |
| `content/site.json`                                                        | The site's name and address, used for every canonical link and the sitemap |
| `content/pages/*.json`                                                     | The text of each page; see [editing page text](content/pages/README.md)    |
| `templates/pages/*.html`                                                   | Page layout and link destinations, with placeholders for the text          |
| `content/pages.json`                                                       | Each page's address, template and text file                                |
| `content/blog/`                                                            | Blog posts; see [writing a post](content/blog/README.md)                   |
| `../docs/modding/`                                                         | The modding docs; see [writing the docs](../docs/modding/README.md)        |
| `scripts/`                                                                 | The page, docs and blog renderers, and the sky, font and image builders    |
| `style.css`, `reference-ui.css`, `player-site.css`, `blog.css`, `docs.css` | Styles                                                                     |
| `main.js`, `star-bit-geometry.js`, `star-physics.js`                       | The home page's 3D scene: the Star Bits, their shape and their motion      |
| `site.js`, `docs.js`                                                       | Menus, help search and download counts; the docs sidebar and search        |
| `public/`                                                                  | Files served as they are: icons, the font and the sky pictures             |

The `index.html` files beside the templates, and the `blog/` and `docs/` folders, are generated. Edit the text,
template, post or Markdown instead, then run `npm run content` (the dev server and the build do this for you).

## Publishing

`.github/workflows/website.yml` at the repository root builds and publishes the site to GitHub Pages whenever a
change under `website/` or `docs/modding/` reaches `main`. It can also be run by hand from the Actions tab. See
the comments at the top of that file for the one-time setup and for publishing from a branch instead.

## Home page assets

The home page alone loads Three.js. Everything on it is made for this site:

- The Star Bits are built in code by `star-bit-geometry.js`, a faceted star-candy shape, and coloured from the
  palette in `main.js`.
- The sky is a CSS gradient under two pictures in `public/sky/`, a tiling starfield and a nebula band, drawn by
  `scripts/make-sky.mjs` from fixed seeds. Run `npm run sky` after changing that script and commit the results.
- `public/nebula-word-reference.webp` is the shape the Star Bits gather into; `npm run images:optimize` makes it
  from its PNG in `assets/texture-sources/` and checks the two match pixel for pixel.

## Font

The lettering is NebulaDisplay, built from [Mochiy Pop P One](https://github.com/fontdasu/Mochiypop) and released
under the SIL Open Font License 1.1 ([`public/fonts/OFL-NebulaDisplay.txt`](public/fonts/OFL-NebulaDisplay.txt)).
`scripts/build-display-font.py` makes `NebulaDisplay.ttf` and `.woff2` from the Mochiy Pop P One release; its header
says how to run it. The font's license is not the GPL; see `THIRD-PARTY-NOTICES.md` at the repository root.

Nebula is not affiliated with Nintendo.
