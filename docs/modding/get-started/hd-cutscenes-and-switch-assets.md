---
title: HD cutscenes & Switch (Hagi) assets
shortTitle: HD cutscenes & Switch assets
intro: How to use the HD textures and cutscenes from your own Switch copy in Nebula, and how to add cutscenes you upscaled yourself.
contentType: get-started
---

## Before you start

You need:

* Nebula 2.0.3 or newer, set up with your own Super Mario Galaxy disc.
* Your own dump of the Switch 1 or Switch 2 version, extracted so you can open its `romfs` folder.

> [!IMPORTANT]
> Please only use files from games you own, and don't share Nintendo's videos or textures with other people. This includes cutscenes you upscaled and any mod you make with the steps on this page.

There are two ways to use the files from the Switch version:

| | LumaLink | Nebula's import |
|---|---|---|
| What you do | Run one command, then import the `.luma` file it makes. | Import the folder on the **Mods** page. |
| HD textures | On every system | On every system |
| HD cutscenes | On every system, if you have FFmpeg | On Windows only |
| Best for | Phones, Macs, Linux, and using the same file on several devices | A quick setup on a Windows PC |

Both keep the sound and subtitles from your Wii disc, and both leave your dump unchanged.

## Making one .luma file with LumaLink

This is the best way for most people, since the HD textures and cutscenes end up in a single file that works on every system.

