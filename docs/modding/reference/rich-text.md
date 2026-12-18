---
title: Nebula Rich Text
shortTitle: Rich text
intro: Formatting syntax for mod and modpack descriptions, including headings, lists, callouts, images, links, and badges.
contentType: reference
---

## About Nebula Rich Text

Mod descriptions in `luma.json` and modpack descriptions in `pack.json` use Nebula Rich Text to format text on the in-game details page. It resembles a strict subset of Markdown: every line maps to a single block construct, raw HTML is forbidden, and unrecognized syntax renders literally or fails validation. `lumalink check` uses the exact same parser as Nebula, guaranteeing that validated text renders identically in-game.

Specify `description` either as an inline string (up to 16 KiB) or as a `.md` file inside `media/` (up to 64 KiB):

```json
{
  "format": "1.1",
  "description": "media/description.md"
}
```

> [!NOTE]
> The `description` field requires manifest format `1.1`. See [luma.json](luma-json.md).

## Example

```markdown
# Gold Flower

Gold Mario throws **gold balls**. An enemy a ball hits turns into *coins*.

![A gold ball on its way to a Goomba](media/throw.png)

## Controls

- Press **B** to throw a ball.
- Up to 3 balls fly at once. Change it on the **Mods** page.

> [!TIP]
> Hold the throw to aim with the pointer.

[badge:gold]NEW[/badge] Works in every galaxy, including mods' own.

Source and issues: [the mod's page](https://example.org/gold-flower)
```

## Blocks

Every block begins at column 0. Blank lines separate paragraphs, lists, and callouts.

| Syntax | Rendered output |
|---|---|
| `# Title`, `## Title`, `### Title` | Single-line heading (levels 1–3). |
| `- item` or `* item` | Bulleted list item. |
| `1. item` to `99. item` | Numbered list item. |
| Line indented by 2+ spaces after a list item | Continuation of the preceding list item. |
| `> [!NOTE]`, `> [!TIP]`, or `> [!WARNING]` followed by `> ` lines | Styled callout card containing the quoted lines. |
| `> ` lines without a `[!KIND]` header | Block quote. |
| `![Caption](media/FILE.png)` on its own line | Captioned image (PNG, JPEG, or static WebP directly in `media/`). |
| `---` on its own line | Horizontal divider. |
| Any other line | Paragraph (consecutive lines join into one paragraph). |

## Inside a line

| Syntax | Rendered output |
|---|---|
| `**bold**` | **bold** |
| `*italic*` | *italic* |
| `~~struck~~` | ~~struck~~ |
| `` `code` `` | Inline monospace code |
| `[label](https://example.org)` | Hyperlink (must use `https://` or `http://`) |
| `[badge:gold]NEW[/badge]` | Colored pill badge (1–24 characters). Valid colors: `gold`, `cyan`, `green`, `red`, `purple`, `blue`, `gray`. |
| `[color:#FF8800]text[/color]` | Colored text using `#RRGGBB` hex notation |

Inline styles can be nested (such as a bold link) as long as tags close in strict inside-out order.

To escape literal formatting characters (`` \ * _ ` ~ [ ] ( ) # > ! - ``), prefix them with `\` (for example, `\*` renders `*`).

## What is refused

`lumalink check` rejects any of the following with error `L223`, reporting the line number and cause:

* Raw HTML (`<` followed by a letter, `/`, or `!`).
* Unsupported tags such as `[size:20]`.
* Unclosed inline markers or tags at the end of a block (such as `**bold` without closing `**`), or unmatched closing markers.
* Overlapping (interleaved) markers such as `**bold *both** italic*`.
* Links without an `https://` or `http://` scheme, or URLs containing embedded usernames.
* Images that are not `.png`, `.jpg`, `.jpeg`, or `.webp` directly in `media/`, missing image files, or images placed inline with other text.
* Captions outside 1–120 characters of plain text.
* Callout types other than `NOTE`, `TIP`, and `WARNING`.
* Unknown badge colors, or badge text outside 1–24 characters of plain text.
* Colors not formatted as `#RRGGBB`.
* Control characters, lines exceeding 2,000 characters, documents exceeding 400 blocks, or files exceeding 64 KiB.

## Further reading

* [luma.json](luma-json.md)
* [Packing and sharing a mod](../how-tos/packing-and-sharing-a-mod.md)
