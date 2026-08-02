#define _POSIX_C_SOURCE 200809L

#include "terminal.h"
#include "scratch.h"
#include "tinyfm.h"

#if TINYFM_DOS_FRAMEBUFFER
#include "dosfb.h"
#endif

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !TINYFM_DOS_FRAMEBUFFER
static size_t screen_cell_index(const Screen *screen, int x, int y)
{
    return (size_t)y * (size_t)screen->width + (size_t)x;
}
#endif

bool screen_resize(Screen *screen, int width, int height)
{
    if (width <= 0 || height <= 0) {
        return false;
    }

#if TINYFM_DOS_FRAMEBUFFER
    if (screen->framebuffer == NULL || width != TINYFM_COLUMNS || height != TINYFM_ROWS) {
        return false;
    }
    screen->width = width;
    screen->height = height;
    return true;
#else
    size_t cell_count = (size_t)width * (size_t)height;
    if (cell_count > SIZE_MAX / sizeof(*screen->cells)) {
        return false;
    }

    Cell *cells = realloc(screen->cells, cell_count * sizeof(*cells));
    if (cells == NULL) {
        return false;
    }

    screen->cells = cells;
    screen->width = width;
    screen->height = height;
    return true;
#endif
}

void screen_set_framebuffer(Screen *screen, uint8_t *framebuffer)
{
#if TINYFM_DOS_FRAMEBUFFER
    screen->framebuffer = framebuffer;
#else
    (void)screen;
    (void)framebuffer;
#endif
}

void screen_destroy(Screen *screen)
{
#if !TINYFM_DOS_FRAMEBUFFER
    free(screen->cells);
#endif
    memset(screen, 0, sizeof(*screen));
}

void screen_write(Screen *screen,
                  int x,
                  int y,
                  uint32_t codepoint,
                  uint8_t foreground,
                  uint8_t background)
{
    if (x < 0 || y < 0 || x >= screen->width || y >= screen->height) {
        return;
    }

#if TINYFM_DOS_FRAMEBUFFER
    (void)screen;
    if (codepoint == CELL_WIDE_CONTINUATION) {
        dosfb_put(screen->framebuffer,
                  x,
                  y,
                  (uint8_t)' ',
                  dosfb_attribute(foreground, background));
        return;
    }
    dosfb_put(screen->framebuffer,
              x,
              y,
              dosfb_from_unicode(codepoint == 0 ? (uint32_t)' ' : codepoint),
              dosfb_attribute(foreground, background));
#else
    screen->cells[screen_cell_index(screen, x, y)] = (Cell){
        .codepoint = codepoint,
        .foreground = foreground,
        .background = background
    };
#endif
}

void screen_clear(Screen *screen, uint32_t codepoint, uint8_t foreground, uint8_t background)
{
#if TINYFM_DOS_FRAMEBUFFER
    (void)screen;
    dosfb_clear(screen->framebuffer, dosfb_attribute(foreground, background));
    if (codepoint != (uint32_t)' ' && codepoint != 0) {
        uint8_t character = dosfb_from_unicode(codepoint);
        uint8_t attribute = dosfb_attribute(foreground, background);
        dosfb_fill(screen->framebuffer,
                   0,
                   0,
                   TINYFM_COLUMNS,
                   TINYFM_ROWS,
                   character,
                   attribute);
    }
#else
    Cell cell = {
        .codepoint = codepoint,
        .foreground = foreground,
        .background = background
    };
    size_t count = (size_t)screen->width * (size_t)screen->height;
    for (size_t index = 0; index < count; ++index) {
        screen->cells[index] = cell;
    }
#endif
}

#if !TINYFM_DOS_FRAMEBUFFER
static bool cells_equal(Cell left, Cell right)
{
    return left.codepoint == right.codepoint &&
           left.foreground == right.foreground &&
           left.background == right.background;
}

static bool save_presented_screen(Terminal *terminal, const Screen *screen)
{
    size_t count = (size_t)screen->width * (size_t)screen->height;
    Cell *cells = realloc(terminal->previous_cells, count * sizeof(*cells));
    if (cells == NULL) {
        terminal->previous_valid = false;
        return false;
    }

    terminal->previous_cells = cells;
    memcpy(terminal->previous_cells, screen->cells, count * sizeof(*cells));
    terminal->previous_width = screen->width;
    terminal->previous_height = screen->height;
    terminal->previous_valid = true;
    return true;
}

static bool find_changed_run(const Terminal *terminal,
                             const Screen *screen,
                             int row,
                             int *first,
                             int *last)
{
    int left = 0;
    int right = screen->width - 1;

    while (left < screen->width) {
        Cell current = screen->cells[screen_cell_index(screen, left, row)];
        Cell previous = terminal->previous_cells[(size_t)row * (size_t)screen->width + (size_t)left];
        if (!cells_equal(current, previous)) {
            break;
        }
        ++left;
    }
    if (left == screen->width) {
        return false;
    }

    while (right > left) {
        Cell current = screen->cells[screen_cell_index(screen, right, row)];
        Cell previous = terminal->previous_cells[(size_t)row * (size_t)screen->width + (size_t)right];
        if (!cells_equal(current, previous)) {
            break;
        }
        --right;
    }

    if (left > 0 &&
        screen->cells[screen_cell_index(screen, left, row)].codepoint ==
            CELL_WIDE_CONTINUATION) {
        --left;
    }
    if (right + 1 < screen->width &&
        screen->cells[screen_cell_index(screen, right + 1, row)].codepoint ==
            CELL_WIDE_CONTINUATION) {
        ++right;
    }

    *first = left;
    *last = right;
    return true;
}
#endif

