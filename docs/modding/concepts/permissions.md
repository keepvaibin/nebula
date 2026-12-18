---
title: About permissions
shortTitle: Permissions
intro: Code mods require player approval before running and must declare every service that accesses capabilities outside the game.
contentType: concepts
---

## About permissions

Mod code interacts with Nebula through services. Most services stay contained within the game—such as drawing overlays or reading mod-defined controls—and require no special permission. Services that reach outside the game, such as the internet, local files, the camera, or the clipboard, require an explicit permission declaration in `luma.json` along with a plain-language explanation.

Players approve a mod once. Nebula prompts again only if a mod update changes its compiled code or declared permissions.

> [!WARNING]
> Mod code compiles to native machine code running inside Nebula's process. Permissions do not sandbox native code—the approval prompt warns players: "This mod runs its own code and can do anything on this device." Permissions exist to disclose which external Nebula services a mod uses and let players block individual services. Each protected service verifies its permission before servicing a request, but running any code mod requires trusting its author.

## Available permissions

| Permission | Label shown to players | Capability granted |
| --- | --- | --- |
| `audio.microphone` | Microphone | Captures audio from the microphone. |
| `capture.camera` | Camera | Captures frames from the camera. |
| `fs.exchange` | Exchange folder | Reads and writes files in the shared Exchange folder accessible to the player and other mods. |
| `input.devices` | Other devices | Communicates with Bluetooth, USB, and MIDI devices. |
| `input.inject` | Controls | Simulates button presses and control inputs as if entered by the player. |
| `inspect.progress` | Observatory progress | Displays the Observatory with a chosen Grand Star count for the current session without modifying save files. Always allowed in dev mode. |
| `native` | Native libraries | Calls OS libraries, loads external native libraries, and renders directly with native graphics API handles (`draw.native`). |
| `net.internet` | Internet | Connects to the internet hosts explicitly listed in `luma.json`. |
| `net.local` | Local network | Connects to devices on the local network and processes on the same machine. |
| `save.game` | Game saves | Reads the player's save files and proposes replacements (each replacement requires explicit player confirmation). |
| `system.clipboard` | Clipboard | Reads and replaces text and images on the system clipboard. |
| `system.links` | Web pages | Opens URLs in the player's default web browser. |

> [!NOTE]
> On platforms where Nebula is built without a microphone or camera backend, Nebula does not prompt for `audio.microphone` or `capture.camera`. Unless the player previously denied them, the mod loads without asking, calls to those services return `LUMA_E_ABSENT` (as on a machine without hardware), and the mod's detail page displays **Not available here**. No decision is stored, so a build with backend support will prompt normally.

## Declaring permissions

Add each required or optional permission to the `permissions` array in `luma.json`. Every entry requires `name` and `why`; `net.internet` also requires a `hosts` list:

```json
"permissions": [
  {
    "name": "net.internet",
    "hosts": ["api.example.org"],
    "why": "Uploads your best times."
  }
]
```

Nebula displays the `why` string verbatim in the approval prompt, so keep it concise and clear. To localize `why`, add translated strings under `text` in `luma.json`. For more information, see [luma.json](../reference/luma-json.md).

Because content-only mods cannot call services, declaring permissions in a mod without code has no effect; LumaLink and Nebula report it as a note.

## Required vs. optional permissions

* **Required permissions:** The mod cannot start if the player denies the permission. The `native` permission is always required.
* **Optional permissions:** The mod still starts if the player denies the permission, and the corresponding service is unavailable (`none` in LumaScript, null table pointer in C).
  * In LumaScript, import optional services with `use optional svc.NAME` and guard every call (for example, `if net != none`). Calling an optional service without a check fails compilation.
  * In C, import the service with `LUMA_OPTIONAL` and check that its table pointer is non-null before calling it.

In the approval prompt, Nebula labels required permissions "Needed to start" and optional permissions "It starts without this".

## When Nebula prompts the player

Nebula displays the approval prompt for a code mod in three situations:

* **On import:** The mod installs regardless of the player's choice. Selecting **Allow** enables it; selecting **Not now** installs it disabled.
* **When enabling:** Turning on a disabled code mod from the **Mods** page triggers the prompt.
* **After an update:** If an update changes the mod's code or adds a permission (or adds a new host to `net.internet`), Nebula disables the mod for the current session, opens the prompt at the title screen, and applies the new decision on the next launch. Editing only a `why` description does not re-prompt.

The prompt displays the mod's name, version, native-code warning, and each requested permission. Default focus starts on **Not now** to prevent accidental approval, and **Choose** lets players selectively allow or deny optional permissions. No service can open, answer, or bypass this prompt.

## Changing decisions later

Players can revoke or re-allow code execution and individual permissions at any time from the mod's detail screen on the **Mods** page. Denied permissions appear under "Not allowed", and changes take effect on the next launch.

## Further reading

* [Calling services](../reference/services/calling-services.md)
* [When a mod fails](when-a-mod-fails.md)
