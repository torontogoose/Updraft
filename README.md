<p align="center"><img src="docs/icon.png" width="96" alt="Updraft icon"></p>

<h1 align="center">Updraft</h1>

<p align="center"><b>A tiny, efficient replacement for Myth.cool, the official app for the llano V12 Ultra laptop cooler.</b><br>
One 187 KB program for Windows. No installer, no Electron, no background services, no telemetry.</p>

<p align="center"><a href="https://github.com/jasonpantoronto/Updraft/releases/latest"><b>Download the latest release</b></a></p>

<p align="center"><img src="docs/screenshot.png" alt="Updraft settings window" width="760"><br>
<sub>Updraft controlling a llano V12 Ultra: custom fan curve driven by the hottest of CPU and GPU, CPU temperature via PawnIO.</sub></p>

## Why Updraft exists

The llano V12 Ultra is a good laptop cooler, but the app it depends on for temperature control, Myth.cool,
is close to bloatware. Version 2.1.80.703 ships:

* a **154 MB Electron (Chromium) app**, `MythCool.exe`, plus Chromium's graphics libraries, a software
  Vulkan renderer, ffmpeg and translation packs;
* a **separate USB service**, `GPP_USB_Center.exe`, that sits between the app and the cooler;
* **HWiNFO hardware-monitoring components** (`HWiNFO64.dll`, `HwMonitor64.exe`);
* a **libusb kernel driver**, SQLite, an updater, a crash reporter and a 7-Zip library;
* a **global keyboard/mouse hook library** and other modules from the GamePP gaming-companion platform
  that Myth.cool is built on.

That is about **213 MB in 47 files** to set the speed of a fan and the color of some LEDs: roughly
1,100 times the size of Updraft. Meanwhile, basic features were missing in everyday use. There was no
dependable way to start with Windows, and the cooler kept spinning and glowing when the laptop went to
sleep or shut down.

Updraft does the job of Myth.cool and nothing else, and adds what was missing:

