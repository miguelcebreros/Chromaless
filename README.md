<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="images/logo-dark.png">
    <img src="images/logo-light.png" alt="Chromaless" width="430">
  </picture>
</p>

A Windows app that removes the coloured fringes ClearType text produces on RWBG WOLED monitors. ClearType assumes that each pixel is made up of red, green and blue subpixels side by side, as on most LCD panels. WOLED panels order their subpixels differently and add a white one, so the colour that ClearType places at the edges of each letter ends up in the wrong position. Chromaless removes this colour while preserving the brightness of every pixel, so the text keeps its original weight and sharpness.

## Overview

Chromaless inspects each frame that the Desktop Window Manager (DWM) is about to display, identifies ClearType text, and removes the colour from the fringed pixels. The correction takes place inside DWM, so it needs no overlay window or screen capture and adds no extra frame of latency. It also supports coloured text, such as hyperlinks and syntax highlighting, and is designed to leave photographs, icons and video unchanged.

Chromaless was developed and tested on a single monitor, the ASUS ROG Strix XG27AQDMG (RWBG WOLED), running Windows 11. Other RWBG WOLED monitors may work but have not been tested. Other OLED types are not supported because their subpixel layouts are different. Chromaless has no effect while Windows HDR is enabled, and it leaves text drawn without ClearType unchanged. Some Windows display features may not work with Chromaless, as compatibility varies.

ClearType (On), Chromaless (Off)

![Photo of ClearType text with Chromaless off](images/photo-off.png)

ClearType (On), Chromaless (On)

![Photo of ClearType text with Chromaless on](images/photo-on.png)

*Hello world!* on the ASUS ROG Strix XG27AQDMG.

## Warnings

- Chromaless loads a DLL into `dwm.exe`. It requires administrator rights, and anti-virus or anti-cheat software may flag it. Before starting a game that uses anti-cheat, untick Start with Windows, restart Windows before playing, and do not open Chromaless.

- It works only with the exact `dwmcore.dll` build described in `dwm_offsets.ini`, which is **10.0.26100.10068**. On any other build, Chromaless will not start correcting until the file has been regenerated (see [Different Windows builds](#different-windows-builds)).

## Setup

Building requires the Microsoft C++ build tools. Install either Visual Studio or Build Tools for Visual Studio, and select the Desktop development with C++ workload.

1. Clone or download this repository.
2. Double-click `build.bat`
3. Run `bin\Chromaless.exe`. The application is placed in the system tray.
4. Click the tray icon and tick Text correction.

Pressing **Ctrl+Alt+K** at any time switches the correction off. When rebuilding, exit Chromaless first, because the new build replaces the existing files in `bin`.

To uninstall, untick Start with Windows, choose Exit from the tray menu, and delete the Chromaless folder together with `%ProgramData%\Chromaless` and `%APPDATA%\Chromaless`.

### Different Windows builds

If Chromaless reports that the offsets file does not match your Windows build, run the script below after building. If it fails, that Windows build needs a change to the source code.

```
python tools\dwm_symbols.py --write-offsets bin\dwm_offsets.ini
```

## License

[MIT License](LICENSE)

[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)
