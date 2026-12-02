---
title: kit.owned
shortTitle: owned
intro: "Who holds a value that several mods ask for at once: claims kept oldest first, the newest holding; ids for handles that a reused slot does not answer."
contentType: reference
---

## About kit.owned

The `kit.owned` module of LumaKit gives you who holds a value that several mods ask for at once: claims kept oldest first, the newest holding; ids for handles that a reused slot does not answer.

To use the module, add `lumakit` to the `needs` of your mod's `luma.json` and write:

```lumascript
use kit.owned
```

### How the module works

Who holds a value that several mods ask for at once. An OwnedStack keeps claims, oldest first; each has an id (never 0, never given again) and the mod it is for. The newest claim holds; when it ends, the one before holds again. The stack keeps no values: its user keeps them under the claim's id (a map<u64, T>), so one stack serves a value of any type. The kit's single values (the camera's field of view, mirror and shake, the loading tips, the random seed, a galaxy's or a dome's definition, the music) and its handles (kit.hud's elements, kit.talk's lines) are kept this way. set() gives a mod one claim, moved on top each time it asks again; add() gives a new claim each time (a queue of lines, a handle per element). An id is a generation: a handle that names an ended claim names nothing, though a newer claim took its place. Ids are unique across every stack (one count for all), so the values of several stacks (one a galaxy name) can share one map. SlotIds (below) gives the records of parallel lists handles that a reused slot does not answer.

The module's source is `lumakit/source/owned.lum`.

## Declarations

| Name | Kind | Description |
|---|---|---|
| [`OwnedStack`](#ownedstack) | Struct |  |
| [`SlotIds`](#slotids) | Struct | Handles to records kept in parallel lists: each record has an id (never 0, never given again) and a slot (its place in the lists). A slot given up is taken by the next record, so the lists are as long as the most records standing at once, not as many as were ever made; a handle to a record given up names nothing, though its slot holds another. |

### `OwnedStack`

```lumascript
pub struct OwnedStack {
    ids: list<u64> = []
    owners: list<u64> = []

    // A new claim for `owner`, on top: its id.
    fn add(var self, owner: u64) -> u64 {
        let id = next_id()
        self.ids.push(id)
        self.owners.push(owner)
        return id
    }

    // `owner`'s one claim, on top: its id, the same as before when it had one (its value is overwritten), else new.
    fn set(var self, owner: u64) -> u64 {
        var i = self.ids.len()
        while i > 0 {
            i -= 1
            if self.owners[i] == owner {
                let id = self.ids.remove(i)
                self.owners.remove(i)
                self.ids.push(id)
                self.owners.push(owner)
                return id
            }
        }
        return self.add(owner)
    }

    // The claim `id` ended; false when it was not standing.
    fn end(var self, id: u64) -> bool {
        for i in 0..self.ids.len() {
            if self.ids[i] == id {
                self.ids.remove(i)
                self.owners.remove(i)
                return true
            }
        }
        return false
    }

    // `owner`'s claims ended (a mod stopped, or gave its value back): their ids, for their values to go.
    fn end_owner(var self, owner: u64) -> list<u64> {
        var gone: list<u64> = []
        var i = self.ids.len()
        while i > 0 {
            i -= 1
            if self.owners[i] == owner {
                gone.push(self.ids.remove(i))
                self.owners.remove(i)
            }
        }
        return gone
    }

    // The newest claim's id; 0 with none.
    fn top(self) -> u64 {
        return self.ids.last() ?? 0
    }

    // The oldest claim's id (the head of a queue); 0 with none.
    fn first(self) -> u64 {
        return self.ids.first() ?? 0
    }

    // `owner`'s newest claim's id; 0 with none.
    fn id_of(self, owner: u64) -> u64 {
        var i = self.ids.len()
        while i > 0 {
            i -= 1
            if self.owners[i] == owner {
                return self.ids[i]
            }
        }
        return 0
    }

    // The mod of claim `id`; 0 when it is not standing.
    fn owner_of(self, id: u64) -> u64 {
        for i in 0..self.ids.len() {
            if self.ids[i] == id {
                return self.owners[i]
            }
        }
        return 0
    }

    // Whether claim `id` stands and is `owner`'s: a handle's test.
    fn held_by(self, id: u64, owner: u64) -> bool {
        return id != 0 and self.owner_of(id) == owner
    }

    fn standing(self, id: u64) -> bool {
        return id != 0 and self.ids.contains(id)
    }

    fn len(self) -> int {
        return self.ids.len()
    }

    // The standing ids, oldest first.
    fn all(self) -> list<u64> {
        return self.ids
    }
}
```

### `SlotIds`

```lumascript
pub struct SlotIds {
    slots: map<u32, int> = {}
    // The id in each slot; 0: free.
    ids: list<u32> = []
    last: u32 = 0

    // A new record's id. Its slot (slot()) is a free one, or ids's length before the call: then the caller pushes a
    // row onto each of its lists, else it overwrites the slot's rows.
    fn take(var self) -> u32 {
        self.last += 1
        var at = self.ids.len()
        var i = 0
        while i < self.ids.len() and at == self.ids.len() {
            if self.ids[i] == 0 {
                at = i
            }
            i += 1
        }
        if at == self.ids.len() {
            self.ids.push(self.last)
        } else {
            self.ids[at] = self.last
        }
        self.slots[self.last] = at
        return self.last
    }

    // The record's slot; none for 0, an id given up, or one never given.
    fn slot(self, id: u32) -> int? {
        return self.slots.get(id)
    }

    // The record `id` given up: its slot free for the next.
    fn give_up(var self, id: u32) {
        if let at = self.slots.remove(id) {
            self.ids[at] = 0
        }
    }

    // The id of the record in `slot`; 0 when the slot is free.
    fn id_at(self, slot: int) -> u32 {
        return self.ids.get(slot) ?? 0
    }

    // How many slots the lists have.
    fn slot_count(self) -> int {
        return self.ids.len()
    }
}
```

Handles to records kept in parallel lists: each record has an id (never 0, never given again) and a slot (its place in the lists). A slot given up is taken by the next record, so the lists are as long as the most records standing at once, not as many as were ever made; a handle to a record given up names nothing, though its slot holds another.

## Further reading

* [LumaKit reference](index.md)
* [About LumaKit](../../concepts/lumakit.md)
