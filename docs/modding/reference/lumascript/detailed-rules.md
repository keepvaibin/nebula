---
title: Detailed rules
shortTitle: Detailed rules
intro: Formal grammar, operator semantics, type-checking edge cases, control flow, and SDK header binding rules for LumaScript.
contentType: reference
---

## About the detailed rules

This page specifies the complete formal rules that supplement the other LumaScript reference pages: the executable EBNF grammar, operators, conversions, JSON serialization, control-flow analysis, `wait`, `defer`, and how LumaLink derives service interfaces from C SDK headers.

## More types and calls

1. **Compound `if let`:** `if let` accepts the same comma-separated condition list as `guard` (for example, `if let r = room, not r.host, let p = r.peers.get() { }`), evaluating left to right. Bound names are scoped strictly to the `if` block.
2. **Container methods:** All built-in container methods are statically checked (never resolved dynamically):
   - `list<T>`: `len() -> int`, `push(T)`, `pop() -> T?`, `insert(int, T)`, `remove(int) -> T` (out-of-bounds triggers a script error), `get(int) -> T?`, `[int]` (out-of-bounds triggers a script error), `contains(T) -> bool` (requires `T` to support `==`), `indexed() -> list<(int, T)>`, `map(fn(T) -> U) -> list<U>`, `filter(fn(T) -> bool) -> list<T>`, `any(fn(T) -> bool) -> bool`, `all(fn(T) -> bool) -> bool`, `sum(fn(T) -> N) -> N` (`N` numeric), `sort()` (requires `T` to support `<`), `sort_by(fn(T, T) -> bool)`, `first() -> T?`, `last() -> T?`. Callback parameters accept inline closures or any matching function value.
   - `map<K, V>`: `len()`, `get(K) -> V?`, `[K]` (reading a missing key triggers a script error; assigning inserts or overwrites), `contains(K)`, `remove(K) -> V?`, `keys() -> list<K>`, `values() -> list<V>` (deterministically sorted across platforms: integers and enums by numeric value, `text` by UTF-8 byte order); supports `for (k, v) in m`.
   - `set<T>`: `len()`, `add(T) -> bool`, `remove(T) -> bool`, `contains(T)`, `values() -> list<T>` (in deterministic sorted order).
   - `text`: `len()` (UTF-8 byte length), `chars()`, `split(text) -> list<text>`, `starts_with(text)`, `ends_with(text)`, `find(text) -> int?`, `slice(int, int)` (byte offsets must fall on UTF-8 code-point boundaries, otherwise a script error occurs), `lower()`, `upper()` (Unicode simple case mapping), `parse_int() -> i64?`, `parse_float() -> f64?`.
   - `bytes`: `len()`, `[int]`, `slice(int, int)`, `push(u8)`, `read_u16`/`u32`/`u64`/`f32`/`f64(at, big: bool)`, `write_u16`/…`(at, value, big: bool)` (out-of-bounds triggers a script error).
3. **Nerves by name:** `nerve "DinoPackunVs1.BattleLv2"` resolves to the game's `const Nerve *` for that class state, accepted wherever a game function expects `const Nerve *` (such as `self.setNerve(nerve "...")`) and comparable to `getCurrentNerve` via `same(...)`. LumaLink validates nerve literals against the game metadata at compile time and lists valid nerves for the class if a name is missing. Runtime string lookup for nerves is not supported—use a `match` over known nerve literals instead.
4. **`wrap ... every override of`:** Supported just like `hook` (for example, `wrap every override of LiveActor::movement { ... }`), with `self` typed as the virtual's declaring class.
5. **Re-entering a hooked function:** Calling a game function from inside a hook on that same function within the same mod bypasses that mod's hooks on the function while still invoking other mods' hooks and the game implementation (for example, an `after MR::getPlayerPos` hook calling `MR::getPlayerPos` avoids infinite recursion).
6. **Assigning `result =` for pointer-to-vector returns:** When a game function returns `Vec3f *` or `const TVec3f &`, assigning `result = v` stores `v` in a per-hook static slot on the game thread and returns its address, valid until that hook runs again.
7. **Nerve metadata source:** Game nerve symbols derive from `NEW_NERVE` and `NEW_NERVE_ONEND` macros in the game source (for example, `NEW_NERVE(BossKameckVs1NrvBattleLv2, BossKameckVs1, BattleLv2)` maps to `nerve "BossKameckVs1.BattleLv2"` with its per-build address).

---