static void terminal_invalidate(Terminal *terminal)
{
#if TINYFM_DOS_FRAMEBUFFER
    (void)terminal;
#else
    terminal->previous_valid = false;
#endif
}

void terminal_set_cursor(Terminal *terminal, int x, int y, bool visible)
{
    terminal->cursor_x = x;
    terminal->cursor_y = y;
    terminal->cursor_visible = visible;
}

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define CONSOLE_CURSOR_SIZE 25

static void apply_console_cursor(HANDLE handle, bool visible, SHORT x, SHORT y)
{
    if (visible) {
        COORD position = {x, y};
        SetConsoleCursorPosition(handle, position);
    }

    CONSOLE_CURSOR_INFO cursor_info = {
        .dwSize = CONSOLE_CURSOR_SIZE,
        .bVisible = visible ? TRUE : FALSE
    };
    SetConsoleCursorInfo(handle, &cursor_info);
}

static HANDLE as_handle(void *value)
{
    return (HANDLE)value;
}

static void *as_void_pointer(HANDLE value)
{
    return (void *)value;
}

static HANDLE active_output_handle(const Terminal *terminal)
{
    HANDLE ui_output = as_handle(terminal->ui_output_handle);
    return ui_output != NULL && ui_output != INVALID_HANDLE_VALUE
         ? ui_output
         : as_handle(terminal->original_output_handle);
}

static bool configure_ui_buffer(HANDLE buffer, const CONSOLE_SCREEN_BUFFER_INFO *source_info)
{
#if TINYFM_DOS_FRAMEBUFFER
    SHORT window_width = TINYFM_COLUMNS;
    SHORT window_height = TINYFM_ROWS;
#else
    SHORT window_width = (SHORT)(source_info->srWindow.Right - source_info->srWindow.Left + 1);
    SHORT window_height = (SHORT)(source_info->srWindow.Bottom - source_info->srWindow.Top + 1);
#endif

    COORD largest = GetLargestConsoleWindowSize(buffer);
    if (largest.X > 0 && window_width > largest.X) {
        window_width = largest.X;
    }
    if (largest.Y > 0 && window_height > largest.Y) {
        window_height = largest.Y;
    }
    if (window_width < 1 || window_height < 1) {
        return false;
    }

    SMALL_RECT tiny_window = {0, 0, 0, 0};
    SetConsoleWindowInfo(buffer, TRUE, &tiny_window);

    COORD buffer_size = source_info->dwSize;
    if (buffer_size.X < window_width) {
        buffer_size.X = window_width;
    }
    if (buffer_size.Y < window_height) {
        buffer_size.Y = window_height;
    }
    if (!SetConsoleScreenBufferSize(buffer, buffer_size)) {
        buffer_size.X = window_width;
        buffer_size.Y = window_height;
        if (!SetConsoleScreenBufferSize(buffer, buffer_size)) {
            return false;
        }
    }

    SMALL_RECT window = {
        .Left = 0,
        .Top = 0,
        .Right = (SHORT)(window_width - 1),
        .Bottom = (SHORT)(window_height - 1)
    };
    if (!SetConsoleWindowInfo(buffer, TRUE, &window)) {
        return false;
    }

    apply_console_cursor(buffer, false, 0, 0);
    return true;
}

bool terminal_initialize(Terminal *terminal)
{
    memset(terminal, 0, sizeof(*terminal));

    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
    if (input == INVALID_HANDLE_VALUE || output == INVALID_HANDLE_VALUE ||
        input == NULL || output == NULL) {
        return false;
    }

    DWORD input_mode = 0;
    DWORD output_mode = 0;
    if (!GetConsoleMode(input, &input_mode) || !GetConsoleMode(output, &output_mode)) {
        return false;
    }

    terminal->input_handle = as_void_pointer(input);
    terminal->original_output_handle = as_void_pointer(output);
    terminal->original_input_mode = input_mode;
    terminal->initialized = true;
    return true;
}

static void set_raw_input(Terminal *terminal)
{
    DWORD input_mode = terminal->original_input_mode;
    input_mode &= ~(DWORD)(ENABLE_ECHO_INPUT | ENABLE_LINE_INPUT | ENABLE_PROCESSED_INPUT |
                           ENABLE_QUICK_EDIT_MODE);
    input_mode |= ENABLE_EXTENDED_FLAGS;
    SetConsoleMode(as_handle(terminal->input_handle), input_mode);
}

