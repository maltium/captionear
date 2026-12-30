<p align="center"><img src="icons/captionear-256.png" alt="Captionear logo" width="80"></p>

<h1 align="center">Captionear</h1>

<p align="center">Live subtitles for anything your PC plays, or your microphone, with translation into 26 languages.<br>
<b>Private and offline: it runs entirely on your own computer.</b></p>

<p align="center">
<img alt="Version 0.2.0" src="https://img.shields.io/badge/version-v0.2.0-007ec6">
<img alt="C++20" src="https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&logoColor=white">
<img alt="Qt 6" src="https://img.shields.io/badge/Qt-6-41cd52?logo=qt&logoColor=white">
<a href="LICENSE"><img alt="MIT licence" src="https://img.shields.io/badge/licence-MIT-5a9e1b"></a>
</p>

<p align="center"><img src="docs/trailer.webp" alt="Captionear subtitling a German video, an online course, a Spanish video call and a Japanese passer-by" width="1000"></p>

<p align="center"><sub>Illustration with scripted subtitles; the subtitle bar is the real one.<br>
Clip: <a href="https://commons.wikimedia.org/wiki/File:Gladiatoren_im_antiken_Rom.webm">Gladiatoren im antiken Rom</a>, ZDF/Terra X/Gruppe 5 and others, <a href="https://creativecommons.org/licenses/by/4.0/">CC BY 4.0</a>, shortened, with subtitles added.</sub></p>

## What Captionear does

Captionear shows subtitles in a bar that floats over your other windows. Speech recognition
and translation both run on your own computer, so no audio is uploaded or saved.

- Subtitles for one app, for all sound, or for your microphone
- About 100 spoken languages, detected automatically
- Translation into 26 languages, with or without the original above it
- Needs the internet only to download its models

## Get started

1. Download one of these from the latest release:
   - **Windows 10 or 11:** `Captionear-*-x64-setup.exe`, or the `.zip` to run it without installing.
     Windows may warn that it doesn't know the publisher, as the files aren't signed: choose **More info**
     and then **Run anyway**
   - **Debian 12, Ubuntu 24.04, Linux Mint 22 or newer:** the `.deb`. Open it to install it, or run
     `sudo apt install ./captionear_*_amd64.deb`
   - **Other Linux:** the AppImage. Make it executable with `chmod +x Captionear-*.AppImage`
2. Open Captionear and press **Download** to get its models.
3. Play something. **Ctrl+Alt+C** shows or hides the subtitles.

You need 64-bit Windows 10 (version 2004 or later) or Windows 11, or 64-bit Linux with PipeWire and X11,
such as Linux Mint 22. Preferably also a graphics card with a Vulkan driver, which the usual drivers for
Windows include. The processor has to support AVX2, as nearly all since about 2013 do.

The app suggests models that suit your PC. You can switch at any time.

| Speech recognition | Download | Graphics memory | |
|---|---|---|---|
| **Best** | 1.6 GB | 4 GB | The fewest mistakes, even with noise |
| **Small** | 0.5 GB | Not needed | More mistakes, mostly in languages other than English |
| **Base** | 0.15 GB | Not needed | The fastest, but only good with clear English |

| Translation | Download | Graphics memory | |
|---|---|---|---|
| **Best** | 5.1 GB | 10 GB | The most natural |
| **Light** | 1.3 GB | 6 GB | Twice as fast, but often takes figures of speech literally |

## The subtitle bar

<p align="center"><img src="docs/bar.png" alt="The subtitle bar and its buttons, with a Spanish sentence above its English translation" width="800"></p>

Hover over the bar for its buttons, drag it to move it, and scroll to resize the text.
The padlock lets clicks pass through to the window below; unlock it from the tray icon.

## Settings

Open them with **⋯** on the bar, or from the tray icon. **Translate** has its own button on the bar.

| | |
|---|---|
| **Listen to** | One app, all sound, or a microphone |
| **Speech recognition** | Best, Small or Base model |
| **Spoken language** | Detected, or fixed to one of 26 |
| **Translate** | Off, translation only, or with the original; into 26 languages; Best or Light model |
| **Speed** | *Fastest*: words may change. *Balanced*: words appear once settled. *Steadiest*: whole sentences |
| **Appearance** | Width, 1 to 5 lines, text size, blurred glass, and how long text stays |
| **Shortcut** | Ctrl+Alt+C, or your own |
| **Models** | Download or remove them |
| **Start on login** | Off by default |

## How it works

