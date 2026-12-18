---
title: Tests in the mod
shortTitle: Tests in the mod
intro: Writing unit and in-game `test` blocks directly inside LumaScript source files.
contentType: reference
---

## About tests in the mod

A `test` block verifies your mod's logic using `expect` assertions. When an `expect` assertion fails, the test runner reports the source file, line number, and the evaluated values on both sides of the comparison.

```lumascript
test "two balls at most" {
    expect count_after_throws(5) == 2
}
```

Use `test game "NAME" { }` for tests that require the running game environment. Omit `game` for pure unit tests that do not access game state.

To write end-to-end integration tests that drive gameplay scenarios, create test suite files and run them with `lumalink test`. See [Testing a mod](../../how-tos/testing-a-mod.md).

## Further reading

* [LumaScript reference](index.md)
* [Test files](../test-files.md)