| | Myth.cool 2.1.80 | Updraft |
|---|---|---|
| Size | about 213 MB, 47 files | 187 KB, 1 file |
| Built on | Electron (Chromium + Node.js) plus a USB service | native Win32 C, one process |
| Background services | a separate USB service | none |
| Kernel drivers in the package | libusb0.sys | none (optional [PawnIO](https://pawnio.eu) for CPU temperature) |
| Start with Windows | not available in our use | yes, with no prompt at each start |
| Cooler off on sleep and shutdown, back on after | not available in our use | yes |
| Updater, telemetry, network access | ships an updater module | none |

## Features

| Feature | Details |
|---|---|
| Auto Low / Medium / High | The original's speed ranges: 300–1000, 600–2000 and 1000–2800 rpm, following temperature from 40 to 90 °C |
| Manual | A speed slider (300–2800 rpm). Tick **Cooler dial** to let the cooler's own dial control the fan. Turning the dial switches the app to Manual by itself, like the original. |
| Custom curve | Drag points, double-click to add a point (up to 8), right-click to delete one. **Load a preset into the curve** starts from the Low, Medium or High curve. |
| Sensor | Hottest of CPU / GPU (default), CPU only, or GPU only. A sensor that is asleep (for example a powered-down dGPU) falls back to the other one. |
| Hold speed within ±3 °C | The original's hysteresis: small temperature wobbles don't change the fan, and short spikes are smoothed out. |
| Lighting | On/off, Solid / Breathing / Color gradient / Color chase, 5 colors, brightness and effect speed. The buttons on the cooler keep working, and the app picks up what you press. |
| Start with Windows | At sign-in, with administrator rights and no prompt (see below). |
| Sleep and shutdown | When the PC sleeps (including Modern Standby), hibernates, shuts down, restarts or signs out, the cooler and its lights turn off. On wake or sign-in they come back with your settings. |
| Exit | Hands the fan back to the cooler's dial and leaves the cooler running. |
| Fail-safe | If no temperature can be read for 5 seconds, the fan runs at the current mode's maximum. |
| Unplug / replug | Detected automatically; settings are re-applied when the cooler comes back. |
| Diagnostics | Shows what the cooler reports, the protocol values in use and a log; **Copy all** for bug reports. |

Updraft uses almost nothing while it sits in the tray: one thread wakes once or twice a second to read
two temperatures and talk to the cooler, and Windows' efficiency mode is on while no window is open.

## Compatible hardware

* **Cooler:** the **llano V12 Ultra** (USB ID `374A:B101`), which Updraft was developed and tested on.
  Other llano coolers that Myth.cool controls over USB probably use the same protocol but are untested.
  Updraft only talks to llano devices (vendor `374A`) that look exactly like the V12 Ultra. To try another
  cooler, set its `vid`/`pid` under `[device]` in the settings file and check **Diagnostics**. Reports are
  welcome as issues (please attach **Copy all** from Diagnostics).
* **Connection:** the cooler's **USB-C data cable** must go to the laptop; the power adapter alone is
  not enough.
* **PC:** Windows 11 x64. Windows 10 x64 (version 1607 or newer) should work but is untested. There is no
  ARM build.
* **CPU temperature:** Intel Core and AMD Ryzen CPUs through the free, signed PawnIO driver. Laptops whose
  firmware offers an ACPI thermal zone also work without any driver. If Windows offers no CPU temperature
  at all, Updraft shows a **Get CPU sensor** button that installs PawnIO with winget.
* **GPU temperature:** NVIDIA, AMD and Intel GPUs, read from Windows' own GPU performance data (the same
  source as Task Manager), without vendor tools and without waking a sleeping dGPU.

## Getting started

1. Close or uninstall Myth.cool; its USB service would fight Updraft over the cooler.
2. Connect the cooler's USB-C data cable to the laptop.
3. Download `Updraft.exe` from the [latest release](https://github.com/jasonpantoronto/Updraft/releases/latest)
   and put it in a folder of its own, ideally `C:\Program Files\Updraft\` (see below). Windows SmartScreen
   may warn that the app isn't recognized because it isn't code-signed: click **More info → Run anyway**.
4. The window should say **Cooler connected**. Closing it keeps Updraft running in the tray; click the tray
   icon to open it again, right-click it for modes, lights, power and Exit.
5. Tick **Start with Windows** and accept the administrator prompt. That's the only prompt you will see.

Settings live in `%APPDATA%\Updraft\config.ini`.

## Administrator rights, and is it safe?

**Why admin:** only for the CPU temperature. PawnIO, the driver that reads it, serves only programs with
administrator rights. The fan, the lights and the GPU temperature work without admin.

**How:** when you tick Start with Windows (or click **Run as admin**), Windows asks once and Updraft
registers one Task Scheduler task, "Updraft", that runs it with your highest rights. It's used at sign-in
and also when you start `Updraft.exe` yourself, so there's no prompt after that first one. The task lets
your account run it but not change it. Anything that could replace `Updraft.exe` could still get it
started with administrator rights, which is why a folder only administrators can change, such as
`C:\Program Files\Updraft\`, is the best place for it.

**What Updraft does with those rights:**

* It talks to the cooler over USB, using the same 8-byte commands as the original software.
* It reads the CPU temperature through PawnIO, using two signed modules from the official PawnIO module
  release; only their read functions are called.
* It reads GPU temperatures from Windows.
* It stores its settings in your user profile.

It makes **no network connections**: the exe doesn't link any networking library. The one exception is
the **Get CPU sensor** button, which, when you click it, opens a console window running
`winget install namazso.PawnIO`. There is no telemetry, no updater and no installer, and the full source
code is in this repository.

### VirusTotal

The release build was scanned on VirusTotal:
**[68 of 69 engines found nothing](https://www.virustotal.com/gui/file/5f15ce9d9d9d32760f0ec9e6486571cd1b598456acf00c862d0f0ca59fbfe38f)**
(`Updraft.exe` 1.2.0, SHA-256 `5f15ce9d9d9d32760f0ec9e6486571cd1b598456acf00c862d0f0ca59fbfe38f`).
Clean results include Avast, AVG, Avira, BitDefender, ClamAV, CrowdStrike Falcon, Dr.Web, Emsisoft, ESET,
Fortinet, Google, Kaspersky, Malwarebytes, McAfee, Panda, SentinelOne, Sophos, Symantec, Trend Micro and
Webroot.

**The one detection, Microsoft's `Trojan:Win32/Wacatac.B!ml`, is a false positive.** It isn't a match
with known malware. Names ending in `!ml` are Microsoft's generic, automated (machine-learning)
classifications, and they regularly hit small programs that are brand new, have few downloads and aren't
code-signed. Updraft is all three. Such a model can also be wary of the things Updraft legitimately does:
it embeds two signed driver modules (PawnIO's, for the CPU temperature), registers a scheduled task that
starts it with administrator rights, and talks to a USB device. All of that is described above, and every
line of it is in this repository.

If Microsoft Defender warns about or quarantines `Updraft.exe` before Microsoft clears the detection,
you can:

* check that your download's SHA-256 matches the one above (`Get-FileHash Updraft.exe` in PowerShell);
* look at the [VirusTotal report](https://www.virustotal.com/gui/file/5f15ce9d9d9d32760f0ec9e6486571cd1b598456acf00c862d0f0ca59fbfe38f) yourself;
* or build it from source (below). With the same compiler the result is identical to the release, byte
  for byte, except the 4 bytes of the build time stamp and header checksum.

## Uninstall

Run `Updraft.exe --uninstall` (one administrator prompt): it stops Updraft and removes its task and
startup entries. Then delete `Updraft.exe` and `%APPDATA%\Updraft`.

## Building from source

Updraft is plain C (C11) built with MinGW-w64; there are no third-party libraries. On Linux:

```sh
sudo apt install gcc-mingw-w64-x86-64 make
make                 # dist/Updraft.exe, checked by tools/check_pe.py
make test            # 1.3 million unit-test checks (host gcc with AddressSanitizer/UBSan)
```

The release was built with MinGW-w64 GCC 13 (`gcc-mingw-w64-x86-64` from Debian/Ubuntu, win32 threads).
Builds with that compiler differ from the release only in the build time stamp and checksum in the
header.

`tests/` also holds the Windows end-to-end test (a driver plus a simulated cooler, run under Wine), a
smoke test of the real build and a libFuzzer target for the settings parser and the control engine.

## How it works

The cooler is a USB HID device. Updraft sends an 8-byte feature report
`[control, speed, power, lights_off<<7 | effect, color, light speed, brightness, checksum]` and reads the
state back after a query (`80 00 00 00 00 00 00 7F`). Byte 0 of the reply is `0x80` while the app drives the
fan and `0x88` once someone turns the dial. Speeds 1–100 map to 300–2800 rpm. Every value can be adjusted
under `[protocol]` in the settings file for other coolers. The protocol was worked out from the behavior
of the official software and the cooler itself, for interoperability.

## Credits and legal

Updraft is an independent project, not affiliated with or endorsed by llano or GamePP. "llano",
"V12 Ultra" and "Myth.cool" belong to their owners, and the comparisons above describe the Myth.cool
2.1.80.703 package as distributed. CPU temperatures use [PawnIO](https://pawnio.eu) by namazso; its
modules are embedded under the LGPL-2.1 (see [THIRD-PARTY.txt](THIRD-PARTY.txt)).

Updraft is released under the [MIT License](LICENSE).
