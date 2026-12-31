<p align="center">
  <img src="assets/icon.png" width="72" height="72" alt="DarkFrame">
</p>

<h1 align="center">DarkFrame</h1>

<p align="center">
  No more white title bars, menus, and dialogs in Premiere Pro, Media Encoder, After Effects, and Audition.<br>
  This small Windows app matches them to your dark theme without touching Adobe's files or your projects.
</p>

<p align="center">
  <a href="https://github.com/rayyansukri/DarkFrame/releases/latest/download/DarkFrame-v2.0-x64-Portable.zip"><strong>Download DarkFrame</strong></a>
</p>

<table width="100%">
  <tr>
    <th width="50%">Before</th>
    <th width="50%">After</th>
  </tr>
  <tr>
    <td align="center"><img src="assets/before.png" alt="Premiere Pro without DarkFrame"></td>
    <td align="center"><img src="assets/after.png" alt="Premiere Pro with DarkFrame"></td>
  </tr>
</table>

## Features

- Dark title bars, menus, right-click menus, dialogs, scroll bars, and tooltips
- No white flashes when Adobe apps, the Home screen, or dialogs open and close
- Follows the theme you pick in Adobe (Darkest, Dark, or Light) and switches with it
- Runs in the background with under 2 MB of RAM and no tray icon
- Can start with Windows, no administrator rights needed
- Doesn't modify any Adobe files, and **Stop Service** brings the default look back

## How to Use

<table width="100%">
  <tr>
    <td valign="middle">
      <ol>
        <li>Download <code>DarkFrame-v2.0-x64-Portable.zip</code> from the <a href="https://github.com/rayyansukri/DarkFrame/releases/latest">Releases</a> page.</li>
        <li>Extract the <code>DarkFrame</code> folder anywhere and open <code>DarkFrame.exe</code>.</li>
        <li>Check the apps you use and <strong>Start automatically with Windows</strong>, then click <strong>Start Service</strong>.</li>
        <li>Close the window. DarkFrame keeps running in the background.</li>
      </ol>
      <p>Open <code>DarkFrame.exe</code> again to change settings or stop it.</p>
    </td>
    <td width="360" align="center" valign="middle">
      <img src="assets/ui.png" width="338" alt="DarkFrame settings window">
    </td>
  </tr>
</table>

### "Windows protected your PC"

DarkFrame doesn't have a paid signing certificate, so Windows shows this warning the first time you open it. Click **More info**, then **Run anyway**. You can check the [VirusTotal report](https://www.virustotal.com/gui/file/73872ab01e99f6e0c750f188b0a3b8dee2bcae2b9d7051c203b379a5004f237f) first or build it from source.

## Supported Apps

| App | Status |
|---|---|
| Premiere Pro | Tested on 2027 |
| Media Encoder | Tested on 2027 |
| After Effects | Should work, not tested yet |
| Audition | Should work, not tested yet |

Beta versions are supported too. Testing was done on Windows 11, so Windows 10 and older Adobe versions are still untested. The shade may be slightly off in Audition and older Premiere Pro versions, and Adobe apps that run as administrator may not work.

If something looks off, please [open an issue](https://github.com/rayyansukri/DarkFrame/issues).

## More Info

<details>
<summary>How it works</summary>

<br>

DarkFrame loads a small DLL (`DarkFrameHook.dll`) into the supported Adobe apps while they are running. The DLL turns on the dark mode that Windows already has and colors the parts Windows leaves white, such as the menu bar. The color comes from the Adobe app's own theme, not from the Windows theme.

Nothing is changed on disk, and **Stop Service** restores the default look right away.

</details>

<details>
<summary>Configuration</summary>

<br>

Settings are saved in `config.ini` next to `DarkFrame.exe`, or in `%APPDATA%\DarkFrame` if that folder is read-only.

To force a theme instead of following Adobe, change `Mode` to `Darkest`, `Dark`, or `Light`:

```ini
[Theme]
Mode=Auto
```

Command-line options:

- `--background` starts the service without opening the window
- `--stop` stops DarkFrame and restores the default look

</details>

<details>
<summary>Building from source</summary>

<br>

You need Visual Studio 2022 or later (or the free Build Tools) with **Desktop development with C++**. Then run:

```bat
build.bat
```

The files are written to the `dist` folder.

</details>

## Disclaimer

DarkFrame is an unofficial tool and is not affiliated with, endorsed by, or sponsored by Adobe. This repository will be archived once Adobe adds native dark title bars, menus, and dialogs.

## License

MIT License. See [LICENSE](LICENSE).