bool terminal_enter_ui(Terminal *terminal)
{
    if (!terminal->initialized) {
        return false;
    }
    if (terminal->ui_active) {
        return true;
    }

    HANDLE ui_output = as_handle(terminal->ui_output_handle);
    if (ui_output == NULL || ui_output == INVALID_HANDLE_VALUE) {
        HANDLE original_output = as_handle(terminal->original_output_handle);
        CONSOLE_SCREEN_BUFFER_INFO original_info;
        if (!GetConsoleScreenBufferInfo(original_output, &original_info)) {
            return false;
        }

        ui_output = CreateConsoleScreenBuffer(
            GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            NULL,
            CONSOLE_TEXTMODE_BUFFER,
            NULL);
        if (ui_output == INVALID_HANDLE_VALUE) {
            return false;
        }

        if (!configure_ui_buffer(ui_output, &original_info)) {
            CloseHandle(ui_output);
            return false;
        }
        terminal->ui_output_handle = as_void_pointer(ui_output);
    }

    if (!SetConsoleActiveScreenBuffer(ui_output)) {
        return false;
    }

    set_raw_input(terminal);
    terminal->ui_active = true;
    terminal_invalidate(terminal);
    SetConsoleTitleW(L"tinyfm — C23 two-panel file manager");
    return true;
}

void terminal_leave_ui(Terminal *terminal)
{
    if (!terminal->initialized || !terminal->ui_active) {
        return;
    }

    SetConsoleActiveScreenBuffer(as_handle(terminal->original_output_handle));
    SetConsoleMode(as_handle(terminal->input_handle), terminal->original_input_mode);
    terminal->ui_active = false;
    terminal_invalidate(terminal);
}

void terminal_enable_raw_input(Terminal *terminal)
{
    if (terminal->initialized) {
        set_raw_input(terminal);
    }
}

void terminal_shutdown(Terminal *terminal)
{
    terminal_leave_ui(terminal);

    HANDLE ui_output = as_handle(terminal->ui_output_handle);
    if (ui_output != NULL && ui_output != INVALID_HANDLE_VALUE) {
        CloseHandle(ui_output);
    }

#if !TINYFM_DOS_FRAMEBUFFER
    free(terminal->previous_cells);
    free(terminal->output_cells);
#endif
    memset(terminal, 0, sizeof(*terminal));
}

void terminal_get_size(const Terminal *terminal, int *columns, int *rows)
{
#if TINYFM_DOS_FRAMEBUFFER
    (void)terminal;
    int width = TINYFM_COLUMNS;
    int height = TINYFM_ROWS;
#else
    int width = 80;
    int height = 25;
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (GetConsoleScreenBufferInfo(active_output_handle(terminal), &info)) {
        width = info.srWindow.Right - info.srWindow.Left + 1;
        height = info.srWindow.Bottom - info.srWindow.Top + 1;
    }
#endif
    if (columns != NULL) {
        *columns = width;
    }
    if (rows != NULL) {
        *rows = height;
    }
}

#if !TINYFM_DOS_FRAMEBUFFER
static WORD color_attribute(uint8_t foreground, uint8_t background)
{
    return (WORD)((foreground & 0x0fu) | ((background & 0x0fu) << 4u));
}

static WCHAR console_character(uint32_t codepoint)
{
    if (codepoint == CELL_WIDE_CONTINUATION) {
        return L' ';
    }
    if (codepoint == 0 || codepoint > 0xffffu ||
        (codepoint >= 0xd800u && codepoint <= 0xdfffu)) {
        return L'?';
    }
    return (WCHAR)codepoint;
}

static CHAR_INFO *desktop_output_cells(Terminal *terminal, size_t count)
{
    if (count > SIZE_MAX / sizeof(CHAR_INFO)) {
        return NULL;
    }
    if (count <= terminal->output_capacity) {
        return terminal->output_cells;
    }
    CHAR_INFO *cells = realloc(terminal->output_cells, count * sizeof(*cells));
    if (cells == NULL) {
        return NULL;
    }
    terminal->output_cells = cells;
    terminal->output_capacity = count;
    return cells;
}
#endif

