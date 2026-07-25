# tinyfm

Proof-of-concept two-panel file manager written in GNU C23.

The UI is rendered into an in-memory cell grid. The terminal backend compares the
new grid with the previous one and writes only changed rows/ranges:

- Win32: native `WriteConsoleOutputW`, no ANSI box drawing and no code-page damage.
- Linux/POSIX: ANSI cursor positioning with changed-range output, never a full
  `ESC[2J` redraw on each key press.

## Build

Needs [Zig](https://ziglang.org/), CMake ≥ 3.20, and Ninja (or Make).

```powershell
.\build.ps1                         # → build\x86_64-windows-gnu-minsizerel\tinyfm.exe
.\build.ps1 -Target Linux           # → build\x86_64-linux-gnu-minsizerel\tinyfm
```

```sh
./build.sh                          # → build/x86_64-linux-gnu-minsizerel/tinyfm
./build.sh MinSizeRel Windows       # → build/x86_64-windows-gnu-minsizerel/tinyfm.exe
```

Toolchain: `cmake/zig.cmake` (`-DTINYFM_ZIG_TARGET=<triple>`).

## Run

```sh
./tinyfm [left-directory] [right-directory]
```