1. [Install LumaLink](installing-lumalink.md) 1.0.3 or newer.
1. Install [FFmpeg](https://ffmpeg.org/download.html), which LumaLink uses to convert the cutscenes. Close and reopen your terminal afterwards.

   On Windows:

   ```powershell
   winget install Gyan.FFmpeg
   ```

   On macOS:

   ```sh
   brew install ffmpeg
   ```

   On Ubuntu and Debian:

   ```sh
   sudo apt install ffmpeg
   ```

1. Open a terminal and run this command with the path to your own `romfs` folder:

   ```sh
   lumalink switch "path/to/romfs" -o switch-hd.luma
   ```

   LumaLink finds the textures, converts the nine cutscenes, checks the finished mod, and writes `switch-hd.luma`. The textures only take a few seconds. The cutscenes take longer, depending on your computer.

1. In Nebula, open **Settings** and select the **Mods** page. Select **Import file** and choose `switch-hd.luma`, or drag the file onto the Nebula window.
1. Restart Nebula.

To use the same file on your phone, copy `switch-hd.luma` to it and import it on the **Mods** page there.

You can add these options to the command:

| Option | What it does |
|---|---|
| `--skip-movies` | Makes a smaller mod with only the HD textures. |
| `--windows-only` | Keeps the cutscenes in their original format. This is faster and doesn't need FFmpeg, but the cutscenes only play on Windows. |

If LumaLink can't find FFmpeg, it still makes the mod with the cutscenes in their original format and shows you the command to install FFmpeg. For every option, see [lumalink switch](../reference/lumalink-commands/switch.md).

## Importing the folder in Nebula

You can also import the files without LumaLink:

1. In Nebula, open **Settings** and select the **Mods** page.
1. Select **Import folder** and choose the `romfs` folder of your dump, or drag that folder onto the Nebula window. The folder that contains `romfs` works too.
1. Wait until Nebula says how many textures and cutscenes it added, then restart Nebula.

The new mod is called **Switch HD**, and you can turn it on and off like any other mod.

On Windows, the import includes the nine HD cutscenes. On macOS, Linux, and Android, Nebula only plays cutscenes in its own `.nmov` format, so the import adds the textures and tells you that the cutscenes were left out. To get the cutscenes on those systems as well, use [LumaLink](#making-one-luma-file-with-lumalink).

## What you get

The Switch version has 1,974 HD pictures, and Nebula uses the 1,226 that certainly belong to a texture in the Wii game. It leaves out the others, so you never see a wrong picture. Textures with text on them match the language you play in wherever the Switch version has a picture for that language.

The nine cutscenes play in 1080p at 60 FPS:

| Cutscene | Luigi's version |
|---|---|
| `PrologueA.webm` | |
| `PrologueB.webm` | |
| `FinalBattle.webm` | `FinalBattleLuigi.webm` |
| `EpilogueA.webm` | `EpilogueALuigi.webm` |
| `EndingA.webm` | `EndingALuigi.webm` |
| `EndingB.webm` | |

If you use another texture pack at the same time, the mod higher in your list is used wherever both have the same texture.

## Adding single cutscenes by hand

If you only want some of the cutscenes, or made your own, you can put the videos in Nebula's Movies folder. In a Switch dump, the cutscenes are in this folder:

```text
romfs/data/video_replace/MarioGalaxy/MovieData/
```

Don't rename them, since Nebula uses the file name to know which cutscene to replace.

### On Windows

1. In Nebula, go to **Settings** > **Graphics** and select **Open** next to **Movies folder**.
1. Copy the `.webm` files into that folder.
1. Close Nebula and open it again.

Nebula then plays the HD videos with the sound and subtitles from your Wii disc.

If the old cutscenes still play, your PC is probably missing the VP9 video extension. You can install **VP9 Video Extensions** from the Microsoft Store, or convert the videos to MP4 with FFmpeg:

```powershell
ffmpeg -i PrologueA.webm -c:v libx264 -crf 16 -pix_fmt yuv420p PrologueA.mp4
```

To convert all nine at once, open PowerShell in the folder with the videos and run this command:

```powershell
Get-ChildItem *.webm | ForEach-Object { ffmpeg -i $_.Name -c:v libx264 -crf 16 -pix_fmt yuv420p "$($_.BaseName).mp4" }
```

After that, replace the `.webm` files in the Movies folder with the `.mp4` files.

### On macOS, Linux, and Android

On these systems, Nebula can only play cutscenes in its own `.nmov` format, which is made from AV1 video. The Switch cutscenes are VP9 videos, so you need to convert them to AV1 first and then to `.nmov`. The `.nmov` files work on every system, so you can also make them on a Windows PC and copy them to your phone or Mac.

1. Open a terminal in the folder with the `.webm` files and convert them to AV1. Converting all nine can take a while, depending on your computer.

   On macOS and Linux:

   ```sh
   mkdir av1
   for f in *.webm; do
     ffmpeg -nostdin -i "$f" -vf setparams=range=tv:colorspace=bt709:color_primaries=bt709:color_trc=bt709 \
       -c:v libsvtav1 -crf 20 -preset 6 -pix_fmt yuv420p -an "av1/$f"
   done
   ```

   On Windows, in PowerShell:

   ```powershell
   New-Item -ItemType Directory av1
   Get-ChildItem *.webm | ForEach-Object { ffmpeg -i $_.Name -vf setparams=range=tv:colorspace=bt709:color_primaries=bt709:color_trc=bt709 -c:v libsvtav1 -crf 20 -preset 6 -pix_fmt yuv420p -an "av1\$($_.Name)" }
   ```

1. Turn each AV1 video into a `.nmov` file with `nebula-import`, which comes with Nebula on Windows and Linux:

   ```sh
   nebula-import movie av1/PrologueA.webm PrologueA.nmov
   ```

   You need to use the full path to `nebula-import`, since it isn't on your `PATH`:

   | System | Where to find it |
   |---|---|
   | Linux | `files/nebula-import` in the extracted `Nebula-Linux-x64.tar.gz` |
   | Windows | `nebula-import.exe` in the `versions\<version>` folder of your Nebula installation |
   | macOS | The Mac app doesn't include `nebula-import`. You can build it from Nebula's source with `cargo build --release --locked -p nebula-import`, make the files on a Windows or Linux computer, or [let LumaLink convert the cutscenes](#making-one-luma-file-with-lumalink) instead. |

   To convert all nine at once, use one of these commands with the full path in place of `nebula-import`.

   On macOS and Linux:

   ```sh
   for f in av1/*.webm; do nebula-import movie "$f" "$(basename "$f" .webm).nmov"; done
   ```

   On Windows, in PowerShell:

   ```powershell
   Get-ChildItem av1\*.webm | ForEach-Object { & "nebula-import.exe" movie $_.FullName "$($_.BaseName).nmov" }
   ```

1. Add the `.nmov` files to Nebula:

   * **macOS and Linux:** Go to **Settings** > **Graphics**, select **Open** next to **Movies folder**, and copy the files into that folder. Then close Nebula and open it again.
   * **Android:** Put the files in a folder named `movies`, zip that folder, and copy the `.zip` to your phone. In Nebula, go to **Settings** > **Mods**, select **Import file**, and choose the `.zip`. Then turn the mod on and select **Apply**.

Nebula keeps the sound and subtitles from your Wii disc on these systems as well.

## Making a mod with your own cutscene

If you made your own video and want to share it as a mod, you can pack it into a `.luma` file with [LumaLink](installing-lumalink.md). The same `.luma` file works on every system, and Nebula converts the AV1 video to `.nmov` when the game starts.

A `.luma` mod replaces the sound of the cutscene as well as the picture, so you need to include the sound in the mod. The subtitles from the disc are also turned off for that cutscene. If you want to keep the sound and subtitles from the disc, use the Movies folder instead.

1. Create the mod:

   ```sh
   lumalink new my-cutscene --id my-cutscene --name "My Cutscene" --summary "A new opening cutscene." --author "Your name"
   ```

1. Create the folder `my-cutscene/layers/base/assets/movies/` and add these two files to it:

   * `PrologueA.webm` is your video in AV1. You can make it with the FFmpeg command from the steps above.
   * `PrologueA.ogg` is the sound in Ogg Vorbis. You can also use a WAV or FLAC file.

1. In the same folder, create a file named `PrologueA.movie.json` with this text. `replace` is the name of the cutscene you want to replace, without a file extension.

   ```json
   {
     "file": "PrologueA.webm",
     "audio": "PrologueA.ogg",
     "replace": "PrologueA"
   }
   ```

1. Pack the mod:

   ```sh
   lumalink pack my-cutscene
   ```

You can then import the `.luma` file on the **Mods** page like any other mod. If you want to play a video inside a level instead of replacing a cutscene, see [A video in a galaxy](../tutorials/a-video-in-a-galaxy.md).

## Upscaling the Wii cutscenes yourself

You can also upscale the original cutscenes from your Wii disc. For this you need your disc image, [Dolphin](https://dolphin-emu.org/), and an upscaling tool of your choice.

1. In Dolphin, right-click the game, select **Properties**, and open the **Filesystem** tab.
1. Right-click the `MovieData` folder and extract it. The nine cutscenes in it are `.thp` files.
1. Convert the cutscene you want with FFmpeg, which can open `.thp` files directly:

   ```sh
   ffmpeg -i PrologueA.thp -c:v libx264 -crf 16 -pix_fmt yuv420p PrologueA.mp4
   ```

1. Upscale the video. Keep its length and speed the same, so it still matches the sound from the disc.
1. Save the upscaled video with the same name as the original, for example `PrologueA.mp4`.
1. On Windows, put the video in the Movies folder and restart Nebula. On other systems, convert it to `.nmov` first by following the [steps above](#on-macos-linux-and-android) with this FFmpeg command, which also converts the colors of the Wii video:

   ```sh
   ffmpeg -i PrologueA.mp4 -vf scale=out_color_matrix=bt709:out_range=tv -colorspace bt709 -color_primaries bt709 -color_trc bt709 -c:v libsvtav1 -crf 20 -preset 6 -pix_fmt yuv420p -an PrologueA.webm
   ```

## Troubleshooting

| Problem | What to try |
|---|---|
| Nebula or LumaLink can't find the Switch files. | Choose the `romfs` folder itself. It needs to have a `data` folder with `texture_replace` in it. |
| The textures look the same as before. | Check that **Switch HD** is turned on under **Settings** > **Mods**, then restart Nebula. |
| The old cutscene still plays. | Check that the file has the exact name from the table above, then close Nebula and open it again. |
| The old cutscene still plays on macOS, Linux, or Android. | Check that the file is a `.nmov` file, since only Windows can play `.webm` and `.mp4` files from the Movies folder. |
| The old cutscene still plays on Windows. | Convert the video to MP4 with the command above. |
| `nebula-import` says the file is `V_VP9`. | Convert the video to AV1 first. |
| `nebula-import` says the colors of the video are wrong. | Use the full AV1 command above, since its color options fix this. |

If you're still stuck, feel free to ask on [Discord](https://discord.gg/2fJEdhAw2f).

## Further reading

* [Installing mods](installing-mods.md)
* [Installing LumaLink](installing-lumalink.md)
* [lumalink switch](../reference/lumalink-commands/switch.md)
* [movie service](../reference/services/movie.md)