bool terminal_present(Terminal *terminal, const Screen *screen, Scratch *scratch)
{
    if (!terminal->ui_active || screen->width <= 0 || screen->height <= 0) {
        return false;
    }

    HANDLE handle = active_output_handle(terminal);
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (!GetConsoleScreenBufferInfo(handle, &info)) {
        return false;
    }

    size_t count = (size_t)screen->width * (size_t)screen->height;
#if TINYFM_DOS_FRAMEBUFFER
    ScratchMark mark = scratch_mark(scratch);
    CHAR_INFO *output = scratch_alloc(scratch, count * sizeof(*output));
    if (output == NULL) {
        scratch_rewind(scratch, mark);
        return false;
    }
#else
    (void)scratch;
    CHAR_INFO *output = desktop_output_cells(terminal, count);
    if (output == NULL) {
        return false;
    }
#endif

#if TINYFM_DOS_FRAMEBUFFER
    const uint8_t *framebuffer = screen->framebuffer;
    for (size_t index = 0; index < count; ++index) {
        uint8_t character = framebuffer[index * 2u];
        uint8_t attribute = framebuffer[index * 2u + 1u];
        uint32_t codepoint = dosfb_cp437_to_unicode(character);
        output[index].Char.UnicodeChar =
            codepoint > 0xffffu ? L'?' : (WCHAR)codepoint;
        output[index].Attributes = (WORD)attribute;
    }

    bool full_redraw = true;
#else
    for (size_t index = 0; index < count; ++index) {
        output[index].Char.UnicodeChar = console_character(screen->cells[index].codepoint);
        output[index].Attributes = color_attribute(screen->cells[index].foreground,
                                                   screen->cells[index].background);
    }

    bool full_redraw = !terminal->previous_valid ||
                       terminal->previous_width != screen->width ||
                       terminal->previous_height != screen->height;
#endif

    bool success = true;
    COORD buffer_size = {(SHORT)screen->width, (SHORT)screen->height};

    if (full_redraw) {
        COORD origin = {0, 0};
        SMALL_RECT target = {
            .Left = info.srWindow.Left,
            .Top = info.srWindow.Top,
            .Right = (SHORT)(info.srWindow.Left + screen->width - 1),
            .Bottom = (SHORT)(info.srWindow.Top + screen->height - 1)
        };
        success = WriteConsoleOutputW(handle, output, buffer_size, origin, &target) != 0;
    }
#if !TINYFM_DOS_FRAMEBUFFER
    else {
        for (int row = 0; row < screen->height; ++row) {
            int first;
            int last;
            if (!find_changed_run(terminal, screen, row, &first, &last)) {
                continue;
            }

            COORD origin = {(SHORT)first, (SHORT)row};
            SMALL_RECT target = {
                .Left = (SHORT)(info.srWindow.Left + first),
                .Top = (SHORT)(info.srWindow.Top + row),
                .Right = (SHORT)(info.srWindow.Left + last),
                .Bottom = (SHORT)(info.srWindow.Top + row)
            };
            if (!WriteConsoleOutputW(handle, output, buffer_size, origin, &target)) {
                success = false;
                break;
            }
        }
    }
#endif

#if TINYFM_DOS_FRAMEBUFFER
    scratch_rewind(scratch, mark);
#endif

#if TINYFM_DOS_FRAMEBUFFER
    if (!success) {
        return false;
    }
#else
    if (!success || !save_presented_screen(terminal, screen)) {
        return false;
    }
#endif

    if (terminal->cursor_visible &&
        terminal->cursor_x >= 0 && terminal->cursor_y >= 0 &&
        terminal->cursor_x < screen->width && terminal->cursor_y < screen->height) {
        apply_console_cursor(handle,
                             true,
                             (SHORT)(info.srWindow.Left + terminal->cursor_x),
                             (SHORT)(info.srWindow.Top + terminal->cursor_y));
    } else {
        apply_console_cursor(handle, false, 0, 0);
    }

    return true;
}

static Input decode_windows_key(const KEY_EVENT_RECORD *event)
{
    Input input = {.key = KEY_NONE, .character = '\0', .alt = false, .ctrl = false};
    if (!event->bKeyDown) {
        return input;
    }

    const DWORD control = event->dwControlKeyState;
    const bool alt = (control & (LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED)) != 0;
    const bool ctrl = (control & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) != 0;
    const bool shift = (control & SHIFT_PRESSED) != 0;
    const WORD vk = event->wVirtualKeyCode;
    WCHAR unicode = event->uChar.UnicodeChar;

    input.alt = alt;
    input.ctrl = ctrl;

    if (alt && !ctrl) {
        if (vk == VK_F1) {
            input.key = KEY_ALT_F1;
            return input;
        }
        if (vk == VK_F2) {
            input.key = KEY_ALT_F2;
            return input;
        }
    }

    if (ctrl && !alt) {
        switch (vk) {
            case VK_F3: input.key = KEY_CTRL_F3; return input;
            case VK_F4: input.key = KEY_CTRL_F4; return input;
            case VK_F5: input.key = KEY_CTRL_F5; return input;
            case VK_F6: input.key = KEY_CTRL_F6; return input;
            case VK_F7: input.key = KEY_CTRL_F7; return input;
            case VK_F8: input.key = KEY_CTRL_F8; return input;
            case VK_F9: input.key = KEY_CTRL_F9; return input;
            case 'C': input.key = KEY_QUIT; return input;
            case 'O': input.key = KEY_TOGGLE_USER_SCREEN; return input;
            case 'R': input.key = KEY_REFRESH; return input;
            case VK_HOME: input.key = KEY_CTRL_HOME; return input;
            case VK_END: input.key = KEY_CTRL_END; return input;
            default: break;
        }
    }

    if (shift && !ctrl && !alt) {
        if (vk == VK_F6) {
            input.key = KEY_SHIFT_F6;
            return input;
        }
        if (vk == VK_F7) {
            input.key = KEY_SHIFT_F7;
            return input;
        }
    }

    switch (vk) {
        case VK_UP: input.key = KEY_UP; return input;
        case VK_DOWN: input.key = KEY_DOWN; return input;
        case VK_LEFT: input.key = KEY_LEFT; return input;
        case VK_RIGHT: input.key = KEY_RIGHT; return input;
        case VK_HOME: input.key = KEY_HOME; return input;
        case VK_END: input.key = KEY_END; return input;
        case VK_PRIOR: input.key = KEY_PAGE_UP; return input;
        case VK_NEXT: input.key = KEY_PAGE_DOWN; return input;
        case VK_TAB: input.key = KEY_TAB; return input;
        case VK_ESCAPE: input.key = KEY_ESCAPE; return input;
        case VK_BACK: input.key = KEY_BACKSPACE; return input;
        case VK_INSERT: input.key = KEY_MARK; return input;
        case VK_DELETE: input.key = KEY_DELETE; return input;
        case VK_F2: input.key = KEY_F2; return input;
        case VK_F3: input.key = KEY_F3; return input;
        case VK_F4: input.key = KEY_F4; return input;
        case VK_F5: input.key = KEY_F5; return input;
        case VK_F6: input.key = KEY_F6; return input;
        case VK_F7: input.key = KEY_F7; return input;
        case VK_F8: input.key = KEY_F8; return input;
        case VK_F10: input.key = KEY_F10; return input;
        case VK_RETURN: input.key = KEY_ENTER; return input;
        case VK_MULTIPLY: input.key = KEY_INVERT_MARKS; return input;
        case VK_ADD: input.key = KEY_MARK_MASK; return input;
        case VK_SUBTRACT: input.key = KEY_UNMARK_MASK; return input;
        default: break;
    }

    if (unicode == 0 && alt && !ctrl) {
        if (vk >= 'A' && vk <= 'Z') {
            unicode = (WCHAR)(vk - 'A' + 'a');
        } else if (vk >= '0' && vk <= '9') {
            unicode = (WCHAR)vk;
        }
    }

    if (unicode >= 32 && unicode < 127) {
        input.key = KEY_CHAR;
        input.character = (char)unicode;
    }
    return input;
}

