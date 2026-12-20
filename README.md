# Bonk7

A launcher that sets up Windows 7 to run [Megabonk](https://store.steampowered.com/app/3405340/Megabonk/).

**[Download Bonk7.exe](https://github.com/colebolebole/Bonk7/releases)**

> **Not yet confirmed on Windows 7.** Bonk7 has only been tested on Windows 11, partly by simulating
> Windows 7. If you try it on a real Windows 7 PC, please
> [open an issue](https://github.com/colebolebole/Bonk7/issues) and say how it went. **Copy report** gives you
> the text to paste.

![Bonk7 showing a list of checks, with VxKex NEXT still to install](docs/screenshot.png)

*Screenshot from a simulated Windows 7 test.*

## Why it is needed

Megabonk is built with Unity 2023.2, which dropped Windows 7. The game asks for Windows functions that
Windows 7 does not have, so it cannot start there. [VxKex NEXT](https://github.com/YuZhouRen86/VxKex-NEXT),
a free and open-source compatibility layer, supplies them.

Bonk7 checks the PC, installs VxKex NEXT, switches it on for Megabonk and starts the game in Direct3D 11.
On Windows 7 it also renames one controller plugin that crashes the game there. It changes no other game files.

## What you need

- Windows 7 64-bit with Service Pack 1
- Updates KB2670838 and KB3063858 (Bonk7 checks for them and links to them)
- A graphics card with a Windows 7 driver and Direct3D 11
- Megabonk in your Steam library, with Steam running and signed in

Bonk7 itself needs no .NET or Visual C++ runtime.

## How to use it

1. Download `Bonk7.exe` from the [releases page](https://github.com/colebolebole/Bonk7/releases) and open it.
   It is not signed, so Windows may warn you about it.
2. Work down the list. Most lines marked **FIX** have a button next to them.
3. Press **Play**.

If the VxKex download fails (Windows 7 cannot always connect to GitHub), download
`KexSetup_Release_1_2_4_2487.exe` on another PC from the
[VxKex NEXT releases page](https://github.com/YuZhouRen86/VxKex-NEXT/releases), put it next to
`Bonk7.exe` and click **Install** again.

## If something goes wrong

| Problem | Try |
| --- | --- |
| Steam will not start or wants a newer Windows | Click **Steam won't start?**, then close and reopen Steam. |
| Megabonk will not start | Tick **Tell the game it is on Windows 10**, click **Apply**, then **Play**. |
| "Runtime Error!" from Microsoft Visual C++ Runtime Library | Use the latest Bonk7, which switches off the plugin known to cause this. |
| It starts but crashes | Tick **Start without mods** if you use BepInEx. Update the graphics driver. |
| Still stuck | Click **Copy report** and **Open logs**, then open an issue. |

Valve no longer supports Steam on Windows 7, so a Steam update can break it at any time.

## What it changes on your PC

- **VxKex NEXT:** downloaded from its GitHub page, only after you agree. Bonk7 checks the file's SHA-256
  before it opens the installer.
- **VxKex settings:** switched on for `Megabonk.exe`, and for Steam only if you ask. Windows asks for
  permission each time.
- **`Rewired_WindowsGamingInput.dll`:** renamed to `Rewired_WindowsGamingInput.dll.off` in `Megabonk_Data\Plugins\x86_64`
  when you press Play. It needs Windows 10 and stops the game from starting on Windows 7.
- **`Bonk7.ini`:** your options, saved next to `Bonk7.exe`.

To undo it, uninstall VxKex NEXT in Control Panel, delete `Bonk7.exe` and `Bonk7.ini`, then remove `.off` from the plugin's name
(or verify the game files in Steam).

## Build it yourself

Run `build.bat`. It needs the Visual Studio C++ Build Tools and a Windows SDK. If yours are not in the
default Visual Studio 2026 Build Tools folder, run it from an x64 Native Tools Command Prompt.

`Bonk7.exe /report <file>` writes the check results to a file without opening the window.

## Credits

Bonk7 relies on [VxKex NEXT](https://github.com/YuZhouRen86/VxKex-NEXT) by YuZhouRen86 and contributors, based
on VxKex by vxiiduu. It is a fan project, not connected to the developer of Megabonk, Valve or VxKex NEXT.
You need your own copy of the game.