1. PipeWire, or Windows itself, passes on the sound of the app you chose.
2. A small model finds the parts where someone is speaking.
3. [Whisper](https://github.com/openai/whisper) turns them into text, again and again as the sentence grows.
4. Hy-MT3 translates the text, if you asked for that.

## Also in the box

**A command-line tool** that prints the subtitles in a terminal, for example
`captionear-cli --app Firefox --into it`. For now you have to [build it](#build) yourself.

## Questions

**Why do the first subtitles take so long?** The graphics driver needs 10 to 25 seconds to
prepare the models. It keeps the result, so later starts are quicker.

**Does it work without a graphics card?** Yes, with the Small or Base model. Whole sentences then
appear about 2 seconds after they are said, or 2 to 4 with Light translation, measured on 4 cores of a
desktop processor.

**Does it work with AMD or Intel graphics?** It should, but only NVIDIA has been tested.

**Why doesn't it hear my microphone on Windows?** Check that **Let desktop apps access your microphone**
is on, in Windows' settings under **Privacy & security > Microphone**. Other sound doesn't need that.

**Does it work on Wayland?** That's untested. The built-in shortcut won't work there; set one
in your desktop's settings that runs the app with `--toggle`.

**Where does it keep things?** On Linux, settings are in `~/.config/captionear` and models in
`~/.local/share/captionear/models`. On Windows, they are in `%APPDATA%\captionear` and
`%LOCALAPPDATA%\captionear\models`; the uninstaller asks whether to remove them.

**Which languages can it translate into?** Arabic, Chinese, Czech, Dutch, English, French, German,
Greek, Hebrew, Hindi, Hungarian, Indonesian, Italian, Japanese, Korean, Norwegian, Polish,
Portuguese, Romanian, Russian, Spanish, Swedish, Thai, Turkish, Ukrainian and Vietnamese. Use the
Best model if you can, as Light makes more mistakes in some of them.

## Build

### On Linux

You need Git, a C++20 compiler, CMake 3.25, Ninja, `pkg-config`, `qt6-base-dev`, `qt6-l10n-tools`,
`libpipewire-0.3-dev`, `libx11-dev`, `libxcomposite-dev` and `libvulkan-dev`. The versions in Ubuntu 24.04
and Linux Mint 22 are new enough; Debian 12's `libvulkan-dev` is too old. The first time, CMake also
downloads the source code of whisper.cpp and llama.cpp.

```bash
cmake -S . -B build -G Ninja
cmake --build build
build/src/captionear
```

To make the `.deb` and the AppImage, which needs only Docker, run `packaging/build-packages.sh`. GitHub
does the same for every change, and for a tag such as `v0.1.0` it also prepares a release, with the text
from the [changelog](CHANGELOG.md).

### On Windows

You need Git, Visual Studio 2022 or later with **Desktop development with C++**, the
[Vulkan SDK](https://vulkan.lunarg.com/sdk/home#windows), and [Qt 6](https://doc.qt.io/qt-6/get-and-install-qt.html)
for MSVC 2022 64-bit. In the **x64 Native Tools Command Prompt** that comes with Visual Studio, with Qt's `bin`
folder in the `PATH`:

```bat
cmake -S . -B build -G Ninja
cmake --build build
build\src\captionear
```

To make the installer and the `.zip`, get [Inno Setup](https://jrsoftware.org/isinfo.php) too, and in
PowerShell 7 run `packaging\build-packages.ps1 -Qt C:\Qt\6.12.1\msvc2022_64`, with your own Qt folder.

## Contributing

Bug reports and pull requests are welcome, especially results from AMD and Intel graphics.
To translate the app into your language, see [translations](translations/README.md).

Before sending a change, run the tests:

```bash
ctest --test-dir build --output-on-failure
tests/live_capture.sh
tests/microphone_capture.sh
tests/output_capture.sh
```

The last three play speech and check what is heard. They need a speech model, `espeak-ng`,
`pactl` and `pw-cat`. Run them one at a time. On Windows, there is one instead, for PowerShell 7:
`tests\capture.ps1`. It plays aloud, unless you name another output that nobody hears.

## Licence

[MIT](LICENSE). Captionear includes [whisper.cpp](https://github.com/ggml-org/whisper.cpp),
[llama.cpp](https://github.com/ggml-org/llama.cpp) and other code under their own licences;
see [`licences/`](licences). The models are downloaded separately from their makers.

The trailer contains part of [Gladiatoren im antiken Rom](https://commons.wikimedia.org/wiki/File:Gladiatoren_im_antiken_Rom.webm)
by ZDF/Terra X/Gruppe 5/Susanne Utzt, Cristina Trebbi/Jens Boeck, Dieter Stürmer/Fabian Wienke/Sebastian
Martinez/xkopp, polloq, under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). It was shortened, and
subtitles were added.
