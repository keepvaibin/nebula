---
title: Keyboard and controller controls
shortTitle: Controls
intro: Play with a keyboard and mouse or almost any controller, rebind inputs, and tune pointer, gyro, and vibration settings.
contentType: reference
---

## About controls

Super Mario Galaxy expects a single Wii Remote with a Nunchuk. Nebula maps your keyboard, mouse, and controllers onto that virtual Wii Remote, and you can rebind every Wii input.

All of the following devices work simultaneously:

* Keyboard and mouse
* Xbox (XInput) controllers
* Nintendo Switch Pro Controller, Joy-Con (a left and right pair act as one controller), and Nintendo Switch 2 Pro Controller
* PlayStation DualShock 4, DualSense, and DualSense Edge controllers
* Steam Controller (2026 and 2015) and built-in Steam Deck controls
* Generic HID game controllers
* Real Wii Remotes (see [Using a Wii Remote](using-a-wii-remote.md))

Nebula processes each controller report as it arrives, and the game reads the latest input state every frame—so a button press just before the frame polls takes effect on that frame.

## Default controls

Controller defaults follow *Super Mario Galaxy* in *Super Mario 3D All-Stars* on Nintendo Switch, with three changes:

* Star Bits are bound to **L**, **LB**, or **L1** (instead of **ZR**).
* **ZR**, **RT**, or **R2** triggers a spin.
* **ZL**, **LT**, or **L2** crouches.

| Action (Wii input) | Keyboard and mouse | Xbox | Switch Pro and Switch 2 Pro | PlayStation | Steam |
|---|---|---|---|---|---|
| Jump, confirm (<kbd>A</kbd>) | <kbd>Space</kbd>, <kbd>Enter</kbd>, left mouse button | A | A | Cross | A |
| Jump in gameplay, back in menus | None | B | B | Circle | B |
| Star Bits, back (<kbd>B</kbd>) | <kbd>Left Shift</kbd>, <kbd>Right Shift</kbd>, right mouse button | LB | L | L1 | LB |
| Crouch, ground pound (<kbd>Z</kbd>) | <kbd>Z</kbd>, <kbd>Left Ctrl</kbd>, <kbd>Right Ctrl</kbd> | LT | ZL | L2 | LT |
| Reset camera (<kbd>C</kbd>) | <kbd>C</kbd> | Left stick click | Left stick click | L3 | Left stick click |
| Spin (shake Wii Remote) | <kbd>Q</kbd>, <kbd>E</kbd> | X, Y, RB, RT | X, Y, ZR, shake controller | Square, Triangle, R2, shake controller | X, Y, RT, shake controller |
| Move (Nunchuk stick) | <kbd>W</kbd> <kbd>A</kbd> <kbd>S</kbd> <kbd>D</kbd> | Left stick | Left stick | Left stick | Left stick |
| Camera, first person (D-pad) | Arrow keys | D-pad | D-pad, or right stick while gyro points | D-pad, or right stick while gyro points | D-pad, or right stick while gyro points |
| Pointer | Mouse, <kbd>I</kbd> <kbd>J</kbd> <kbd>K</kbd> <kbd>L</kbd> | Right stick | Gyro, or right stick when gyro is off | Gyro, or right stick when gyro is off | Gyro, or right stick when gyro is off |
| Recenter pointer | <kbd>R</kbd> | Right stick click | R | R1 | RB |
| Pause (<kbd>Plus</kbd>) | <kbd>=</kbd>, <kbd>P</kbd> | Menu | Plus | Options | Menu |
| <kbd>Minus</kbd> | <kbd>-</kbd>, <kbd>M</kbd> | View | Minus | Create (Share) | View |
| HOME Menu | <kbd>H</kbd> | None | Home | PS | Steam |
| <kbd>1</kbd>, <kbd>2</kbd> | <kbd>1</kbd>, <kbd>2</kbd> (and numpad) | None | None | None | None |
| Shake Nunchuk | None | None | None | None | None |

Switch controllers follow Nintendo button labels (Nintendo **A** maps to Wii <kbd>A</kbd>). Xbox, PlayStation, and Steam controllers follow physical position (**Cross** is the bottom face button, matching Xbox **A**).

The following extra buttons have no default binding: **Capture**, **GL**, **GR**, and **C** (Switch 2 Pro Controller); touchpad click, mute, and paddles (PlayStation); and **QAM**, **L4**, **R4**, **L5**, **R5**, and trackpad clicks (Steam).

### How B works on a controller

Pressing **B** on a controller never fires Star Bits. Instead, it acts as Wii <kbd>B</kbd> (back) on menus and confirmation prompts—including the HOME Menu, pause menu, galaxy map, title screen, file select, star select, yes/no dialogs, the storybook, and the observatory dome selector—and as Wii <kbd>A</kbd> (jump) during gameplay. Nebula chooses the role when you press **B** and holds that role until you release it. **L**, **LB**, and **L1** always send Wii <kbd>B</kbd>.

