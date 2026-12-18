# Writing the Nebula modding documentation

The modding documentation at `nebula.keepvaibin.com/modding/docs/` is built from the Markdown files in this directory. Running `npm run content` (as well as `npm run dev` and `npm run build`) inside `website/` compiles these files into HTML with sidebar navigation, search, on-page tables of contents, and previous/next links.

Because these pages are also read directly on GitHub and referenced from source comments, keep filenames stable. If you move or rename a page, add the old path to `redirects.json`.

## Directory structure

| Folder | Sidebar section | Content type |
| --- | --- | --- |
| `get-started/` | Get started | Introductions, installation guides, and the quickstart. |
| `concepts/` | Concepts | Architectural explanations of how mods and subsystems work. |
| `how-tos/` | How-tos | Task-focused guides written as numbered steps. |
| `tutorials/` | Tutorials | End-to-end walkthroughs that build complete mods. |
| `reference/lumascript/` | LumaScript | Language specification and compiler reference. |
| `reference/lumakit/` | LumaKit | API reference for each LumaKit module. |
| `reference/services/` | Services | API reference for each LumaCore service. |
| `reference/lumalink-commands/` | LumaLink commands | CLI reference for each `lumalink` subcommand. |
| `reference/` (top-level files) | Mod files, Game data | File formats, validator codes, the C API, and game symbols. |
| `examples/` | None | Complete example mods published as downloadable `.zip` archives. |

* `sections.json` maps folders to sidebar sections and groups.
* `site.json` defines navigation chrome and homepage copy.
* `redirects.json` maps retired URLs to their replacements.

## Page ordering

Each directory's `index.md` is its section landing page. Sidebar items appear in the order they are linked from `index.md`. Any table on a landing page whose first column is **Article**, **Tutorial**, or **Section** renders as a card grid using each target page's `intro` field as its card description.

## Front matter

Every documentation page starts with YAML front matter:

```markdown
---
title: Testing a mod
shortTitle: Test a mod
intro: Write automated tests that launch Nebula with your mod, simulate input, and verify the results.
contentType: how-tos
example: first-mod
---
```

| Field | Required | Description |
| --- | --- | --- |
| `title` | Yes | Page heading and browser title in sentence case. Start how-tos and tutorials with a gerund (for example, `Adding models`). |
| `shortTitle` | No | Shorter label used in the sidebar and breadcrumbs. |
| `intro` | Yes | One or two sentences displayed beneath the title, on landing cards, and in search results. |
| `contentType` | Yes | One of `landing`, `get-started`, `concepts`, `how-tos`, `tutorials`, or `reference`. |
| `example` | No | Directory name under `examples/`. Displays a download button on the page. |

Do not include a `#` top-level heading—the site generator renders `title` as the page's H1. Start sections with `##` (included in the "In this article" menu) and use `###` for subsections.

## Links

Use relative paths so links work both on the generated site and on GitHub:

```markdown
For more information, see [LumaKit: hud](../reference/lumakit/hud.md#counter).
```

Heading anchors follow GitHub's slug rules: lowercase text, punctuation removed, and spaces replaced with hyphens (`-`). The documentation build fails if any link points to a missing page or heading.

## Code blocks

Always specify a language after the opening fence: `lumascript`, `json`, `shell`, `c`, `hlsl`, or `text`. Adding a second token displays a filename label above the block. State which file a snippet belongs in (or which directory to run a command from), and show expected output after commands where helpful.

## Callouts

Use GitHub-flavored alerts for side notes, tips, and warnings:

```markdown
> [!NOTE]
> Useful context that readers should keep in mind.

> [!TIP]
> A helpful shortcut or recommended practice.

> [!WARNING]
> Actions that can break a mod or overwrite player data.
```

## Style guide

Follow the [GitHub Docs style guide](https://docs.github.com/en/contributing/style-guide-and-content-model/style-guide):

* Write for players who know Super Mario Galaxy and may be new to modding.
* Use second person ("you"), present tense, and active voice. Keep paragraphs concise and scannable.
* Put the most common workflow first; move advanced edge cases to later sections or reference pages.
* Format UI elements in **bold** exactly as they appear in the interface (for example, the **Mods** page, **Apply**). Format keyboard keys and controller buttons with `<kbd>` (for example, <kbd>A</kbd>, <kbd>Enter</kbd>).
* Write placeholders in uppercase with hyphens (for example, `MOD-FOLDER`) and explain what to replace them with.
* Verify all names, error codes, limits, and defaults directly against LumaLink and Nebula.
