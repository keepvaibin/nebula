---
title: Nebula on iPhone and iPad
shortTitle: iPhone and iPad
intro: Build Nebula for iPhone and iPad, package an .ipa, install it with a sideloading tool, and set up the game from your disc image.
contentType: how-tos
---

## About Nebula on iPhone and iPad

Nebula for iPhone and iPad runs the same core components as the macOS build: the Metal renderer, the game module, and the importer that prepares game assets from your Super Mario Galaxy disc image. Because Nebula is not distributed on the App Store, you build the app on a Mac and install it on your device.

> [!IMPORTANT]
> The iPhone and iPad builds have only ever been started in the iOS Simulator, never on a real iPhone or iPad. Treat them as untested on devices.

Nebula requires iOS or iPadOS 16 or later. It renders at full native resolution across all four orientations on iPad (portrait and landscape) and in portrait and both landscape orientations on iPhone.

## Building Nebula

To build for iOS, you need an Apple silicon Mac, Xcode, the [build tools for the macOS app](../../README.md#build-from-source) (CMake, Ninja, Python, and Rust), and a tools folder, here `~/nebula-tools`, with LLVM in `toolchain/llvm`. Run the commands from the root of the Nebula source.

1. Add the Rust target for iPhone and iPad, and tell the build where LLVM is:

   ```sh
   rustup target add aarch64-apple-ios
   export LLVM_ROOT=~/nebula-tools/toolchain/llvm
   ```

   For the iOS Simulator, also run `rustup target add aarch64-apple-ios-sim`.

1. Fetch the dependencies and build `libc++` for macOS and iOS (you only need to do this once):

   ```sh
   sh tools/fetch_build_deps.sh ~/nebula-tools/deps apple
   sh platform/apple/build_libcxx.sh <llvm-source> ~/nebula-tools/toolchain/llvm ~/nebula-tools/toolchain/libcxx macos arm64
   sh platform/apple/build_libcxx.sh <llvm-source> ~/nebula-tools/toolchain/llvm ~/nebula-tools/toolchain/libcxx ios arm64
   ```

   Replace `ios` with `ios-simulator` to build `libc++` for the iOS Simulator.

1. Build the macOS app first. The iOS build uses its shader tools.

   ```sh
   sh platform/apple/build_macos.sh -t ~/nebula-tools -w ~/nebula-work/mac
   ```

1. Build and bundle the iOS app. The `-H` folder is inside the `-w` folder of the macOS build:

   ```sh
   sh platform/ios/build_ios.sh -t ~/nebula-tools -w ~/nebula-work/ios-device \
       -H ~/nebula-work/mac/macos-arm64/host/host-tools -p iphoneos
   ```

   This produces `~/nebula-work/ios-device/Nebula.app`. Pass `-p iphonesimulator` to target the iOS Simulator, and use `-j` to limit parallel compilation jobs.

The shaders of the **Ray Traced** look are made during both builds and need `dxc`, which is in the [Vulkan SDK](https://vulkan.lunarg.com/sdk/home). Set `VULKAN_SDK` to the SDK's folder before you build. Without it the app builds and runs, but **Ray Traced** does not start.

By default, `build_ios.sh` signs the app ad hoc (`-c -`), which is sufficient for the Simulator or for re-signing with a sideloading tool. To sign directly for a physical device, pass a signing identity with `-c` and a provisioning profile with `-e`.

## Extended Virtual Addressing

Nebula maps its game data file, `game.pak` (about 4.2 GB), into memory as a whole. On iPhone and iPad this needs the **Extended Virtual Addressing** capability (`com.apple.developer.kernel.extended-virtual-addressing`) on the app's App ID. A device build signed by `build_ios.sh` takes its entitlements from the provisioning profile you pass with `-e`.

* **Paid Apple Developer Program account:** turn on Extended Virtual Addressing for the App ID, then make the provisioning profile.
* **Free Apple ID:** Apple does not offer this capability to free accounts. You can install the app, but expect that it cannot open the game data. This has not been tried on a real device.

The bundle ID is `dev.nebula.galaxy`, set in `platform/ios/Info.ios.plist.in`. If your account cannot register that ID, change it there to one of your own before you build.

## Making an .ipa

Sideloading tools install `.ipa` archives, which are ZIP files containing `Nebula.app` inside a top-level `Payload` directory:

```sh
cd ~/nebula-work/ios-device
rm -rf ipa && mkdir -p ipa/Payload
cp -R Nebula.app ipa/Payload/
(cd ipa && zip -qry ../Nebula.ipa Payload)
```

> [!NOTE]
> Your sideloading tool signs the `.ipa` again when it installs it, so the ad-hoc signature from the build does not matter. Each game module is in a framework of its own (`smg_game.framework` and `smg_game_plain.framework`), because these tools sign one program per framework. The build checks this.

## Installing Nebula

Each tool below signs Nebula with your Apple ID and installs it on your device. See [Extended Virtual Addressing](#extended-virtual-addressing) first: a free Apple ID can install Nebula, but cannot give it that capability. We have not tested whether these tools turn it on for a paid account.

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

### With Xcode and a paid Developer account

1. In Xcode, open **Settings** > **Accounts** and add your Apple ID.
1. Connect your device, enable **Developer Mode** under **Settings** > **Privacy & Security** > **Developer Mode**, and restart the device.
1. Build with your development identity and a provisioning profile for bundle ID `dev.nebula.galaxy` that includes Extended Virtual Addressing, then install the app:

   ```sh
   platform/ios/build_ios.sh ... -p iphoneos -c "Apple Development: you@example.com (TEAMID)" -e path/to/profile.mobileprovision
   xcrun devicectl device install app --device <device> ~/nebula-work/ios-device/Nebula.app
   ```

1. On your device, go to **Settings** > **General** > **VPN & Device Management** and trust your developer certificate.

A free Apple ID gives you only a **Personal Team**, which cannot add Extended Virtual Addressing. Its profiles also expire after 7 days.

## Setting up the game

On first launch, Nebula prompts you for your Super Mario Galaxy disc image and prepares the game data once. Preparation takes several minutes (about six on a fast PC) and requires roughly 4.6 GB of free storage.

Provide your disc image in either of two ways:

* Tap **Choose disc image…** and select it in the Files picker. Nebula reads the image in place without copying it first.
* Place the disc image in Nebula's folder in the Files app (**On My iPhone** or **On My iPad** > **Nebula**), then open Nebula. Nebula detects the image and begins setup automatically.

You can also reuse a `game.pak` prepared by Nebula on a Mac: copy it into Nebula's folder in the Files app and launch Nebula, which moves the file into place.

> [!WARNING]
> Nebula stores the prepared game data, your saves, and logs inside the app container. Deleting the Nebula app permanently deletes all of these files.

## Mods

Import mods the same way as on macOS: go to **Settings** > **Mods** and select an archive or folder in the Files picker. You can also copy them into Nebula's folder in the Files app and open Nebula: it takes `.luma`, `.lumas`, `.zip`, `.7z`, and `.rar` files, and folders that hold a `luma.json`.

Nebula moves each of these into the `Imported` subfolder and imports it from there. When the import succeeds, Nebula deletes that copy from `Imported`. A mod that was not imported stays in `Imported`.

Because of iOS platform restrictions, not all macOS mods work on iPhone and iPad:

* **Content-only `.luma` mods:** Supported.
* **Code mods:** Unsupported on physical devices. iOS permits executing only code signed with the app bundle, and Nebula does not generate executable code at runtime. Because `ios-arm64` binaries inside a `.luma` file are unsigned on import, Nebula never runs mod code on devices and does not prompt you to enable it. The mod's content files and layers still load, and the **Mods** page explains why its code is disabled. Mods that depend on LumaKit are also disabled because LumaKit does not yet have an iOS build.
* **Mod folders:** A folder with a `luma.json` is accepted. Convert other loose mod folders into a `.luma` file with LumaLink on a computer first.