### Pausing

Tap <kbd>Plus</kbd> or <kbd>Minus</kbd> to pause. If you press either button while holding <kbd>A</kbd> or <kbd>B</kbd>, the game pauses as soon as you release them.

### Button pictures

In-game button prompts (<kbd>A</kbd>, <kbd>B</kbd>, <kbd>C</kbd>, <kbd>Z</kbd>, <kbd>1</kbd>, <kbd>2</kbd>, <kbd>Plus</kbd>, and <kbd>Minus</kbd> across the title screen, dialogue, tutorials, and menus) automatically adapt to the active controller and your bindings:

* Xbox face buttons appear in their standard colors.
* Switch and PlayStation face buttons appear in white.
* Shoulder buttons, triggers, and stick clicks display by label.
* Generic controllers display Xbox-style icons by button position.
* DualShock 3 displays **Select** and **Start**; GameCube controllers display **L**, **R**, **ZL**, **Z**, and **Start**.
* Text that teaches a shake of the Wii Remote ("Shake ... to skate") shows your spin button or spin key. Text about pointing or tilting the remote, or about the remote itself, keeps the remote's picture. With a real Wii Remote, or a controller that spins by its own motion, every message shows the remote.

To force a single icon style regardless of device, open **Settings** > **GENERAL** and set **Button icons** to **Wii**, **Xbox**, **Nintendo Switch**, or **PlayStation**. Choosing **Xbox**, **Nintendo Switch**, or **PlayStation** also applies that style to the Settings menu hints, while **Wii** and **Auto** follow the most recently used device.

Texture packs that replace original button icons remain visible when **Button icons** is set to **Wii**. Nebula's custom icon set renders as drawn unless a texture pack explicitly replaces those icon textures by name.

## Input modes

Select an input mode in the first row of the **CONTROLS** page in Settings:

| Mode | `input_mode` value | Active input sources |
|---|---|---|
| **INPUT: AUTO** (default) | `auto` | All connected devices simultaneously. The row displays the active device. |
| **INPUT: KEYBOARD+MOUSE ONLY** | `keyboard_mouse` | Keyboard and mouse only (controllers still navigate the Settings menu). |
| **INPUT: CONTROLLER ONLY** | `controller` | Game controllers only. |
| **INPUT: WII REMOTE (SENSOR BAR)** | `real_wiimote` | Real Wii Remote pointing at a sensor bar. |
| **INPUT: WII REMOTE (MOTION)** | `wiimote_motion` | Real Wii Remote pointing with Wii MotionPlus. |
| **INPUT: PHONE** | `phone` | Android, iPhone, and iPad only. On-screen touch controls. |

If no device is available for the selected mode (for example, **CONTROLLER ONLY** with no controller connected), Nebula pauses gameplay and notifies you until a device reconnects. Press <kbd>F1</kbd> or <kbd>Enter</kbd> to open Settings and switch modes. On a phone or tablet, tap the screen to switch to the touch controls.

To bring the touch controls back without opening the game:

* **Android:** In the Nebula launcher, open **Settings** > **Controllers** > **Reset to touch controls**. Close the game first.
* **iPhone and iPad:** Touch and hold the Nebula icon on the Home Screen and choose **Reset to touch controls**.

### How Auto mode shares the pointer

In **INPUT: AUTO**, whichever pointer source moved last (mouse, pointer keys, right stick, or gyro) controls the Star Pointer. Another source takes over after the active source stays still for 250 milliseconds. Keeping a controller connected keeps the pointer active on screen.

While a controller is connected, Auto mode ignores synthetic keyboard and mouse input generated by software such as Steam's desktop controller layout to prevent double inputs.

A real Wii Remote takes priority on its first button press and yields control when you press a key, mouse button, or another controller input.

## Pointer, gyro and motion

### Mouse

Moving the mouse moves the pointer whenever the cursor is inside the game viewport, even if another window has focus. Keyboard keys and mouse buttons still require window focus. The mouse pointer never auto-hides.

### Pen and tablet

A tablet's pen moves the pointer as the mouse does, on Windows, Linux and macOS, with no tablet settings in Nebula. Touching the tablet with the tip is the left mouse button (<kbd>A</kbd>), and the barrel button is the right mouse button (<kbd>B</kbd>). Hovering moves the pointer without pressing anything, and lifting the pen out of range lets both buttons go. The pen also works in the Settings menu. On Linux the pen needs a window system that reports tablet tools (Wayland, or X11 with XInput 2).

### Right stick

Tilting the right stick moves the pointer slowly near the center and up to `pointer_speed` at full deflection. The pointer stops at the edges of the viewport.

### Gyro

Switch, PlayStation, and Steam controllers aim using their built-in gyroscope:

