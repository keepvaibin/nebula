# Making a release

GitHub builds, checks and uploads every package. The PC with the release keys checks them again, signs, and sends only the
signatures. The keys and the private terms never leave that PC.

## Before the tag

1. The release notes are in `.github/release-notes/<version>.md`, the version is in `CMakeLists.txt`. Every release's notes have
   the short summary that the update notice inside the game shows, between two marks that GitHub's page does not show:

   ```
   <!-- nebula-summary -->
   * The first change players notice, in one sentence.
   * The next one.

   Nebula will always be free. If you'd like to support keepvaibin, you can do so at https://keepvaibin.com/donate
   <!-- /nebula-summary -->
   ```

   The notice shows what stands between the marks and nothing else of the page. The summary lists the version's key changes, ends with
   that last line word for word, and has at most 1500 characters and 48 lines. `tools/release_check.ps1 -ReleaseNotes <file>` refuses
   notes without it, here, in the release workflow and again before the signing. Nebula 2.0.1 and older do not know the marks: their
   notice shows the page's first 8 lines, at most 400 characters, and a mark among those as a line of text.
2. `python -X utf8 tools/preflight.py` passes. It is what both workflows run first: the release check's scan of the sources and the tests of
   the release's own tools. Nothing is compiled before it passed.
3. The commit is on `main` and its [Check](../.github/workflows/check.yml) run is green. The release refuses any other commit.
4. Run the [Release](../.github/workflows/release.yml) workflow by hand on `main` with **dry run**. It builds and checks
   everything and uploads nothing. A run on `main` is also what fills the caches a tag reads; a tag's own run writes none. A newer dry run of the same branch ends
   the older one. Nothing ends a tag's run.

## The release

1. Push the tag `v<version>`. The workflow makes a draft release. Each package goes on it when its own checks and the LumaKit check
   have passed. A job that failed can be run again on its own ("Re-run failed jobs"): the draft takes the new file and drops
   signatures made for the old one.
2. On the PC with the keys, at the tag's commit:

   ```
   python -X utf8 tools/release_finish.py v<version> --dry-run --work <new folder>
   ```

   It stops unless the whole run is green, the release is still a draft, and every package is, by SHA-256, the file the run checked.
   Then it downloads the packages (six at a time, each tried three times) and runs the release check with Defender and the private
   terms. It sends nothing. The `--work` folder keeps the downloads and a note of the clean Defender scan for the signing.
3. Sign:

   ```
   python -X utf8 tools/release_finish.py v<version> --reuse <the dry run's folder> -- -AndroidSigning <signing.properties> -Evidence <folder>
   ```

   What follows `--` goes to `installer/sign-release.ps1`, which explains its options. With `--reuse` nothing is downloaded twice:
   every file of the folder is hashed again and held against the run's SHA-256, a wrong, extra or missing file ends the run, and
   Defender does not scan the same files again with the same definitions. Without `--reuse` the packages are downloaded again. Each
   signature is made over the SHA-256 the file was checked with, and only while the file still has it. At the end the draft is compared with what was
   signed. If it stops half way, run it again: what is signed already is kept.
4. Look at the draft, then publish it: `gh release edit v<version> --draft=false`.

The signed Android app is not sent from the PC. Its signature is (some 50 KB), and the
[join workflow](../.github/workflows/release-join.yml) makes the signed app on GitHub from it and the unsigned one. It has to come out
with the SHA-256 it has on the PC, or it is not uploaded.

## What to expect

| Case | What happens |
| --- | --- |
| A pre-release (`-beta.N`) | No mod support, so the LumaKit check is left out. The other checks stay. An out-of-date speed profile is told, not judged. |
| A dry run | Builds and checks all, makes no release. |
| The source check fails | Nothing is built. |
| LumaKit's check fails | Nothing goes on the draft. |
| One package fails | The others go on the draft. `release_finish.py` signs nothing until the whole run is green. |
| The tag's run a second time | The draft is kept, its files are replaced, old signatures are taken away. |
| The release is published | Nothing can be added to it any more. Make a new version. |

The release check reads the bytes with `tools/release_scan.py` (Python 3, one process for each processor), so a machine that runs
`tools/release_check.ps1` needs Python beside PowerShell.

The Mac app and the Android app are built one processor to a machine and joined (`platform/apple/build_macos.sh -S` and `-P`,
`platform/android/build_apk.ps1 -PartsOnly` and `-Parts`), and Setup's importer is built while the programs are
(`installer/build-native-setup.ps1 -ImporterOnly` and `-Importer`). Without those options each script builds the whole package on
one PC, as before.

The ray tracing denoiser plug-in is built only when something that goes into it changed since the release its archives are on
(`tools/denoiser_plan.py`). The archives players download are fetched and checked in every run. **Rebuild denoiser** in the workflow's
form builds it anyway.
