---
title: Nebula on iPhone and iPad
shortTitle: iPhone and iPad
intro: Build Nebula on your Mac, install it on your iPhone or iPad, and set up the game from your own disc.
contentType: how-tos
---

> [!IMPORTANT]
> **Before you start**
>
> Nebula isn't on the App Store, so you have to build the app on a Mac and install it yourself. You need:
>
> * **A Mac with Apple silicon** (M1 or newer).
> * **An iPhone or iPad with iOS 16 or iPadOS 16 or later**, and about 4.6 GB of free space on it.
> * **A paid Apple Developer account.** The game file, `game.pak`, is about 4.2 GB, and Nebula needs to open all of it at once. iOS only allows this for apps with a permission called Extended Virtual Addressing, which Apple only gives to paid accounts. You can install Nebula with a free Apple ID, but it most likely won't be able to open the game.
> * **Your own Super Mario Galaxy disc image**, or a `game.pak` that Nebula already made on your Mac.
>
> Please keep in mind that Nebula for iPhone and iPad has only been tested in the iOS Simulator so far, so I can't promise that it works on a real device yet.

You only need to do Step 1 once. Run all of the commands below in the **Terminal** app on your Mac.

## Step 1: Prepare your Mac

1. Install [Xcode](https://apps.apple.com/app/xcode/id497799835) from the App Store, then open it once so it can finish installing.
1. Install [Homebrew](https://brew.sh/), then use it to get the build tools:

   ```sh
   brew install cmake ninja python
   ```

1. Install [Rust](https://rustup.rs/), then close Terminal and open it again. Add support for iPhone and iPad with this command:

   ```sh
   rustup target add aarch64-apple-ios
   ```

1. Download Nebula's source code and go into its folder. You need to be in this folder for all of the commands that follow.

   ```sh
   git clone https://github.com/keepvaibin/nebula.git ~/nebula
   cd ~/nebula
   ```

1. Download LLVM, which is the compiler Nebula is built with, and its source code. The two downloads are about 1.6 GB together.

   ```sh
   mkdir -p ~/nebula-tools/toolchain/llvm ~/nebula-tools/llvm-source
   curl -fL https://github.com/llvm/llvm-project/releases/download/llvmorg-22.1.6/LLVM-22.1.6-macOS-ARM64.tar.xz | tar -xJf - -C ~/nebula-tools/toolchain/llvm --strip-components 1
   curl -fL https://github.com/llvm/llvm-project/releases/download/llvmorg-22.1.6/llvm-project-22.1.6.src.tar.xz | tar -xJf - -C ~/nebula-tools/llvm-source --strip-components 1
   ```

1. Download the libraries Nebula uses, and build the C++ library for your Mac and for iOS:

   ```sh
   sh tools/fetch_build_deps.sh ~/nebula-tools/deps apple
   sh platform/apple/build_libcxx.sh ~/nebula-tools/llvm-source ~/nebula-tools/toolchain/llvm ~/nebula-tools/toolchain/libcxx macos arm64
   sh platform/apple/build_libcxx.sh ~/nebula-tools/llvm-source ~/nebula-tools/toolchain/llvm ~/nebula-tools/toolchain/libcxx ios arm64
   ```

1. If you want to use the **Ray Traced** look, install the [Vulkan SDK](https://vulkan.lunarg.com/sdk/home) and set `VULKAN_SDK` to its folder before you build. You can skip this step if you don't need ray tracing.

## Step 2: Build the app

1. Tell the build where to find LLVM. You need to run this line again whenever you open a new Terminal window to build.

   ```sh
   export LLVM_ROOT=~/nebula-tools/toolchain/llvm
   ```

1. Build the Mac app, since the iPhone and iPad build uses some tools that are made in this step:

   ```sh
   sh platform/apple/build_macos.sh -t ~/nebula-tools -w ~/nebula-work/mac
   ```

1. Build the iPhone and iPad app:

   ```sh
   sh platform/ios/build_ios.sh -t ~/nebula-tools -w ~/nebula-work/ios-device \
       -H ~/nebula-work/mac/macos-arm64/host/host-tools -p iphoneos
   ```

The finished app is at `~/nebula-work/ios-device/Nebula.app`.

If your Mac slows down too much during a build, add `-j 4` to the end of the command so it only compiles 4 files at a time.

## Step 3: Install on your iPhone or iPad

I recommend installing Nebula with Xcode's tools, since you can turn on Extended Virtual Addressing yourself that way. You can also use a sideloading app like AltStore, SideStore, or Sideloadly, but I haven't tested if they turn it on for a paid account.

### With your paid Apple Developer account

1. In Xcode, open **Settings** > **Accounts** and add your Apple ID. If you don't have a certificate yet, select **Manage Certificates**, click **+**, and choose **Apple Development**.
1. Connect your iPhone or iPad to your Mac. On the device, go to **Settings** > **Privacy & Security** > **Developer Mode**, turn it on, and restart the device.
1. Go to [Certificates, Identifiers & Profiles](https://developer.apple.com/account/resources) on Apple's website and make an App ID for `dev.nebula.galaxy`. Turn on **Extended Virtual Addressing** in its list of capabilities.

   If Apple says that ID isn't available, use one of your own, like `com.yourname.nebula`. Then change `dev.nebula.galaxy` to your ID in `platform/ios/Info.ios.plist.in`.

1. On the same website, make an **iOS App Development** provisioning profile for that App ID. Select your certificate and your device, then download the profile. If your device isn't in the list, add it under **Devices** with its UDID first. To see the UDID, select your device in Finder and click the text below its name.
1. Find the name of your certificate with this command. It looks like `Apple Development: you@example.com (TEAMID)`.

   ```sh
   security find-identity -v -p codesigning
   ```

1. Build the app again with your certificate (`-c`) and your profile (`-e`), so it's signed for your device:

   ```sh
   sh platform/ios/build_ios.sh -t ~/nebula-tools -w ~/nebula-work/ios-device \
       -H ~/nebula-work/mac/macos-arm64/host/host-tools -p iphoneos \
       -c "Apple Development: you@example.com (TEAMID)" -e path/to/profile.mobileprovision
   ```

1. Find your device in this list, then install the app. Replace `<device>` with the identifier from the list.

   ```sh
   xcrun devicectl list devices
   xcrun devicectl device install app --device <device> ~/nebula-work/ios-device/Nebula.app
   ```

1. If your device says it doesn't trust the developer, go to **Settings** > **General** > **VPN & Device Management** and trust your certificate.

### With AltStore, SideStore, or Sideloadly

These apps install `.ipa` files, so make one from your app first:

```sh
cd ~/nebula-work/ios-device
rm -rf ipa && mkdir -p ipa/Payload
cp -R Nebula.app ipa/Payload/
(cd ipa && zip -qry ../Nebula.ipa Payload)
```

This makes `~/nebula-work/ios-device/Nebula.ipa`. The sideloading app signs it again with your Apple ID when you install it.

**AltStore or SideStore**

1. Install AltStore (with AltServer on your Mac or PC) or SideStore on your device by following the steps on their website.
1. Send `Nebula.ipa` to your device, for example with AirDrop to the **Files** app.
1. In AltStore or SideStore, open **My Apps**, tap **+**, and select `Nebula.ipa`.

**Sideloadly**

1. Connect your device to your Mac or PC with a cable.
1. Open Sideloadly, drag `Nebula.ipa` onto the window, enter your Apple ID, and click **Start**.

> [!IMPORTANT]
> With a free Apple ID, sideloaded apps expire after 7 days, and you can only have 3 of them installed at once. When Nebula expires it won't open until you sign it again, but your game and saves stay on the device. AltStore and SideStore renew it for you while they can reach AltServer or the SideStore helper connection. With Sideloadly you have to install it again yourself.

## Step 4: Copy your game file

Nebula asks for your game when you open it for the first time. You can add it in one of these three ways:

* **Choose your disc image in Nebula:** Tap **Choose disc image…** and select the file. Nebula reads the disc image from where it is, so it doesn't need space for a copy.
* **Put your disc image in Nebula's folder:** In the Files app, copy it to **On My iPhone** or **On My iPad** > **Nebula**, then open Nebula. The setup starts automatically.
* **Use the `game.pak` from your Mac:** If you already play Nebula on your Mac, you can copy its `game.pak` and skip the setup. Connect your device to your Mac, select it in Finder, open the **Files** tab, and drag `game.pak` onto **Nebula**. You can find the file in `~/Library/Application Support/Nebula/game` on your Mac. Nebula moves it to the right folder the next time you open the app.

If you use a disc image, Nebula needs to prepare the game once. This takes several minutes (about six on a fast PC) and needs about 4.6 GB of free space.

> [!WARNING]
> The game, your saves, and the logs are stored inside the app, so they are deleted if you delete Nebula from your device.

Nebula runs at the full resolution of your screen. It supports all four orientations on iPad, and portrait and both landscape orientations on iPhone.

## Using mods

To add a mod, go to **Settings** > **Mods** and select the file. You can also copy mods into Nebula's folder in the Files app and open Nebula. Both ways accept `.luma`, `.lumas`, `.zip`, `.7z`, and `.rar` files, as well as folders with a `luma.json` in them.

Nebula moves mods from its folder into the `Imported` folder while it imports them, and deletes them from there when the import works. A mod that stays in `Imported` couldn't be imported.

Please keep in mind that not every mod works on iPhone and iPad:

* `.luma` mods that only change content work normally.
* Mods with code load without their code, since iOS only runs code that was signed together with the app. The **Mods** page shows the reason next to the mod.
* Mods that need LumaKit are turned off, since there is no iOS version of LumaKit yet.
* Mod folders without a `luma.json` need to be converted into a `.luma` file with LumaLink on a computer first.

## Trying it in the iOS Simulator

You can try the iPhone and iPad app on your Mac without a device or a paid account. Follow Step 1 and build the Mac app from Step 2, then run these commands:

```sh
rustup target add aarch64-apple-ios-sim
sh platform/apple/build_libcxx.sh ~/nebula-tools/llvm-source ~/nebula-tools/toolchain/llvm ~/nebula-tools/toolchain/libcxx ios-simulator arm64
sh platform/ios/build_ios.sh -t ~/nebula-tools -w ~/nebula-work/ios-sim \
    -H ~/nebula-work/mac/macos-arm64/host/host-tools -p iphonesimulator
```

Then start a Simulator from Xcode and drag `~/nebula-work/ios-sim/Nebula.app` onto it.
