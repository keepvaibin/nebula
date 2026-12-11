---
title: kit.player
shortTitle: player
intro: "The player as a sandbox or a practice tool reads and moves them: where they are, how fast, and coins, star bits, health and air given as play gives them."
contentType: reference
---

## About kit.player

The `kit.player` module of LumaKit gives you the player as a sandbox or a practice tool reads and moves them: where they are, how fast, and coins, star bits, health and air given as play gives them.

To use the module, add `lumakit` to the `needs` of your mod's `luma.json` and write:

```lumascript
use kit.player
```

### How the module works

The player as a sandbox or a practice tool reads and moves them: where they are, how fast they go, and their coins, star bits, health and air given as the game gives them. Built on the game's own player functions by name (MR::getPlayerPos, MR::setPlayerPos, MR::incCoin...), so the HUD, sounds and counters follow as they do in play. Moves, forms and characters are kit.player.state, kit.player.form and kit.player.character.

The module's source is `lumakit/source/player.lum`.

## Declarations

| Name | Kind | Description |
|---|---|---|
| [`pos`](#pos) | Function | Where the player is; none while no stage with a player is loaded. |
| [`set_pos`](#set_pos) | Function | The player put at `at` at once, as the game puts them at a start point. |
| [`velocity`](#velocity) | Function | How fast the player moves, per frame at 60 frames a second; none while no stage with a player is loaded. |
| [`coins`](#coins) | Function |  |
| [`star_bits`](#star_bits) | Function |  |
| [`give_coins`](#give_coins) | Function | Coins given as picking them up gives them (a life at every 50, as in play). |
| [`give_star_bits`](#give_star_bits) | Function | Star bits given as picking them up gives them. |
| [`heal`](#heal) | Function | Health given back, up to the player's most. |
| [`give_air`](#give_air) | Function | Air given back under water, up to the most. |
| [`is_dead`](#is_dead) | Function |  |

### `pos`

```lumascript
pub fn pos() -> vec3?
```

Where the player is; none while no stage with a player is loaded.

### `set_pos`

```lumascript
pub fn set_pos(at: vec3)
```

The player put at `at` at once, as the game puts them at a start point.

### `velocity`

```lumascript
pub fn velocity() -> vec3?
```

How fast the player moves, per frame at 60 frames a second; none while no stage with a player is loaded.

### `coins`

```lumascript
pub fn coins() -> u32
```

### `star_bits`

```lumascript
pub fn star_bits() -> u32
```

### `give_coins`

```lumascript
pub fn give_coins(n: u32)
```

Coins given as picking them up gives them (a life at every 50, as in play).

### `give_star_bits`

```lumascript
pub fn give_star_bits(n: u32)
```

Star bits given as picking them up gives them.

### `heal`

```lumascript
pub fn heal(n: u32)
```

Health given back, up to the player's most.

### `give_air`

```lumascript
pub fn give_air(n: u32)
```

Air given back under water, up to the most.

### `is_dead`

```lumascript
pub fn is_dead() -> bool
```

## Further reading

* [LumaKit reference](index.md)
* [About LumaKit](../../concepts/lumakit.md)