* Rotating left or right moves the pointer horizontally.
* Tilting up or down moves the pointer vertically.

On Android, **CONTROLS** > **Use device motion with controller** (Auto by default: on for a controller built into the device, as Android 10 and later report it, off for a USB or Bluetooth one and for one whose ids an outer controller shares; `auto`, `1` or `0` as `device_motion_with_controller` in `runtime_settings.ini`) aims, tilts and shakes with the phone's or handheld's own sensors while the controller has no gyroscope. A controller's own gyroscope always wins. In co-star mode the device's motion is player 1's.

Playing by touch on Android, **CONTROLS** also has **Gyro pointer** (off by default): tilting the device aims the Star Pointer while tapping and dragging go on working, with its own sensitivity, **Invert pointer left/right**, **Invert pointer up/down**, **Recenter pointer**, and a round button next to HOME that brings the pointer back to the middle. **Arrange** on-screen controls can move that button, and once you have moved it, it stays on screen in play whether the gyro pointer is on or not. **Tilt steering** chooses how you steer the Star Ball and the ray: **Motion** (the default) uses the tilt of the device, and **Stick** uses the on-screen stick. **Motion shake** (on) turns shake-to-spin off or on, with its sensitivity. The keys are `phone_gyro_pointer`, `phone_gyro_sensitivity`, `phone_invert_pointer_x`, `phone_invert_pointer_y`, `phone_tilt` (`1` for Motion, `0` for Stick), `phone_shake` and `phone_shake_sensitivity`.

The device's own sensors aim by its screen, for touch and for a controller alike: tilt it to the right, its right edge away from you, and the pointer goes right; raise its top edge toward you and the pointer goes up. This is the same however you hold the device.

Gyro aiming with a controller works whether you hold it flat or upright. At `gyro_sensitivity=1`, turning 40 degrees spans one full screen width. Nebula recalibrates gyro drift whenever the controller rests. Pointing past the viewport hides the pointer (like a Wii Remote), and turning back brings it back into view.

### Touchpad

PlayStation controllers can aim with their touchpad, and Steam controllers with their right trackpad. Sliding your finger moves the pointer like a laptop trackpad, and lifting your finger leaves the pointer in place. Touching the pad takes over the pointer immediately, even when gyro aiming is active.

To choose which pointer inputs are enabled, open **CONTROLS** and set **POINTER**:

* **STICK:** Right stick only.
* **MOTION:** Gyro only.
* **TOUCHPAD:** Touchpad only.
* **MOTION + TOUCHPAD:** Both gyro and touchpad (default).

The **POINTER** setting only displays options supported by the connected controller.

**TOUCHPAD SENSITIVITY** controls slide distance (`0.2` to `5.0`). At `1.0`, sliding across the full width of the touchpad spans one screen width.

### Recentering the pointer

Press **R** (Switch), **R1** or **RB** (PlayStation/Steam), right stick click (Xbox), or <kbd>R</kbd> (keyboard) to center the pointer and restore a hidden pointer on any screen. Holding the button locks the pointer to the center and ignores stick or gyro movement; releasing it sets your current aim direction as the new center.

### Hiding a still pointer

Like the Nintendo Switch release, a controller pointer that stays within `pointer_hide_radius` (default `0.12`, or 2.4 degrees of rotation) for `pointer_hide_seconds` (default `4` seconds) automatically hides. Small hand movements inside the radius do not reset the timer.

* A hidden gyro pointer reappears at the center when you press the recenter button.
* A hidden stick pointer also reappears when you move the right stick.

### Shake

On Switch, PlayStation, and Steam controllers, a sharp jolt or quick wrist flick registers as a Wii Remote shake. Each shake lasts 60 milliseconds with a 280-millisecond cooldown.

With a mouse or pen, set **CONTROLS** > **Mouse shake** to **Low**, **Medium** or **High** (off by default), then move the pointer quickly to one side and straight back to spin. One shake gives one spin, however long you keep shaking; pause briefly before the next. Sweeping in one direction, circling and slow aiming do not spin. Mouse shake does nothing in menus or while a mod's first-person look holds the controls.

### Tilt

Star Ball and Ray Surfing stages steer using Wii Remote tilt:

* **Switch, PlayStation, and Steam controllers:** Your grip orientation when the section begins is treated as level. Tilt to roll the Star Ball or tilt left and right to steer the ray. Press **R** to recalibrate level to your current grip.
* **Xbox controllers:** Steer with the left stick.
* **Keyboard:** Steer with <kbd>W</kbd> <kbd>A</kbd> <kbd>S</kbd> <kbd>D</kbd>.

The most recently used device controls steering, and the pointer stays visible during tilt sections. Outside tilt sections, tilt rests neutral and the pointer does not rotate with the controller.

### Camera on the right stick

Pushing the right stick left or right rotates the camera by one step per push, matching a single press of the Wii D-pad.

