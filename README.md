# tinyfm

Two-panel terminal file manager in GNU C23, in the spirit of FAR Manager.

The UI is an in-memory cell grid. Only changed cells are flushed:

- **Windows:** `WriteConsoleOutputW`
- **Linux:** ANSI cursor updates (no full-screen clear each key)

## Features

- Two panels, FAR-like double frames and status footer
- Navigation, command line, FAR Default Highlighting by type
- ZIP as folders (browse only, no extract)
- F3 viewer (wrap with F2)
- F7 make folder, F8 delete, quit confirm
- Fast Find (`Alt`+char), panel sort (`Ctrl+F3`…`F9`)
- Alt+F1 / Alt+F2 change drive (Windows), `H` toggle hidden, Ctrl+R refresh, Ctrl+O user screen

## Build

Needs CMake ≥ 3.20, Ninja (or Make), and either:

- **CLion / MinGW GCC** — open the project and build (host compiler), or
- **[Zig](https://ziglang.org/)** on `PATH` — use `cmake/zig.cmake` (see below / `CMakePresets.json`)

### CLion

Use the default MinGW toolchain profile (`cmake-build-minsizerel`). No Zig required.

For Zig profiles: **Settings → Build → CMake** and enable preset `zig-windows` or `zig-linux` (from `CMakePresets.json`). Zig must be on `PATH`.

### Windows (Zig)

```powershell
cmake -S . -B build/x86_64-windows-gnu-minsizerel -G Ninja `
  --toolchain cmake/zig.cmake `
  -DTINYFM_ZIG_TARGET=x86_64-windows-gnu `
  -DCMAKE_BUILD_TYPE=MinSizeRel
cmake --build build/x86_64-windows-gnu-minsizerel
```

Cross-compile a Linux ELF from Windows:

```powershell
cmake -S . -B build/x86_64-linux-gnu-minsizerel -G Ninja `
  --toolchain cmake/zig.cmake `
  -DTINYFM_ZIG_TARGET=x86_64-linux-gnu `
  -DCMAKE_BUILD_TYPE=MinSizeRel
cmake --build build/x86_64-linux-gnu-minsizerel
```

### Linux (Zig)

```sh
chmod +x cmake/zig-cc cmake/zig-ar cmake/zig-ranlib

cmake -S . -B build/x86_64-linux-gnu-minsizerel -G Ninja \
  --toolchain cmake/zig.cmake \
  -DTINYFM_ZIG_TARGET=x86_64-linux-gnu \
  -DCMAKE_BUILD_TYPE=MinSizeRel
cmake --build build/x86_64-linux-gnu-minsizerel
```

Without Ninja, use `-G "Unix Makefiles"` and omit `CMAKE_MAKE_PROGRAM`.

## Run

```sh
./build/x86_64-linux-gnu-minsizerel/tinyfm [left-directory] [right-directory]
# Windows: build\x86_64-windows-gnu-minsizerel\tinyfm.exe
```

## Keys

| Key | Action |
|-----|--------|
| Arrows / Home / End / PgUp / PgDn | Move selection |
| Tab | Switch panel |
| Enter | Open dir / enter ZIP / launch file |
| Backspace | Parent directory (or edit command line) |
| Esc | Clear command line |
| F3 | View file (on a folder: calculate size) |
| F2 | Viewer: wrap on/off |
| F7 / F8 | Make folder / delete |
| F10 / Q / Ctrl+C | Quit |
| Ctrl+F3…F9 | Sort (name, ext, time, size, unsorted, ctime, atime) |
| Alt+char | Fast Find |
| Alt+F1 / Alt+F2 | Change drive (left / right panel) |
| Ctrl+R | Refresh |
| Ctrl+O | User screen |
| H | Toggle hidden files |
