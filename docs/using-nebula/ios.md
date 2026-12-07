---
title: Nebula on iPhone and iPad
shortTitle: iPhone and iPad
intro: Build Nebula for iPhone and iPad, make an .ipa, install it with a sideloading tool, and set up the game from your own disc image.
contentType: how-tos
---

## About Nebula on iPhone and iPad

Nebula for iPhone and iPad is the same game as on a Mac: the Metal renderer, the game module and the importer that prepares the game from your own Super Mario Galaxy disc image. There is no App Store release. You build the app on a Mac and install it yourself.

Nebula needs iOS or iPadOS 16 or later. It runs in every orientation on an iPad (both portrait and both landscape), and in both landscape orientations and portrait on an iPhone. The picture fills the screen at its full resolution in each.

## Building Nebula

You need a Mac with Apple silicon, Xcode, and the toolchain folder the macOS build uses (LLVM, libc++ built for iOS, and the dependency checkouts). Build the macOS app on the same Mac first: its shader tools run during the iOS build.

1. Build libc++ for iOS, once:

   ```sh
   platform/apple/build_libcxx.sh <llvm-source> ~/nebula-tools/toolchain/llvm ~/nebula-tools/toolchain/libcxx ios arm64
   ```

   Use `ios-simulator` in place of `ios` for the Simulator's libc++.

1. Build and pack the app:

   ```sh
   platform/ios/build_ios.sh -t ~/nebula-tools -w ~/nebula-work/ios-device \
       -H ~/nebula-work/build/macos-arm64/host/host-tools -p iphoneos
   ```

   The result is `~/nebula-work/ios-device/Nebula.app`. Use `-p iphonesimulator` for the iOS Simulator on the Mac, and `-j` to limit how many compiles run at once.

`build_ios.sh` signs the app ad hoc (`-c -`) unless you give it a signing identity with `-c` and a provisioning profile with `-e`. An ad-hoc app runs in the Simulator. For a device, a sideloading tool signs it again with your Apple ID, or you sign it yourself with `-c` and `-e`.

## Making an .ipa

A sideloading tool takes an `.ipa`: a zip file with the app in a folder named `Payload`.

```sh
cd ~/nebula-work/ios-device
rm -rf ipa && mkdir -p ipa/Payload
cp -R Nebula.app ipa/Payload/
(cd ipa && zip -qry ../Nebula.ipa Payload)
```

`zip -y` keeps the links inside the game module's framework as links. The tool that installs the `.ipa` signs it again, so the ad-hoc signature does not matter.

## Installing Nebula

Each of these tools signs Nebula with your own Apple ID and installs it. With a free Apple ID, an app stays signed for 7 days and you can have at most 3 sideloaded apps at a time. After 7 days Nebula does not open until it is signed again. Your game data and saves stay on the device.

### AltStore or SideStore

1. Install AltStore (with AltServer on your Mac or PC) or SideStore on the device, following its own instructions.
1. Copy `Nebula.ipa` to the device, for example with AirDrop to the Files app.
1. In AltStore or SideStore, open **My Apps**, tap **+** and choose `Nebula.ipa`.

AltStore and SideStore sign Nebula again before the 7 days run out when they can reach their helper (AltServer on your computer, or SideStore's own connection).

### Sideloadly

1. Connect the device to your Mac or PC with a cable.
1. Open Sideloadly, drop `Nebula.ipa` on its window and enter your Apple ID.
1. Click **Start**.

Repeat these steps within 7 days to sign Nebula again.

### Xcode with a free Apple ID

1. In Xcode, open **Settings** > **Accounts** and add your Apple ID. Xcode makes a **Personal Team** for it.
1. Connect the device, turn on **Developer Mode** on it (**Settings** > **Privacy & Security** > **Developer Mode**), and let it restart.
1. Build with your Personal Team's development identity and a provisioning profile for the bundle ID `dev.nebula.galaxy`, then install the app:

   ```sh
   platform/ios/build_ios.sh ... -p iphoneos -c "Apple Development: you@example.com (TEAMID)" -e path/to/profile.mobileprovision
   xcrun devicectl device install app --device <device> ~/nebula-work/ios-device/Nebula.app
   ```

1. On the device, open **Settings** > **General** > **VPN & Device Management** and trust your developer certificate.

A free Personal Team's profiles last 7 days, as with the other tools.

## Setting up the game

The first start asks for your Super Mario Galaxy disc image. Nebula reads it and prepares the game from it, once. This takes about a minute and needs about 4.4 GB free.

You can give Nebula the disc image in either of two ways:

- Tap **Choose disc image…** and pick it in the Files picker. The image is read where it is: it is not copied first.
- Put it in Nebula's folder in the Files app (**On My iPhone** or **On My iPad** > **Nebula**), then open Nebula. Nebula finds it and starts at once.

A `game.pak` made by Nebula on a Mac works too: put it in Nebula's folder in the Files app and open Nebula. It is moved into place.

Nebula keeps the prepared game, your saves and its log inside the app. Deleting Nebula deletes them.

## Mods

Mods import as on a Mac: in **Settings** > **Mods**, choose an archive or a folder in the Files picker, or put the `.luma` file or archive in Nebula's folder in the Files app and open Nebula. Nebula moves each file it imported to the folder's `Imported` folder.

An iPhone or iPad cannot run every mod a Mac runs:

- Mods packed as `.luma` files that change game content work.
- A mod's code runs only from a library signed for your device. iOS loads no other code, and Nebula makes none while it runs. A `.luma` file's code for `ios-arm64` is not signed when you import it, so a mod's code is never run on a device and Nebula does not ask to allow it; its files and layers still play, and the Mods page says why its code is off. LumaKit has no iOS version yet, so the mods that need it are off too.
- Loose mod files that need converting (the unconverted folders a Mac plays as they are) need a computer: convert them to a `.luma` file with LumaLink first.