## Co-Star mode

Co-Star mode gives a second player their own Star Pointer. To turn it on, open **Settings** > **CONTROLS** and set **Co-Star** to **ON**.

Nebula picks player 2's device from what is connected:

| Connected | Player 1 | Player 2 |
|---|---|---|
| Two or more controllers | Every other controller, plus the keyboard and mouse | The controller you connected last |
| One controller and a mouse | The controller and the keyboard | The mouse |
| One controller, no mouse | The controller and the keyboard | Nobody |
| No controller | The keyboard and mouse | Nobody |

Player 2 keeps the same controller until you disconnect it, even if you connect a third one. If player 1's controller disconnects, player 2's controller takes over for player 1 until the other one is back. While one of Nebula's menus is open, the mouse works the menu instead.

| Player 2 action | Controller | Mouse |
|---|---|---|
| Aim | Right stick | Move the mouse |
| Collect Star Bits | Point at them | Point at them |
| Shoot Star Bits | Star Bits button (**L**, **LB**, or **L1**) | Right button |
| Hold an enemy in place | Point at it and hold jump | Point at it and hold the left button |
| Boost Mario's jump, or make him spin in midair | Point at Mario and press jump | Point at Mario and press the left button |

Player 2's buttons follow the bindings of their controller type. Gyro, touchpad, and touchscreen aiming are for player 1 only, and Co-Star mode is unavailable while player 1 uses a real Wii Remote.

## Vibration

When the game activates the Wii Remote rumble motor (for example, when firing Star Bits, taking damage, or during tremors), the active controller vibrates:

* **Xbox, PlayStation, and Steam controllers:** High-frequency (light) motor.
* **Switch Pro Controller and Joy-Con:** HD Rumble.
* **Switch 2 Pro Controller (USB):** Native rumble report.
* **Real Wii Remote:** Original Wii Remote motor commands.

Nebula models the Wii Remote motor's inertia—ramping up over roughly 30 milliseconds and spinning down over 60 milliseconds—so short game pulses feel smooth. Triggering a Wii input from a keyboard or mouse routes rumble to the keyboard (which has no motor).

Vibration stops immediately if any of the following occur:

* The game window loses focus.
* A pause menu, HOME Menu, or Settings menu opens.
* Gameplay stalls for 100 milliseconds.
* The controller disconnects.
* Nebula exits or crashes.

