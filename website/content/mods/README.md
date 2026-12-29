# The Mods page catalog

`mods.json` is the list shown at `/mods/`. Only the site's owner adds to it, and there is no submission form.

## Add a mod

1. Put its icon (square, 256×256) and banner (16:9, 1280×720) in `website/public/mod-media/<id>/`. WebP keeps them small.
2. Add an entry to `mods.json`:

```json
{
  "id": "my-mod",
  "title": "My Mod",
  "author": "keepvaibin",
  "tags": ["camera"],
  "description": "What it does.\n\nA blank line starts a new paragraph.",
  "icon": "mod-media/my-mod/icon.webp",
  "media": { "type": "banner", "src": "mod-media/my-mod/banner.webp" },
  "links": {
    "github": "https://github.com/you/my-mod",
    "gamebanana": "https://gamebanana.com/mods/1",
    "download": "https://github.com/you/my-mod/releases/download/v1.0.0/my-mod.luma"
  }
}
```

3. Run `npm run content` and `npm test` in `website/`. A wrong entry stops the render and says what to fix.

## The fields

- `id`: lower-case letters, digits and dashes. It is the mod's own address, `/mods/#my-mod`.
- `title`, `author`, `description`: plain text. HTML is shown as typed.
- `tags`: a list of words the search also looks at. It may be empty (`[]`).
- `icon`: a file under `website/public/`, or an `https://` address.
- `media`: what sits above the title.
  - `{ "type": "banner", "src": "…" }`: a 16:9 picture.
  - `{ "type": "video", "src": "…", "poster": "…" }`: a trailer. `src` is a YouTube address, an `https://` `.mp4`, or an `.mp4` under `website/public/`. `poster` is the picture shown before it plays, and may be left out.
- `links`: `github`, `gamebanana` and `download`, each an `https://` address. Leave out the ones the mod doesn't have. `links` itself may be left out.

## Adding a trailer later

Change the mod's `media` to the video type and keep the banner as its poster:

```json
"media": {
  "type": "video",
  "src": "https://youtu.be/XXXXXXXXXXX",
  "poster": "mod-media/nebula-free-cam/banner.webp"
}
```

While `src` is `""` and there is a `poster`, the poster is shown as a banner. Nothing is loaded from YouTube until a visitor presses play.
