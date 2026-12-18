---
title: Using a Wii Remote
shortTitle: Wii Remote
intro: Play Nebula with a real Wii Remote using an IR sensor bar or Wii MotionPlus.
contentType: how-tos
---

## About Wii Remote support

Nebula supports real Wii Remotes (`RVL-CNT-01` and `RVL-CNT-01-TR`), with or without a Nunchuk, on Windows and Android. You can control the Star Pointer in two ways:

* **Sensor bar:** Uses the Wii Remote's IR camera.
* **Motion:** Uses Wii MotionPlus, either built in (`RVL-CNT-01-TR`) or attached externally.

Nebula reads buttons, the accelerometer, the IR camera, the Nunchuk, and MotionPlus, and drives the Wii Remote's rumble motor.

## Connecting a Wii Remote on Windows

1. Pair your Wii Remote in Windows Bluetooth settings, or plug in a Mayflash DolphinBar.
1. Start Nebula. The **CONTROLS** page displays `WII REMOTE CONNECTED` or `WII REMOTE AND NUNCHUK CONNECTED`.

## Connecting a Wii Remote on Android

On Android, connect a Wii Remote using a Mayflash DolphinBar over USB. Built-in Android Bluetooth cannot pass Wii Remote data to apps.

1. Set the DolphinBar to **Mode 4**.
1. Connect the DolphinBar to your device's USB port (using a USB-C adapter if needed). Android prompts you to open Nebula.
1. When Android asks for permission to access the USB device, select **Always** and allow it.

Both pointer modes, the Nunchuk, and rumble work identically to Windows. While a Wii Remote is active, on-screen touch controls hide automatically.

### Why the phone's Bluetooth does not work

* **L2CAP restrictions:** Android's classic Bluetooth L2CAP sockets require Enhanced Retransmission Mode, whereas a Wii Remote only supports Basic Mode. Connections drop roughly 100 milliseconds after the link opens.
* **Kernel driver memory:** Pairing through Android settings routes the controller to the kernel `hid-wiimote` driver, which requires a contiguous 1 MB memory allocation that often fails on long-running devices with `"Can't alloc device"`.
* **Filtered sensors:** Even if the kernel driver initializes, Android only exposes standard gamepad buttons and axes to apps. Accelerometer, IR camera, and MotionPlus reports are not forwarded.

## Choosing an input mode

Select your Wii Remote mode in the first row of the **Controls** page in Settings:

| Mode | `runtime_settings.ini` value | Pointer source | Button behavior |
|---|---|---|---|
| **INPUT: AUTO** | `auto` | Sensor bar when a Wii Remote is active. | Every button is sent to the game. |
| **INPUT: WII REMOTE (SENSOR BAR)** | `real_wiimote` | Sensor bar. | Every button is sent to the game. |
| **INPUT: WII REMOTE (MOTION)** | `wiimote_motion` | Wii MotionPlus (falls back to sensor bar if MotionPlus is absent). | <kbd>2</kbd> controls and recenters the pointer. |

In both Wii Remote modes, you can navigate every menu without using the pointer:

* Use the D-pad or Nunchuk stick to move focus.
* Press <kbd>A</kbd> to confirm.
* Press <kbd>B</kbd> to go back.

You can play through the entire game without a sensor bar; only the Star Pointer (for collecting/shooting Star Bits and grabbing Pull Stars) requires pointing.

## Pointing by motion

In **INPUT: WII REMOTE (MOTION)** mode, the pointer behaves like the gyro pointer in Super Mario 3D All-Stars on Nintendo Switch:

* **Activate:** Press <kbd>2</kbd> to show the pointer. It remains hidden until you first press <kbd>2</kbd> after connecting.
* **Recenter:** Press and hold <kbd>2</kbd> to lock the pointer to the center of the screen. Releasing <kbd>2</kbd> resumes tracking from your current pointing direction.
* **Auto-hide:** Holding the remote still within 2.4 degrees for 5 seconds hides the pointer until you press <kbd>2</kbd> again.
* **Off-screen tracking:** Turning past the screen edge hides the pointer; turning back brings it back into view (tracked up to one screen width past each edge).
* **Star Ball sections:** Hold the remote upright; the pointer stays active while upright.

Turning the remote 40 degrees spans one full screen width. Nebula automatically calibrates gyro drift whenever the remote rests, and ignores movement slower than 1.5 degrees per second.

> [!NOTE]
> In motion mode, <kbd>2</kbd> is reserved for the pointer and is not forwarded to the game. The game only checks <kbd>2</kbd> for generic "press any button" prompts, which <kbd>A</kbd> also satisfies.

### The Wii Remote line on the CONTROLS page

The status line on the **CONTROLS** page reports the remote's live connection state (it is read-only and has no arrows):

| Status message | Meaning |
|---|---|
| `NO WII REMOTE CONNECTED` | No Wii Remote is detected. |
| `WII REMOTE CONNECTED` or `WII REMOTE AND NUNCHUK CONNECTED` | The remote is connected and ready. |
| `PRESS 2 TO CENTER THE POINTER` | Motion mode is active and MotionPlus is ready. |
| `TURNING ON THE MOTIONPLUS` | Motion mode is initializing MotionPlus. |
| `NO MOTIONPLUS. POINTING AT THE SENSOR BAR` | Motion mode is selected, but the remote has no MotionPlus; falling back to the sensor bar. |

## Further reading

* [Keyboard and controller controls](keyboard-and-controller-controls.md)