Configure vibration with `vibration` (on/off) and `rumble` (strength). See [Tuning values](#tuning-values).

## Joy-Con

1. Pair both Joy-Con in Windows Bluetooth settings by holding the sync button on each rail, or connect both halves to a charging grip via USB.
1. Launch Nebula. A single left and right Joy-Con pair automatically as **Joy-Con (L/R)** on startup.

A paired Joy-Con set uses the Nintendo Switch layout and icons: the left half provides the stick, D-pad, **L**, **ZL**, **Minus**, and **Capture**, while the right half provides face buttons, stick, **R**, **ZR**, **Plus**, and **Home**. The right half handles pointer and tilt input, shaking either half triggers a spin, and both halves vibrate.

### Pairing more than two halves

If more than two Joy-Con are connected (for two-player setups or swapping halves), select **PAIR JOY-CON** on the **CONTROLS** page. Hold **L** on a left Joy-Con and **R** on a right Joy-Con simultaneously to pair them, just like the Switch **Change Grip/Order** screen. Holding a single shoulder button does not split an existing pair. Custom pairings are not saved across restarts.

Nebula polls empty rails on a connected charging grip every 2 seconds to detect newly attached Joy-Con.

## Steam Deck, Steam Controller and 8BitDo

The **Steam** column in the default controls table applies to Steam Deck controls and both Steam Controller models. Nebula disables their built-in keyboard/mouse lizard mode automatically.

* **Steam Deck:** Sticks, triggers, gyro, both trackpad clicks, **L4**, **R4**, **L5**, **R5**, **QAM** (unbound by default), and vibration.
* **Steam Controller (2015, USB or wireless dongle):** Stick, right trackpad as right stick/pointer, left trackpad clicks as D-pad, grip paddles as **L4**/**R4**, gyro, and trackpad haptics. Bluetooth LE mode is not supported—use USB or the wireless dongle.
* **Steam Controller (2026, USB, Bluetooth LE, or wireless dongle):** Buttons, sticks, gyro, and vibration. Only trackpad clicks are read (not touch surfaces).

When launched through Steam, Steam Input exposes Steam controllers as Xbox controllers; Nebula yields those devices to Steam so inputs are not duplicated. When launched outside Steam with Steam's desktop controller configuration enabled, Auto mode ignores Steam's synthetic keyboard and mouse input whenever a controller is connected.

8BitDo controllers work in every switch mode:

* **X-Input:** Works as an Xbox controller.
* **Switch:** Works as a Switch Pro Controller (stick calibration and motion work if supported by the model).
* **D-Input:** Works as a generic HID controller; rebind as needed on the **CONTROLS** page.

## Supported controllers

| Controller | Connection | Notes |
|---|---|---|
| Xbox | XInput (slots 0–3) | Active while the game window has focus. |
| Switch Pro Controller | USB or Bluetooth | Reads factory stick and motion calibration and lights player LED 1. |
| Switch 2 Pro Controller | USB only | Requires the WinUSB driver on its second USB interface ("Interface 1"), installable with Zadig. Without WinUSB, the **CONTROLS** page displays `NEEDS WINUSB`. Bluetooth LE is not supported. |
| DualShock 4, DualSense, DualSense Edge | USB or Bluetooth | Reads motion calibration, sets the light bar to gray once, and uses the light motor for rumble. Supports buttons, sticks, analog triggers, touchpad click, mute, and Edge paddles/Fn buttons. Sony's USB wireless adapter and third-party clones are not supported. |
| Steam Controller (2026) | USB, Bluetooth LE, or wireless receiver | See [Steam Deck, Steam Controller and 8BitDo](#steam-deck-steam-controller-and-8bitdo). |
| Steam Controller (2015) | USB or wireless receiver | See [Steam Deck, Steam Controller and 8BitDo](#steam-deck-steam-controller-and-8bitdo). |
| Generic controller | USB or Bluetooth (HID) | Any other HID joystick or gamepad, shown by product name. Vibration is not supported. |

### Generic controller layout

Generic HID controllers map inputs by button index. Because layouts vary across models, rebind inputs on the **CONTROLS** page if needed.

| Input | Default mapping |
|---|---|
| Buttons 1–4 | Face buttons (Button 1 jumps; Button 2 goes back in menus) |
| Buttons 5–6 | Shoulders |
| Buttons 7–8 | Triggers (when reported as buttons) |
| Button 9 | Back |
| Button 10 | Start |
| Buttons 11–12 | Stick clicks |
| Button 13 | Home |
| X and Y axes | Left stick |
| Z and Rz axes (or Rx and Ry) | Right stick |
| Remaining axis pair (or Brake and Accelerator) | Triggers |
| Hat | D-pad |

## Changing controls

Open the in-game Settings menu by pressing <kbd>F1</kbd>, **View+Menu** (Xbox/Steam), **Share+Options** (PlayStation), or **Minus+Plus** (Switch), then go to **CONTROLS**. You can also pause the game and select **SETTINGS**. All of Nebula's settings are in this menu, and there is no separate settings app.

| Row / action | Keyboard | Controller |
|---|---|---|
| **INPUT:** select input mode | <kbd>Left</kbd> / <kbd>Right</kbd> | D-pad or stick |
| **EDIT:** select device profile to edit | <kbd>Left</kbd> / <kbd>Right</kbd> | D-pad or stick |
| Binding row: add next pressed input | <kbd>Enter</kbd> or <kbd>Right</kbd> | A |
| Binding row: clear bindings | <kbd>Backspace</kbd> | X |
| Cancel waiting for input | <kbd>Esc</kbd> | None |
| Apply changes | <kbd>Space</kbd> | Y |

The **EDIT** row lists **Keyboard and mouse** alongside every currently connected controller by model name (duplicate models are numbered with their transport: USB, Bluetooth, or wireless). `ACTIVE` marks the device that most recently sent input. Editing a controller updates bindings and tuning for its entire controller family (Xbox, Switch Pro, Switch 2 Pro, PlayStation, or Steam).

### Binding rules

* Each Wii input accepts up to four bindings. Adding a fifth replaces the fourth.
* Stick and pointer direction rows accept stick axes and buttons. Mouse buttons can only be bound to button rows.
* To bind the mouse wheel, start adding an input on a row and turn the wheel up or down. A notch holds the binding for 50 milliseconds, and further notches lengthen the hold. While a mod's first-person look (such as a free camera) holds the controls, the wheel belongs to that mod and presses no binding.
* A stick direction bound to a button triggers at 50% tilt and releases below 35%.
* A right-stick direction bound to both a pointer row and another row acts as the pointer while gyro is off and as the other row while gyro is active.
* Controller-only inputs can only be bound while a controller is connected.

## The controls file

Nebula stores control bindings and tuning in `runtime_settings.ini` next to `config.ini`:

```ini
input_mode=auto
controls_version=7
bind.keyboard.a=Space, Enter, MouseLeft
bind.xbox.jump_back=B
bind.switch_pro.b=L
tune.switch_pro.gyro_sensitivity=1
```

Each `bind.SCHEME.TARGET` line lists the inputs mapped to a Wii target, and each `tune.SCHEME.NAME` line sets a tuning parameter.

When Nebula loads an older `controls_version`, it migrates entries that still match old defaults to the current defaults while preserving your custom edits.

### Schemes

`keyboard`, `xbox`, `switch_pro`, `switch_pro2`, `playstation`, `steam`, and `generic`.

### Targets

`a`, `b`, `c`, `dpad_down`, `dpad_left`, `dpad_right`, `dpad_up`, `home`, `jump_back`, `minus`, `nunchuk_shake`, `one`, `plus`, `pointer_down`, `pointer_left`, `pointer_recenter`, `pointer_right`, `pointer_up`, `shake`, `stick_down`, `stick_left`, `stick_right`, `stick_up`, `two`, and `z`.

### Input names

| Device | Valid names |
|---|---|
| Keyboard | Key names such as `Space`, `LShift`, `W`, `Num1`, `F5`, `Equals`, or `VK2E` for a raw virtual-key code |
| Mouse | `MouseLeft`, `MouseRight`, `MouseMiddle`, `Mouse4`, `Mouse5`, `MouseWheelUp`, `MouseWheelDown` |
| Xbox | `A`, `B`, `X`, `Y`, `LB`, `RB`, `LT`, `RT`, `LS`, `RS`, `Menu`, `View`, `DpadUp`, `DpadDown`, `DpadLeft`, `DpadRight` |
| Switch | `A`, `B`, `X`, `Y`, `L`, `R`, `ZL`, `ZR`, `LS`, `RS`, `Plus`, `Minus`, `Home`, `Capture`, `GL`, `GR`, `C`, `DpadUp`, `DpadDown`, `DpadLeft`, `DpadRight` |
| PlayStation | `Cross`, `Circle`, `Square`, `Triangle`, `L1`, `R1`, `L2`, `R2`, `L3`, `R3`, `Options`, `Share`, `Create`, `PS`, `Touchpad`, `LeftPaddle`, `RightPaddle`, `Mute`, `LeftFn`, `RightFn`, `DpadUp`, `DpadDown`, `DpadLeft`, `DpadRight` |
| Steam | `A`, `B`, `X`, `Y`, `LB`, `RB`, `LT`, `RT`, `LS`, `RS`, `Menu`, `View`, `Steam`, `QAM`, `L4`, `R4`, `L5`, `R5`, `LPad`, `RPad`, `DpadUp`, `DpadDown`, `DpadLeft`, `DpadRight` |
| Generic | `Button1` to `Button19`, `LT`, `RT`, `DpadUp`, `DpadDown`, `DpadLeft`, `DpadRight` |
| Sticks (all controllers) | `LX+`, `LX-`, `LY+`, `LY-`, `RX+`, `RX-`, `RY+`, `RY-` |

### Tuning values

| Parameter (`tune.SCHEME.`) | Applies to | Range | Default |
|---|---|---|---|
| `gyro_pointer` | Gyro controllers | `0` or `1` | `1` |
| `gyro_sensitivity` | Gyro controllers | `0.2` to `5.0` (at `1`, 40 degrees spans one screen width) | `1` |
| `invert_pointer_y` | All schemes | `0` or `1` | `0` |
| `mouse_shake` | Keyboard and mouse | `off`, `low` (a wide, fast shake), `medium`, or `high` (a small, gentle shake) | `off` |
| `motion` | Gyro controllers | `off`, `remote`, or `nunchuk` (target Wii controller for motion) | `remote` |
| `pointer_deadzone` | Controllers | `0` to `0.9` of full tilt from center | Xbox: `0.27`; generic controllers: `0.15`; others: `0.12` |
| `pointer_hide_radius` | Controllers | `0` to `0.5` pointer units (`2` equals one screen width) | `0.12` |
| `pointer_hide_seconds` | Controllers | `0` to `60` seconds (`0` disables auto-hide) | `4` |
| `pointer_speed` | All schemes | `0.2` to `6.0` pointer units per second at full tilt (`2` equals one screen width) | Keyboard: `1.6`; controllers: `2.4` |
| `rumble` | Controllers | `10` to `100` percent, in steps of `10` | `50` |
| `shake_sensitivity` | Gyro controllers | `1` (hard shake) to `5` (light shake) | `3` |
| `device_pointer` | Controllers without motion, on Android with the device's sensors | `0` or `1` (aim by the device's gyroscope) | `1` |
| `device_motion` | Controllers without motion, on Android with the device's sensors | `off`, `remote`, or `nunchuk` (what shaking the device does) | `remote` |
| `stick_curve` | Controllers | `1` (straight) to `3`: the move stick's response between the dead zone and `stick_outer`, as that share of the travel raised to this power | `1` |
| `stick_deadzone` | Controllers | `0` to `0.9` of full tilt | Xbox: `0.24`; generic controllers: `0.15`; others: `0.12` |
| `stick_outer` | Controllers | `0.5` to `1` of full tilt: the push that already counts as full | `1` |
| `touch_pointer` | PlayStation and Steam | `0` or `1` | `1` |
| `touch_sensitivity` | PlayStation and Steam | `0.2` to `5.0` (at `1`, one full touchpad slide spans one screen width) | `1` |
| `trigger_threshold` | Controllers | `0.05` to `0.95` of a trigger's travel, from which it counts as pressed | `0.376` (96 of 255) |
| `vibration` | Controllers | `0` or `1` | `1` |

## Screenshots

On Windows, Linux and macOS, press <kbd>F2</kbd> to save a screenshot (on a Mac keyboard you may need <kbd>Fn</kbd>+<kbd>F2</kbd>). It works in play, in menus, while paused and over the Settings menu. A **Screenshot Saved** card with the file's name then rises in the bottom right corner; click it to open the folder. The card is never part of a picture, and it does not appear while a mod hides the whole HUD.

To use another key, open **Settings** > **GENERAL**, choose **Screenshot key** and press the new key. <kbd>Backspace</kbd> on that row leaves screenshots without a key. **Screenshots folder** below it opens the folder with your pictures. The key is saved as `screenshot_key` in `runtime_settings.ini`.

The picture is a PNG at the size of the game's window (the whole screen when full screen), or at the **Internal resolution** where that is larger; its HUD and menus are drawn at that size too. It is always in standard colour (SDR), even with HDR on, and has no black bars. It is saved as `screenshots/nebula-YYYYMMDD-HHMMSS.png` in Nebula's data folder (`%LOCALAPPDATA%\Nebula` on Windows, `~/.local/share/Nebula` on Linux, `~/Library/Application Support/Nebula` on macOS, or the `data` folder of a portable copy).

The screenshot key takes no screenshot while you are choosing a key for a control, while a benchmark runs, or if you have bound the same key to a control or a mod you have turned on uses it: it then does what you bound it to.

## Settings menu

Open or close the Settings menu by pressing <kbd>F1</kbd>, **View+Menu** (Xbox/Steam), **Share+Options** (PlayStation), or **Minus+Plus** (Switch), or by choosing **Settings** from the pause menu. Settings can be opened after you select a save file (not during boot logos, the title screen, or file select). While open, gameplay, music, sound effects, and video playback pause. Any buttons held when closing the menu are ignored by the game until you release them.

| Keyboard | Controller | Action |
|---|---|---|
| <kbd>F1</kbd> | View+Menu, Share+Options, Minus+Plus | Open or close menu |
| <kbd>Tab</kbd> / <kbd>Page Down</kbd>, <kbd>Page Up</kbd> | RB / R, LB / L | Next page, previous page |
| <kbd>Up</kbd>, <kbd>Down</kbd> | D-pad or left stick up/down | Move selection |
| <kbd>Left</kbd>, <kbd>Right</kbd> | D-pad or left stick left/right, A | Change selected value |
| <kbd>Left</kbd>, <kbd>Right</kbd>, <kbd>Space</kbd> | D-pad or left stick left/right, A | Choose and activate a button in a button row (such as **Import file** or **Open**) |
| <kbd>Enter</kbd> | Y | Apply changes (use <kbd>Space</kbd> or **Y** on the **CONTROLS** page) |
| <kbd>Backspace</kbd> | X | Revert unsaved changes (clears the row on a binding row) |
| <kbd>Esc</kbd> | B, Menu, or Plus | Close menu |

On Switch controllers, **A** confirms and **B** closes. On PlayStation controllers, **Cross** confirms, **Circle** closes, **Square** clears/undoes, and **Triangle** applies.

### Using a pointer in the settings menu

You can also navigate Settings with a mouse or Wii Remote; hovering selects the row beneath the pointer:

* Click a setting's arrows (or anywhere on the row) to step values; holding repeats.
* Drag slider handles or click along the track to adjust volume, sharpening, and numeric control sliders.
* Hold **A** or the left mouse button and drag to scroll long lists.
* Scroll the mouse wheel to scroll the page. While a keyboard row waits for an input, the wheel is the input chosen.

### Applying changes

All edits—including audio mix and text speed—remain staged until you select **Apply**. Pressing **Undo** or closing the menu discards unapplied changes. If you attempt to close with pending edits, Nebula prompts you:

* <kbd>Enter</kbd> or **Y:** Apply changes and close.
* <kbd>Backspace</kbd> or **X:** Discard changes and close.
* <kbd>Esc</kbd> or **B:** Return to the Settings menu.

> [!NOTE]
> Changing the UI or game language takes effect after you restart Nebula, because language tables are loaded once during startup.

### Pages

The Settings menu contains eight pages: **DISPLAY** (with the HUD's shape, size and margin and the controller battery sign), **GRAPHICS**, **CONTROLS**, **AUDIO**, **GENERAL** (text speed, button icons, the FPS display, the screenshot key and folder, language, Discord integration, and Miis), **MODS**, **SYSTEM**, and **ACCESSIBILITY**. Texture packs, texture dumping, and the movies folder are located under **GRAPHICS**. A ninth page, **ADVANCED** (any galaxy and star, the Grand Stars), is a testing tool: it appears only when Nebula is started with `--mod-dev`, never in a normal release.

### The ACCESSIBILITY page

| Group | Setting | Values | What it does |
|---|---|---|---|
| VISION | COLOUR FILTER | OFF, PROTANOPIA, DEUTERANOPIA, TRITANOPIA | Separates colors that are hard to tell apart: protanopia and deuteranopia for red and green, tritanopia for blue and yellow. |
| | FILTER STRENGTH | 0 to 100% (shown while a filter is on) | How strongly the colors are shifted. |
| | COMET SHAPES | OFF, ON | Gives each Prankster Comet a shape as well as a color. |
| | HIGH-CONTRAST POINTER | OFF, ON | A larger Star Pointer in yellow and black. |
| | SCREEN SHAKE | OFF, 10 to 100% | How much the camera shakes. OFF keeps it still. |
| | REDUCE MOTION | OFF, ON | Menus fade in and out and change pages at once, without sliding. |
| | HIGH CONTRAST | OFF, ON | Darker text and marks in the menus. |
| DIALOGUE | DIALOGUE SIZE | 80 to 180% | The text size of dialogue and story scenes. |
| | DIALOGUE BACKGROUND | OFF, 10 to 100% | A dark background behind story scene text. |
| | SPEAKER NAMES | OFF, ON | Shows who is speaking above their lines. |
| GAMEPLAY | CROUCH | HOLD, TOGGLE | TOGGLE crouches on one press and stands up on the next. |
| | SPIN WHILE HELD | OFF, ON | Hold the spin button to keep spinning. |
| | SPIN HELP | OFF, ON | A spin pressed slightly too early still happens. |
| HEARING | MONO SOUND | OFF, ON | Plays the same sound from both sides. |

### The MODS page

The **MODS** page displays two columns: disabled mods on the left and enabled mods on the right. When two enabled mods modify the same file or texture, the higher mod in the list takes priority.

To enable, disable, or reorder a mod:

* **Pointer:** Hold **A** or the left mouse button on a mod, drag it to the insertion line, and release.
* **Keyboard or controller:** Press **A** (or <kbd>Space</kbd>) to pick up the mod, move it with the D-pad or stick (left disables, right enables, up/down reorders), and press **A** again to drop it.

Action buttons below the lists let you import a file or folder, open the selected mod's options, open the `mods` folder, and rescan the folder. Selecting **Apply** prompts you to restart Nebula so the updated mod load order takes effect. To uninstall a mod, select it on the **MODS** page and choose **REMOVE**. You can also close Nebula and delete the mod from the `mods` folder yourself. Nebula keeps which mods are on, their order and their options in `mods.ini`, next to `config.ini`.

A mod's **Details** page shows what the mod is, and its **Settings** page holds its options, keys and texture categories. A change on the Settings page takes effect when you select **Apply** (<kbd>Enter</kbd>, or the confirm button shown at the bottom). **Back** asks whether to apply or discard changes that were not applied.

An option whose choices have pictures opens a grid of cards. Move in it with the D-pad, stick or arrow keys, and by a screenful with LB and RB (<kbd>Page Up</kbd>, <kbd>Page Down</kbd>). Select a card with **A**, <kbd>Space</kbd>, a click or a tap.

## HOME Menu

Press <kbd>H</kbd>, **Home** (Switch), **PS** (PlayStation), or **Steam** (Steam controllers) to open the HOME Menu over the paused game. It provides **Return to game**, **Reset**, and **Quit** (**Reset** and **Quit** ask for confirmation).

| Keyboard | Controller | Action |
|---|---|---|
| <kbd>Up</kbd>, <kbd>Down</kbd>, <kbd>Left</kbd>, <kbd>Right</kbd> | D-pad or left stick | Select item |
| <kbd>Enter</kbd>, <kbd>Space</kbd> | A | Confirm |
| <kbd>Esc</kbd>, <kbd>Backspace</kbd> | B | Go back or close menu |

You can also hover with the pointer and click to select an option.

## Acknowledgements

Nebula implements its controller stack natively. Protocol handling references SDL's zlib-licensed HIDAPI drivers (Switch, Switch 2, PlayStation 4, PlayStation 5, and Steam Controller), Valve's zlib-licensed `controller_structs.h` and `controller_constants.h`, the Linux `hid-steam.c` driver, and dekuNukem's Nintendo Switch reverse-engineering documentation. Gyro pointer axes follow JoyShockMapper's player-space and world-space conventions.

## Further reading

* [Using a Wii Remote](using-a-wii-remote.md)
* [Diagnostics](diagnostics.md)
