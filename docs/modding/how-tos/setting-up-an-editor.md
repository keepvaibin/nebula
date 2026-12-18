---
title: Setting up an editor
shortTitle: Set up an editor
intro: Configure Visual Studio Code or any LSP-compatible editor to get real-time diagnostics, autocomplete, hover docs, and formatting for LumaScript.
contentType: how-tos
---

## About the LumaScript language server

`lumalink lsp` runs the LumaScript Language Server Protocol (LSP) server. It runs the same validation engine as `lumalink build` and surfaces diagnostics live as you type, localized to LumaLink's configured language.

| Feature | Behavior |
| --- | --- |
| Errors and warnings | Inline squiggles as you type; manifest issues highlight directly in `luma.json`. |
| Autocomplete | Suggests game classes, functions, fields, tables, sounds, asset names, and your mod's own symbols. Triggers after `.`, `::`, `` ` ``, and `/`. |
| Hover info | Displays a symbol's declaration, summary, and reference link. |
| Signature help | Shows function parameters while you enter call arguments. |
| Go to definition and references | Jumps across your mod's modules and any dependencies declared in `needs`. |
| Rename symbol | Updates a symbol and every reference to it across your mod. |
| Document and workspace symbols | Populates the file outline and workspace symbol search. |
| Formatting | Formats `.lum` files identically to `lumalink format`. |

## Prerequisites

* LumaLink installed via LumaLink Setup. See [Installing LumaLink](../get-started/installing-lumalink.md).
* Nebula installed via Nebula Setup. Without an installed game description, the server checks LumaScript syntax only and reports all game symbols as unknown.

## Setting up Visual Studio Code

1. Install Visual Studio Code from [code.visualstudio.com](https://code.visualstudio.com/).
1. Open the LumaLink desktop app and click **Settings**.
1. Click **Add LumaScript to Visual Studio Code**. Wait until LumaLink displays "Added.".
1. In Visual Studio Code, open your mod directory (the directory containing `luma.json`).
1. Open any `.lum` file. The language server starts automatically and writes status messages to the **LumaScript** output channel.

> [!TIP]
> After updating LumaLink, click **Add LumaScript to Visual Studio Code** again to upgrade the extension.

### Visual Studio Code settings

Open **File** > **Preferences** > **Settings** and search for `LumaScript` to customize the extension:

| Setting | Default | Description |
| --- | --- | --- |
| `lumascript.lumalink` | `lumalink` | Path to the LumaLink executable. Defaults to the LumaLink Setup installation, then searches `PATH`. Set an explicit full path to use another build. |
| `lumascript.names` | Empty | Path to the game description directory (the `luma` folder beside Nebula). Leave empty to use the installed Nebula copy. |
| `lumascript.sdk` | Empty | Path to the directory containing `luma.h` for service declarations. Leave empty to check `LUMA_INCLUDE`, then the `sdk` folder inside the game description directory. |

Changing any setting restarts the server automatically. To restart it manually, open the Command Palette and run **LumaScript: Restart the language server**.

### Installing the extension from the command line

LumaLink Setup bundles the VSIX package at `editors/lumascript.vsix` inside LumaLink's install directory. Install it directly with:

```shell
code --install-extension PATH-TO-LUMALINK/editors/lumascript.vsix
```

Replace `PATH-TO-LUMALINK` with your platform's install location:

| Platform | Default LumaLink directory |
| --- | --- |
| Windows | `%LOCALAPPDATA%\Programs\LumaLink` |
| macOS | `~/Library/LumaLink` |
| Linux | `~/.local/share/lumalink` |

## Setting up other LSP editors

Any editor with an LSP client—including Neovim, Helix, Emacs, Sublime Text, Zed, and Kate—can run `lumalink lsp` for `.lum` files using these parameters:

| Parameter | Configuration |
| --- | --- |
| Command | `lumalink lsp` (use the full path if `lumalink` is not on `PATH`) |
| Optional flags | `--names FOLDER`, `--sdk FOLDER`, `--no-installed`, `--language LANGUAGE` |
| Transport | Standard input and output (`stdio`) |
| Position encoding | UTF-16 (LSP default) |
| Workspace root | Directory containing `luma.json` |

For full flag details, see [lumalink lsp](../reference/lumalink-commands/lsp.md).

### Neovim example

Add the following configuration to `init.lua`:

```lua
vim.filetype.add({ extension = { lum = "lumascript" } })
vim.api.nvim_create_autocmd("FileType", {
  pattern = "lumascript",
  callback = function(args)
    vim.lsp.start({
      name = "lumalink",
      cmd = { "lumalink", "lsp" },
      root_dir = vim.fs.root(args.buf, { "luma.json" }),
    })
  end,
})
```

### Helix example

Add the following entries to `languages.toml`:

```toml
[language-server.lumalink]
command = "lumalink"
args = ["lsp"]

[[language]]
name = "lumascript"
scope = "source.lumascript"
file-types = ["lum"]
roots = ["luma.json"]
language-servers = ["lumalink"]
```

### Syntax highlighting

The Visual Studio Code extension bundles a TextMate grammar for LumaScript syntax highlighting. For other editors that support TextMate grammars, use `editors/vscode/syntaxes/lumascript.tmLanguage.json` from the LumaLink source repository.

## Troubleshooting

* **"Visual Studio Code was not found."** — LumaLink checks `PATH` and standard VS Code installation paths for the `code` CLI. Install Visual Studio Code or add `code` to `PATH`, then retry **Add LumaScript to Visual Studio Code**.
* **"This copy of LumaLink has no LumaScript extension."** — Your LumaLink binary was not installed with LumaLink Setup. Reinstall via LumaLink Setup.
* **"LumaLink could not start." in Visual Studio Code** — Set `lumascript.lumalink` to the full path of your `lumalink` executable.
* **Game symbols show as unknown** — The language server could not locate an installed Nebula build. Install Nebula with Nebula Setup, or configure `lumascript.names`.
* **External edits show stale diagnostics** — The server reads open buffers from the editor and closed files from disk. Save or reopen the externally modified file to refresh diagnostics.

## Further reading

* [Creating a mod](creating-a-mod.md)
* [lumalink lsp](../reference/lumalink-commands/lsp.md)
* [lumalink format](../reference/lumalink-commands/format.md)