The sections below refine the language rules in full detail; the grammar under [Grammar](#grammar) is executable.

## Words

- **Reserved keywords** (cannot be used as mod identifiers): `use`, `pub`, `let`, `var`, `fn`, `return`, `if`, `else`, `while`, `for`, `in`, `break`, `continue`, `match`, `struct`, `enum`, `class`, `override`, `hook`, `wrap`, `replace`, `proceed`, `skip`, `state`, `states`, `go`, `wait`, `task`, `stop`, `on`, `option`, `true`, `false`, `none`, `self`, `result`, `as`, `and`, `or`, `not`, `extern`, `export`, `defer`, `test`, `expect`, `guard`, `start`, `log`, `ref`. (`const` and `is` are no longer keywords.) `state` written directly before a `.` is not the keyword: it names the [state service](../services/state.md) (`state.capture`, `state.State`).
- **Contextual keywords** (special only in specific grammar positions; usable as normal identifiers elsewhere): `before`, `after`, `every`, `override`, `of`, `until`, `frames`, `seconds`, `fact`, `optional`, `enter`, `update`, `exit`, `game`, `c`, `draw`, `layers`, `stage`, `frame`, `load`, and the content keywords `model`, `effect`, `sound`, `layout`, `text`, `font`, `movie`, `data`, `nerve` (which act as content literals only when immediately followed by a string literal).
- **Member and scope segments:** Any word is permitted after `::` or `.` (for example, `GameScene::start`, `GameScene::update`, `x.frames`, `p.0`).
- **Module paths:** `use` paths may contain reserved words (such as `use kit.player.state` or `use ./player/state`). Without `as`, the module binds under its final segment, and a reserved word immediately before `.` in an expression resolves to that imported module (`state.enter(...)`).
- **Game statics:** Qualified game statics use their C++ name (`GameSystem::sInstance`), so `game` is not reserved and `use svc.save.game` binds `game` cleanly.

## Lines

A newline terminates a statement, field, enum variant, literal entry, or `match` arm unless:
- It occurs inside `(...)` or `[...]` (newlines resume terminating inside nested `{...}` blocks).
- The line ends with an operator, `,`, `:`, `->`, `=>`, or an opening delimiter.
- The following line begins with `else` (except `else =>` inside `match`).

Inside `{...}` for literals, structs, enums, and `match` expressions, entries may be separated by `,`, newlines, or both. After a statement ending in a block's closing `}`, another statement may follow on the same line (`enter { ... } wait 180 frames`).

## Hooks: re-entry, replace's error path, threads, order

- **Recursive re-entry:** The per-hook re-entrancy flag clears immediately before `core->proceed(call)` and is restored afterward, ensuring recursive game functions—and overrides calling base methods under `every override of`—invoke every mod's hooks on each nested call.
- **`replace` error fallback:** If a `replace` hook raises a runtime script error, Nebula falls back via `core->proceed(call)` (running downstream wraps and the game function) rather than `invoke` (which would re-enter all hooks from the top).
- **Game-thread enforcement:** All LumaScript hooks, tasks, and handlers execute exclusively on the game thread. Generated entry guards check the thread first; invocations from other threads are skipped (`before` does not skip, `wrap` proceeds, `after` preserves the result) and log `S0901` once per hook. Calling an `export c fn` from C on another thread similarly skips execution, returns the zero value for its return type, and logs `S0901`; calling a library export off-thread attributes `S0901` to the caller without executing the library body. Because game metadata does not track which game functions run off-thread, off-thread hooks are diagnosed via `S0901` at runtime rather than at build time.
- **Cross-mod order:** Higher-priority mods in the player's load order wrap lower-priority mods: their `before` hooks run first, their `after` hooks run last (so their `result` wins), and their `wrap` hooks enclose lower-priority wraps.

## Handles across a stage change

Game objects end in two ways, both tracked automatically by `ref<C>`: individually when the destructor runs, and in bulk when a stage unloads (which frees most actors without invoking destructors). In either case, every `ref<C>` pointing to a freed object expires and returns `none` from `.get()`. Only classes derived from `NameObj` (or explicitly marked with a tracked lifetime in metadata) may be used with `ref<C>`; any other type fails compilation.

## Operators and precedence

Listed from lowest to highest precedence:

1. `??` (right-associative)
2. `or`
3. `and`
4. Prefix `not`
5. Comparisons: `==`, `!=`, `<`, `<=`, `>`, `>=` (non-chaining; `a == b == c` is a compile error)
6. Ranges: `..`, `..=`
7. Bitwise OR: `|`
8. Bitwise XOR: `^`
9. Bitwise AND: `&`
10. Shifts: `<<`, `>>`
11. Addition and subtraction: `+`, `-`
12. Multiplication, division, remainder: `*`, `/`, `%`
13. Prefix `-`, `wait`, `start`, `optional`
14. Type cast: `as` (binds tighter than all binary operators: `a as u32 * b as u32` parses as `(a as u32) * (b as u32)`)
15. Postfix: call `(...)`, index `[i]`, member access `.name`, optional chaining `?.name`, and force unwrap `!` (raises a runtime script error if `none`)

LumaScript has no prefix `!`, `&&`, `||`, or ternary `? :` operators. `x == none` and `x != none` work on any `T?` even when `T` does not support `==`.

## Calls: named arguments

Function calls list positional arguments first, followed by named arguments (`name: value`), such as `draw.tint(a, multiply: #FFFFFF, add: c)`. Passing an unknown parameter name, duplicating an argument, or omitting a required argument fails compilation.

Named arguments work on mod functions, LumaKit functions, and SDK services. Game functions accept positional arguments only because game metadata may omit parameter names. Enum variants with named fields are constructed using call syntax (`actor.Sensor.Body(radius: 70.0)`) with positional or named arguments. Mutable pass-by-reference arguments use `var x`.

## Null game pointers

Every game pointer result, pointer field read, and `const char *` value has type `T?` (or `text?`) unless metadata marks it non-null (derived from C++ reference types `T &`). Accordingly, `MarioAccess::getPlayerActor()` returns `MarioActor?` (yielding `none` when no player exists), and `none` can be passed to nullable pointer parameters (`initModelManagerWithAnm("Crumble", none, false)`). `self` inside hooks and classes is always non-null.

## Hook heads

A hook target may be written as `Class::name`, as a backtick-quoted overload signature (`` `MR::isNear(const LiveActor *, f32)` ``), or followed by a parameter list. Parameter lists accept bare names (`(actor, at, dist)`) or LumaScript-typed parameters (`MR::isInWater(at: vec3)`) to disambiguate overloads (matching zero or multiple overloads fails compilation and lists candidates). `-> name` binds the return value in an `after` hook; `-> type` annotates the return type in a `before` hook that uses `skip <value>`.

## Module level

Only top-level declarations may appear at module scope: `use`, `option`, `let`, `var`, `fn`, `struct`, `enum`, `class`, `task`, hooks, `on`, `states`, `test`, `extern`, and `export`. Module-level `let` and `var` initializers may be arbitrary expressions; they execute at mod startup in module order before `on start` (after all imports are bound). `const` has been removed—use module-level `let` (the compiler constant-folds constant initializers automatically). Bare statements at module scope are not allowed; place startup logic inside `on start { }`.

## Literals

- `[a, b]`: list literal; `{}`: empty map or set inferred from context; `{k: v, ...}`: map literal; `{a, b}`: set literal; `Name { field: v, shorthand }`: struct literal (capitalized type name or module-qualified such as `item.Item { ... }`), separated by `,` or newlines.
- Struct literals cannot appear directly in conditions of `if`, `while`, `match`, `guard`, or `for ... in` because `{` would be ambiguous with a block; wrap them in parentheses.
- **`json.Value`:** Literals (lists, maps with `text` keys, strings, numbers, booleans, and `none`) automatically convert recursively when expected as `json.Value`. `json.Value` provides `.text`, `.int`, `.float`, `.bool`, `.list`, `.map` (each returning `T?`), plus `.get(text) -> Value?` and `.at(int) -> Value?`.

## Conversions

`wrap(...)` is no longer a conversion—`wrap` is reserved strictly for hooks. Use `low_bits<T>(n)` to keep the low bits of an integer in type `T`. Built-ins that accept a type parameter (`json.decode<T>`, `low_bits<T>`) take `<T>` immediately before `(`; no other expressions accept type arguments (see [Not in LumaScript](not-in-lumascript.md)). Integer bounds are available as `u32.max`, `i16.min`, and so on.

## Options

`option <key>: <type>` binds an entry from `luma.json`'s `options` object by key. Expected LumaScript types match each option's `kind`:
- `toggle` -> `bool`
- `number` -> `int` when `default` and every present `min`, `max`, and `step` are whole numbers; otherwise `f32` (declaring `int` for a fractional option fails compilation)
- `text` -> `text`
- `choice` -> `text` (one of the declared `values`, usable directly in `match`)
- `key` -> `input.Action`

Options are read directly by identifier (`balls_at_once`); there is no `option("key")` function.

## Smaller words

- Prefer single canonical APIs: `filter` (no `retain`: write `balls = balls.filter(...)`), `set.add` (no `insert`), `filter(...).last` (no `last_where`), and `h.get() == none` (no `empty`).
- `map[K]` returns `V` (script error if absent); `map.get(K)` returns `V?`.
- Compare object views and service handles for identity with `same(a, b)` (no `same_stream`).
- `self` is valid only as the first parameter of a struct or class method; free functions declare explicit parameter names.
- `match` patterns accept integer, `text`, or `bool` literals, negated numeric literals, qualified enum variants (`E.Case(x)`, `E.Case { a }`), and tuples of patterns, with `else =>` as the catch-all arm (not `_ =>`). Each arm body is a single statement or block.
- Closure parameters must be typed; the return type may be omitted for void closures (`fn(i: int) { ... }`).

## `pending<T>` and text with placeholders

- Asynchronous operations (such as `fs.read`, `screen.choose`, `talk.ask`, and `cutscene.play`) return `pending<T>`. Only `wait` consumes a `pending<T>`, and `wait` is permitted only inside a `task`, a state body or `enter` block, or a wait-capable `on` handler (`on start` and service events, which the compiler lowers into tasks). Using `wait` in a regular `fn` or hook is a compile error. Dropping a `pending<T>` without `wait` emits note `S0097`.
- `text "Key"` looks up a localized mod message row and fills `{name}` placeholders via trailing named arguments (`text "Coop.Hosting"(address: outside)`). Every placeholder declared across all languages in that row must be supplied, with no extras; validation runs at compile time.
- Content literals require plain string literals without `{...}` interpolation (`nerve "{a}.{b}"` is a compile error).

## Grammar

```ebnf
(* G.1 tokens *)
IDENT    = letter_or_ "_" { letter | digit | "_" } ;          (* not a reserved word *)
GAME     = "`" { any but "`" and line end } "`" ;
NUMBER   = "0x" hex {hex|"_"} | "0b" bin {bin|"_"} | digit {digit|"_"} ["." digit {digit|"_"}] [exp] [suffix] ;
COLOR    = "#" hex*6 [hex*2] ;
STRING   = ["r"|"b"] '"' { char | "{{" | "{" expr "}" } '"' ;   (* "{...}" interpolates; not in r or b strings *)
comments = "//" ... line end | "/*" ... "*/" (nesting) ;
END      = line end | ";" ;

(* G.2 module *)
module   = { item END } ;
item     = use | option | ["pub"] ( binding | fn | struct | enum | class | task ) | hook | on | states | test
         | extern | export ;
use      = "use" ( "c" STRING | ["optional"] ( "." "/" WORD { "/" WORD } | WORD { "." WORD } )
           [ "." "{" IDENT { "," IDENT } "}" ] [ "as" IDENT ] ) ;
option   = "option" IDENT ":" type ;
binding  = "let" pattern [":" type] "=" expr | "var" IDENT ( ":" type ["=" expr] | "=" expr ) ;
fn       = "fn" IDENT params ["->" type] block ;
params   = "(" [ param { "," param } ] ")" ;
param    = ["var"] ( "self" | IDENT ":" type ["=" expr] ) ;   (* self: first, in a struct or class only *)
struct   = ["c"] "struct" IDENT "{" { ( IDENT ":" type ["=" expr] | fn ) SEP } "}" ;
enum     = "enum" IDENT "{" { IDENT [ ("(" | "{") { IDENT ":" type SEP } (")" | "}") ] SEP } "}" ;
class    = "class" IDENT ":" gname "{" { ( binding | "override" "fn" IDENT lparams ["->" type] block | fn | hook ) END } "}" ;
task     = "task" IDENT params block ;
hook     = ( "hook" ("before" | "after") | "wrap" | "replace" ) ["every" "override" "of"] gname [lparams]
           [ "->" ( IDENT | type ) ] block ;                    (* -> IDENT names an after's result *)
lparams  = "(" [ IDENT [":" type] { "," IDENT [":" type] } ] ")" ;
gname    = GAME | IDENT { "::" ["~"] WORD } ;                   (* WORD: any word, reserved or not *)
on       = "on" ( "start" | "stop" | "frame" | "load" | "option" IDENT | "stage" STRING | "draw" dotted
           | "layers" "->" type | dotted [ "(" [ IDENT { "," IDENT } ] ")" ] ) block ;
states   = "states" IDENT "for" IDENT "{" { ( "state" IDENT "{" { ( ("enter"|"update"|"exit") block | stmt ) END } "}"
           | "start" IDENT ) END } "}" ;                        (* exactly one start *)
test     = "test" ["game"] STRING block ;
extern   = "extern" "c" "fn" IDENT params ["->" type] ;
export   = "export" "c" "fn" IDENT params ["->" type] block ;
SEP      = { "," | END } ;                                      (* at least one between entries *)

(* G.3 types *)
type     = ( "(" type { "," type } ")" | "fn" "(" [ type { "," type } ] ")" ["->" type] | "ref" targs
           | ( GAME | IDENT { ("." | "::") IDENT } ) [targs] ) { "?" } ;
targs    = "<" type { "," type } ">" ;

(* G.4 expressions, loosest first *)
expr     = coalesce ;
coalesce = or_ [ "??" coalesce ] ;
or_      = and_ { "or" and_ } ;
and_     = not_ { "and" not_ } ;
not_     = "not" not_ | compare ;
compare  = range [ ("==" | "!=" | "<" | "<=" | ">" | ">=") range ] ;
range    = bor { (".." | "..=") bor } ;
bor      = bxor { "|" bxor } ;  bxor = band { "^" band } ;  band = shift { "&" shift } ;
shift    = sum { ("<<" | ">>") sum } ;  sum = product { ("+" | "-") product } ;
product  = unary { ("*" | "/" | "%") unary } ;
unary    = "-" unary | "wait" ( "until" expr | unary [ "frames" | "seconds" ] ) | "start" postfix
         | "optional" postfix                       (* a game function's call only: S0162 *)
         | postfix { "as" type } ;
postfix  = primary { args | "[" expr "]" | ("." | "?.") WORD [targs] | "!" } ;   (* targs only before "(" *)
args     = "(" [ arg { "," arg } ] ")" ;  arg = ["var"] expr | IDENT ":" expr ;   (* positional first *)
primary  = NUMBER | COLOR | STRING | "true" | "false" | "none" | "self" | "result" | "proceed" "(" ")"
         | "ref" args | if | match | "fn" params ["->" type] block | "(" expr { "," expr } ")"
         | "[" [ expr { "," expr } ] "]" | "{" { expr [":" expr] SEP } "}"
         | CONTENT STRING [args]                                (* plain STRING; args for "text" only *)
         | GAME | IDENT { "::" ["~"] WORD } | IDENT [targs] | dotted "{" { IDENT [":" expr] SEP } "}" ;
                                                                (* struct literal: capitalized last name; not in a condition *)
dotted   = IDENT { "." IDENT } ;
CONTENT  = "model" | "effect" | "sound" | "layout" | "text" | "font" | "movie" | "data" | "nerve" ;

(* G.5 statements *)
block    = "{" { stmt END } "}" ;          (* after a "}" the next stmt may follow on the line *)
stmt     = binding | fn | "return" [expr] | "break" | "continue" | "stop" | "skip" [expr] | "go" dotted
         | "defer" stmt | "log" ["fact" expr] expr | "expect" expr | "guard" conds "else" block
         | "while" cond_expr block | "for" pattern "in" cond_expr block | expr [ assignop expr ] ;
if       = "if" conds block { "else" "if" conds block } [ "else" block ] ;
conds    = cond { "," cond } ;  cond = ["let" pattern "="] cond_expr ;   (* cond_expr: no struct literal *)
match    = "match" cond_expr "{" { ( "else" | pattern ) "=>" ( block | stmt ) SEP } "}" ;
pattern  = "(" pattern { "," pattern } ")" | NUMBER | "-" NUMBER | STRING | COLOR | "true" | "false" | "none"
         | dotted [ "(" [ pattern { "," pattern } ] ")" | "{" [ IDENT { "," IDENT } ] "}" ] ;
assignop = "=" | "+=" | "-=" | "*=" | "/=" | "%=" | "&=" | "|=" | "^=" | "<<=" | ">>=" ;
```

---

## A `replace` off the game thread

Off-thread invocations execute no script hooks: `before` does not skip, `wrap` proceeds, `after` preserves the return value, and `replace` proceeds so the original game function runs and its return value stands. Each skipped hook logs `S0901` once.

## Match patterns

Enum variants in `match` arms must be qualified with their enum name (`Shape.Ball(r)`, `Shape.Box { w, h }`, `(Shape.Dot, 0)`). A bare identifier at the top level of an arm or tuple pattern is a compile error (`S0016`) so typos cannot silently act as catch-alls. Inside variant payloads, bare identifiers bind fields (`Shape.Ball(r)`). `_` is never a valid identifier or wildcard pattern (`S0010`/`S0021`); use `else =>` for catch-all arms. `let`, `if let`, and `for` accept binding identifiers as usual.

## Options: which values decide `int` or `f32`

A `number` option in `luma.json` resolves to `int` when `default` (always required) and every present `min`, `max`, and `step` field are whole numbers (omitted bounds are ignored). If any present value is fractional, the option resolves to `f32`.

## A struct literal in a condition

Struct literals cannot appear directly in conditions: `if Point { x: 1 } == p` fails at `{` (`S0014`), directing you to wrap the struct literal in parentheses. The parser also emits targeted suggestions when encountering C-style `&&` (`and`), `||` (`or`), or prefix `!` (`not`).

## What may be `none`, by evidence, both ways

- **Results and fields:** Pointer-typed results and fields default to `T?` unless game metadata proves them non-null.
- **Parameters:** Pointer parameters default to non-optional `T` unless metadata explicitly marks them nullable based on evidence:
  - The game function checks the pointer before dereferencing (`if (p)`, `p != nullptr`, `p == nullptr`).
  - The function only forwards the pointer to parameters already proved nullable.
  - A reviewed manual annotation with a documented rationale.
  Passing `none` or `T?` to a non-optional `T` parameter fails compilation (`S0067`), prompting you to unwrap with `if let`, `guard let`, or `??`. `var x` arguments are never null. Examples of nullable parameters include parameter 2 of `LiveActor::initModelManagerWithAnm`, parameters 3 and 4 of `MR::calcGravityVector(const LiveActor *, ...)`, and parameters 1 and 2 of `MR::getFirstPolyOnLineToMap`.
- **Interpolating `T?`:** String interpolation (`"{x}"`) rejects `T?` (`S0067`); write `{x ?? ...}` or unwrap first. Passing `T?` where `T` is expected produces the same error for both mod functions and game functions.
- **Pointer results never returning null:** Even if a function never returns null in practice (for example, `MR::getCurrentStageName`, which returns `""` before a stage loads), its `const char *` C signature still maps to `text?`, so write `MR::getCurrentStageName() ?? ""`.
- **Player availability:** No player actor exists during boot, on file select, or while a scene is initializing:
  - `MarioAccess::getPlayerActor()` returns `MarioActor?`, which evaluates to `none` until the player exists. Guard access with `if let p = MarioAccess::getPlayerActor() { ... }`.
  - Safe query helpers that handle a missing player gracefully include `MR::getPlayerPos`, `getPlayerCenterPos`, `getPlayerRotate`, `getPlayerShadowRotate`, and `getPlayerGravity` (return `none` as `vec3?`); `getPlayerHitRadius` (returns `0`); `isPlayerInAreaObj` (returns `false`); and `getPlayerUpVec`, `getPlayerFrontVec`, `getPlayerSideVec`, and `getPlayerGroundPos` (leave their output parameter unchanged).
  - All other `MarioAccess` and `MR` player functions assume a live player and will crash the game if called without one—always guard them with `holds("player")` or `if let p = MarioAccess::getPlayerActor()`.

## Nested wraps

Under `every override of`, a base method's `wrap` executes inside an override's `wrap`. When modifying module-level state around `proceed()`, always save and restore the previous value (`let was = current; current = self; proceed(); current = was`) rather than resetting unconditionally to `none`.

- In an `after` hook, `-> IDENT` immediately before `{` binds the result variable (even if the identifier happens to be a type name like `bool`, since the return type is fixed by the game signature). Any other token sequence after `->` parses as a type.
- `on draw <dotted>` accepts any dotted path (`d.Point.Hud` after `use draw as d`). Any `on <word>.<...>` parses as a service event path (`on stage.entered`, `on frame.x`); `start`, `stop`, `frame`, `load`, `stage`, `layers`, and `draw` act as built-in lifecycle keywords only when not followed by `.`.
- `log fact` recognizes `fact` as a keyword only when immediately followed by the start of a value expression (string, number, identifier, color, game name, `true`, `false`, `none`, `self`, `result`). Expressions like `log fact + 1` or `log fact.n` log a variable named `fact`. When the fact key begins with a string literal, `+`-concatenated terms belong to the key (`"hits_" + n`) and the following expression is the value (allowing values starting with `(`, `[`, or `-`, such as `log fact "odd" (n & 1) != 0`). Otherwise, the key is a single expression (`log fact name_of(k) v`).
- Trailing commas are disallowed before `)` and `]` in parenthesized/bracketed lists (parameters, arguments, lists, tuples, function types, patterns, event parameter lists), but allowed before `}` in brace-delimited `SEP` lists.
- Only a block's closing `}` permits another statement on the same line; struct literals, maps, `match` expressions, and declarations require a newline or `;` before the next statement.
- Hook and override parameter lists (`lparams`) allow only names with optional types; `var` and default values are rejected.
- `use` supports `.{names}` on local module paths and `as` on every import form.
- When closing type arguments, tokens starting with `>` split off their leading `>` (so `list<int>= []` and `map<text, list<int>>= {}` parse cleanly).
- Every `states` block must have exactly one `start` line (`S0020`).
- **Nesting depth (`MAX_DEPTH = 512`):** Each nested delimiter, block, nested type, nested pattern, `not`, unary `-`, `wait` argument, `defer` body, interpolation expression, or chained binary/postfix node counts toward the 512-level limit (`a + b + c` is depth 2; `x as A as B` is depth 2). Exceeding the limit reports `S0022` and continues parsing. The compiler runs on a dedicated 64 MB worker stack so every valid program under the limit parses reliably.
- Structs and enums share the same 512-level field nesting limit (including recursive cycles through `list<S>`), reporting `S0022` once on the root type and skipping deeper checks on the cycle.
- The lexer preserves newlines after `>` and `>>` so type annotations ending in `>` terminate lines (`items: list<int>`, `target: ref<Actor>`, `var m: map<text, list<int>>`), while the parser skips newlines after binary `>` and `>>` operators (`a >` / `b` still parses as one comparison).
- String interpolations (and nested strings inside them) must close on the same line (`S0004`).
- A single leading UTF-8 BOM is ignored; `CRLF` and lone `CR` both terminate lines.
- Non-ASCII letters inside identifiers (`café`) report `S0023` once for the token and continue parsing as an identifier.
- Diagnostic codes `S0001`–`S0024` are localized via `LumaLink.Script.*` in all 14 languages; runtime codes start at `S0901`. When two diagnostics occur at the exact same source location, only the first is emitted.
- Type arguments must appear on the same line as the call's `(` (`S0025`).

## Type arguments at a line end

Splitting a generic built-in call's type arguments and opening `(` across lines (`json.decode<list<int>>` followed by `(data)` on the next line) triggers `S0025` at `(` and recovers as a call. Shift comparisons such as `a < b >>` followed by `(c)` continue to parse as `a < (b >> (c))`.

## What the checker reads

The following sections specify type-checking behavior inside function bodies (`S0047`–`S0100`, localized in all 14 languages).

## Strings

- **Escape sequences:** `\n`, `\t`, `\r`, `\0`, `\\`, `\"`, `\'`, `\{`, `\}`; `\xHH` (below `0x80` in `text`, any byte in `b"..."`); `\u{H}` through `\u{HHHHHH}` (valid Unicode scalar values, excluding surrogates). Any other escape triggers `S0093`. Raw strings (`r"..."`) perform no escaping. Because the lexer consumes `\u{...}` as one escape, its `{` does not start interpolation.
- **String building:** Combine text via interpolation (`"{a}{b}"`) rather than `+`. Formattable types are numbers, `bool`, `text`, `json.Value`, vectors, `quat`, `color`, `mat34`, mod/game enums, and lists/sets/maps/tuples of formattable types. Interpolating `T?` triggers `S0067`; non-formattable types trigger `S0080`.
- `t.bytes` returns the UTF-8 byte sequence of `t` as `bytes`.

## Operators

| Operator | Operands | Result |
|---|---|---|
| `+`, `-`, `*`, `/`, `%` | Two numbers of the same type | Same numeric type |
| `+`, `-` | Two vectors of the same dimension | Same vector type |
| `*`, `/` | Vector and `f32` (`f32 * v` also valid for `*`) | Same vector type |
| `+` | Two `color` values | `color` |
| `*` | `color` and `f32` | `color` |
| `&`, `\|`, `^` | Two integers of the same type | Same integer type |
| `<<`, `>>` | Integer shifted by any integer type | Left operand's integer type |
| `==`, `!=` | Two values of the same comparable type | `bool` |
| `<`, `<=`, `>`, `>=` | Two numbers of the same type, or two `text` values | `bool` |
| `..`, `..=` | Two integers of the same type | Range |
| `and`, `or`, `not` | `bool` | `bool` |
| `??` | `T?` and `T` (or `T?`) | `T` (or `T?`) |

- `%` computes truncated remainder toward zero, preserving the left operand's sign (`-7 % 2 == -1`). Floating-point `%` is exact (`-7.5 % 2.0 == -1.5`), yielding `NaN` if the divisor is zero.
- A numeric literal adopts the type of its peer operand (`x + 1` with `x: u8` produces `u8`; `1.5 * v` produces `f32 * vec3`). Two literals default to `int`, or `f32` if either is a float. Binary mismatches emit `S0065`; unary mismatches emit `S0066`.
- **Comparable types (`==`, `!=`, `list.contains`):** All types except functions, object views, game arrays, service handles, classes, tasks, `pending`, and content literals. Containers, optionals, tuples, structs, and enums are comparable when all contained fields are comparable (self-referential structs via lists compare by their remaining fields). Use `same(a, b)` for object views and service handles (`S0073`).
- `x == none` and `x != none` require an optional `T?`; applying them to a non-optional value emits `S0086`.

## Built-in calls

| Call | Parameters | Return type |
|---|---|---|
| `min`, `max`, `clamp` | Numbers of the same type | Same numeric type |
| `abs` | Signed integer or float | Same numeric type |
| `sqrt`, `sin`, `cos`, `atan2` | Floats of the same type (literals default to `f32`) | Same float type |
| `lerp(a, b, t)` | Two floats, vectors, or colors of the same type, plus `t` (`f32` or matching float type) | Type of `a` |
| `dot`, `length` | Vectors of the same dimension | `f32` |
| `cross` | Two `vec3` | `vec3` |
| `normal` | Any vector | Same vector type |
| `hash32(t)` | `text` | `u32` |
| `low_bits<T>(n)` | Integer type `T`, any integer `n` | `T` |
| `vec2`, `vec3`, `vec4`, `quat` | 2, 3, 4, or 4 `f32` arguments | Matching vector or quaternion |
| `color(r, g, b)`, `color(r, g, b, a)` | `f32` channels in `0..1` | `color` |
| `same(a, b)` | Related object views, mod class instance and base view, `nerve` and `const Nerve *`, or two handles of the same service type (all may be `T?`) | `bool` |

Built-in functions accept positional arguments only. Bare `json` is not a value (`S0083`).

## json

- **JSON-compatible types:** `bool`, numbers, `text`, `json.Value`, vectors, `quat`, `color`, `mat34`, game enums; lists, sets, optionals, and tuples of JSON data; maps keyed by `text`, integers, `bool`, or enums with JSON values; mod structs and enums whose fields are JSON data. Value game structs are excluded because they may contain pointers (copy needed fields into a mod struct instead). Object views, `ref<C>`, functions, `bytes`, tasks, `pending`, classes, and service handles are rejected (`S0094`).
- **JSON encoding (`json.decode` uses the exact inverse):**

  | Value | JSON representation |
  |---|---|
  | `bool`, number, `text` | `true`/`false`, JSON number (integers serialized exactly, even past `2^53`), JSON string |
  | `none` | `null` |
  | `vec2`, `vec3`, `vec4`, `quat` | `[x, y]`, `[x, y, z]`, `[x, y, z, w]`, `[x, y, z, w]` |
  | `color` | `[r, g, b, a]` (each channel `0..1`) |
  | `mat34` | `[[...], [...], [...]]` (3 rows of 4) |
  | List, set, or tuple | JSON array |
  | Map | JSON object (integer keys in decimal, `bool` as `"true"`/`"false"`, enum keys by variant name) |
  | Mod struct | JSON object keyed by field name |
  | Unit enum variant | String variant name (`"Walk"`) |
  | Payload enum variant | `{"Case": {fields by name}}` |
  | Game enum | Variant name (first declared name for aliased values) |

  Encoding `NaN` or infinite floats raises runtime script error `S0917`. When decoding objects, unknown keys are ignored, missing fields use their defaults if present, and missing required fields cause `json.decode` to return `none`.
- Literals in a `json.Value` position convert recursively; non-literal expressions nested inside them must be JSON-compatible.
- `json.encode(x)` serializes JSON-compatible values (reading bare list/map literals as `json.Value`) to `text`.
- `json.decode<T>(data)` parses `text` or `bytes` into `T?` (returning `none` on parse or schema mismatch).
- `json.Value` accessors `.int` (`i32?`) and `.float` (`f32?`) return `none` if the value is not numeric or does not fit (for example, out-of-range integers or fractional values for `.int`). `.text`, `.bool`, `.list`, `.map`, `.get(k)`, and `.at(i)` follow the same optional pattern.

## Calls

- Named arguments may include `var` (`name: var x`).
- **Game overload resolution:** Filters overloads matching the argument types (`S0058` if none match). If multiple match, prefers exact matches (integer literals match `i32` exactly, float literals match `f32` exactly—matching C++ for integers while defaulting floats to `f32`). If still ambiguous on a view, prefers matching `const` qualification. Remaining ambiguity fails with `S0059` listing all candidates; disambiguate with a backtick-quoted signature.
- **Members vs. statics (`luma_functions.json`):** Member functions must be called on a receiver (`actor.appear()`) or via qualified name on `self` inside a matching class or hook (`LiveActor::appear()`); calling them without a receiver emits `S0100`. Static and free functions take no receiver. If `luma_functions.json` is absent, note `S0033` is emitted once per name and calls are accepted as written.
- Game overloads with no callable forms (such as variadics) emit `S0090`; individual unmarshalable parameters or return types emit `S0060` or `S0061` with the specific reason.
- Unmarked pointers to numbers, vectors, or enums cannot cross; non-const `T &` parameters require `var x` (`S0062`, `S0063`).
- Game functions taking a record by pointer or reference require a live view, never a copied value struct (`let b = a.mBox` creates a copy and triggers `S0098`; pass `a.mBox` directly as in `MR::useBox(a.mBox)`).

## `as`

`as` converts between numeric types, between game enums and integers in both directions, and from dataless mod enums to integers. All other casts fail with `S0069`.

## The game's enums

- In expressions, reference game enum values as `Mode::Walk` (unscoped global enums may also be written unqualified, such as `Walk`); values of unnamed enums have type `int`.
- In `match` patterns, write enum paths with `.` (`Mode.Walk`), since patterns do not use `::`. Missing-case diagnostics (`S0068`) format cases the same way. Aliased enumerators sharing a numeric value count as a single case for exhaustiveness.
- `as` converts game enums to and from integer types.

## Places

Valid assignment targets (`=`, `+=`, and `var` arguments) are: `var` locals; fields, vector components (`v.x`), tuple elements, or indexed elements (`list`, `map`, `bytes`) of a writable place; fields of a mod class; parts of `self` inside a `var self` struct method; members of `self` inside a class or hook; mutable game fields, globals, and array elements accessed through a non-const view; and `result` inside `after`/`wrap`/`replace` hooks. Attempting to write anywhere else triggers `S0064` (`let` bindings, non-`var` parameters, options, temporaries, `self` itself, `const` game members, `const` views, or closure-captured variables).

- **Constant literal expressions:** Pure literal expressions (`1 + 2`, `1 << 4`, `(1 << 4) - 17`) adopt the expected numeric type (including integer literals in float contexts), defaulting to `int` (or `f32` if any literal is a float). Integer literal expressions evaluate at compile time and check range against the target type (`let x: u8 = 200 + 100` emits `S0050` for `300`). In bit shifts, a literal left operand adopts the target type or `int`, never the shift count's type (`1 << n` with `n: u8` has type `int`).
- **`const` overload tie-breaking:** When `const` and non-`const` overloads both match, a `const` view selects the `const` overload and a mutable view selects the non-`const` overload.
- **Float literals:** Float literals match `f32` exactly (unlike C++, which defaults to `double`), matching the game's `f32`-based math APIs.

## Flow, as the checker reads it

The following sections specify LumaLink's control-flow, lifetime, and suspension checks.

## Returns and `guard`

- Every function, struct/class method, exported function, non-void closure, local `fn`, and `on layers` handler with a return type must terminate on every path with `return value` or an unbreakable `while true` loop (a `break` inside a nested inner loop does not break the outer loop). `if` and `match` terminate only when every branch terminates (`if` without `else` never terminates). Reaching the closing `}` emits `S0101` naming the expected return type.
- A `guard` `else` block must exit on every path via `return`, `stop`, `break`, `continue`, `go`, `skip`, or an exhaustive branching statement (`S0102` at the `else` block's `{`).
- Hook-specific return rules for `wrap` and `before` are covered under **A hook's body** below.

## Views

A **view**—any game class instance, game array or field group, or mod class instance—cannot outlive its enclosing statement. Attempting to store a view in any of the following positions emits `S0103` with the corresponding reason:

- Module-level `let` or `var` (`Script.Keep.Module`).
- Struct field, enum variant field, or class field (`Script.Keep.Field`).
- Task parameter, since tasks run on subsequent frames (`Script.Keep.Task`).
- Deferred closure capturing an outer view, `self`, or member through `self` (`Script.Keep.Closure`). Immediate built-in closures (`filter`, `map`, `any`, `all`, `sum`, `sort_by`) execute synchronously within the statement and may capture views, though nested deferred closures inside them may not.
- Local declared in a state body and read inside `update` or `exit` on later frames (`Script.Keep.State`).

View restrictions propagate recursively through `?`, tuples, lists, sets, and maps: a local `list<Kuribo>` is permitted within a single statement or frame, but cannot be stored anywhere a single view is disallowed.

Plain value game structs (no vtable, crossing by value) are copied when read through a view or `?.` (`let b = a?.mBox` yields `Box?`) and are not views.

To retain a reference to a game object across frames or callbacks, wrap it in `ref(x)` and dereference with `h.get()`, which returns `none` after destruction.

## `wait`

- **Allowed contexts:** `wait` is allowed inside a `task`, a state body or `enter` block, `on start`, `on stage`, `on option`, `on <service>.<event>` (lowered into tasks when they contain `wait`), and `test game`. It is forbidden inside `fn`, hooks, closures, state `update`/`exit` blocks, `on stop`, `on frame`, `on load`, `on draw`, `on layers`, and plain `test` blocks (`S0105`, `Script.Wait.Where`).
- **Statement position:** `wait` must be the first operation evaluated in its statement so no temporary subexpressions live across suspension. It may stand as an expression statement, the initializer of `let`/`var`, the right-hand side of `=`, or the condition of `if`/`guard`, optionally wrapped by immediate outer operations that evaluate after it (`wait p ?? ""`, `(wait p).name`, `wait p as int`, `not wait p`, `(wait p).f(x)`). Embedding `wait` inside larger expressions (`1 + wait p`, `f(wait p)`, `x += wait p`) fails with `S0105` (`Script.Wait.Inside`); extract the awaited value into a separate `let` binding first.
- **Views across `wait`:** Using a local view created before a `wait` after that `wait` emits `S0104` once per local, naming the wait line. This includes:
  - Views read on a later iteration of a loop that contains `wait`.
  - Views referenced in a `wait until` predicate (evaluated on subsequent frames).
  - The iterated view collection of a `for` loop whose body waits.
  - The target view of an assignment whose right-hand side waits (`a.x = wait p`).
  Tasks have no `self`. Inside a `states` block for a class, `self` belongs to the state machine's actor and remains valid across `wait`.

## `defer`

Code inside `defer` must complete normally without escaping its enclosing scope: `return`, `stop`, `go`, `skip`, `wait`, and `break`/`continue` targeting an outer loop are all rejected (`S0106`). Loops wholly inside the `defer` statement may `break` and `continue` normally.

## The `time` service in LumaScript

## `use svc.time`: the table as it is

- Functions match the C header directly with `mod` supplied automatically by the compiler: `time.now -> time.Now`, `time.monotonic_ns -> i64`, `time.wall -> time.Wall`, `time.set_rate(rate: u32)`, `time.hold`, `time.release`, `time.step(count: u32) -> bool`, `time.timer(clock: time.Clock, after: u64, every: u64, fn(count: u32)) -> time.Timer?`, and `time.cancel(timer: time.Timer)`.
- Status mapping: `set_rate`, `hold`, `release`, and `cancel` return void (misuse is logged by the service); `step` returns `false` on `LUMA_E_BUSY` (another mod holds time or the game is loading) and `true` on `LUMA_OK`; `timer` returns `none` if refused; `now` and `wall` cannot fail.
- Type naming (shared across all services): `Luma<Service><Name>` structs and enums become `<service>.<Name>` (`time.Now`, `time.Wall`, `time.Clock.Frames`/`.Steps`/`.Nanoseconds`, `time.State`), and handles become `<service>.<Name>` (`time.Timer`). Leading `size` and `reserved` fields are hidden—the compiler sets `size` for the imported minor version and zero-initializes `reserved`.
- `time.on_frame` and `time.on_step` cannot be called directly; use `on frame` and `on step` instead (`S0108`, `Script.Svc.Handler`).

## `on frame` and `on step`

- `on frame { }` runs at the beginning of each presented frame (even while game time is held) in mod load order, before the mod's tasks advance. Each module may define at most one `on frame` (invoked in module order). `on start`, `on stop` (reverse module order), `on mods.stopped`, and `on mods.cut` likewise allow one definition per module.
- `on step { }` and `on step(now: time.Now) { }` register a mod-wide handler (at most one per mod) bound to `time.on_step`, running once per simulation step before scene update (0 times on a held frame, up to 16 times at high speed). `now` carries the current step's `step` and `step_in_frame`. Duplicate `on step`, `on load`, or `on layers` handlers across a mod—or duplicate per-module `on frame`, `on start`, `on stop`, `on mods.stopped`, or `on mods.cut` handlers—emit `S0109` (`Script.On.Twice`).
- `on mods.stopped(gone)` (untyped or `u64`) handles LumaKit/library consumer teardown (when a mod that called this library stops). To handle `svc.mods`'s `STOPPED` event, annotate the parameter type explicitly: `on mods.stopped(e: mods.StoppedEvent)`.
- `on mods.cut(name)` (untyped or `text`) runs when a fault in another mod aborts a call into this mod while this mod remains active (`LumaModInfo.cut`; see [When a mod fails](../../concepts/when-a-mod-fails.md)). It runs once on the faulting thread before any other code in this mod executes, passing the aborted export name (or `""`). The runtime restores internal error-reporting and scratch state beforehand so the handler can clean up mod state. It cannot `wait`, and runs per module in module order.
- Calling a function value owned by another mod dispatches through `LumaCore.call_mod`: if the callback faults, the owning mod is disabled and the call returns the zero/empty value for its return type; if it raises a script error, the error logs against the owner and returns the empty value while the caller continues. Local function values call directly without boundary overhead.
- `on step` cannot `wait` (`S0105`, `Script.Wait.Where`) and is never lowered into a task, though it may `start` one.

## `wait N frames` and `wait N seconds`

- `wait N frames` counts presented frames and continues advancing even while simulation time is held. `wait 0 frames` resumes on the next frame pass.
- `wait N seconds` counts simulation steps at 60 steps per second (`ceil(N * 60)` steps, where `N` is a non-negative `int` or `f32`). It respects the simulation rate and pauses when the game pauses. For wall-clock delays, use `wait until time.monotonic_ns >= end`.
- Implementation: the mod's frame pass reads `time.now` once per frame, resuming frame waits against `frame` and second waits against `step`. Waits do not consume any of the 64 per-mod `time.timer` slots. Any mod that uses `wait` automatically imports `time` 1.0 (requiring no permission).
- To schedule delayed or repeating actions, write a `task` with `wait` (and a loop for periodic work).

## `on time.timer` is refused

Although service event syntax allows `on time.timer(...)`, timer events dispatch exclusively to the callback passed to `time.timer(...)` rather than to a mod-wide handler. Writing `on <service>.<event>` for any per-request event emits `S0107` (`Script.On.PerRequest`).

## Codes

The rules above correspond to `S0107` (`Script.On.PerRequest`), `S0108` (`Script.Svc.Handler`), `S0109` (`Script.On.Twice`), and `S0105` (including `on step`), localized in all 14 languages.

## Hooks, tasks and states as the checker reads them; `is_state`; `keep`/`kept`

For usage overviews, see [Hooks](hooks.md), [Tasks](tasks.md), and [State machines](state-machines.md). The rules below detail how LumaLink validates hook heads, hook bodies, state transitions, and reload persistence.

## A hook's head

- **Target resolution:** `Name::function` resolves in priority order by: backtick-quoted signature (`` `MR::isNear(const LiveActor *, const Vec3f &, f32)` ``), parameter count, and explicit parameter types (matching call overload rules). Unknown names emit `S0047`; mismatched parameter counts emit `S0112`.
- **Parameter typing:** Numbers, value types, enums, and value structs map identically to calls; pointers to numbers, values, or enums map to mutable `T?` (`none` for `NULL`); `const T &` is read-only; object pointers map to views. Explicit parameter type annotations must match the resolved signature.
- **`self`:** Available for member functions, constructors, and destructors; unavailable for free and static functions.
- **Allowed hook kinds:** General functions allow `before`, `after`, `wrap`, and `replace`; constructors, destructors, and notification-only functions allow only `before` and `after` (`S0113`). `every override of` requires a virtual method (`S0114`). Hooks declared inside a `class` must target a member of that class's base game class or ancestor (`S0115`).
- **Return values:** `-> name` binds the result in the body; `-> T` asserts its type. Void functions reject any return binding, type, assignment, or valued `skip` (`S0116`). Pointer and reference results are assignable.
- **Strings:** `const char *` parameters arrive as `text?`; assigning a new value writes an interned copy (`lumart_text_keep`) before `proceed()` in `wrap` or upon exit in `before` (only if mutated, and never on script error). `const char16_t *` return values accept `text`/`text?` via an interned UTF-16 copy (interior NUL bytes raise `S0918`).
- **Unreachable parameters:** Unmarshalable parameters may be ignored with `_` (passed through untouched by the kernel) or omitted by omitting the entire parameter list; naming them emits `S0060`.

## A hook's body

- `skip` is allowed only directly inside a `before` hook body (`S0117`): bare `skip` for void functions (`S0118`) and `skip v` with a value of the return type for non-void functions (`S0119`).
- `result` is allowed only directly inside `after`, `wrap`, or `replace` hook bodies, never inside nested closures (`S0120`). Reading `result` in `wrap` or `replace` on a path before `proceed()` or `result = v` emits `S0124`.
- `proceed()` is allowed only directly inside a `wrap` body (`S0121`) and may execute at most once along any path, including loop back-edges (`S0122`).
- Every exit path (implicit end or `return`) of a non-void `wrap` or `replace` must produce a return value via `proceed()` or `result = v` (`S0123`).
- Accessing `self` in a constructor's `before` hook (before initialization) or a destructor's `after` hook (after destruction) emits `S0128`.

## `stop`, `go` and `is_state`

- `stop` is permitted only inside a `task`, a `states` machine, or a wait-capable handler (`S0125`).
- `go S` transitions within the enclosing state machine; `go M.S` transitions from a machine, method, or hook of machine `M`'s class (`S0126` elsewhere). Using unqualified `go S` from a class method emits `S0130` listing the class's machines. Each state may declare at most one `enter`, `update`, and `exit` block (`S0129`).
- `is_state(S)` and `is_state(M.S)` return `bool`, evaluating to `true` while machine `M` is in state `S`. Scope and qualification rules match `go` (`S0126`, `S0127`, `S0130`); passing a runtime expression instead of a state name emits `S0131` (for example, `not is_state(OrbKingStates.Dizzy)`).
- Diagnostic messages map by code (`Script.S0109`, etc.) across all 14 languages. `S0109` reports the file and line of the first declaration (`first`, such as `src/main.lum:12`). `S0110` catches negative literal waits at compile time (`wait -N frames`/`seconds`); runtime negative waits trigger `S0902`.

## `keep` and `kept`

- `keep(value) -> bool` (valid only directly inside `on stop`) JSON-encodes `value` and stores it via `LumaCore.keep` for Dev Mode hot-reloads. Returns `true` on success, or `false` (and logs a notice) if the encoded payload exceeds 1 MiB. If called multiple times, the last call wins.
- `kept<T>() -> T?` (valid only directly inside `on start`, before any `wait`, since stored bytes expire once `start` returns) decodes the payload saved by the previous reload as `T`, returning `none` if nothing was saved or if schema decoding fails (decoding mismatches also log a notice).
- Calling `keep` or `kept` outside those contexts emits `S0132` (`Script.Keep.Stop`, `Script.Kept.Start`); non-JSON types emit `S0094`. Both are standard names and can be shadowed by local mod declarations.

## Codes

The hook, state, and reload-persistence checks correspond to `S0112`–`S0132` along with sub-phrases `Script.Result.Before`/`NotHook`, `Script.Proceed.NotWrap`/`Replace`, `Script.Self.NotYet`/`Gone`, `Script.Keep.Stop`, and `Script.Kept.Start` in all 14 languages.

## Services as the checker reads them from their headers

LumaLink derives every SDK service interface mechanically from its C header using the uniform rules below (`time` serves as the reference example). Anything not declared in the target metadata reports `S0047` rather than guessing.

## Where a face comes from

- `use svc.<name>` requires a matching entry in the target metadata's `services` list and the corresponding `luma_<name>.h` header from the bundled SDK (`native/include`). Dotted sub-services (such as `system.clipboard`) live in the top-level service's header (`luma_system.h`).
- Header formatting is verified by LumaLink's automated mirror tests during LumaLink builds so malformed headers never surface as modder errors.

## Names

- Service struct `Luma<Name>Service` exposes methods as `<name>.<member>` (excluding `base`; `mod` is supplied automatically).
- Using the service's CamelCase prefix (`LumaSystemClipboard` for `system.clipboard`), structs `<Prefix><T>` and named enums `<Prefix><T>` map to `<name>.<T>`. Enum variants strip their common `LUMA_..._` prefix and convert to CamelCase (`LUMA_TIME_FRAMES` -> `time.Clock.Frames`, `LUMA_SYSTEM_D3D12` -> `system.Renderer.D3d12`).
- Event enum `<Prefix>Event` defines lowercase event kinds `<name>.<kind>`.
- Integer `#define LUMA_<NAME>_<C>` macros and unnamed enum members map to uppercase constants `<name>.<C>` (such as `time.TIMERS_MOST`).

## Parameters, after `mod`

| C parameter signature | LumaScript mapping |
|---|---|
| Numeric type or `bool` | Same type |
| Named service enum | Matching service enum |
| `const char *x` (without trailing length) | `text` (interior NUL raises `S0918`) |
| `const char *`, `const void *`, or `const uint8_t *` followed by `uint64_t` | Single `text` (for `char`) or `bytes` argument; length passed automatically |
| `const <Prefix><T> *` | Struct by value (`size` populated and `reserved` zeroed automatically); optional `T?` if the header comment documents `null:` |
| `<Prefix><T>` by value, or `LumaColor` | Struct by value; `color` (packed as `0xRRGGBBAA`) |
| `X fn, void *user` (`typedef void (*X)(void *user, args...)`) | Single `fn(args)` callback retained until mod stop and invoked via a compiler trampoline (for example, `draw.at`) |
| Typed handle `<Prefix><K>` (`typedef` of `LumaHandle`) | `<name>.<K>` |
| Untyped `LumaHandle` | `<name>.Request` |
| `LumaEventFn fn, void *user` | Single callback closure argument |
| Non-const pointer to number, enum, or struct | Output value (omitted from arguments; returned in result) |
| `char *`, `void *`, or `uint8_t *` followed by `uint64_t` | Output buffer returned as `text` or `bytes` |

Functions with any other parameter form are excluded from LumaScript (`S0060`, `ServiceParam`) while remaining callable from C mods.

## Results

- **Status filtering:** Header comments list every returned status. Programmer errors (`ARGUMENT`, `THREAD`, `HANDLE`, `LIMIT`) are reported directly by the service and `CANCELLED` never reaches running code; neither is surfaced as a script return value. Remaining `LUMA_E_*` codes are operational answers.
- **Output values:** A single output maps to `T`; multiple outputs map to a tuple. Output buffers (`text` or `bytes`) are queried for required length first (`NULL`, `0`) and then populated.
- **Synchronous return mapping (without `LUMA_PENDING`):**
  - `int32_t` status with no operational answers: returns outputs (or void); misuse yields zero/empty values after logging.
  - `int32_t` status with operational answers: returns `T?` wrapping outputs (`none` on error/answer), or `bool` (`true` for `LUMA_OK`) when there are no outputs.
  - Non-status `int64_t`, `uint32_t`, or `uint64_t`: returns the integer directly.
  - Length-returning `int64_t` with operational answers (such as `save.get`): folded into the output buffer's `T?`.
- **Asynchronous operations (`LUMA_PENDING`):** See [Requests and their events](#requests-and-their-events).

## Requests and their events

- A request function taking `LumaEventFn fn, void *user` and `LumaHandle *out` can be invoked in two ways:
  - **Callback form:** `f(args, fn(e: <name>.<Kind>Event) { })` returns `<name>.<K>?` (`none` if refused) and dispatches the closure at frame start for each event (subject to [Views](#views)). The event struct exposes `status: svc.Answer?` (`none` on `LUMA_OK`), `value: u64`, and `flags`.
  - **Awaitable form:** `f(args) -> pending<R?>` (available when the header documents that the request closes after delivering its event). `R` is the event's `value` (`u64`) or its paired take payload (below), evaluating to `none` on any error or refusal.
- **Take functions:** Any service member documented as callable `inside the <KIND> event's call` is invoked automatically by the runtime rather than exposed directly to scripts: its extracted `text` or `bytes` populates `e.data` in callbacks and serves as `R` for awaited requests.
- **`svc.Answer`:** Shared status enum across all services (`Denied`, `Absent`, `NotFound`, `Exists`, `Io`, `Timeout`, `Closed`, `Memory`, `Busy`, `Format`, `TooLarge`, `Unreachable`, `State`), covering every operational `LUMA_E_*` code.
- `cancel(LumaHandle)` maps to `<name>.cancel(h)` returning void.

## Handlers and codes

- `on <name>.<kind>(e) { }` binds mod-wide service events (event kinds not claimed by any request comment). Using `on` for a per-request event emits `S0107`.
- Members documented with `set by on <x>` (such as `time.on_frame` and `time.on_step`) are registered via `on` and cannot be referenced or called directly (`S0108`).
- Literal arguments outside documented header ranges (`<param>: <a> to <b>`, such as `time.step` `1..=16` and `time.set_rate` `1..=16000`) fail at compile time with `S0111`.
- Importing a service without declaring its required permission in `luma.json` fails validation with `L506` at the `use` line.

## `time` read from its header

- `time.now -> time.Now`, `time.wall -> time.Wall`, `time.monotonic_ns -> i64`, `hold`, `release`, `set_rate(rate: u32)`, and `step(count: u32) -> bool` match the [time](../services/time.md) service specification.
- `time.timer(clock: time.Clock, after: u64, every: u64, fn(e: time.TimerEvent)) -> time.Timer?` passes an event record whose `e.value` holds the firing count, matching the uniform request event shape.
- `time.Clock`, `time.State`, and `time.Timer` derive directly from `LumaTimeClock`, `LumaTimeState`, and the timer handle typedef.

## Codes

The service header checks above emit `S0107`, `S0108`, and `S0111`, localized across all 14 languages.

- Synchronous handle creators (returning `LUMA_OK` without `LUMA_PENDING` or a callback, such as `content.fx.start` writing `LumaContentFxEffect *out`) return the handle directly (`content.fx.Effect`); failures report an error and yield a zero handle (subsequent calls report `LUMA_E_HANDLE`).
- Each request's event kind is extracted from `a <KIND> event follows` (or `an <KIND> event follows`) in its header comment, yielding `fn(e: <name>.<Kind>Event)`. Requests with missing or unknown event kinds are rejected (`S0060`, `ServiceParam`). Requests may not declare output pointers other than their handle.
- `LumaColor` packs `color` channels (`0..1`) into `0xRRGGBBAA` via `round(c * 255)`.
- Multi-table headers (such as `luma_mods.h` for `mods`, `mods.ids`, and `mods.install`) declare each service name via `#define LUMA_<X>_NAME "<a.b>"`; parent services do not inherit symbols from dotted child services.
- Shared status codes (`ARGUMENT`, `CANCELLED`, `THREAD`) are omitted from per-member comments and never alter return types.

## Streams

- A service function accepting `LumaEventFn fn, void *user` whose header comment contains `events: KIND(fields), KIND(fields)` defines a **stream**—a persistent handle (or listener plus accepted sockets) delivering multiple event kinds. Streams may return `LUMA_OK` immediately (such as `net.udp_open` or `net.tcp_listen`) or `LUMA_PENDING`. Functions without an `events:` line use the single-event request form in [Requests and their events](#requests-and-their-events).
- Streams accept `fn(e: <name>.Event)`, where `<name>.Event` is a service-wide tagged enum with one CamelCase variant per listed `KIND` (`DATAGRAM` -> `Datagram`) carrying consistent typed fields:
  - `socket`: event handle (`LumaEvent.handle`) typed as the member's handle kind; for `ACCEPTED`, carries the newly accepted socket (`LumaEvent.value`), and subsequent events (`DATA`, `SENT`, `CLOSED`) on accepted sockets invoke the listener's callback with that socket handle.
  - `data`: `bytes` (or `text` when documented as UTF-8), automatically fetched via the kind's take function (`take`, `take_datagram`) or read from `LumaEvent.data`.
  - `from`: secondary take output (for example, `LumaNetPeer` mapped to `net.Peer { host: text, port: u16 }`).
  - `status`: `svc.Answer?` (`none` for `LUMA_OK`), `value`: `u64`, and `flags`: `u32`.
- Stream callbacks run at frame start and stream creation returns `<name>.<K>?`, matching requests. The C ABI is unaffected because `events:` lives strictly in header comments.
- Stream headers include `luma_net.h` (10 members across both tables), followed by audio (`stream_open`, `tap_open`), capture (`open`), input (`watch_device`, `open`), mods (`watch_options`, `watch_mods`), and repeating timers.

## Struct fields, constants and text

- Pointer fields in service structs map to safe values: `const char *` -> `text`, `const void *`/`const uint8_t *` + `uint64_t` -> `bytes`, and `const <Prefix><T> *` + `uint32_t` -> `list<<name>.<T>>`. Length, count, and `size` fields are populated automatically and omitted in scripts. Omitting a pointer field passes `NULL`; all non-pointer fields are required (`S0075`). Structs containing other pointer forms cannot be used from LumaScript.
- Unnamed `enum { }` values in service headers become uppercase numeric constants (for example, `LUMA_INPUT_TEXT_NAME` -> `input.TEXT_NAME`). Event enum entries represent events rather than constants.
- Service enums, game enums, and `svc.Answer` format as variant names in text; numeric constants format as integers.
- `text "Key"` resolves localized mod message row `Key` in the player's language, falling back to `Key` if undefined. Created in `on start` before game messages load, it defers lookup until evaluated; evaluating it early returns the raw key and logs a one-time notice. Inline message formatting uses bracketed tags (see [Message tags](message-tags.md)).
- `log` accepts any `text` expression (literal, interpolated string, `text "Key"`, variable, or function result).

```lumascript
use svc.input
use svc.net.internet as internet

fn said(answer: internet.Answer?) -> text {
    if let a = answer {
        return "failed: {a}"
    }
    return "ok"
}

on start {
    let pad = input.Pad.CoStar
    log "pad {pad}, name kind {input.TEXT_NAME}, {said(none)}"
    let title = text "Title"
    log title
}
```

Running this logs `pad CoStar, name kind 2, ok` followed by `Title` (because `title` is evaluated during `on start` before game message tables load, triggering a one-time notice). Storing `title` in a variable and logging it later in `on stage` outputs the localized message text. For standalone examples of each rule, see [Text and service values](text-and-service-values.md).

## Further reading

* [LumaScript reference](index.md)
