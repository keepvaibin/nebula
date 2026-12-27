---
title: Build codes
shortTitle: Build codes
intro: Complete catalog of LumaScript compiler diagnostic codes (`S0001`–`S0800`) reported by LumaLink.
contentType: reference
---

## About build codes

When LumaLink builds a mod, each LumaScript diagnostic is printed with its severity, code, message, and source location:

```text
error S0012: `&&` is written `and` (source/main.lum:2:10)
```

Errors stop the build—no binary is produced until every error is resolved. Notes are informational and do not block compilation. Running `lumalink check` on a mod folder executes the same script checks and prints all script errors and notes ahead of the validator report, along with a dedicated summary line (for example, `Scripts (source/): Errors: 0. Notes: 1.`), without compiling a binary. LumaLink collects and reports every error and note in a single pass rather than stopping at the first error, localized in the active `--language` (any of the game's 14 supported languages).

In the message templates below, braced placeholders represent values filled in per diagnostic: `{found}` is the construct in your script, `{expected}` is what the language requires, `{what}` is the syntactic or semantic category, and `{name}` is a symbol name.

Codes `S0901` and above are runtime script errors reported while Nebula is running rather than build-time codes. See [Errors](errors.md) and [The compiled form](compiled-form.md#run-time-error-codes).

## Codes

| Code | Kind | Message |
|---|---|---|
| S0001 | error | found {found}, expected {expected} |
| S0002 | error | backtick-quoted name is not closed on the same line |
| S0003 | error | string literal is not closed on the same line |
| S0004 | error | interpolated expression inside string is missing a closing `}` |
| S0005 | error | {found} is not a valid token in LumaScript |
| S0006 | error | `/*` block comment is not closed before end of file |
| S0010 | error | `_` cannot be used as an identifier |
| S0011 | error | logical negation before a value is written `not`, not `!` |
| S0012 | error | {found} is written {expected} |
| S0013 | error | chained comparisons are not allowed; combine them with `and` |
| S0014 | error | wrap a struct literal inside a condition in parentheses |
| S0015 | error | {found} requires a plain string literal without interpolation |
| S0016 | error | a bare identifier in a `match` arm would match every value; name an enum variant or write `else =>` |
| S0017 | error | {found} is only allowed at top level, not inside a block |
| S0018 | error | a positional argument cannot follow a named argument |
| S0019 | error | `self` is only valid as the first parameter of a struct or class method |
| S0020 | error | `states` requires exactly one `start` declaration |
| S0021 | error | `_` is not a catch-all pattern here; write `else =>` |
| S0022 | error | nesting exceeds {limit} levels; extract intermediate `let` bindings or helper functions |
| S0023 | error | {found}: identifiers may contain only ASCII letters (`a`–`z`, `A`–`Z`), digits (`0`–`9`), and `_` |
| S0024 | error | the compiler could not spawn its worker thread ({found}); free system memory and rebuild |
| S0025 | error | type arguments and the opening `(` of a call must appear on the same line |
| S0026 | error | `{name}` is already declared in this scope (first declared on line {line}) |
| S0027 | error | `use {found}`: module not found |
| S0028 | error | `use {found}`: add `{need}` to `needs` in `luma.json` (`lumalink add need {need}`) |
| S0029 | error | circular module dependency: {chain} |
| S0030 | error | `{name}` does not exist in module `{module}` |
| S0031 | error | `{name}` in module `{module}` is not `pub` |
| S0032 | error | `use c {found}`: C header not found in this mod |
| S0033 | note | `{found}` requires {what}, which is not yet present in this target's metadata; check skipped |
| S0034 | error | `{found}` is not a type |
| S0035 | error | `{found}` is not a type; closest match: {near} |
| S0036 | error | `{found}` expects {expected} type arguments |
| S0037 | error | game type `{found}` cannot be used in LumaScript: {why} |
| S0038 | error | map and set keys must be integers, `text`, `bool`, or dataless enums, not `{found}` |
| S0039 | error | a `class` must derive from a game class; `{found}` is not a game class |
| S0040 | error | `option {found}`: no option with this key exists in `luma.json` |
| S0041 | error | `option {found}`: option declared in `luma.json` requires type `{expected}` |
| S0042 | error | `states ... for {found}`: no mod class named `{found}` exists |
| S0043 | error | `start {found}`: this state machine has no state named `{found}` |
| S0044 | error | `ref<{found}>`: `ref` requires a game class or a mod-defined class |
| S0045 | error | recursive value types have infinite size: {chain} (store one in a `list` or `ref`) |
| S0046 | note | `{found}` resolves to a LumaScript or mod symbol here; write `` `{found}` `` in backticks to refer to the game symbol |
| S0047 | error | `{found}` is undefined (not a local, module symbol, import, standard symbol, or game symbol) |
| S0048 | error | `{found}` is undefined; closest match: {near} |
| S0049 | error | type mismatch: found `{found}`, expected `{expected}` |
| S0050 | error | numeric literal `{found}` does not fit in `{expected}` |
| S0051 | error | `{found}` has no field, method, or variant named `{name}` |
| S0052 | error | cannot call value of non-function type `{found}` |
| S0053 | error | `{name}` expects {expected} arguments, but {found} were provided |
| S0054 | error | `{callee}` has no parameter named `{name}` |
| S0055 | error | argument `{name}` was provided more than once |
| S0056 | error | `{callee}` is missing required argument `{name}` |
| S0057 | error | game functions accept positional arguments only, not named argument `{name}:` |
| S0058 | error | no overload of game function `{found}` matches these arguments; candidates: {signatures} |
| S0059 | error | ambiguous call to `{found}` ({signatures}); qualify the exact signature in backticks |
| S0060 | error | game function `{found}` cannot be called from LumaScript because of parameter `{param}`: {why} (hooks may ignore it as `_`) |
| S0061 | error | game function `{found}` cannot be called from LumaScript because of its return type: {why} |
| S0062 | error | `{found}` mutates parameter `{param}`; pass the argument as `var x` |
| S0063 | error | `{found}` does not mutate parameter `{param}`; omit `var` |
| S0064 | error | target is not assignable: {why} |
| S0065 | error | operator `{op}` cannot be applied to `{left}` and `{right}` |
| S0066 | error | unary operator `{op}` cannot be applied to `{found}` |
| S0067 | error | optional `{found}?` used where `{found}` is expected; unwrap it first with `if let`, `guard let`, or `??` |
| S0068 | error | non-exhaustive `match`: uncovered cases {cases} and no `else` arm |
| S0069 | error | `as` converts between numeric types and between game enums and integers, not `{found}` to `{expected}` |
| S0070 | error | `{found}` is only valid inside a loop |
| S0071 | error | `return` is missing a value of expected type `{expected}` |
| S0072 | error | `return` cannot take a value in a function, task, or handler with no return type |
| S0073 | error | `==` and `!=` do not support `{found}` (compare views and service handles with `same`) |
| S0074 | error | `<`, `<=`, `>`, and `>=` apply only to numbers and `text`, not `{found}` |
| S0075 | error | `{found}` literal is missing required field `{name}` (no default value) |
| S0076 | error | struct literal used on non-struct type `{found}` (construct enum variants with `( )`) |
| S0077 | error | indexing `[ ]` is not supported on `{found}` |
| S0078 | error | cannot infer type for `{found}` from context |
| S0079 | error | `self` is only valid inside a struct or class method |
| S0080 | error | value of type `{found}` cannot be formatted as `text` |
| S0081 | error | expression produces no value where a value is required |
| S0082 | error | `if` used as an expression requires an `else` branch |
| S0083 | error | `{found}` is {what}, not a value |
| S0084 | error | `{found}` is a task; start it with `start` |
| S0085 | error | `start` requires a task, not `{found}` |
| S0086 | error | `!` cannot be applied to non-optional type `{found}` |
| S0087 | error | refutable pattern (such as an enum variant or literal) is not allowed in `let` or `for` |
| S0088 | error | `ref` cannot track `{found}` because the game does not destroy it via `NameObj` |
| S0089 | error | cannot infer type of `{found}`; add an explicit type annotation |
| S0090 | error | no overload of game function `{found}` is callable from LumaScript ({signatures}) |
| S0091 | error | `{found}` mutates its receiver, which is read-only here |
| S0092 | error | brace literal cannot mix `key: value` entries with bare elements |
| S0093 | error | `{found}` is not a valid string escape sequence |
| S0094 | error | `{found}` cannot be serialized or deserialized as JSON |
| S0095 | error | cannot iterate over `{found}` with `for`; expected a list, set, map, range, or game array |
| S0096 | error | `match` over an unbounded type (such as numbers or `text`) requires an `else` arm |
| S0097 | note | `pending` handle dropped without calling `wait` |
| S0098 | error | cannot call a game method on a copied `{found}` value; pass a live game object view instead |
| S0099 | error | `wait` expects `N frames`, `N seconds`, `until <condition>`, a `task`, or a `pending` handle, not `{found}` |
| S0100 | error | game function `{found}` is a member function; call it on a receiver (`x.name(...)`) or via `self` inside a matching class or hook |
| S0101 | error | control can reach the end of this function without returning `{expected}` |
| S0102 | error | `guard` `else` block must exit the enclosing scope with `return`, `stop`, `break`, or `continue` |
| S0103 | error | `{found}` is a game object view and cannot be stored {why}; store a `ref` handle instead |
| S0104 | error | game object view `{found}` created before the `wait` on line {line} cannot be used after it; store a `ref` and call `.get()` after waiting |
| S0105 | error | `wait` is not allowed here: {why} |
| S0106 | error | `{found}` is not allowed inside `defer` (deferred blocks cannot exit early or suspend) |
| S0107 | error | `on {event}` is not a standalone handler; pass a callback to {call} instead |
| S0108 | error | `{name}` must be registered with `on {what}` rather than called directly |
| S0109 | error | duplicate `on {what}` handler (first declared at {first}); `on frame`, `on start`, `on stop`, and `on mods.stopped` are limited to one per module, and other `on` handlers to one per mod |
| S0110 | error | `wait {found}` is negative; wait durations must be `0` or greater |
| S0111 | error | `{name}` parameter `{param}` has value {found}, outside valid range {low}..={high} |
| S0112 | error | hook declares {found} parameters, but `{name}` takes {expected} |
| S0113 | error | `{found}` supports only `before` and `after` hooks (constructor, destructor, or notification-only function) |
| S0114 | error | `every override of {found}`: `{found}` is not virtual; hook it without `every override of` |
| S0115 | error | hook inside class `{class}` targets `{found}`, which is not a member of `{class}`'s base game class |
| S0116 | error | `{found}` returns void; it has no result to bind, type, assign, or pass to `skip` |
| S0117 | error | `skip` is only valid directly inside a `before` hook body |
| S0118 | error | `skip` cannot take a value because `{found}` returns void; write bare `skip` |
| S0119 | error | `skip` requires a return value of type `{expected}` for `{found}` |
| S0120 | error | `result` is not valid here: {why} |
| S0121 | error | `proceed()` is not valid here: {why} |
| S0122 | error | `proceed()` can execute more than once along a path (first call on line {line}) |
| S0123 | error | a path in this hook exits without producing `{found}`'s `{expected}` result; call `proceed()` or assign `result = ...` |
| S0124 | error | `result` may be read before `proceed()` or `result = ...` executes |
| S0125 | error | `stop` is only valid inside a task, state machine, or suspendable handler |
| S0126 | error | `{what}` is only valid inside a state machine or methods of its associated class |
| S0127 | error | `{found}` is not a state in machine `{machine}` |
| S0128 | error | `self` is not valid here: {why} |
| S0129 | error | duplicate `{found}` block in this state (first declared on line {line}) |
| S0130 | error | `{what}` inside a class method must qualify the machine for `{found}`: write `M.{found}` where `M` is one of {machine} |
| S0131 | error | `is_state` expects a single state written as `S` inside its machine or `M.S` outside it |
| S0132 | error | `{what}` is not allowed here: {why} |
| S0133 | error | parameter {param} of `{found}` expects an array of exactly {expected} elements, got {count} |
| S0134 | error | service function `{found}` cannot be called from LumaScript because of parameter `{param}`: {why} |
| S0135 | error | service function `{found}` cannot be called from LumaScript: {why} |
| S0136 | error | `{kind} "{found}"` was not found in this mod, its dependencies, or the game |
| S0137 | error | `text "{found}"` requires placeholder `{name}`; pass `{name}: value` |
| S0138 | error | `text "{found}"` has no placeholder named `{name}` in any language |
| S0139 | error | `text "{found}"` requires named placeholder arguments (`name: value`) |
| S0140 | error | `override fn {found}`: game class `{class}` and its ancestors have no virtual `{found}`; declare a regular `fn` or hook it instead |
| S0141 | error | cannot derive a mod class from `{found}`; base classes must be polymorphic and start with `NameObj` |
| S0142 | error | `override fn {name}` declares {found} parameters, but the overridden virtual takes {expected} |
| S0143 | error | `base.{found}`: inside `override fn {name}`, `base.` can only call the base implementation of `{name}` |
| S0144 | error | `{found}` is not a registered game factory entry |
| S0145 | error | class `{found}` cannot replace itself; specify the game factory entry to replace |
| S0146 | error | class `{found}`: the game factory has no entry named `{base}`; specify a creator with `made by <name>` |
| S0147 | error | `override fn {found}`: `{class}` has multiple virtuals named `{found}` with the same parameter count: {signatures} |
| S0148 | error | `made by` must precede `replaces`: `class X : Base made by <name> replaces <name>` |
| S0149 | error | factory entry `{found}` constructs `{made}` instead of `{base}` |
| S0150 | error | `{found}` is not a known game data table |
| S0151 | error | `set_table` or `table` cannot access `{found}`: {why} |
| S0152 | error | index {found} is out of bounds for array of length {count} |
| S0153 | error | `as_class<{expected}>` requires a view in the same inheritance hierarchy as `{expected}`, not `{found}` |
| S0154 | error | `{found}` requires preconditions {needs}, which are not proved here: {how} |
| S0155 | error | `can` expects a single game function name (for example, `can(MR::isPlayerDead)`) |
| S0156 | error | `holds` expects a valid guarantee-set name ({sets}, for example `holds("player")`) |
| S0157 | error | optional service `svc.{found}` must be checked before use with `if {alias} != none` or `guard {alias} != none` |
| S0158 | error | `match` space is too large for exhaustiveness checking; add an `else` arm |
| S0160 | error | dependency `{need}` was compiled with an incompatible LumaLink runtime layout ({found}, expected {layout}); rebuild `{need}` with a current LumaLink |
| S0161 | error | task `{found}` cannot accept `var` parameters because it outlives the caller; return the updated value as the task result instead |
| S0162 | error | `optional` can only prefix a game function call (for example, `optional MR::f(x)`) |
| S0163 | error | the game dereferences `{field}` without null-checking it; assign a non-optional `{expected}` (to clear it intentionally, use an `extern c fn`) |
| S0164 | note | `{call}` requires permission `"{permission}"`, which is not declared in `luma.json` ({when}). Add it with `lumalink add permission {permission} MOD-FOLDER --why "reason"` |
| S0800 | error | LumaLink does not yet support compiling {what} |

## What S0164 names

`S0164` flags a call that requires a permission missing from `luma.json`. It applies both to SDK service functions that declare a per-function permission (such as `inspect.set_grand_stars`) and to library functions that declare one (such as LumaKit's `progress.set_grand_stars`). The diagnostic states whether Nebula rejects the call unconditionally or only outside Dev Mode.

## What S0800 names

`S0800` reports language constructs that are part of LumaScript's design but not yet implemented in the current LumaLink compiler backend. The following construct descriptions can appear in `{what}`:

* `!`
* ! on this type
* `( )`
* `-`
* \- on this type
* == on {type}
* `?.`
* ?. on a call of this kind
* ?. on this type
* `[ ]`
* \[ ] on this game place
* \[ ] on {type}
* a bit-field of a game enum whose storage does not read
* a bit-field of this type
* a bit-field wider than 32 bits
* a bool
* a C argument of this type
* a C call with named or missing arguments
* a C parameter of type {type}
* a C result of type {type}
* a c struct field of type {type}
* a call
* a call leaving out a parameter of another mod whose default is not a literal
* a call missing an argument
* a call of another mod's function giving {type}
* a call of another mod's function with a `var` parameter
* a call of another mod's function with a parameter of type {type}
* a call of this item
* a call of this item of another mod
* a call of this kind
* a call of this task
* a call of this value
* a class field bound by a pattern
* a class field of this type
* a class field outside its class's overrides
* a class's own fn
* a closure
* a closure of this type
* a colour literal
* a component of this value
* a content name
* a content name made at run time (write `<kind>_named(..)`)
* a copy of a game struct
* a copy of this game struct after ?.
* a field of self outside a hook
* a field of this game place
* a field of this service struct
* a field of this value
* a field the types file does not give
* a field whose type does not read
* a function with a parameter or result of this type
* a game argument of type {type}
* a game argument past its signature
* a game array as a whole
* a game call whose signature does not cross
* a game call whose signature does not read
* a game call with a counted list
* a game call with another number of arguments than its parameters
* a game constant of this type
* a game constant whose value does not read
* a game enum stored in other than 32 bits
* a game name in backquotes
* a game place of type {type}
* a game record argument of this kind
* a game result of type {type}
* a global the types file does not give
* a global whose type does not read
* a hook on a function returning {type}
* a hook parameter of type {type}
* a hook whose signature does not cross
* a list
* a list literal of this type
* a literal of this service struct
* a literal pattern on {type}
* a local of type {type}
* a map key of an enum with values in JSON
* a map or set
* a member
* a member function called on self outside a hook
* a member place of this kind
* a module value of type {type}
* a module-level pattern
* a name
* a number
* a number of this type
* a pattern without a value
* a place of this kind
* a request whose event's take its value does not size
* a service function giving two out buffers
* a service function taking bytes
* a service function taking or giving {type}
* a service its header gives no version
* a set in JSON
* a stream whose events' fields or takes LumaLink does not write
* a string
* a string as {type}
* a struct function called without its value
* a struct holding a value of this kind
* a struct literal
* a task giving a value of this type
* a task with a parameter of this type
* a text argument without its placeholder's name
* a text key made at run time
* a text struct passed this way
* a text that is no string literal
* a tuple
* a tuple pattern on this value
* a value missing its field
* a value of type {type}
* a waited request of this value
* a whole game array written
* a whole game object written
* abs of this type
* an array of a game enum whose storage does not read
* an array of this element type
* an assignment
* an enum holding a value of this kind
* an exported C function's parameter of type {type}
* an exported C function's var parameter
* an expression
* an extern C function's var parameter
* an operator
* an option of type {type}
* an option without the mods (or input) service's header
* an override of a function returning {type}
* an override parameter of type {type}
* an override whose signature does not cross
* an override's result that may be none for a pointer to a number
* `as`
* base.f(...) given another object for a reference parameter
* base.f(...) given another value for a pointer parameter to a number or vector
* braces of this type
* `break`
* bytes as text
* bytes in JSON
* `continue`
* `defer`
* dot of this type
* `expect`
* expect outside a test
* `fail`
* `for`
* for over {type}
* {from} where {to} goes
* get() on a handle of this type
* `go`
* go from here
* go to this state
* `guard`
* hook ... every override of, on {on}, whose object or arguments are not those of {target}
* if as a value
* if let on {type}
* if or match giving {type}
* is_state from here
* is_state of this
* json.decode of a map keyed by {type}
* json.decode of this type
* json.decode of {type}
* length of this type
* lerp of this type
* let or var
* `log`
* low_bits of this type
* `match`
* match on {type}
* `{name}()`
* `none`
* none of this type
* `not`
* on draw at this point
* on draw without the draw service's header
* on option without the mods service's header
* on stage with a name made while running
* on step without the time service's header
* `on {event}`
* `optional`
* {op} on {left} and {right}
* `proceed()`
* proceed() outside a wrap
* ref of this value
* `ref(...)`
* `result`
* result of a function with none
* `return`
* return with a value here
* same() of these values
* `self`
* self as a place
* self here
* `skip`
* skip with a value that may be none for a pointer to a number
* `start`
* start of another mod's task (call it: `wait f(args)` waits on its pending)
* start of this kind
* states for a class whose base has no control() to run them from
* `stop`
* this case
* this conversion
* this field of a service struct
* this function as a value
* this game place as a whole
* this literal
* this member
* this member after ?.
* this name as a value
* this number
* this number in JSON
* this pattern
* this pattern in for
* this place
* this shorthand field
* this struct function
* this struct function of another mod
* this tuple
* this tuple index
* this value in JSON
* {type} as text
* `{type}.{name}()`
* `wait`
* wait here
* wait on a pending of this type
* wait on a pending result
* `while`

## Further reading

* [Errors](errors.md)
* [Detailed rules](detailed-rules.md)
* [Not in LumaScript](not-in-lumascript.md)
