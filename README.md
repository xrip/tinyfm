# tinyfm

Proof-of-concept two-panel file manager written in GNU C23.

The UI is rendered into an in-memory cell grid. The terminal backend compares the
new grid with the previous one and writes only changed rows/ranges:

- Win32: native `WriteConsoleOutputW`, no ANSI box drawing and no code-page damage.
- Linux/POSIX: ANSI cursor positioning with changed-range output, never a full
  `ESC[2J` redraw on each key press.

File enumeration and metadata use POSIX-style `opendir`, `readdir`, `stat`, and
path functions available with GCC on Linux and MinGW-w64.

## Implemented

- two independent panels;
- directory navigation;
- `Tab` switches the active panel;
- `Enter` opens a directory or launches a file;
- `Backspace` goes to the parent directory;
- arrows, `Home`, `End`, `Page Up`, `Page Down` move the selection;
- `R` refreshes the active panel;
- `F10`, `Q`, or `Ctrl+C` exits.

Viewing, editing, copying, moving, and menus are intentionally not implemented.

## Build

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

Windows requires GCC/MinGW-w64. Linux requires GCC.

## Run

```sh
./build/tinyfm [left-directory] [right-directory]
```
