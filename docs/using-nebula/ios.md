---
title: Nebula on iPhone and iPad
shortTitle: iPhone and iPad
intro: Build Nebula for iPhone and iPad, package an .ipa, install it with a sideloading tool, and set up the game from your disc image.
contentType: how-tos
---

## About Nebula on iPhone and iPad

Nebula for iPhone and iPad runs the same core components as the macOS build: the Metal renderer, the game module, and the importer that prepares game assets from your Super Mario Galaxy disc image. Because Nebula is not distributed on the App Store, you build the app on a Mac and install it on your device.

Nebula requires iOS or iPadOS 16 or later. It renders at full native resolution across all four orientations on iPad (portrait and landscape) and in portrait and both landscape orientations on iPhone.

## Building Nebula

To build for iOS, you need an Apple silicon Mac, Xcode, and the macOS build toolchain directory (LLVM, `libc++` for iOS, and dependency checkouts). Build the macOS app on the same Mac first, as the iOS build depends on its host shader tools.

1. Build `libc++` for iOS (you only need to do this once):

   ```sh
   platform/apple/build_libcxx.sh <llvm-source> ~/nebula-tools/toolchain/llvm ~/nebula-tools/toolchain/libcxx ios arm64
   ```

   Replace `ios` with `ios-simulator` to build `libc++` for the iOS Simulator.

1. Build and bundle the app:

   ```sh
   platform/ios/build_ios.sh -t ~/nebula-tools -w ~/nebula-work/ios-device \
       -H ~/nebula-work/build/macos-arm64/host/host-tools -p iphoneos
   ```

   This produces `~/nebula-work/ios-device/Nebula.app`. Pass `-p iphonesimulator` to target the iOS Simulator, and use `-j` to limit parallel compilation jobs.

By default, `build_ios.sh` signs the app ad hoc (`-c -`), which is sufficient for the Simulator or for re-signing with a sideloading tool. To sign directly for a physical device, pass a signing identity with `-c` and a provisioning profile with `-e`.

## Making an .ipa

Sideloading tools install `.ipa` archives, which are ZIP files containing `Nebula.app` inside a top-level `Payload` directory:

```sh
cd ~/nebula-work/ios-device
rm -rf ipa && mkdir -p ipa/Payload
cp -R Nebula.app ipa/Payload/
(cd ipa && zip -qry ../Nebula.ipa Payload)
```

> [!NOTE]
> The `-y` flag preserves symbolic links inside the game module's framework. Your sideloading tool re-signs the `.ipa` during installation, so the initial ad-hoc signature does not affect installation.

## Installing Nebula

Each tool below signs Nebula with your Apple ID and installs it on your device.

> [!IMPORTANT]
> With a free Apple ID, sideloaded apps expire after 7 days and you can have at most 3 sideloaded apps installed at once. After 7 days, Nebula will not launch until you re-sign it, but your game data and saves remain intact on the device.

### AltStore or SideStore

1. Install AltStore (with AltServer on your Mac or PC) or SideStore on your device following the tool's documentation.
1. Transfer `Nebula.ipa` to your device (for example, via AirDrop to the **Files** app).
1. In AltStore or SideStore, open **My Apps**, tap **+**, and select `Nebula.ipa`.

AltStore and SideStore automatically refresh Nebula before the 7-day signature expires whenever they can reach AltServer or the SideStore helper connection.

### Sideloadly

1. Connect your device to your Mac or PC with a cable.
1. Open Sideloadly, drag `Nebula.ipa` onto the window, and enter your Apple ID.
1. Click **Start**.

Repeat these steps within 7 days to renew the signature.

### Xcode with a free Apple ID

1. In Xcode, open **Settings** > **Accounts** and add your Apple ID. Xcode creates a **Personal Team** automatically.
1. Connect your device, enable **Developer Mode** under **Settings** > **Privacy & Security** > **Developer Mode**, and restart the device.
1. Build with your Personal Team's development identity and a provisioning profile for bundle ID `dev.nebula.galaxy`, then install the app:

   ```sh
   platform/ios/build_ios.sh ... -p iphoneos -c "Apple Development: you@example.com (TEAMID)" -e path/to/profile.mobileprovision
   xcrun devicectl device install app --device <device> ~/nebula-work/ios-device/Nebula.app
   ```

1. On your device, go to **Settings** > **General** > **VPN & Device Management** and trust your developer certificate.

Free Personal Team provisioning profiles expire after 7 days, just like sideloading tools.

## Setting up the game

On first launch, Nebula prompts you for your Super Mario Galaxy disc image and prepares the game data once. Preparation takes several minutes (about six on a fast PC) and requires roughly 5.6 GB of free storage.

Provide your disc image in either of two ways:

* Tap **Choose disc image…** and select it in the Files picker. Nebula reads the image in place without copying it first.
* Place the disc image in Nebula's folder in the Files app (**On My iPhone** or **On My iPad** > **Nebula**), then open Nebula. Nebula detects the image and begins setup automatically.

You can also reuse a `game.pak` prepared by Nebula on a Mac: copy it into Nebula's folder in the Files app and launch Nebula, which moves the file into place.

> [!WARNING]
> Nebula stores the prepared game data, your saves, and logs inside the app container. Deleting the Nebula app permanently deletes all of these files.

## Mods

Import mods the same way as on macOS: go to **Settings** > **Mods** and select an archive or folder in the Files picker, or copy `.luma` files and archives into Nebula's folder in the Files app and open Nebula. Nebula moves imported files into the `Imported` subfolder.

Because of iOS platform restrictions, not all macOS mods work on iPhone and iPad:

* **Content-only `.luma` mods:** Supported.
* **Code mods:** Unsupported on physical devices. iOS permits executing only code signed with the app bundle, and Nebula does not generate executable code at runtime. Because `ios-arm64` binaries inside a `.luma` file are unsigned on import, Nebula never runs mod code on devices and does not prompt you to enable it. The mod's content files and layers still load, and the **Mods** page explains why its code is disabled. Mods that depend on LumaKit are also disabled because LumaKit does not yet have an iOS build.
* **Unconverted loose mod folders:** Unsupported directly on iOS. Convert loose folders into a `.luma` archive on a computer using LumaLink before transferring them to your device.
