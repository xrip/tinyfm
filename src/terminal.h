#ifndef TINYFM_TERMINAL_H
#define TINYFM_TERMINAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "scratch.h"

#ifndef _WIN32
#include <termios.h>
#endif

#ifndef TINYFM_DOS_FRAMEBUFFER
#define TINYFM_DOS_FRAMEBUFFER 1
#endif

typedef enum {
    KEY_NONE,
    KEY_UP,
    KEY_DOWN,
    KEY_LEFT,
    KEY_RIGHT,
    KEY_HOME,
    KEY_END,
    KEY_PAGE_UP,
    KEY_PAGE_DOWN,
    KEY_ENTER,
    KEY_BACKSPACE,
    KEY_TAB,
    KEY_ESCAPE,
    KEY_F2,
    KEY_F3,
    KEY_F7,
    KEY_F8,
    KEY_F10,
    KEY_CTRL_F3,
    KEY_CTRL_F4,
    KEY_CTRL_F5,
    KEY_CTRL_F6,
    KEY_CTRL_F7,
    KEY_CTRL_F8,
    KEY_CTRL_F9,
    KEY_ALT_F1,
    KEY_ALT_F2,
    KEY_QUIT,
    KEY_REFRESH,
    KEY_TOGGLE_USER_SCREEN,
    KEY_CHAR
} Key;

typedef struct {
    Key key;
    char character;
    bool alt;
    bool ctrl;
} Input;

typedef enum {
    COLOR_BLACK,
    COLOR_BLUE,
    COLOR_GREEN,
    COLOR_CYAN,
    COLOR_RED,
    COLOR_MAGENTA,
    COLOR_YELLOW,
    COLOR_LIGHT_GRAY,
    COLOR_DARK_GRAY,
    COLOR_LIGHT_BLUE,
    COLOR_LIGHT_GREEN,
    COLOR_LIGHT_CYAN,
    COLOR_LIGHT_RED,
    COLOR_LIGHT_MAGENTA,
    COLOR_BRIGHT_YELLOW,
    COLOR_WHITE
} Color;

enum {
    CELL_WIDE_CONTINUATION = UINT32_MAX
};

typedef struct {
    uint32_t codepoint;
    uint8_t foreground;
    uint8_t background;
} Cell;

typedef struct {
#if TINYFM_DOS_FRAMEBUFFER
    uint8_t *framebuffer;
#else
    Cell *cells;
#endif
    int width;
    int height;
} Screen;

typedef struct Terminal Terminal;

struct Terminal {
#ifdef _WIN32
    void *input_handle;
    void *original_output_handle;
    void *ui_output_handle;
    unsigned long original_input_mode;
#else
    struct termios original_termios;
#endif
#if !TINYFM_DOS_FRAMEBUFFER
    Cell *previous_cells;
    int previous_width;
    int previous_height;
    bool previous_valid;
#ifdef _WIN32
    void *output_cells;
    size_t output_capacity;
#endif
#endif
    int cursor_x;
    int cursor_y;
    bool cursor_visible;
    bool initialized;
    bool ui_active;
};

bool screen_resize(Screen *screen, int width, int height);
void screen_set_framebuffer(Screen *screen, uint8_t *framebuffer);
void screen_destroy(Screen *screen);
void screen_clear(Screen *screen, uint32_t codepoint, uint8_t foreground, uint8_t background);
void screen_write(Screen *screen,
                  int x,
                  int y,
                  uint32_t codepoint,
                  uint8_t foreground,
                  uint8_t background);

#if !TINYFM_DOS_FRAMEBUFFER
void screen_fill(Screen *screen, Cell cell);
Cell *screen_cell(Screen *screen, int x, int y);
const Cell *screen_const_cell(const Screen *screen, int x, int y);
#endif

bool terminal_initialize(Terminal *terminal);
void terminal_shutdown(Terminal *terminal);
bool terminal_enter_ui(Terminal *terminal);
void terminal_leave_ui(Terminal *terminal);
void terminal_enable_raw_input(Terminal *terminal);
void terminal_get_size(const Terminal *terminal, int *columns, int *rows);
void terminal_invalidate(Terminal *terminal);
void terminal_set_cursor(Terminal *terminal, int x, int y, bool visible);
bool terminal_present(Terminal *terminal, const Screen *screen, Scratch *scratch);
/* timeout_ms < 0 blocks; >= 0 returns KEY_NONE on timeout. */
Input terminal_read_input(int timeout_ms);

#endif
