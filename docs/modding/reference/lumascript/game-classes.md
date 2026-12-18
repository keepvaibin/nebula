---
title: Classes derived from the game's
shortTitle: Classes derived from the game's
intro: Defining LumaScript subclasses that inherit from game classes and override virtual methods.
contentType: reference
---

## About classes derived from the game's

A LumaScript `class` can derive from a derivable game class, add custom fields, and override virtual methods.

```lumascript
class GoldBall : Kuribo {
    var age: int = 0
    override fn control() { age += 1; if age > 300 { kill() } else { base.control() } }
}
```

- You may omit parameter type annotations on an `override` when the method name matches a single virtual method on the base class (for example, `override fn receiveMsgPlayerAttack(msg, other, mine)`); the compiler infers the parameter types from the base signature.
- Any game class marked as derivable in the game metadata can serve as a base class. Nebula registers the derived class with the game's actor factory so stages can spawn it by name (`GoldBall`) just like a built-in actor.
- Fields declared on the subclass belong to the mod and are stored alongside the native object via the kernel extension mechanism. Base class fields and methods are accessed directly by name just like on any game object view.
- `override` replaces the base virtual method only for instances of the derived class; use `base.control()` to invoke the base implementation. Overriding a non-virtual or unlisted method fails compilation and names the invalid member.

## Further reading

* [LumaScript reference](index.md)