Input terminal_read_input(int timeout_ms)
{
    Input input = {.key = KEY_NONE, .character = '\0', .alt = false, .ctrl = false};
    HANDLE input_handle = GetStdHandle(STD_INPUT_HANDLE);
    if (input_handle == NULL || input_handle == INVALID_HANDLE_VALUE) {
        return input;
    }

    for (;;) {
        DWORD wait = WaitForSingleObject(input_handle,
                                         timeout_ms < 0 ? INFINITE : (DWORD)timeout_ms);
        if (wait != WAIT_OBJECT_0) {
            return input;
        }

        INPUT_RECORD record;
        DWORD read_count = 0;
        if (!ReadConsoleInputW(input_handle, &record, 1, &read_count) || read_count == 0) {
            return input;
        }

        if (record.EventType != KEY_EVENT) {
            if (timeout_ms >= 0) {
                timeout_ms = 0;
            }
            continue;
        }

        input = decode_windows_key(&record.Event.KeyEvent);
        if (input.key != KEY_NONE) {
            return input;
        }

        if (timeout_ms >= 0) {
            timeout_ms = 0;
        }
    }
}

#else

#include <stdarg.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <unistd.h>

typedef struct {
    Scratch *scratch;
    char *data;
    size_t length;
    size_t capacity;
} OutputBuffer;

static bool output_reserve(OutputBuffer *buffer, size_t additional)
{
    if (additional > SIZE_MAX - buffer->length) {
        return false;
    }

    size_t required = buffer->length + additional;
    if (required <= buffer->capacity) {
        return true;
    }

    size_t capacity = buffer->capacity == 0 ? 512 : buffer->capacity;
    while (capacity < required) {
        if (capacity > SIZE_MAX / 2) {
            capacity = required;
            break;
        }
        capacity *= 2;
    }

#if TINYFM_DOS_FRAMEBUFFER
    char *data = scratch_alloc(buffer->scratch, capacity);
    if (data == NULL) {
        return false;
    }
    if (buffer->length > 0 && buffer->data != NULL) {
        memcpy(data, buffer->data, buffer->length);
    }
    buffer->data = data;
#else
    char *data = realloc(buffer->data, capacity);
    if (data == NULL) {
        return false;
    }
    buffer->data = data;
#endif
    buffer->capacity = capacity;
    return true;
}

static bool output_append_bytes(OutputBuffer *buffer, const char *data, size_t length)
{
    if (!output_reserve(buffer, length)) {
        return false;
    }
    memcpy(buffer->data + buffer->length, data, length);
    buffer->length += length;
    return true;
}

static bool output_append_format(OutputBuffer *buffer, const char *format, ...)
    __attribute__((format(printf, 2, 3)));

static bool output_append_format(OutputBuffer *buffer, const char *format, ...)
{
    char local[64];
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(local, sizeof(local), format, arguments);
    va_end(arguments);

    if (length < 0) {
        return false;
    }
    if ((size_t)length < sizeof(local)) {
        return output_append_bytes(buffer, local, (size_t)length);
    }

    size_t text_length = (size_t)length;
    if (!output_reserve(buffer, text_length + 1u)) {
        return false;
    }

    va_start(arguments, format);
    vsnprintf(buffer->data + buffer->length, text_length + 1u, format, arguments);
    va_end(arguments);
    buffer->length += text_length;
    return true;
}

static bool write_all(const char *data, size_t length)
{
    size_t written = 0;
    while (written < length) {
        ssize_t result = write(STDOUT_FILENO, data + written, length - written);
        if (result > 0) {
            written += (size_t)result;
        } else if (result < 0 && errno == EINTR) {
            continue;
        } else {
            return false;
        }
    }
    return true;
}

