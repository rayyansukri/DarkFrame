<p align="center">
  <img src="assets/icon.png" width="72" height="72" alt="DarkFrame">
</p>

<h1 align="center">DarkFrame</h1>

<p align="center">
  Lightweight Windows utility that makes Premiere Pro, Media Encoder, After Effects, and Audition truly dark on Windows 10/11, without modifying any Adobe files.
</p>

<table width="100%">
  <tr>
    <th width="50%">Before</th>
    <th width="50%">After</th>
  </tr>
  <tr>
    <td align="center"><img src="assets/before.png" alt="Before"></td>
    <td align="center"><img src="assets/after.png" alt="After"></td>
  </tr>
</table>

## Supported Applications

- Adobe Premiere Pro (and Beta)
- Adobe Media Encoder (and Beta)
- Adobe After Effects (and Beta)
- Adobe Audition (and Beta)

### Testing Status

- **Tested directly:** Premiere Pro 2027 and Media Encoder 2027 on Windows 11 (x64).
- **Not tested directly yet:** After Effects, Audition, older Premiere Pro versions, and Windows 10. After Effects and Audition share the same DVA window architecture, so they are expected to work.
- **May look slightly different:** Audition and older Premiere Pro versions use a brightness slider, while DarkFrame has three fixed shades, so the frame color may not match exactly.
- **May not work:** Adobe apps that are run as administrator.

If something looks wrong in one of the untested apps, please open an issue.

## Features

- Darkens Win32 title bars, menu bars, right-click menus, dropdowns, dialogs, tool windows, and tooltips
- Automatically matches your Adobe app's Darkest, Dark, or Light UI brightness (independent of the Windows theme)
- Switches almost instantly when you change the theme in Adobe's preferences
- Prevents white flashes when Adobe windows, the Home screen, and dialogs open or close
- Optional menu bar separator line (off by default for a flat look)
- Removes the blank top bar on untitled modal alerts (such as the "Save project" prompt)
- Runs quietly in the background under 2 MB of RAM with no system tray icon
- Optional Windows startup with no administrator privileges required
- Never modifies Adobe installation files, projects, plugins, or Windows system files
- Restores the default Windows look immediately when you click **Stop Service**

## How to Use

<table width="100%">
  <tr>
    <td valign="middle">
      <ol>
        <li>Go to the <strong>Releases</strong> page and download <code>DarkFrame-v2.0-x64-Portable.zip</code>.</li>
        <li>Extract the <code>DarkFrame</code> folder anywhere (keep <code>DarkFrame.exe</code> and <code>DarkFrameHook.dll</code> together).</li>
        <li>Double-click <code>DarkFrame.exe</code>.</li>
        <li>Check the applications you use and click <strong>Start Service</strong>.</li>
        <li>Close the window (<code>X</code>). DarkFrame will stay running quietly in the background.</li>
      </ol>
      <p>To change settings or stop DarkFrame later, simply open <code>DarkFrame.exe</code> again. Closing the window while the service is stopped exits DarkFrame completely.</p>
    </td>
    <td width="360" align="center" valign="middle">
      <img src="assets/ui.png" width="338" alt="DarkFrame settings window">
    </td>
  </tr>
</table>

### Updating from v1

Quit the old version first. If v1 is still running, opening v2 only brings the old window back up.

1. Close your Adobe apps.
2. Open the old `DarkFrame.exe`, click **Stop Service**, then close the window.
3. Replace `DarkFrame.exe` and `DarkFrameHook.dll` with the new ones. Keep `config.ini` if you want to keep your settings.
4. Open the new `DarkFrame.exe` and click **Start Service**. The bottom-right corner of the window should show `v2.0`.

### First Launch ("Windows protected your PC")

Because DarkFrame is a free open-source release without a paid signing certificate, Windows Defender SmartScreen will show **"Windows protected your PC"** (`Unknown publisher`) the first time you open `DarkFrame.exe`:

1. Click **More info**.
2. Click **Run anyway**.

This prompt only appears once. You can also check the [VirusTotal scan report (v2.0)](https://www.virustotal.com/gui/file/1ec2c6807ad2836a45d3f2f06aa2c04e3479ba5ec1dda5793a8cc60ae7ba8619), verify `SHA256SUMS.txt` on the Releases page, or build `DarkFrame.exe` yourself from source (see **Building from Source** below).

## Advanced & Developer Info (Optional)

You do not need any of the options below for normal daily use.

<details>
<summary>How It Works</summary>

DarkFrame does not patch or modify any Adobe binaries on disk. When the service is running, it attaches a lightweight Win32 hook DLL (`DarkFrameHook.dll`) to supported Adobe processes at runtime:

- **Automatic theme matching:** In `Auto` mode (default), DarkFrame detects each Adobe app's own UI brightness (*Darkest*, *Dark*, or *Light*) rather than the Windows system theme, since Adobe apps manage their appearance independently of Windows.
- **Native Win32 dark mode:** It enables Windows' built-in dark mode APIs (`uxtheme` and DWM) for the process and subclasses standard Win32 elements (menu bars, context menus, scroll arrows, dialogs, and tooltips) so they render dark consistently.
- **Shared across Adobe apps:** Premiere Pro, Media Encoder, After Effects, and Audition all share Adobe's DVA Win32 window architecture, so the same hook logic covers all four without per-app UI patches.
- **Fully reversible:** Clicking **Stop Service** cleanly unhooks and restores the default Windows look immediately.

</details>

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

Requires Windows 10/11 (x64) and Visual Studio 2022 or later, or its free Build Tools, with **Desktop development with C++**:

```bat
build.bat
```

Output files are written to `dist\DarkFrame.exe` and `dist\DarkFrameHook.dll`. The build is reproducible: the same source and compiler version always produce identical files.

</details>

## Disclaimer

DarkFrame is an unofficial third-party utility and is not affiliated with, endorsed by, or sponsored by Adobe Inc. This repository is maintained as a workaround and will be archived once Adobe adds native Windows dark mode support for title bars, menus, and dialogs.

## License

MIT License. See [LICENSE](LICENSE).
