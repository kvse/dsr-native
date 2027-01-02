# dsr-native — Dark Souls Remastered (Switch) native loader for Android

<img alt="Android 10+" src="https://img.shields.io/badge/Android-10%2B-green?logo=android"> <img alt="Adreno 6xx, 7xx, 8xx" src="https://img.shields.io/badge/Adreno-6xx%20%7C%207xx%20%7C%208xx-brightgreen"> <img alt="Mali: in progress" src="https://img.shields.io/badge/Mali-In%20Progress-yellowgreen"> <img alt="Xclipse: experimental" src="https://img.shields.io/badge/Xclipse-Experimental-yellow"> [![Latest release](https://img.shields.io/github/v/release/kvse/dsr-native?color=blue)](https://github.com/kvse/dsr-native/releases/latest) [![GitHub downloads](https://img.shields.io/github/downloads/kvse/dsr-native/total?color=blue)](https://github.com/kvse/dsr-native/releases)

Runs the game's original ARM64 code (`exefs/main`) directly on an ARM64 Android device.

**[Download the latest release](https://github.com/kvse/dsr-native/releases/latest)** · [Installation](#installation) · [Report an issue](#reporting-an-issue)

<img width="400" alt="The Painted World on an AYN Thor, with the second screen below" src="https://github.com/user-attachments/assets/77575dbb-e2a7-41bb-8d34-41160388a1c1" /> <img width="400" alt="Anor Londo on an AYN Thor, with the second screen below" src="https://github.com/user-attachments/assets/fbe4e857-45c4-43a6-831b-6247925a92a4" />

> [!IMPORTANT]
> **No game files are included, for obvious reasons. You must obtain a legal copy of the Nintendo Switch version of Dark Souls: Remastered on your own. I cannot help you with this step.**


## Status

The game is very playable, but still in development, so expect some visual bugs and minor performance issues. Base v1.0.0 and update v1.0.3 are supported.

| GPU | Support |
|---|---|
| **Adreno** (Snapdragon) | Fully supported, best experience |
| **Mali-G1-Ultra** (Dimensity 9500) | Dedicated 5th-gen Mali & All-Big-Core performance profile (AFBC lean storage, narrow/scoped tile barriers, coherent cached staging, full 8-core parallelism) |
| **Mali** (other) | Mostly supported, may still have issues |
| **Xclipse** (Exynos) | Experimental |
| **PowerVR** | Experimental |

Tested with an AYN Thor, a OnePlus 6T, and MuMuPlayer.


## How does it run?

A stable **60 FPS** on a Snapdragon 8 Gen 2 or equivalent, in any area, without changing any graphics settings. It runs at the Switch's 720p by default, and you can raise or lower that with the render scale. Temps average around **60°C**, and RAM usage is low.

> [!NOTE]
> Expect some texture flickering and stuttering the first time you enter a new area, while its shaders are prepared. They are saved, so it should run smoothly the next time.


## Requirements

- An ARM64 device with **Android 10** or newer
- **More than 6 GB of RAM** recommended
- Your own copy of the game, as an `.nsp` / `.xci` file or already extracted
- Your own `prod.keys`, if you install from an `.nsp` / `.xci` file


## Features

**Game**
- [x] Working cutscenes, lighting and in-game rendering
- [x] Full audio, including NPC voice lines and sound effects
- [x] 60 FPS+ patch, with 30, 45, 60, auto or unlocked frame rates
- [x] 41 trophies that unlock as you play
- [x] Mod support, with .zip import
- [x] Built-in cheats, plus support for cheat files

**Graphics**
- [x] Render scale, FSR 1, FXAA, shadow quality and more
- [x] 16:9, 4:3, 21:9 or fill the screen
- [x] Mailbox frame presentation for lower input latency
- [x] Custom drivers (Turnip) on Adreno

**Controls**
- [x] Full controller support, with rumble and button remapping
- [x] Switch, PlayStation or Xbox button icons
- [x] Customizable on-screen touch controls

**App**
- [x] Second-screen companion for the AYN Thor and other dual-screen handhelds
- [x] Settings menu in two styles and 10 color schemes
- [x] Menu in 11 languages
- [x] Choose where your saves and app files are kept
- [x] Update notifications


## Installation

Install the APK from the [latest release](https://github.com/kvse/dsr-native/releases/latest), open it and allow access to files. The app then asks where it should keep its files (saves, settings, mods, logs):

- **Select folder:** any folder you like.
- **Use system folder:** nothing to set up, but **Android deletes it, saves included, when you uninstall the app.**
- **Continue using Downloads:** only shown if you already have a `Download/DSRNative` folder.

You can change this later in the settings, and your files are moved for you. Next, add the game with one of these methods.

### Method 1: from an .nsp / .xci file (easiest)

> [!IMPORTANT]
> Requires your own `prod.keys` file.

1. Tap **Select nsp/xci**.
2. Select the game file, along with its v1.0.3 update file if you have it (optional).
3. Select your `prod.keys` if the app asks for it.

The app extracts everything into the `game` folder inside your app folder, then starts the game. You can delete the `.nsp` / `.xci` files afterwards.

To add the update later, use **Install game or update from .nsp / .xci…** in the settings.

### Method 2: from extracted files

> [!NOTE]
> You need the game's **romfs** and **exefs** files. Method 1 does this for you, but if you prefer to do it yourself, you can use a program like Ryubing to extract them.

1. Put all the **romfs** files in one folder, including the **movww** and **movjp** folders.
2. Create a folder called **exefs** next to them, and put your extracted **exefs** files inside.
3. In the app, tap **Choose folder** and select the folder from step 1.

Your folder structure should look like this:

<img width="270" height="480" alt="The game folder, with the exefs, movjp and movww folders next to the romfs files" src="https://github.com/user-attachments/assets/1f08d681-820d-40d6-a912-261bbbfcf294" />


## Opening the settings menu

Any of these work while the game is running:

- Hold **−** and **+** on your controller for a second
- Swipe in from the left edge of the screen
- Press **Back**
- Tap **Menu** on the second screen


## Reporting an issue

1. Open the settings menu and find the **Issues** section under **Settings**.
2. Tap **Share logs** or **Save logs as zip**. The zip covers your current session and the three before it.
3. [Open an issue](https://github.com/kvse/dsr-native/issues), attach the zip, and describe what happened and on which device.

If the app crashes before you can open the menu, the logs are in the `logs` folder inside your app folder.




<details>
<summary><h2>Building and debugging</h2></summary>

### GitHub Actions (no local tools needed)

Fork this repo and push to it. Every push runs `.github/workflows/build.yml`, which builds the APK and runs the tests on x86-64 and arm64. Download the APK from the run page under *Artifacts* → `dsr-native-apk-<commit>`. You can also start a build by hand from the *Actions* tab (*Build* → *Run workflow*).

**Stable release APKs:** Before publishing a GitHub release, run *Build* manually on the exact commit to release and enter its planned tag (e.g. `v0.8.1`) in `release_version`. Download the verified `dsr-native-apk-<commit>-v0.8.1` artifact and attach that APK to the matching release. A push of a stable version tag also builds a matching APK. Do not attach the ordinary CI artifact to a release: it retains the run-number version. The build checks the actual APK's package, version name and fixed version code before uploading it; no signing or install compatibility settings change.

Do not commit game files. The repo only contains source code, and `.gitignore` blocks game data.

### Android Studio

Open `android/` in Android Studio with the NDK and CMake installed, and run it. Or, from a shell with the Android SDK configured:

```
cd android && gradle assembleDebug
```

### Host tool (Linux)

Builds the same loader and system layer for a dry run against the real game files:

```
cmake -S . -B build-host && cmake --build build-host -j
./build-host/dsr_dryrun /path/to/game --list --verbose
```

On x86 it loads and links the game's code, then prints which imports are covered. On an arm64 Linux machine, `--run` executes the game the same way the APK does, which is useful for debugging without a phone.

### Log files

Every launch writes `logs/dsr_YYYYMMDD_HHMMSS.txt` in the app folder, with a logcat copy next to it. It contains device info, every runtime message and, after a crash, a report with registers and a backtrace. Addresses are given as `main+0x...` offsets, which you can look up in Ghidra with the ELF from `tools/mkelf.py`. The same output goes to logcat:

```
adb logcat -s "DSR/*"
```

</details>


## Credits

- PlayStation button icons by **luizclaudio98** and Xbox 360 button icons by **LockedDream**, both on Nexus Mods

This is an unofficial fan project, not affiliated with FromSoftware, Bandai Namco or Nintendo.

## **NOTE: THE ASSISTANCE OF AI WAS HEAVILY USED DURING THIS PROJECT.**
