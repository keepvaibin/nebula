---
title: Nebula Rich Text
shortTitle: Rich text
intro: The text of a mod's or a modpack's description: headings, lists, callouts, pictures, links and badges.
contentType: reference
---

## About Nebula Rich Text

A mod's `description` in `luma.json`, and a modpack's in `pack.json`, is written in Nebula Rich Text. The game shows it on the mod's page. It looks like Markdown, but it is smaller and stricter: every line means one thing, there is no HTML, and anything it doesn't name shows as you wrote it. LumaLink's `check` reads it exactly as the game does, so what passes the check is what players see.

A description is either the text itself in `luma.json`, up to 16 KiB, or a file under `media/` ending in `.md`, up to 64 KiB:

```json
{
  "format": "1.1",
  "description": "media/description.md"
}
```

The description needs format 1.1. For more information, see [luma.json](luma-json.md).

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

Each block starts at the beginning of a line. A blank line ends a paragraph, a list or a callout.

| Write | Gives |
|---|---|
| `# Title`, `## Title`, `### Title` | A heading, on one line. |
| `- item` or `* item` | A bullet item. |
| `1. item` to `99. item` | A numbered item. |
| A line indented by 2 or more spaces after an item | More of the same item. |
| `> [!NOTE]`, `> [!TIP]` or `> [!WARNING]`, then `> ` lines | A callout card of that kind, with the `> ` lines inside it. |
| `> ` lines with no `[!KIND]` first | A quote. |
| `![Caption](media/FILE.png)` alone on a line | A picture, with its caption. PNG, JPEG or WebP, directly in the mod's `media/` folder. Use PNG or JPEG: Nebula 2.0.0 can't show WebP yet. |
| `---` alone on a line | A line across the page. |
| Any other line | A paragraph. Lines that follow each other join into one paragraph. |

## Inside a line

| Write | Gives |
|---|---|
| `**bold**` | **bold** |
| `*italic*` | *italic* |
| `~~struck~~` | Struck-through text. |
| `` `code` `` | Text in a fixed-width font. |
| `[label](https://example.org)` | A link. It must start with `https://` or `http://`. |
| `[badge:gold]NEW[/badge]` | A small colored label of 1 to 24 characters. The colors are `gold`, `cyan`, `green`, `red`, `purple`, `blue` and `gray`. |
| `[color:#FF8800]text[/color]` | Text in that color, written as `#` and six hex digits. |

Marks can hold each other, such as a link in bold, as long as they don't cross: close the inner one before the outer one.

To show one of `` \ * _ ` ~ [ ] ( ) # > ! - `` as itself, put `\` before it: `\*` shows a star.

## What is refused

`lumalink check` refuses these with L223, and names the line and what is wrong:

* HTML: `<` followed by a letter, `/` or `!`.
* A tag it doesn't have, such as `[size:20]`.
* A mark or a tag left open at the end of its block, such as `**bold` with no closing `**`, or a close with nothing to close.
* Marks that cross, such as `**bold *both** italic*`. Close the inner one first.
* A link that isn't an `https://` or `http://` address, or that has a user name in it.
* A picture that isn't a `.png`, `.jpg`, `.jpeg` or `.webp` file directly in `media/`, one that isn't in the mod, or one that shares its line with other text.
* A caption that isn't 1 to 120 characters of plain text.
* A callout kind other than `NOTE`, `TIP` and `WARNING`.
* A badge color not in the list, or badge text that isn't 1 to 24 characters of plain text.
* A color that isn't written `#RRGGBB`.
* A control character, a line over 2,000 characters, more than 400 blocks, or more than 64 KiB of text.

## Further reading

* [luma.json](luma-json.md)
* [Packing and sharing a mod](../how-tos/packing-and-sharing-a-mod.md)