bool terminal_initialize(Terminal *terminal)
{
    memset(terminal, 0, sizeof(*terminal));
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        return false;
    }
    if (tcgetattr(STDIN_FILENO, &terminal->original_termios) != 0) {
        return false;
    }

    terminal->initialized = true;
    return true;
}

static bool set_raw_input(Terminal *terminal)
{
    struct termios raw = terminal->original_termios;
    raw.c_iflag &= (tcflag_t)~(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
    raw.c_oflag &= (tcflag_t)~OPOST;
    raw.c_cflag |= CS8;
    raw.c_lflag &= (tcflag_t)~(ECHO | ICANON | IEXTEN | ISIG);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    return tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) == 0;
}

bool terminal_enter_ui(Terminal *terminal)
{
    if (!terminal->initialized) {
        return false;
    }
    if (terminal->ui_active) {
        return true;
    }

    if (!set_raw_input(terminal)) {
        return false;
    }

    /* "\x1b=" is application keypad mode: it is the only way to tell grey
     * multiply, plus, and minus apart from the plain characters. */
    static const char enter_sequence[] =
        "\x1b[?1049h\x1b[?25l\x1b=\x1b[H\x1b]0;tinyfm — C23 two-panel file manager\x07";
    if (!write_all(enter_sequence, sizeof(enter_sequence) - 1)) {
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &terminal->original_termios);
        return false;
    }

    terminal->ui_active = true;
    terminal_invalidate(terminal);
    return true;
}

void terminal_leave_ui(Terminal *terminal)
{
    if (!terminal->initialized || !terminal->ui_active) {
        return;
    }

    static const char leave_sequence[] = "\x1b[0m\x1b[?25h\x1b>\x1b[?1049l";
    write_all(leave_sequence, sizeof(leave_sequence) - 1);
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &terminal->original_termios);
    terminal->ui_active = false;
    terminal_invalidate(terminal);
}

void terminal_enable_raw_input(Terminal *terminal)
{
    if (terminal->initialized) {
        set_raw_input(terminal);
    }
}

void terminal_shutdown(Terminal *terminal)
{
    terminal_leave_ui(terminal);
#if !TINYFM_DOS_FRAMEBUFFER
    free(terminal->previous_cells);
#endif
    memset(terminal, 0, sizeof(*terminal));
}

void terminal_get_size(const Terminal *terminal, int *columns, int *rows)
{
    (void)terminal;
#if TINYFM_DOS_FRAMEBUFFER
    int width = TINYFM_COLUMNS;
    int height = TINYFM_ROWS;
#else
    int width = 80;
    int height = 25;
    struct winsize size = {0};
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 &&
        size.ws_col != 0 && size.ws_row != 0) {
        width = size.ws_col;
        height = size.ws_row;
    }
#endif
    if (columns != NULL) {
        *columns = width;
    }
    if (rows != NULL) {
        *rows = height;
    }
}

static int ansi_color_code(uint8_t color, bool background)
{
    static const int base_codes[8] = {0, 4, 2, 6, 1, 5, 3, 7};
    int code = base_codes[color & 7u] + (background ? 40 : 30);
    if ((color & 8u) != 0) {
        code += 60;
    }
    return code;
}

static bool output_append_utf8(OutputBuffer *buffer, uint32_t codepoint)
{
    char encoded[4];
    size_t length;

    if (codepoint <= 0x7fu) {
        encoded[0] = (char)codepoint;
        length = 1;
    } else if (codepoint <= 0x7ffu) {
        encoded[0] = (char)(0xc0u | (codepoint >> 6u));
        encoded[1] = (char)(0x80u | (codepoint & 0x3fu));
        length = 2;
    } else if (codepoint <= 0xffffu && !(codepoint >= 0xd800u && codepoint <= 0xdfffu)) {
        encoded[0] = (char)(0xe0u | (codepoint >> 12u));
        encoded[1] = (char)(0x80u | ((codepoint >> 6u) & 0x3fu));
        encoded[2] = (char)(0x80u | (codepoint & 0x3fu));
        length = 3;
    } else if (codepoint <= 0x10ffffu) {
        encoded[0] = (char)(0xf0u | (codepoint >> 18u));
        encoded[1] = (char)(0x80u | ((codepoint >> 12u) & 0x3fu));
        encoded[2] = (char)(0x80u | ((codepoint >> 6u) & 0x3fu));
        encoded[3] = (char)(0x80u | (codepoint & 0x3fu));
        length = 4;
    } else {
        encoded[0] = '?';
        length = 1;
    }

    return output_append_bytes(buffer, encoded, length);
}

