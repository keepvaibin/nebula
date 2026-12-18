---
title: Lexical structure
shortTitle: Lexical structure
intro: Comments, identifiers, statement termination, keywords, and literals in LumaScript.
contentType: reference
---

## About lexical structure

This page defines the lexical syntax of LumaScript source files: comments, identifiers, statements, blocks, reserved keywords, and literal forms.

- **Comments:** Line comments start with `//` and run to the end of the line. Block comments use `/* ... */` and support nesting.
- **Identifiers:** Begin with an ASCII letter or `_`, followed by ASCII letters, digits, or `_`. Game symbol names may contain `::` separators (for example, `MR::getPlayerPos` or `Kuribo::exeWander`). File-local game functions use backtick-quoted identifiers matching the spelling in the game metadata (for example, `` `Game/Enemy/Kuribo.cpp#KuriboParam::KuriboParam` ``); backticks accept any symbol name.
- **Statements:** Terminated by a newline or `;`. A line ending in an operator, `,`, or an unclosed delimiter continues onto the next line.
- **Blocks:** Delimited by `{ ... }`. Indentation is not syntactically significant; `lumalink format` formats code with four-space indentation.
- **Keywords:** `use`, `pub`, `let`, `var`, `const`, `fn`, `return`, `if`, `else`, `while`, `for`, `in`, `break`, `continue`, `match`, `struct`, `enum`, `class`, `override`, `hook`, `before`, `after`, `wrap`, `replace`, `proceed`, `skip`, `state`, `states`, `go`, `wait`, `until`, `frames`, `seconds`, `task`, `stop`, `on`, `option`, `true`, `false`, `none`, `self`, `result`, `as`, `is`, `and`, `or`, `not`, `extern`, `export`, `defer`, `test`, `expect`.
- **Literals:**
  - Integers: `12`, `0x1F`, `0b101`, `1_000_000`
  - Floating-point numbers: `1.5`, `1e3`, `2.0f64`
  - Booleans and empty optional: `true`, `false`, `none`
  - Strings: `"text {expression} more"` (supports `{...}` interpolation; escape literal braces as `{{`), raw strings `r"raw \ text"`
  - Byte literals: `b"\x00\x01"`
  - Colors: `#FFD700` and `#FFD700CC`
  - Collections and vectors: `[1, 2, 3]` (list), `{"a": 1}` (map), `vec3`

## Further reading

* [LumaScript reference](index.md)
