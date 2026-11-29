# Multiplex 360

An unofficial Plex client for RGH / JTAG / BADUPDATE Xbox 360 consoles.

Multiplex 360 uses its own way of multithreading on the Xbox 360's CPU, which makes video
playback a lot more efficient. It also uses VMX, the CPU's built-in vector unit, which can work on
many pixels at once instead of one by one.

![Home screen](docs/home.png)

- Sign in with a plex.tv/link code or a QR code, Plex Home profiles
- Works at home, over the internet and through Plex Relay
- H.264 up to 1080p30 and 720p60 plays directly on the console's GPU decoder
  ([Xbox360-GPU-Video-Decoding](https://github.com/HG-ERIK/Xbox360-GPU-Video-Decoding));
  anything else is converted by your Plex server
- 5.1 / 7.1 surround: AC3, E-AC3, DTS, AAC, FLAC, TrueHD, PCM
- Report a problem: a QR code opens a filled-in GitHub issue
- Audio and subtitle tracks, quality presets, resume and watched state
- Fills 4:3 TVs too (set the console to 4:3 / normal)
- Updates itself: when a new release is out it asks, shows what's new, and installs it (your
  settings and sign-in stay)

## Install

1. Download `Multiplex360-x.y.zip` from [Releases](../../releases) and unzip it.
2. Copy the `Multiplex360` folder to your console (HDD or USB), with FTP or a USB stick.
3. Start `default.xex` from Aurora, FreeStyle or any dashboard that runs homebrew.
4. A code appears on screen. Go to [plex.tv/link](https://plex.tv/link) on your phone or PC
   and enter it.
5. Pick your profile if your account has more than one. Done.

Works with DashLaunch liveblock on: no Xbox Live or stealth server needed.

The app only writes inside its own folder. To sign out, use Settings or delete `auth.ini`.

Updating: from 0.4 on the app finds new releases by itself and asks before installing (the
previous version stays as `default.old`).

## Controls

![Controller layout](docs/controls.svg)

## Building

Use Windows with Visual C++ in Visual Studio 2010 SP1 and the Xbox 360 XDK
(2.0.21256, verified with 21256.3). Install the SDK's Xbox 360 Visual C++ platform
integration and open a new PowerShell session after installation.

```powershell
.\tools\build.ps1
.\tools\build.ps1 -Project MultiplexGpu
.\tools\build.ps1 -Project Media
```

The script builds the vendored FFmpeg and zlib libraries before the applications,
using MSBuild's incremental checks. The application projects also build mbedTLS.
Release is the default. Pass `-Configuration Debug` to select the Debug projects.

| Project | Release output |
| --- | --- |
| `PlexClient` (CPU decoding) | `build\Release\default.xex` |
| `MultiplexGpu` (GPU decoding where supported) | `build\MultiplexGpu\Release\default.xex` |

For a console installation, include the `Media` folder generated alongside the
chosen XEX. The XDK is a local prerequisite and is outside the source distribution.

The vendored H.264 motion-compensation recorder is experimental. It is compiled
only when `MULTIPLEX_H264_MOTION_DUMP` is defined for libavcodec and the original
`src/gpumath/MotionDump.h` is supplied. The header is absent from the published
v0.5 source. Normal H.264 decoding works with the recorder excluded.

## Credits

- [FFmpeg](https://ffmpeg.org) 0.7, from the FFPlay360 port
- [mbedTLS](https://github.com/Mbed-TLS/mbedtls) 2.16
- [Inter](https://rsms.me/inter/) font (SIL Open Font License)
- [QR Code generator](https://github.com/nayuki/QR-Code-generator) 1.8.0 by Project Nayuki (MIT License)

Not affiliated with Plex, Inc. or Microsoft. Licensed under the GPLv3.
