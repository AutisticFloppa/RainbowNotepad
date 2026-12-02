# Notepad

A small, fast Notepad-style text editor written in C, with a rainbow text mode.
It runs natively on **Linux** (GTK 3) and **Windows** (Win32, single `.exe`, no installer).

## Features

- New, Open, Save and Save As, with a prompt before you lose unsaved changes
- Undo and redo, cut, copy, paste, select all
- Find, Find Next and Replace All (case-insensitive on Linux)
- Go To Line and insert time/date (Linux), insert time/date (Windows)
- Word wrap toggle and font picker
- Status bar with line, column and character count
- **Rainbow text mode**
  - Toggle with the Rainbow button, `Ctrl+R`, or **Format → Rainbow Text**
  - Tick **Remember** to keep your choice the next time you open the app
  - Colours are display-only: saved files are always plain text
- Opens UTF-8 files, with a fallback for older encodings

## Keyboard shortcuts

| Shortcut | Action |
|---|---|
| Ctrl+N / Ctrl+O | New / Open |
| Ctrl+S / Ctrl+Shift+S | Save / Save As |
| Ctrl+Z / Ctrl+Y | Undo / Redo |
| Ctrl+F / F3 | Find / Find Next |
| Ctrl+H | Replace |
| Ctrl+G | Go To Line (Linux) |
| Ctrl+R | Toggle rainbow text |
| F5 | Insert time and date |

## Build

### Linux (Arch, CachyOS and others)

```bash
sudo pacman -S --needed base-devel gtk3
make
./notepad            # or: ./notepad file.txt
```

Optional, to add it to your app menu:

```bash
sudo make install
```

On other distributions, install your GTK 3 development package (for example `libgtk-3-dev` on Debian/Ubuntu) and run `make`.

### Windows

**Option A: build on Windows.** Install [w64devkit](https://github.com/skeeto/w64devkit/releases), open its terminal in the project folder and run:

```bat
build_windows.bat
```

**Option B: cross-compile from Linux.** Install `mingw-w64-gcc`, then:

```bash
x86_64-w64-mingw32-gcc -O2 -s -mwindows notepad_win.c -o notepad.exe \
    -static -lcomdlg32 -lshell32 -lole32 -luuid -lgdi32
```

Either way you get a standalone `notepad.exe` you can double-click.

## Settings

Rainbow mode's "Remember" choice is stored in:

- Linux: `~/.config/notepad/settings.ini`
- Windows: `%APPDATA%\Notepad\settings.ini`

Delete that file to reset it.

## Project layout

```
notepad.c            Linux version (GTK 3)
notepad_win.c        Windows version (Win32 + Rich Edit)
Makefile             Linux build and install
build_windows.bat    Windows build script
notepad.desktop      Linux app-menu launcher
```

## Known limitations

- Windows rainbow colouring only covers the lines currently on screen, so it stays quick on large files.
- Windows build has no Go To Line yet.
- On Linux with rainbow mode on, pressing Enter in a very large file can feel slightly slow.
- Single document per window (no tabs yet).

## Roadmap

- Tabs
- Dark mode
- Animated rainbow
- Go To Line on Windows

## License

Modify share redistribute to your hearts content. i dont care.
