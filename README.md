# e5-rapuyama-linux-userland

A small Linux userland for the **Nokia E5-00** (RapuYama v1, ARM1176JZF-S, about 248 MB RAM,
320x240 screen, QWERTY or AZERTY keyboard).

It is made for Symbian users who want to try Linux without repartitioning or formatting their
memory card. The userland lives in one folder on a FAT32 card, `E:\e5linux-userland\`, next to your Symbian
files. It has its own launcher, a task switcher and a few apps, all driven by the keyboard. The
look and feel is inspired by Symbian S60 and GMenu2X.

It runs on top of the E5 kernel port and Alpine root filesystem by **Kapina-Dev**, a collaborator,
in the `e5` branch of **rapuyama-linux**. The build I provide supports **Wi-Fi only**: there is no
SIM or mobile data support. See the rapuyama-linux documentation or the release notes for the
kernel and boot side.

This repository holds the **userland only**.

> **Status: experimental.** Read the warnings before you install.

## AI usage disclaimer

The components of this userland were designed and written by **Claude**, Anthropic's AI,
taking inspiration from the Symbian S60 user experience and GMenu2X. This includes the launcher,
the task manager, the core apps, and the porting work and patches for X-plore, SuperTux, yaft and
SDL. The original third party software remains the work of its authors. The kernel port and root
filesystem are separate work and are not covered by this statement.



## Warnings

### Disclaimer

**Use this at your own risk. I take no responsibility for any data loss, damaged memory card,
damaged phone or any other harm caused by this software.** It comes with no warranty.

### Your memory card

- A FAT32 card does **not** need to be formatted, and your Symbian data can stay on it.
- Use it with caution anyway. Linux mounts the **whole card** with write access (at `/card`), not
  only the `e5linux-userland` folder. A bug, a wrong command or a crash can damage any file on it.
- **Back up the card first.**
- Do not remove the battery while Linux is running (the card slot is under it). FAT32 has no
  journal.
- Leave Linux with `reboot` in a shell. The boot scripts unmount the card before restarting.

### Security

This system has **no security model**. Treat it like an unlocked device.

| Risk | What it means |
|---|---|
| Everything runs as root | Any app or script can read, change or delete anything. FAT32 has no file permissions. |
| USB shell without a password | If the USB shell is enabled in your boot build, anyone who plugs the phone into a computer gets a root shell on the USB serial port. |
| Wi-Fi key on the card | The saved network is kept in `e5linux-userland/data/wpa_supplicant.conf`. The clear text password is removed, but the stored key is enough to join the network. Anyone who reads the card can take it. |
| FTP server | The default command allows **anonymous read and write access to the whole filesystem, as root**, without encryption. Start it only on a network you trust and stop it after use. |
| Programs on the card | Whoever can write to the card can replace the programs that run as root at the next boot. |

Do not store passwords or private files on this setup, and do not use it on public networks.

## Features

- Starts from a folder on a FAT32 card; your own settings are kept apart from the system files
- Keyboard-driven launcher with sections, grid and list views, themes, fonts and wallpaper
- Multitasking with a task list: switch between running apps, or end them (the launcher and up to
  31 apps, as memory allows)
- Terminal, file manager (X-plore), network, keyboard layout and screen recorder apps
- SuperTux and Hextris
- Wi-Fi (WPA/WPA2, one saved network), power save switch, FTP server
- Screen timeout and keyboard light settings
- QWERTY and AZERTY keymaps, plus your own layouts loaded from the card

## Requirements

- Nokia E5-00
- A FAT32 microSD card
- The boot files and root filesystem from **rapuyama-linux**
- For Wi-Fi: the `wl1251` firmware and calibration files (the LinuxE5 Symbian loader copies them
  to `E:\linux\` on its first run)

## Installation

1. Back up your memory card.
2. Install the boot files by following the rapuyama-linux documentation. A release of this repository
   also carries the kernel `Image`, the device tree `e5.dts` and the `LinuxE5.sis` loader.
3. Get `e5linux-userland.zip` (or build it, see [Building](#building)).
4. Extract it to the root of the card, so that you have `E:\e5linux-userland\system\`.
5. Boot Linux from the loader. The launcher starts by itself.

### Updating

Replace `e5linux-userland/system/` (and `e5linux-userland/apps/` if the apps changed). Keep `data/` and your own
files in `kmaps/`. Copy `menu/` only if you are happy to overwrite your own menu entries, themes
and fonts (`menu/themes/`, `menu/fonts/`).

## Card layout

```
E:\e5linux-userland\  seen as /sd in Linux (the whole card is /card)
  system/bin/          programs
  system/share/        files shipped with the system, including the built-in themes
  system/session/      start-session.sh
  system/VERSION
  menu/                launcher settings and entries (sections/*/*.lnk), your themes/ and fonts/
  kmaps/               keyboard layouts (*.kmap)
  apps/                supertux, xplore, hextris
  data/                settings, saved Wi-Fi network, recordings; $HOME
```

Logs are kept in RAM and are lost at reboot.

## Using it

### Keys

| Key | Action |
|---|---|
| Arrows, Enter | Move, start |
| Power key | Turn the screen off or on |
| Left softkey | Menu |
| Right softkey | Home screen |
| Call key | Next section |
| Backspace | Delete an app entry |
| Menu key, short press | Back to the launcher |
| **Hold the menu key** (0.5 s by default) | Task list |

The softkey, call key and Backspace actions above are those of the launcher.

### Installing packages (apk)

The root filesystem is Alpine, which uses the `apk` package manager. **This has not been tested on
this setup.**

- The root filesystem runs from RAM, so installed packages are **lost at reboot** and take up
  memory.
- Installing packages into the FAT32 card is not supported: FAT32 has no symlinks or Unix
  permissions, which packages depend on.
- Set the clock first, otherwise HTTPS downloads fail with certificate errors.

### Good to know

- **Choosing a running app returns to it.** The launcher looks for a running task with the same
  title and switches to it instead of starting a second copy, as on Symbian. An app that should run
  several times (a second terminal, say) needs the line `multi=1` in its `.lnk` file. Apps that ask
  you to choose a file first (`selectordir`) always start a new copy. Two links with the same title
  count as the same app. Hold the menu key to see and end all tasks.
- **Power > Exit** leaves the launcher and gives you a shell on the first console.
- **Power > Reboot** and **Power off** are intentionally not available yet. Use `reboot` in a
  shell; it restarts into Symbian.
- The clock is not kept across restarts. When online, use *System settings > Clock sync* (or set
  the date and time there by hand).

## Core apps

### Launcher (`e5-launcher`)

The home screen shows the wallpaper, clock, date and battery. Apps are grouped in sections and
shown as a grid or a list. You can add, edit, move, reorder and delete entries, and manage
sections.

Entries use the GMenu2X `.lnk` format (`title`, `description`, `icon`, `exec`, `params`, `home`,
`selectordir`, `selectorfilter`, `env` and `multi`). Unknown keys are kept when you edit an entry. An entry whose
program is missing is hidden. The file picker starts in `$HOME` or in the last folder used.

```
title=Name
description=Short text
icon=/sd/apps/foo/icon.png
exec=/sd/apps/foo/foo
params=-x [selFullPath]
env=SDL_FBCON_SUSPEND=1 FOO="a b"
home=/sd/apps/foo
selectordir=/sd/data
selectorfilter=.iso,.bin
```

`env` sets environment variables for that app only: *Edit application > Environment* in the menu, as
`NAME=value` words separated by spaces, with quotes around a value that contains spaces. They are
applied after `home`, so a link can also override `HOME`.

With `selectordir`, you pick a file before the app starts. `params` can use `[selFullPath]`,
`[selFile]`, `[selFileFull]` and `[selExt]`.

*Appearance:* theme, font, font size, wallpaper.

*System settings:* brightness, keyboard light, screen off timeout, date and time, clock sync from
the internet, plus information about RTC, battery, USB, CPU, memory, kernel and uptime.

### Task list (`e5-tasks`)

The screen of the task daemon: running apps and free memory. Open an app, or select it and press
Backspace to end it. The last row changes how long the menu key must be held.

### Terminal

[yaft](https://github.com/uobikiemukot/yaft), a framebuffer terminal.

### X-plore

The file manager known from Symbian, ported to Linux. See [X-plore port](#x-plore-port).

### Network (`e5-network`)

A front end for the `wifi` script:

- Wi-Fi on or off (the choice is remembered)
- Scan and connect (Up shows or hides the password, Esc or Down cancels)
- Connect or forget the saved network
- Wi-Fi power save (off by default: the `wl1251` chip misses beacons with it on)
- FTP server, with editable folder, port and command (read the [warning](#security) first)

### Keyboard (`e5-keymap`)

Loads a keyboard layout from `kmaps/*.kmap` and remembers it. The choice is applied again at every
start. Also usable from a shell: `e5-keymap --list`, `e5-keymap --apply`.

### Screen recorder (`e5-recorder`)

Records the screen into RAM and writes a `recNNN.fbz` file to `data/` afterwards, so the card
does not slow the recording down. You can set the frame rate, maximum length, memory budget and
start delay. It keeps recording in the background; start it again to see progress, stop or abort.
Convert the file on a computer with `fbz2mp4.py` (needs ffmpeg):

```sh
python3 fbz2mp4.py rec001.fbz out.mp4
```

### Games

**SuperTux** 0.1.3 (MiyooCFW port), at 320x240, without sound.

**Hextris**, a C port of the puzzle game for keypad phones, drawn in software with no extra libraries.
Rotate the hexagon with the left and right arrows (or `A` and `D`) to match falling blocks of the same
colour. Keys: Down = fall faster, `P` or Space = pause, Enter = start or restart, `C` = colour-blind
palette, Esc = quit (it asks first). The top 3 scores are kept in `data/hextris.sco`.

## Themes

Themes and fonts are looked for in two places:

| Folder | Use |
|---|---|
| `menu/themes/`, `menu/fonts/` | **Yours.** Put your own themes and fonts here. They come first. |
| `system/share/themes/`, `system/share/fonts/` | Shipped with the system and replaced by updates. Don't edit. |

To add a theme, create `menu/themes/NAME/theme.conf`. A theme can set:

- colours: `bg head1 head2 row sel text seltext dim good warn bad pop bar1 bar2 track border tab`
- layout: `radius head_h bar_h tab_h row_h pad cols grid_icon list_icon grid_lines grid`
- fonts: `font_title`, `font_text`, `font_small`, `font_big` (name and size)
- `wallpaper`

Built-in fonts are Montserrat. You can add TTF, OTF or LVGL `.bin` fonts in `menu/fonts/`.

### Wallpapers

The home screen wallpaper is a PNG, and it **should be exactly 320x240** (the screen size). Larger
images take seconds to decode and make the home screen hang, so the launcher refuses images bigger
than 480x360.

| Folder | Use |
|---|---|
| `menu/wallpapers/` | **Yours.** Listed in *Menu > Wallpaper*. |
| `system/share/wallpapers/` | Shipped with the system and replaced by updates. Also listed. |

*Menu > Wallpaper > Browse...* picks a PNG from anywhere on the card.

The other apps follow the **colours** of the chosen theme, read when they start.

## Technical notes: multitasking

There is no window manager or compositor. One program owns the framebuffer at a time, and
`e5-taskd` decides which one. The others are stopped, so apps need to know nothing about each
other. The daemon is plain C without libraries, small and static, so that it keeps working when
other things fail.

### Tasks and launching

- There are 32 slots (`MAXSLOT`): slot 0 is the launcher, so up to 31 apps can run beside it. In
  practice free memory sets a lower limit. `MAXT` in `e5-tasks.c` must not be smaller than
  `MAXSLOT`.
- Programs talk to the daemon through the socket `/tmp/e5-taskd.sock`. From a shell:
  `e5-taskd -L [-W] [-T TITLE] [-e VAR=VAL] CMD` launches, `e5-taskd -Q` queries.
- An app can also ask over the socket to be minimized (request `S`), which brings the launcher, or
  a given slot, to the front.
- A launch request carries the working directory, title, arguments and environment. The daemon
  answers `OK` or `ERR`, and answers before it freezes the caller (unless `-W`).
- Launches are refused when available memory is below 20000 KB (change with `-R`).
- Each task gets its own process group. `setpgid` is used rather than `setsid`, so that SDL
  releasing a terminal does not raise `SIGHUP`.

### Freezing

1. If the front task cooperates (it is the launcher or was started with `SDL_FBCON_SUSPEND`, and
   it handles `SIGUSR1`), the daemon sends `SIGUSR1` and waits up to about 800 ms for it to stop
   itself.
2. The daemon then sends `SIGSTOP` to the task's remaining eligible processes: by default those
   that have `/dev/fb0` open (`-A` means all).
3. It raises the frozen task's `oom_score_adj` to 400, so it is preferred if memory runs out.
4. For tasks that do not cooperate, it keeps a copy of the screen.

### Resuming

The screen copy is restored, `oom_score_adj` goes back to 0 and the processes get `SIGCONT`,
children first. A second `SIGCONT` covers a task that was about to stop itself. When a task ends,
the most recently used one comes to the front.

### Task list

Holding the menu key freezes the front task. The daemon waits until all keys are released, grabs
the input devices (apps never see these key presses) and starts `e5-tasks`, talking to it over a
pipe. The daemon keeps the keypad and does the freezing; `e5-tasks` only draws. In the list, Enter
switches to a task, Backspace asks to end it and the menu key goes back. If `e5-tasks` cannot be
used, the daemon draws a plain list itself, so this way out does not depend on LVGL.

### Console and input

SDL is patched to use the framebuffer without a virtual terminal and to read keys from
`/dev/input`. With `-g` (the default) the daemon parks the text console, and gives it back
shortly after the launcher is gone. Because the kernel does not blank a console in that state, the
daemon also handles the screen off timeout.

### Writing an app that cooperates

- **SDL 1.2:** use the patched library with the environment set by `start-session.sh`.
- **LVGL:** use `lvapp.h`. On `SIGUSR1` the main loop raises `SIGSTOP`; after resuming it resets
  the keys and redraws the whole screen. Key translation follows the console keymap, including
  the Shift, Sym and Fn layers.

## X-plore port

[X-plore](https://github.com/turbanoff/X-plore) is by Lonely Cat Games, and its source has been
released into the public domain. The port adds a Linux backend using SDL 1.2

### Status

| Area | State |
|---|---|
| Interface, skins, built-in bitmap fonts | Works |
| Browsing, sorting, marking, copy, move, rename, delete | Works |
| Text editor (search, multi-line, select, copy and paste) | Works |
| Zip: create, open and browse | Works |
| Image viewer (BMP, GIF, ICO, JPG, PCX, PNG) | Works |
| Text and hex viewer | Lightly tested |
| Messaging (shows received files from folders) | Works |
| Sym key characters | Needs the key table to be configured |
| Device information (memory, battery) | Works |
| Task and process lists | Not yet |
| Network clients and servers | Not yet |
| Sound and audio preview | Not yet |
| TrueType fonts, non-Latin scripts | Not yet |
| Opening files with other programs | Not implemented |

### Using it

| Key | Action |
|---|---|
| Arrows, Enter | Navigate, OK |
| `F1` or left Super | Left softkey (Menu) |
| `F2` | Right softkey (Back, Exit) |
| `Esc` | Back |
| Backspace, `Del` | Delete (outside text fields) |
| Letters, Shift + digit | The same shortcuts as on Symbian, for example `r` renames |


- The clipboard works inside X-plore only.
- *Messaging* lists the files in the folders named by `XPLORE_INBOX` (separated by `:`). The
  default is `~/Bluetooth`, `~/Downloads` and `~/received`.
- Keys can be changed in `LibSrc/Linux/KeyMap.inc` and the Sym table in `SymMap.inc`. Run with
  `XPLORE_KEYLOG=1` to see key codes.

### How it is built

- The source tree is **never modified**. `stage.py` copies the needed parts into
  `_deps/xplore-stage` and rewrites `#include` lines (backslashes and letter case).
- `patches.py` then applies small fixes: type sizes and 16-bit `wchar`, pointer-sized integers,
  C++ `new` and `delete`, a renamed namespace that clashed with the C library, and other compiler
  differences.
- Every patch must match the expected number of times, so changed sources stop the build instead of
  producing a wrong binary.
- The new code is in `LibSrc/Linux/`. SDL is used only in `SdlGraph.cpp`; the rest is plain POSIX.
- Use `make restage` after changing the sources or patches. This discards edits made inside the
  staged copy.
- Installed files: `apps/xplore/xplore` and `apps/xplore/Explorer/Data.dta`.

## Building

On a Linux machine with the `arm-linux-gnueabi` toolchain, `python3` and `zip`. Programs are
static, built for `-march=armv6zk -mfpu=vfp -mfloat-abi=softfp`.

```sh
scripts/fetch-lvgl.sh                 # LVGL 9.6.0
third_party/SDL-1.2.15/build.sh       # patched SDL, must come first
scripts/build-sdl-libs.sh             # zlib, libpng, jpeg, FreeType, SDL_image/ttf/gfx
make sdcard                           # build everything, creates out/e5linux-userland and out/e5linux-userland.zip
```

| Command | Result |
|---|---|
| `make` | our programs and the third party ones |
| `make apps` | our programs only |
| `make TARGET=e5 NAME` | one app |
| `make TARGET=sdl` | apps for the build machine (needs `libsdl2-dev`) |
| `make yaft supertux xplore hextris` | one third party program |

X-plore sources are looked for in `.`, `X-plore` or `../X-plore` (the folder containing
`Include/`). Check the end of the `make sdcard` output: programs that were not built are listed as
left out.

`tools/memtest.c` is a small program for testing memory behaviour on the phone: it allocates and
frees a buffer step by step and prints `/proc/meminfo` at each step. The build command is in its
header.

## Known limitations

- No sound (no driver).
- No real time clock: the time resets.
- Wi-Fi only: no SIM or mobile data.
- At most 31 apps open beside the launcher; free memory usually limits this sooner.
- No charging under Linux, and the battery reading may be wrong.
- One saved Wi-Fi network.
- Reboot and Power off are not available from the menu.
- Apps pick up a new theme only when restarted.
- English only.

## Credits

- Kernel, boot files and Alpine rootfs: Kapina-Dev (rapuyama-linux).
- Wallpaper, and the fix for the "lost" free memory (`percpu_pagelist_high_fraction`): fluffleswaffles.
- Icons of the LVGL apps: Mert Çakır. The Network and Keyboard icons were drawn afterwards in the
  same style, with AI help.
- X-plore: Lonely Cat Games.
- Hextris: Logan Engstrom and Garrett Finucane.
- SuperTux, SDL, yaft and LVGL: their respective authors, see Licences below.

## Licences

To be added. Third party parts keep their own licences:

| Component | Licence |
|---|---|
| LVGL | MIT |
| SDL 1.2 | LGPL |
| yaft | MIT |
| SuperTux 0.1.3 | GPL |
| Hextris (original by Logan Engstrom and Garrett Finucane) | GPLv3, the C port too |
| X-plore (Lonely Cat Games) | public domain |

The libraries built by `build-sdl-libs.sh` have their own licences too. The licence of this
project's own code is not decided yet.
