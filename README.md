<p align="center">
  <img src="assets/icon.png" width="72" height="72" alt="DarkFrame">
</p>

<h1 align="center">DarkFrame</h1>

<p align="center">
  Lightweight 64-bit Windows utility that fixes the bright white Win32 title bar, menu bar, right-click menus, dialogs, and tooltips in Adobe video and audio apps.
</p>

## Safe by Design

DarkFrame only adjusts how Windows draws the outer window frame, menus, and dialogs while it is running.

- Never modifies Premiere Pro or any Adobe installation files on disk
- Does not touch your projects, plugins, presets, or Adobe settings
- Requires no administrator privileges and changes no Windows system files
- Clicking **Stop Service** restores the default Windows look immediately without restarting your Adobe app

## Supported Applications

- Adobe Premiere Pro (and Beta)
- Adobe Media Encoder (and Beta)
- Adobe After Effects (and Beta)
- Adobe Audition (and Beta)

Tested directly on Premiere Pro and Media Encoder (Windows 11 x64). After Effects and Audition share the same DVA window architecture and are supported automatically.

## Features

- Darkens Win32 title bars, menu bars, right-click menus, dropdowns, dialogs, tool windows, and tooltips
- Automatically matches your app's Darkest, Dark, or Light UI brightness
- Optional menu bar separator line (off by default for a flat look)
- Removes the blank top bar on untitled modal alerts (such as the "Save project" prompt)
- Runs quietly in the background under 2 MB of RAM with no system tray icon
- Optional Windows startup (no admin required)

## How to Use

1. Go to the **Releases** page and download `DarkFrame-v1.0.0-x64-Portable.zip`.
2. Extract both `DarkFrame.exe` and `DarkFrameHook.dll` into any folder (keep both files together).
3. Double-click `DarkFrame.exe`.
4. Check the applications you use and click **Start Service**.
5. Close the window (`X`). DarkFrame will stay running quietly in the background.

To change settings or stop DarkFrame later, simply open `DarkFrame.exe` again. Closing the window while the service is stopped exits DarkFrame completely.

### First Launch ("Windows protected your PC")

Because DarkFrame is a free open-source release without a paid signing certificate, Windows Defender SmartScreen will show **"Windows protected your PC"** (`Unknown publisher`) the first time you open `DarkFrame.exe`:

1. Click **More info**.
2. Click **Run anyway**.

This prompt only appears once. If you prefer, you can also build `DarkFrame.exe` yourself from source (see **Building from Source** below).

## Advanced & Developer Info (Optional)

You do not need any of the options below for normal daily use.

<details>
<summary>Configuration (config.ini)</summary>

Settings are saved to `config.ini` next to `DarkFrame.exe` (or `%APPDATA%\DarkFrame\config.ini` if the folder is read-only).

If you want to override automatic brightness detection, edit `[Theme]` in `config.ini`:

```ini
[Theme]
Mode=Auto
```

Valid values: `Auto`, `Darkest`, `Dark`, `Light`.

</details>

<details>
<summary>Command-Line Arguments</summary>

- `--background` starts the service immediately without opening the settings window (used by the Windows startup option).
- `--stop` stops a running DarkFrame instance cleanly and restores patched windows.

</details>

<details>
<summary>Building from Source</summary>

Only needed if you want to compile DarkFrame yourself instead of downloading the prebuilt `.zip`.

Requires Windows 10/11 (x64) and MSYS2 UCRT64 (`g++` and `windres` in `PATH`):

```bat
build.bat
```

Output files are written to `dist\DarkFrame.exe` and `dist\DarkFrameHook.dll`.

</details>

## License

MIT License. See [LICENSE](LICENSE).

## Disclaimer

DarkFrame is an unofficial third-party utility and is not affiliated with, endorsed by, or sponsored by Adobe Inc. Adobe, Premiere Pro, After Effects, Media Encoder, and Audition are registered trademarks or trademarks of Adobe in the United States and/or other countries.