bool terminal_present(Terminal *terminal, const Screen *screen, Scratch *scratch)
{
    if (!terminal->ui_active || screen->width <= 0 || screen->height <= 0) {
        return false;
    }

    ScratchMark frame_mark = scratch_mark(scratch);

#if TINYFM_DOS_FRAMEBUFFER
    bool full_redraw = true;
#else
    bool full_redraw = !terminal->previous_valid ||
                       terminal->previous_width != screen->width ||
                       terminal->previous_height != screen->height;
#endif

    bool success = true;
    OutputBuffer output = {.scratch = scratch};

    for (int row = 0; row < screen->height && success; ++row) {
        ScratchMark row_mark = scratch_mark(scratch);
#if TINYFM_DOS_FRAMEBUFFER
        output = (OutputBuffer){.scratch = scratch};
#else
        output.length = 0;
#endif
        int first = 0;
        int last = screen->width - 1;

#if TINYFM_DOS_FRAMEBUFFER
        (void)full_redraw;
#else
        if (!full_redraw && !find_changed_run(terminal, screen, row, &first, &last)) {
            scratch_rewind(scratch, row_mark);
            continue;
        }
#endif

        int current_foreground = -1;
        int current_background = -1;
        success = output_append_format(&output, "\x1b[%d;%dH", row + 1, first + 1);
        for (int column = first; column <= last && success; ++column) {
#if TINYFM_DOS_FRAMEBUFFER
            const uint8_t *cell = screen->framebuffer +
                ((size_t)row * (size_t)screen->width + (size_t)column) * 2u;
            uint8_t foreground = (uint8_t)(cell[1] & 0x0fu);
            uint8_t background = (uint8_t)((cell[1] >> 4u) & 0x0fu);
            uint32_t codepoint = dosfb_cp437_to_unicode(cell[0]);
#else
            Cell cell = screen->cells[screen_cell_index(screen, column, row)];
            if (cell.codepoint == CELL_WIDE_CONTINUATION) {
                continue;
            }
            uint8_t foreground = cell.foreground;
            uint8_t background = cell.background;
            uint32_t codepoint = cell.codepoint == 0 ? (uint32_t)' ' : cell.codepoint;
#endif

            if ((int)foreground != current_foreground || (int)background != current_background) {
                current_foreground = foreground;
                current_background = background;
                success = output_append_format(
                    &output,
                    "\x1b[%d;%dm",
                    ansi_color_code(foreground, false),
                    ansi_color_code(background, true));
            }

            success = output_append_utf8(&output, codepoint);
        }

        if (success && output.length > 0) {
            success = write_all(output.data, output.length);
        }
        scratch_rewind(scratch, row_mark);
    }

    if (success) {
        ScratchMark tail_mark = scratch_mark(scratch);
#if TINYFM_DOS_FRAMEBUFFER
        output = (OutputBuffer){.scratch = scratch};
#else
        output.length = 0;
#endif
        success = output_append_bytes(&output, "\x1b[0m", 4);
        if (success) {
            if (terminal->cursor_visible &&
                terminal->cursor_x >= 0 && terminal->cursor_y >= 0 &&
                terminal->cursor_x < screen->width && terminal->cursor_y < screen->height) {
                success = output_append_format(&output,
                                               "\x1b[3 q\x1b[%d;%dH\x1b[?25h",
                                               terminal->cursor_y + 1,
                                               terminal->cursor_x + 1);
            } else {
                success = output_append_bytes(&output, "\x1b[?25l", 6);
            }
        }
        if (success && output.length > 0) {
            success = write_all(output.data, output.length);
        }
        scratch_rewind(scratch, tail_mark);
    }

    scratch_rewind(scratch, frame_mark);

#if TINYFM_DOS_FRAMEBUFFER
    return success;
#else
    free(output.data);
    return success && save_presented_screen(terminal, screen);
#endif
}

static bool byte_available(int timeout_ms)
{
    fd_set set;
    FD_ZERO(&set);
    FD_SET(STDIN_FILENO, &set);

    struct timeval timeout = {
        .tv_sec = timeout_ms / 1000,
        .tv_usec = (timeout_ms % 1000) * 1000
    };

    return select(STDIN_FILENO + 1, &set, NULL, NULL, &timeout) > 0;
}

static int read_byte(void)
{
    unsigned char value = 0;
    ssize_t count;
    do {
        count = read(STDIN_FILENO, &value, 1);
    } while (count < 0 && errno == EINTR);

    return count == 1 ? value : -1;
}

static bool map_cursor_letter(int letter, Input *input)
{
    switch (letter) {
        case 'A': input->key = KEY_UP; return true;
        case 'B': input->key = KEY_DOWN; return true;
        case 'C': input->key = KEY_RIGHT; return true;
        case 'D': input->key = KEY_LEFT; return true;
        case 'F': input->key = KEY_END; return true;
        case 'H': input->key = KEY_HOME; return true;
        default: return false;
    }
}

/* Application keypad mode sends letters where the key prints a character. */
static char keypad_character(int letter)
{
    switch (letter) {
        case 'j': return '*';
        case 'l': return ',';
        case 'n': return '.';
        case 'o': return '/';
        default: return letter >= 'p' && letter <= 'y' ? (char)('0' + letter - 'p') : '\0';
    }
}

