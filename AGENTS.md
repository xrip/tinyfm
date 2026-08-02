# Repository Guidelines

## Project Structure & Module Organization

`src/` holds the GNU C23 program. `tinyfm.h` gives the embedded host API; `config.h` holds profile size limits; `main.c` has the file manager and UI flow; `terminal.c` and `terminal.h` give Windows and Linux terminal support; `textui.c` draws shared screen helpers and styles; `fileio.c` has path and file helpers; `viewer.c` is the streaming viewer and the desktop-only line editor; `zip.c` and `zip.h` read ZIP files; `scratch.c` and `scratch.h` manage the small work area; and `dosfb.c` and `dosfb.h` draw the DOS-style frame buffer. `tests/` holds small host checks. `cmake/` holds the Zig toolchain files. Root files such as `CMakeLists.txt` and `CMakePresets.json` define builds. Treat build directories as generated output.

## Build, Test, and Development Commands

Use CMake 3.20 or later, Ninja or Make, and MinGW GCC or Zig/Clang.

```powershell
cmake -S . -B build/desktop-minsizerel -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel
cmake --build build/desktop-minsizerel
cmake -S . -B build/embedded-minsizerel -G Ninja -DTINYFM_PROFILE=embedded
cmake --preset zig-windows
cmake --build --preset zig-windows
build\desktop-minsizerel\tinyfm.exe [left-directory] [right-directory]
```

The first two commands make the default desktop build. The third command configures embedded mode explicitly. `desktop-windows` makes the full Windows build; `zig-windows` and `zig-linux` make embedded checks. The last command starts the program.

## Coding Style & Naming Conventions

Keep the current C style: four-space indents, braces on the next line for functions, and short comments for limits or platform rules. Use `snake_case` for functions and variables, `PascalCase` for typedef names, and `UPPER_SNAKE_CASE` for constants and enum values. Keep public declarations in the matching `.h` file. No formatter is set up, so follow nearby code. All builds use `-Wall -Wextra -Wpedantic -Wconversion -Wshadow -Wstrict-prototypes`; new code must build without new warnings.

## Testing Guidelines

CTest runs the optional host checks. Configure with `-DTINYFM_ZIP_SUPPORT=ON -DTINYFM_BUILD_TESTS=ON`, then use `ctest --test-dir build/<name>`. There is no coverage rule. For each change, make a clean build and run a small manual check of the changed action. For terminal or path changes, check both Windows and Linux when possible.

## Commit & Pull Request Guidelines

Use a short, imperative commit subject, like `Add FAR-like fast find and panel sort.` Keep each commit on one clear change. Pull requests should state the purpose, main behavior changes, platforms checked, and commands run. Link an issue when one exists. Add a terminal picture for visible UI changes and note any memory-limit effect.