static void read_escape_sequence(Input *input)
{
    if (!byte_available(20)) {
        input->key = KEY_ESCAPE;
        return;
    }

    int second = read_byte();
    if (second != '[' && second != 'O') {
        if (second >= 32 && second < 127) {
            input->key = KEY_CHAR;
            input->character = (char)second;
            input->alt = true;
            return;
        }
        input->key = KEY_ESCAPE;
        return;
    }
    if (!byte_available(20)) {
        input->key = KEY_ESCAPE;
        return;
    }

    int third = read_byte();

    if (second == 'O') {
        if (map_cursor_letter(third, input)) {
            return;
        }
        /* SS3 P Q R S is F1 to F4; the keypad sends lower-case letters. */
        if (third == 'Q') {
            input->key = KEY_F2;
        } else if (third == 'R') {
            input->key = KEY_F3;
        } else if (third == 'S') {
            input->key = KEY_F4;
        } else if (third == 'M') {
            input->key = KEY_ENTER;
        } else if (third == 'j') {
            input->key = KEY_INVERT_MARKS; /* grey * */
        } else if (third == 'k') {
            input->key = KEY_MARK_MASK; /* grey + */
        } else if (third == 'm') {
            input->key = KEY_UNMARK_MASK; /* grey - */
        } else {
            char typed = keypad_character(third);
            if (typed != '\0') {
                input->key = KEY_CHAR;
                input->character = typed;
            }
        }
        return;
    }

    if (map_cursor_letter(third, input) || third < '0' || third > '9') {
        return;
    }

    int number = third - '0';
    int modifier = 1;
    while (byte_available(20)) {
        int value = read_byte();
        if (value >= '0' && value <= '9') {
            number = number * 10 + value - '0';
            continue;
        }

        if (value == ';') {
            modifier = 0;
            while (byte_available(20)) {
                value = read_byte();
                if (value >= '0' && value <= '9') {
                    modifier = modifier * 10 + value - '0';
                    continue;
                }
                break;
            }
        }

        if (value == '~') {
            if (modifier == 3) {
                switch (number) {
                    case 11: input->key = KEY_ALT_F1; return;
                    case 12: input->key = KEY_ALT_F2; return;
                    default: return;
                }
            }
            if (modifier == 2) {
                if (number == 17) {
                    input->key = KEY_SHIFT_F6;
                    return;
                }
                if (number == 18) {
                    input->key = KEY_SHIFT_F7;
                    return;
                }
            }
            if (modifier == 5) {
                switch (number) {
                    case 13: input->key = KEY_CTRL_F3; return;
                    case 14: input->key = KEY_CTRL_F4; return;
                    case 15: input->key = KEY_CTRL_F5; return;
                    case 17: input->key = KEY_CTRL_F6; return;
                    case 18: input->key = KEY_CTRL_F7; return;
                    case 19: input->key = KEY_CTRL_F8; return;
                    case 20: input->key = KEY_CTRL_F9; return;
                    default: return;
                }
            }
            switch (number) {
                case 1:
                case 7: input->key = KEY_HOME; return;
                case 4:
                case 8: input->key = KEY_END; return;
                case 2: input->key = KEY_MARK; return;
                case 3: input->key = KEY_DELETE; return;
                case 5: input->key = KEY_PAGE_UP; return;
                case 6: input->key = KEY_PAGE_DOWN; return;
                case 15: input->key = KEY_F5; return;
                case 17: input->key = KEY_F6; return;
                case 12: input->key = KEY_F2; return;
                case 13: input->key = KEY_F3; return;
                case 14: input->key = KEY_F4; return;
                case 18: input->key = KEY_F7; return;
                case 19: input->key = KEY_F8; return;
                case 21: input->key = KEY_F10; return;
                default: return;
            }
        }

        if (number == 1) {
            if (modifier == 3) {
                if (value == 'P') {
                    input->key = KEY_ALT_F1;
                    return;
                }
                if (value == 'Q') {
                    input->key = KEY_ALT_F2;
                    return;
                }
            }
            if (modifier == 5) {
                if (value == 'R') {
                    input->key = KEY_CTRL_F3;
                    return;
                }
                if (value == 'S') {
                    input->key = KEY_CTRL_F4;
                    return;
                }
                if (value == 'H') {
                    input->key = KEY_CTRL_HOME;
                    return;
                }
                if (value == 'F') {
                    input->key = KEY_CTRL_END;
                    return;
                }
                if (value == 'k') {
                    input->key = KEY_MARK_MASK;
                    input->ctrl = true;
                    return;
                }
                if (value == 'm') {
                    input->key = KEY_UNMARK_MASK;
                    input->ctrl = true;
                    return;
                }
            }
            map_cursor_letter(value, input);
        }

        return;
    }
}

Input terminal_read_input(int timeout_ms)
{
    Input input = {.key = KEY_NONE, .character = '\0', .alt = false, .ctrl = false};
    if (timeout_ms >= 0 && !byte_available(timeout_ms)) {
        return input;
    }

    int key = read_byte();
    switch (key) {
        case -1:
            break;
        case 3:
            input.key = KEY_QUIT;
            break;
        case 8:
        case 127:
            input.key = KEY_BACKSPACE;
            break;
        case 9:
            input.key = KEY_TAB;
            break;
        case 10:
        case 13:
            input.key = KEY_ENTER;
            break;
        case 15:
            input.key = KEY_TOGGLE_USER_SCREEN;
            break;
        case 18:
            input.key = KEY_REFRESH;
            break;
        case 27:
            read_escape_sequence(&input);
            break;
        default:
            if (key >= 32 && key < 127) {
                input.key = KEY_CHAR;
                input.character = (char)key;
            }
            break;
    }
    return input;
}

#endif
