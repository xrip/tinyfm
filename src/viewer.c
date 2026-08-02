#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700

#include "viewer.h"

#include "fileio.h"
#include "textui.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int viewer_content_rows(int rows)
{
    int content = rows - 2;
    return content > 0 ? content : 1;
}

static void viewer_set_status(Viewer *viewer, const char *text)
{
    if (text == NULL) {
        viewer->status[0] = '\0';
        return;
    }
    snprintf(viewer->status, sizeof(viewer->status), "%s", text);
}

static bool viewer_load_window(Viewer *viewer, uint64_t offset)
{
    if (viewer->file == NULL) {
        return false;
    }
    if (offset > viewer->file_size) {
        offset = viewer->file_size;
    }

    size_t want = VIEWER_WINDOW_BYTES;
    if (offset + want > viewer->file_size) {
        want = (size_t)(viewer->file_size - offset);
    }
    if (!file_seek(viewer->file, offset)) {
        return false;
    }

    size_t got = want > 0 ? fread(viewer->window, 1, want, viewer->file) : 0;
    if (want > 0 && got != want && ferror(viewer->file)) {
        return false;
    }
    viewer->window_offset = offset;
    viewer->window_length = got;
    return true;
}

static bool viewer_ensure_byte(Viewer *viewer, uint64_t offset)
{
    if (offset >= viewer->file_size) {
        return false;
    }
    if (offset >= viewer->window_offset &&
        offset < viewer->window_offset + viewer->window_length) {
        return true;
    }
    if (offset >= viewer->window_offset + viewer->window_length) {
        return viewer_load_window(viewer, offset);
    }

    uint64_t start = 0;
    if (offset + 1u > VIEWER_WINDOW_BYTES) {
        start = offset + 1u - VIEWER_WINDOW_BYTES;
    }
    return viewer_load_window(viewer, start);
}

static int viewer_byte_at(Viewer *viewer, uint64_t offset)
{
    if (viewer->editing && viewer->edit_buf != NULL) {
        if (offset >= viewer->edit_len) {
            return -1;
        }
        return (unsigned char)viewer->edit_buf[offset];
    }
    if (offset >= viewer->file_size) {
        return -1;
    }
    if (!viewer_ensure_byte(viewer, offset)) {
        return -1;
    }
    return (unsigned char)viewer->window[offset - viewer->window_offset];
}

static uint64_t viewer_next_line_start(Viewer *viewer, uint64_t offset)
{
    while (offset < viewer->file_size) {
        int byte = viewer_byte_at(viewer, offset++);
        if (byte < 0) {
            return viewer->file_size;
        }
        if (byte == '\n') {
            return offset;
        }
    }
    return viewer->file_size;
}

static uint64_t viewer_previous_line_start(Viewer *viewer, uint64_t offset)
{
    if (offset == 0) {
        return 0;
    }

    uint64_t cursor = offset - 1u;
    int b = viewer_byte_at(viewer, cursor);
    if (b < 0) {
        return 0;
    }
    if (b == '\n') {
        --cursor;
    }
    while (cursor > 0) {
        int prev = viewer_byte_at(viewer, cursor - 1u);
        if (prev < 0 || prev == '\n') {
            return cursor;
        }
        --cursor;
    }
    return 0;
}

/* End offset of the line that starts at line_start (points past '\n', or EOF). */
static uint64_t viewer_line_end(Viewer *viewer, uint64_t line_start)
{
    uint64_t offset = line_start;
    while (offset < viewer->file_size) {
        int byte = viewer_byte_at(viewer, offset);
        if (byte < 0) {
            return viewer->file_size;
        }
        ++offset;
        if (byte == '\n') {
            return offset;
        }
    }
    return viewer->file_size;
}

/* Content end: line_end with trailing CR/LF stripped. */
static uint64_t viewer_content_end(Viewer *viewer, uint64_t line_start, uint64_t line_end)
{
    uint64_t end = line_end;
    if (end > line_start && viewer_byte_at(viewer, end - 1u) == '\n') {
        --end;
        if (end > line_start && viewer_byte_at(viewer, end - 1u) == '\r') {
            --end;
        }
    }
    return end;
}

/* Offset of the last drawable line. If the file ends with '\n' there is a
 * final empty line at EOF; otherwise the last content line is the end. */
static uint64_t viewer_last_line_start(Viewer *viewer)
{
    uint64_t offset = viewer->file_size;
    if (offset > 0 && viewer_byte_at(viewer, offset - 1u) != '\n') {
        offset = viewer_previous_line_start(viewer, offset);
    }
    return offset;
}

static bool viewer_detect_crlf(Viewer *viewer)
{
    for (uint64_t offset = 0; offset < viewer->file_size && offset < 4096u; ++offset) {
        int byte = viewer_byte_at(viewer, offset);
        if (byte == '\n') {
            return offset > 0 && viewer_byte_at(viewer, offset - 1u) == '\r';
        }
        if (byte < 0) {
            break;
        }
    }
    return false;
}

static uint64_t viewer_last_screen_top(Viewer *viewer, int rows)
{
    int limit = viewer->wrap ? 1 : viewer_content_rows(rows);

    /* Start from the last drawable line and walk back so it lands on the
     * bottom row of the screen. */
    uint64_t offset = viewer_last_line_start(viewer);
    for (int step = 1; step < limit && offset > 0; ++step) {
        uint64_t prev = viewer_previous_line_start(viewer, offset);
        if (prev == offset) {
            break;
        }
        offset = prev;
    }
    return offset;
}

static void viewer_clamp_top(Viewer *viewer, int rows)
{
    uint64_t max_top = viewer_last_screen_top(viewer, rows);
    if (viewer->top_offset > max_top) {
        viewer->top_offset = max_top;
    }
}

/* Byte offset of the start of the last visible line on the current screen.
 * FAR Manager bases the viewer percentage on this position, so the indicator
 * tracks how far through the file the visible content has reached. */
static uint64_t viewer_screen_bottom(Viewer *viewer, int rows)
{
    int limit = viewer_content_rows(rows);
    uint64_t offset = viewer->top_offset;
    for (int step = 1; step < limit; ++step) {
        if (offset >= viewer->file_size) {
            break;
        }
        uint64_t next = viewer_next_line_start(viewer, offset);
        if (next <= offset) {
            break;
        }
        offset = next;
    }
    return offset;
}

static uint32_t viewer_next_codepoint(Viewer *viewer, uint64_t *offset, bool *end_of_line)
{
    *end_of_line = false;
    if (*offset >= viewer->file_size) {
        *end_of_line = true;
        return 0;
    }

    int first = viewer_byte_at(viewer, *offset);
    if (first < 0) {
        *end_of_line = true;
        return 0;
    }
    if (first == '\n') {
        ++(*offset);
        *end_of_line = true;
        return 0;
    }
    if (first == '\r') {
        uint64_t next = *offset + 1u;
        *offset = (next < viewer->file_size && viewer_byte_at(viewer, next) == '\n') ? next + 1u
                                                                                    : next;
        *end_of_line = true;
        return 0;
    }

    char bytes[5] = {(char)first, 0, 0, 0, 0};
    size_t length = 1;
    if ((first & 0xe0) == 0xc0) {
        length = 2;
    } else if ((first & 0xf0) == 0xe0) {
        length = 3;
    } else if ((first & 0xf8) == 0xf0) {
        length = 4;
    }
    for (size_t index = 1; index < length; ++index) {
        int byte = viewer_byte_at(viewer, *offset + index);
        if (byte < 0 || (byte & 0xc0) != 0x80) {
            length = 1;
            break;
        }
        bytes[index] = (char)byte;
    }

    const char *cursor = bytes;
    uint32_t codepoint = utf8_decode(&cursor);
    *offset += (uint64_t)(cursor - bytes);
    return codepoint;
}

static size_t viewer_line_display_width(Viewer *viewer, uint64_t line_start)
{
    uint64_t offset = line_start;
    size_t width = 0;
    for (;;) {
        bool end_of_line = false;
        uint32_t codepoint = viewer_next_codepoint(viewer, &offset, &end_of_line);
        if (end_of_line) {
            break;
        }
        if (codepoint == '\t') {
            width = (width + 8u) / 8u * 8u;
            continue;
        }
        if (codepoint < 32u || codepoint == 127u) {
            codepoint = '.';
        }
        int char_width = unicode_width(codepoint);
        width += char_width > 0 ? (size_t)char_width : 1u;
    }
    return width;
}

static void draw_viewer_line_from_offset(Screen *screen,
                                         int row,
                                         int columns,
                                         Viewer *viewer,
                                         uint64_t line_start,
                                         size_t left_column)
{
    screen_fill_rect(screen, 0, row, columns, 1, ' ', STYLE_PANEL);
    if (columns <= 0) {
        return;
    }

    uint64_t offset = line_start;
    size_t visual_column = 0;
    int x = 0;

    while (x < columns) {
        bool end_of_line = false;
        uint32_t codepoint = viewer_next_codepoint(viewer, &offset, &end_of_line);
        if (end_of_line) {
            break;
        }

        if (codepoint == '\t') {
            size_t tab_stop = (visual_column + 8u) / 8u * 8u;
            while (visual_column < tab_stop && x < columns) {
                if (visual_column >= left_column) {
                    screen_put_codepoint(screen, x++, row, ' ', STYLE_PANEL);
                }
                ++visual_column;
            }
            continue;
        }

        if (codepoint < 32u || codepoint == 127u) {
            codepoint = '.';
        }

        int width = unicode_width(codepoint);
        if (width <= 0) {
            width = 1;
        }
        if (visual_column < left_column) {
            visual_column += (size_t)width;
            continue;
        }
        if (x + width > columns) {
            break;
        }
        screen_put_codepoint(screen, x, row, codepoint, STYLE_PANEL);
        x += width;
        visual_column += (size_t)width;
    }
}

static size_t buffer_display_width(const char *text, size_t length)
{
    size_t width = 0;
    size_t index = 0;
    while (index < length) {
        if (text[index] == '\t') {
            width = (width + 8u) / 8u * 8u;
            ++index;
            continue;
        }
        const char *previous = text + index;
        const char *cursor = previous;
        uint32_t codepoint = utf8_decode(&cursor);
        size_t step = (size_t)(cursor - previous);
        if (step == 0) {
            codepoint = (unsigned char)text[index];
            step = 1;
        }
        if (codepoint < 32u || codepoint == 127u) {
            codepoint = '.';
        }
        int char_width = unicode_width(codepoint);
        width += char_width > 0 ? (size_t)char_width : 1u;
        index += step;
    }
    return width;
}

static void draw_viewer_line_from_buffer(Screen *screen,
                                         int row,
                                         int columns,
                                         const char *text,
                                         size_t length,
                                         size_t left_column)
{
    screen_fill_rect(screen, 0, row, columns, 1, ' ', STYLE_PANEL);
    if (columns <= 0) {
        return;
    }

    size_t index = 0;
    size_t visual_column = 0;
    int x = 0;

    while (index < length && x < columns) {
        if (text[index] == '\t') {
            size_t tab_stop = (visual_column + 8u) / 8u * 8u;
            while (visual_column < tab_stop && x < columns) {
                if (visual_column >= left_column) {
                    screen_put_codepoint(screen, x++, row, ' ', STYLE_PANEL);
                }
                ++visual_column;
            }
            ++index;
            continue;
        }

        const char *previous = text + index;
        const char *cursor = previous;
        uint32_t codepoint = utf8_decode(&cursor);
        size_t step = (size_t)(cursor - previous);
        if (step == 0) {
            codepoint = (unsigned char)text[index];
            step = 1;
        }
        if (codepoint < 32u || codepoint == 127u) {
            codepoint = '.';
        }

        int width = unicode_width(codepoint);
        if (width <= 0) {
            width = 1;
        }
        if (visual_column < left_column) {
            visual_column += (size_t)width;
            index += step;
            continue;
        }
        if (x + width > columns) {
            break;
        }
        screen_put_codepoint(screen, x, row, codepoint, STYLE_PANEL);
        x += width;
        visual_column += (size_t)width;
        index += step;
    }
}

static int viewer_percent(Viewer *viewer, int rows)
{
    if (viewer->file_size == 0) {
        return 100;
    }
    uint64_t bottom = viewer_screen_bottom(viewer, rows);
    if (bottom >= viewer->file_size) {
        return 100;
    }
    return (int)((bottom * 100u) / viewer->file_size);
}

static size_t line_visual_column(const char *text, size_t length, size_t byte_index);

static void draw_viewer_status(Screen *screen, Viewer *viewer, int columns, int rows)
{
    char clock[8];
    format_clock(clock, sizeof(clock));

    char percent_text[8];
    snprintf(percent_text, sizeof(percent_text), "%d%%", viewer_percent(viewer, rows));

    char status[128];
    if (viewer->editing) {
        size_t cursor_col = viewer->line_loaded
                              ? line_visual_column(viewer->line, viewer->line_length,
                                                   viewer->cursor_byte) + 1u
                              : 1u;
        snprintf(status,
                 sizeof(status),
                 "│%s│%-9" PRIu64 "│Col %-3zu│%-4s│%s",
                 viewer->overwrite ? "Ovr" : "Ins",
                 viewer->file_size,
                 cursor_col,
                 percent_text,
                 clock);
    } else {
        snprintf(status,
                 sizeof(status),
                 "│t│ANSI │%-9" PRIu64 "│Col %-3zu│%-4s│%s",
                 viewer->file_size,
                 viewer->wrap ? 1u : viewer->left_column + 1u,
                 percent_text,
                 clock);
    }

    int status_width = utf8_width(status);
    if (status_width > columns) {
        status_width = columns;
    }
    int path_width = columns - status_width;

    screen_fill_rect(screen, 0, 0, columns, 1, ' ', STYLE_SELECTED);
    if (path_width > 0) {
        const char *path = viewer->path;
        int path_text_width = utf8_width(path);
        if (path_text_width > path_width) {
            path = utf8_skip_columns(path, path_text_width - path_width);
        }
        screen_draw_text(screen, 0, 0, path, path_width, STYLE_SELECTED);
    }
    if (status_width > 0) {
        screen_draw_text(screen, columns - status_width, 0, status, status_width, STYLE_SELECTED);
    }

    if (viewer->status[0] != '\0' && rows > 2) {
        screen_fit_text(screen, 0, rows - 2, viewer->status, columns, STYLE_SELECTED);
    }
}

static void viewer_draw_key_bar(Screen *screen, const Viewer *viewer, int row, int columns)
{
    if (viewer->editing) {
        const KeyBarItem items[] = {
            {"1", "Help", false},
            {"2", "Save", true},
            {"3", "View", false},
            {"4", "Edit", false},
            {"5", "", false},
            {"6", "", false},
            {"7", "", false},
            {"8", "", false},
            {"9", "", false},
            {"10", "Quit", true}
        };
        draw_key_bar(screen, row, columns, items, (int)(sizeof(items) / sizeof(items[0])));
        return;
    }

    const KeyBarItem items[] = {
        {"1", "Help", false},
        {"2", viewer->wrap ? "UnWrap" : "Wrap", true},
        {"3", "View", false},
        {"4", "Edit", true},
        {"5", "", false},
        {"6", "", false},
        {"7", "", false},
        {"8", "", false},
        {"9", "", false},
        {"10", "Quit", true}
    };
    draw_key_bar(screen, row, columns, items, (int)(sizeof(items) / sizeof(items[0])));
}

static size_t line_utf8_prev(const char *text, size_t length, size_t index)
{
    if (index == 0 || index > length) {
        return 0;
    }
    size_t cursor = index - 1u;
    while (cursor > 0 && ((unsigned char)text[cursor] & 0xc0u) == 0x80u) {
        --cursor;
    }
    return cursor;
}

static size_t line_utf8_next(const char *text, size_t length, size_t index)
{
    if (index >= length) {
        return length;
    }
    const char *cursor = text + index;
    (void)utf8_decode(&cursor);
    size_t next = (size_t)(cursor - text);
    return next > length ? length : next;
}

static size_t line_visual_column(const char *text, size_t length, size_t byte_index)
{
    size_t width = 0;
    size_t index = 0;
    while (index < byte_index && index < length) {
        if (text[index] == '\t') {
            width = (width + 8u) / 8u * 8u;
            ++index;
            continue;
        }
        const char *cursor = text + index;
        uint32_t codepoint = utf8_decode(&cursor);
        size_t step = (size_t)(cursor - (text + index));
        if (step == 0) {
            step = 1;
        }
        if (codepoint < 32u || codepoint == 127u) {
            codepoint = '.';
        }
        int char_width = unicode_width(codepoint);
        width += char_width > 0 ? (size_t)char_width : 1u;
        index += step;
    }
    return width;
}

/* Find the byte offset in text whose visual column is closest to target_col.
 * Used to preserve the cursor column when navigating between lines. */
static size_t line_visual_to_byte(const char *text, size_t length, size_t target_col)
{
    size_t width = 0;
    size_t index = 0;
    while (index < length && width < target_col) {
        if (text[index] == '\t') {
            size_t next_tab = (width + 8u) / 8u * 8u;
            if (next_tab > target_col) {
                break;
            }
            width = next_tab;
            ++index;
            continue;
        }
        const char *previous = text + index;
        const char *cursor = previous;
        uint32_t codepoint = utf8_decode(&cursor);
        size_t step = (size_t)(cursor - previous);
        if (step == 0) {
            step = 1;
        }
        if (codepoint < 32u || codepoint == 127u) {
            codepoint = '.';
        }
        int char_width = unicode_width(codepoint);
        size_t advance = char_width > 0 ? (size_t)char_width : 1u;
        if (width + advance > target_col) {
            break;
        }
        width += advance;
        index += step;
    }
    return index;
}

static bool viewer_load_line_at(Viewer *viewer, uint64_t line_start)
{
    uint64_t line_end = viewer_line_end(viewer, line_start);
    uint64_t content_end = viewer_content_end(viewer, line_start, line_end);
    uint64_t content_length = content_end - line_start;

    viewer->line_start = line_start;
    viewer->line_end = line_end;
    viewer->line_readonly = content_length >= EDIT_LINE_BYTES;
    viewer->cursor_byte = 0;
    viewer->dirty = false;
    viewer->line_loaded = true;

    size_t copy_length =
        content_length < EDIT_LINE_BYTES ? (size_t)content_length : EDIT_LINE_BYTES - 1u;
    for (size_t index = 0; index < copy_length; ++index) {
        int byte = viewer_byte_at(viewer, line_start + index);
        if (byte < 0) {
            viewer->line_length = index;
            return false;
        }
        viewer->line[index] = (char)byte;
    }
    viewer->line_length = copy_length;
    viewer_set_status(viewer, viewer->line_readonly ? "Line too long to edit" : "");
    return true;
}

/* Save the current cursor's visual column as the preferred column.
 * Called after horizontal moves and typing so vertical navigation can
 * preserve it across lines of different length (FAR Manager behaviour). */
static void viewer_sync_preferred_col(Viewer *viewer)
{
    viewer->preferred_col =
        line_visual_column(viewer->line, viewer->line_length, viewer->cursor_byte);
}

/* Adjust top_offset and left_column so the cursor is visible on screen. */
static void viewer_ensure_cursor_visible(Viewer *viewer, int columns, int rows)
{
    /* --- Vertical --- */
    if (viewer->line_start < viewer->top_offset) {
        viewer->top_offset = viewer->line_start;
    } else {
        int limit = viewer_content_rows(rows);
        uint64_t probe = viewer->top_offset;
        bool visible = false;
        for (int seen = 0; seen < limit; ++seen) {
            if (probe == viewer->line_start) {
                visible = true;
                break;
            }
            if (probe >= viewer->file_size) {
                break;
            }
            uint64_t step = viewer_next_line_start(viewer, probe);
            if (step <= probe) {
                break;
            }
            probe = step;
        }
        if (!visible) {
            /* Cursor fell below the visible region: scroll it to the bottom row. */
            if (viewer->line_start == viewer->file_size) {
                viewer->top_offset = viewer_last_screen_top(viewer, rows);
            } else {
                viewer->top_offset = viewer->line_start;
                for (int seen = 1; seen < limit; ++seen) {
                    uint64_t prev = viewer_previous_line_start(viewer, viewer->top_offset);
                    if (prev == viewer->top_offset) {
                        break;
                    }
                    viewer->top_offset = prev;
                }
            }
        }
    }
    viewer_clamp_top(viewer, rows);

    /* --- Horizontal (non-wrap only) --- */
    if (!viewer->wrap) {
        size_t visual =
            line_visual_column(viewer->line, viewer->line_length, viewer->cursor_byte);
        if (visual < viewer->left_column) {
            viewer->left_column = visual;
        } else if (visual >= viewer->left_column + (size_t)columns) {
            viewer->left_column = visual - (size_t)columns + 1u;
        }
    }
}

/* Move the cursor to a new line, preserving the preferred column.
 * Shared by viewer and editor navigation. */
static void viewer_goto_line(Viewer *viewer, uint64_t line_start, int columns, int rows)
{
    if (viewer->editing && viewer->dirty && !viewer_commit_line(viewer)) {
        return;
    }
    if (line_start > viewer->file_size) {
        line_start = viewer->file_size;
    }
    (void)viewer_load_line_at(viewer, line_start);
    viewer->cursor_byte =
        line_visual_to_byte(viewer->line, viewer->line_length, viewer->preferred_col);
    viewer_ensure_cursor_visible(viewer, columns, rows);
}

/* Page up/down: scroll the viewport by one screen and move the cursor
 * to the new top (page up) or bottom (page down) line. */
/* Page up/down in the editor: scroll the viewport by one screen and move
 * the cursor to the same screen row it occupied before, preserving its
 * column (FAR Manager behaviour). */
static void viewer_page_vertical(Viewer *viewer, bool down, int columns, int rows)
{
    int limit = viewer_content_rows(rows);

    /* Remember how many lines the cursor sits below the viewport top. */
    int screen_row = 0;
    for (uint64_t probe = viewer->top_offset; probe < viewer->line_start; ++screen_row) {
        uint64_t next = viewer_next_line_start(viewer, probe);
        if (next <= probe) {
            break;
        }
        probe = next;
    }

    /* Scroll the viewport by one page. */
    uint64_t new_top = viewer->top_offset;
    for (int step = 0; step < limit; ++step) {
        uint64_t adj = down ? viewer_next_line_start(viewer, new_top)
                            : viewer_previous_line_start(viewer, new_top);
        if (adj == new_top) {
            break;
        }
        new_top = adj;
    }
    viewer->top_offset = new_top;

    /* Place the cursor at the same screen row in the scrolled viewport. */
    uint64_t target = new_top;
    for (int step = 0; step < screen_row; ++step) {
        uint64_t next = viewer_next_line_start(viewer, target);
        if (next <= target) {
            break;
        }
        target = next;
    }

    if (viewer->editing && viewer->dirty && !viewer_commit_line(viewer)) {
        return;
    }
    uint64_t last_line = viewer_last_line_start(viewer);
    if (target > last_line) {
        target = last_line;
    }
    (void)viewer_load_line_at(viewer, target);
    viewer->cursor_byte =
        line_visual_to_byte(viewer->line, viewer->line_length, viewer->preferred_col);
    viewer_clamp_top(viewer, rows);
    viewer_ensure_cursor_visible(viewer, columns, rows);
}

/* Viewer-mode navigation: scroll the viewport, no cursor. */
static void viewer_scroll(Viewer *viewer, Key key, int rows)
{
    size_t content_rows = (size_t)viewer_content_rows(rows);
    uint64_t max_top = viewer_last_screen_top(viewer, rows);

    switch (key) {
        case KEY_UP:
            viewer->top_offset = viewer_previous_line_start(viewer, viewer->top_offset);
            break;
        case KEY_DOWN:
            if (viewer->top_offset < max_top) {
                uint64_t next = viewer_next_line_start(viewer, viewer->top_offset);
                if (next > viewer->top_offset) {
                    viewer->top_offset = next;
                }
            }
            break;
        case KEY_LEFT:
            if (!viewer->wrap && viewer->left_column > 0) {
                --viewer->left_column;
            }
            break;
        case KEY_RIGHT:
            if (!viewer->wrap) {
                ++viewer->left_column;
            }
            break;
        case KEY_PAGE_UP:
            for (size_t index = 0; index < content_rows; ++index) {
                uint64_t previous = viewer_previous_line_start(viewer, viewer->top_offset);
                if (previous == viewer->top_offset) {
                    break;
                }
                viewer->top_offset = previous;
            }
            break;
        case KEY_PAGE_DOWN:
            for (size_t index = 0; index < content_rows; ++index) {
                if (viewer->top_offset >= max_top) {
                    break;
                }
                uint64_t next = viewer_next_line_start(viewer, viewer->top_offset);
                if (next <= viewer->top_offset) {
                    break;
                }
                viewer->top_offset = next;
            }
            break;
        case KEY_HOME:
            viewer->top_offset = 0;
            viewer->left_column = 0;
            break;
        case KEY_END:
            viewer->top_offset = max_top;
            break;
        default:
            break;
    }
    viewer_clamp_top(viewer, rows);
}

static bool viewer_build_temp_path(const Viewer *viewer, char *temp_path, size_t capacity)
{
    char directory[PATH_MAX];
    snprintf(directory, sizeof(directory), "%s", viewer->path);

    char *base = (char *)path_base_name(directory);
    if (base != directory && base > directory) {
        base[-1] = '\0';
    } else {
        directory[0] = '\0';
    }

    char temp_name[96];
    int written = snprintf(temp_name, sizeof(temp_name), "%s.$$$", path_base_name(viewer->path));
    if (written < 0 || (size_t)written >= sizeof(temp_name)) {
        return false;
    }
    if (directory[0] == '\0') {
        written = snprintf(temp_path, capacity, "%s", temp_name);
        return written >= 0 && (size_t)written < capacity;
    }
    return path_join(temp_path, capacity, directory, temp_name);
}

/* Replace bytes [start, end) in edit_buf with new data. Grows the buffer
 * as needed and updates edit_len / file_size. Editor-only. */
static bool edit_buf_replace(Viewer *viewer,
                             size_t start, size_t end,
                             const char *data, size_t length)
{
    size_t tail = viewer->edit_len - end;
    size_t new_len = start + length + tail;

    if (new_len > viewer->edit_cap) {
        size_t new_cap = viewer->edit_cap > 0 ? viewer->edit_cap : 256u;
        while (new_cap < new_len) {
            new_cap *= 2u;
        }
        char *grown = realloc(viewer->edit_buf, new_cap);
        if (grown == NULL) {
            return false;
        }
        viewer->edit_buf = grown;
        viewer->edit_cap = new_cap;
    }

    memmove(viewer->edit_buf + start + length,
            viewer->edit_buf + end,
            tail);
    if (length > 0) {
        memcpy(viewer->edit_buf + start, data, length);
    }
    viewer->edit_len = new_len;
    viewer->file_size = (uint64_t)new_len;
    return true;
}

/* Sync the dirty line buffer into edit_buf (in-memory, no disk I/O). */
bool viewer_commit_line(Viewer *viewer)
{
    if (!viewer->editing || !viewer->dirty) {
        return true;
    }
    if (viewer->line_readonly) {
        viewer_set_status(viewer, "Line too long to edit");
        return false;
    }

    uint64_t content_end = viewer_content_end(viewer, viewer->line_start, viewer->line_end);
    uint64_t term_length = viewer->line_end - content_end;

    char payload[EDIT_LINE_BYTES + 4u];
    memcpy(payload, viewer->line, viewer->line_length);
    size_t payload_length = viewer->line_length;
    for (uint64_t index = 0; index < term_length; ++index) {
        int byte = viewer_byte_at(viewer, content_end + index);
        if (byte < 0) {
            viewer_set_status(viewer, "Cannot read line ending");
            return false;
        }
        payload[payload_length++] = (char)byte;
    }

    if (!edit_buf_replace(viewer,
                          (size_t)viewer->line_start,
                          (size_t)viewer->line_end,
                          payload, payload_length)) {
        viewer_set_status(viewer, "Out of memory");
        return false;
    }

    viewer->line_end = viewer->line_start + (uint64_t)payload_length;
    viewer->dirty = false;
    viewer->file_dirty = true;
    viewer_set_status(viewer, "");
    return true;
}

void viewer_drop_line(Viewer *viewer)
{
    if (!viewer->editing) {
        return;
    }
    viewer->dirty = false;
    (void)viewer_load_line_at(viewer, viewer->line_start);
}

static bool viewer_can_edit(const Viewer *viewer)
{
    return viewer->editing && viewer->line_loaded && !viewer->line_readonly;
}

static bool viewer_insert_bytes(Viewer *viewer, const char *bytes, size_t count)
{
    if (!viewer_can_edit(viewer) || count == 0) {
        return false;
    }
    if (viewer->overwrite && viewer->cursor_byte < viewer->line_length) {
        size_t replace = line_utf8_next(viewer->line, viewer->line_length, viewer->cursor_byte) -
                         viewer->cursor_byte;
        if (viewer->line_length - replace + count >= EDIT_LINE_BYTES) {
            viewer_set_status(viewer, "Line too long to edit");
            return false;
        }
        memmove(viewer->line + viewer->cursor_byte + count,
                viewer->line + viewer->cursor_byte + replace,
                viewer->line_length - viewer->cursor_byte - replace);
        viewer->line_length = viewer->line_length - replace + count;
    } else {
        if (viewer->line_length + count >= EDIT_LINE_BYTES) {
            viewer_set_status(viewer, "Line too long to edit");
            return false;
        }
        memmove(viewer->line + viewer->cursor_byte + count,
                viewer->line + viewer->cursor_byte,
                viewer->line_length - viewer->cursor_byte);
        viewer->line_length += count;
    }
    memcpy(viewer->line + viewer->cursor_byte, bytes, count);
    viewer->cursor_byte += count;
    viewer->dirty = true;
    viewer_set_status(viewer, "");
    return true;
}

static void viewer_delete_backward(Viewer *viewer)
{
    if (!viewer_can_edit(viewer) || viewer->cursor_byte == 0) {
        return;
    }
    size_t previous = line_utf8_prev(viewer->line, viewer->line_length, viewer->cursor_byte);
    size_t remove = viewer->cursor_byte - previous;
    memmove(viewer->line + previous,
            viewer->line + viewer->cursor_byte,
            viewer->line_length - viewer->cursor_byte);
    viewer->line_length -= remove;
    viewer->cursor_byte = previous;
    viewer->dirty = true;
}

static void viewer_delete_forward(Viewer *viewer)
{
    if (!viewer_can_edit(viewer) || viewer->cursor_byte >= viewer->line_length) {
        return;
    }
    size_t next = line_utf8_next(viewer->line, viewer->line_length, viewer->cursor_byte);
    size_t remove = next - viewer->cursor_byte;
    memmove(viewer->line + viewer->cursor_byte,
            viewer->line + next,
            viewer->line_length - next);
    viewer->line_length -= remove;
    viewer->dirty = true;
}

/* Replace the whole span with left + newline + right + original terminator. */
static bool viewer_split_line(Viewer *viewer, int rows)
{
    if (!viewer_can_edit(viewer)) {
        return false;
    }

    size_t split_at = viewer->cursor_byte;
    size_t right_length = viewer->line_length - split_at;
    uint64_t content_end = viewer_content_end(viewer, viewer->line_start, viewer->line_end);
    uint64_t term_length = viewer->line_end - content_end;

    char newline[2];
    size_t newline_length = 0;
    if (viewer->crlf) {
        newline[newline_length++] = '\r';
    }
    newline[newline_length++] = '\n';

    char payload[EDIT_LINE_BYTES + 8u];
    size_t payload_length = 0;
    memcpy(payload + payload_length, viewer->line, split_at);
    payload_length += split_at;
    memcpy(payload + payload_length, newline, newline_length);
    payload_length += newline_length;
    memcpy(payload + payload_length, viewer->line + split_at, right_length);
    payload_length += right_length;
    for (uint64_t index = 0; index < term_length; ++index) {
        int byte = viewer_byte_at(viewer, content_end + index);
        if (byte < 0) {
            return false;
        }
        payload[payload_length++] = (char)byte;
    }

    uint64_t right_start = viewer->line_start + split_at + newline_length;

    if (!edit_buf_replace(viewer,
                          (size_t)viewer->line_start,
                          (size_t)viewer->line_end,
                          payload, payload_length)) {
        viewer_set_status(viewer, "Out of memory");
        return false;
    }

    viewer->file_dirty = true;
    viewer->dirty = false;
    (void)viewer_load_line_at(viewer, right_start);
    viewer->cursor_byte = 0;
    if (viewer->top_offset > right_start) {
        viewer->top_offset = right_start;
    }
    viewer_clamp_top(viewer, rows);
    return true;
}

static bool viewer_join_previous_line(Viewer *viewer, int rows)
{
    if (!viewer_can_edit(viewer) || viewer->line_start == 0) {
        return false;
    }
    if (viewer->dirty && !viewer_commit_line(viewer)) {
        return false;
    }

    uint64_t previous_start = viewer_previous_line_start(viewer, viewer->line_start);
    uint64_t previous_end = viewer_line_end(viewer, previous_start);
    uint64_t previous_content = viewer_content_end(viewer, previous_start, previous_end);
    size_t previous_length = (size_t)(previous_content - previous_start);
    size_t current_length = viewer->line_length;
    uint64_t current_end = viewer->line_end;
    uint64_t current_content = viewer_content_end(viewer, viewer->line_start, current_end);
    uint64_t term_length = current_end - current_content;

    if (previous_length + current_length >= EDIT_LINE_BYTES) {
        viewer_set_status(viewer, "Joined line too long");
        return false;
    }

    char payload[EDIT_LINE_BYTES + 4u];
    size_t payload_length = 0;
    for (size_t index = 0; index < previous_length; ++index) {
        int byte = viewer_byte_at(viewer, previous_start + index);
        if (byte < 0) {
            return false;
        }
        payload[payload_length++] = (char)byte;
    }
    memcpy(payload + payload_length, viewer->line, current_length);
    payload_length += current_length;
    for (uint64_t index = 0; index < term_length; ++index) {
        int byte = viewer_byte_at(viewer, current_content + index);
        if (byte < 0) {
            return false;
        }
        payload[payload_length++] = (char)byte;
    }

    size_t cursor = previous_length;

    if (!edit_buf_replace(viewer,
                          (size_t)previous_start,
                          (size_t)current_end,
                          payload, payload_length)) {
        viewer_set_status(viewer, "Out of memory");
        return false;
    }

    viewer->file_dirty = true;
    viewer->dirty = false;
    if (viewer->top_offset > previous_start) {
        viewer->top_offset = previous_start;
    }
    viewer_clamp_top(viewer, rows);
    (void)viewer_load_line_at(viewer, previous_start);
    viewer->cursor_byte = cursor;
    return true;
}

void viewer_close(Viewer *viewer)
{
    bool wrap = viewer->wrap;
    free(viewer->edit_buf);
    if (viewer->file != NULL) {
        fclose(viewer->file);
    }
    memset(viewer, 0, sizeof(*viewer));
    viewer->wrap = wrap;
}

/* Write the in-memory edit buffer to disk. */
bool viewer_save(Viewer *viewer)
{
    if (!viewer->editing || !viewer->file_dirty) {
        return true;
    }

    char temp_path[PATH_MAX];
    if (!viewer_build_temp_path(viewer, temp_path, sizeof(temp_path))) {
        viewer_set_status(viewer, "Cannot make temp path");
        return false;
    }

    FILE *output = fopen_utf8(temp_path, "wb");
    if (output == NULL) {
        viewer_set_status(viewer, strerror(errno));
        return false;
    }

    bool success = true;
    if (viewer->edit_len > 0 &&
        fwrite(viewer->edit_buf, 1, viewer->edit_len, output) != viewer->edit_len) {
        success = false;
    }
    if (fclose(output) != 0) {
        success = false;
    }

    if (success) {
        success = file_replace(temp_path, viewer->path);
    }
    if (!success) {
        file_remove(temp_path);
        viewer_set_status(viewer, "Cannot save file");
        return false;
    }

    viewer->file_dirty = false;
    viewer_set_status(viewer, "");
    return true;
}

/* Load the entire file into edit_buf and close the file handle.
 * After this, editor mode works purely from memory. */
static bool viewer_load_edit_buf(Viewer *viewer)
{
    size_t alloc_size = viewer->file_size > 0 ? (size_t)viewer->file_size : 1u;
    viewer->edit_buf = malloc(alloc_size);
    if (viewer->edit_buf == NULL) {
        return false;
    }
    viewer->edit_cap = alloc_size;
    viewer->edit_len = (size_t)viewer->file_size;

    if (viewer->file_size > 0 && viewer->file != NULL) {
        if (!file_seek(viewer->file, 0)) {
            free(viewer->edit_buf);
            viewer->edit_buf = NULL;
            return false;
        }
        size_t want = (size_t)viewer->file_size;
        if (fread(viewer->edit_buf, 1, want, viewer->file) != want) {
            free(viewer->edit_buf);
            viewer->edit_buf = NULL;
            return false;
        }
    }

    if (viewer->file != NULL) {
        fclose(viewer->file);
        viewer->file = NULL;
    }
    viewer->window_length = 0;
    return true;
}

bool viewer_open(Viewer *viewer, const char *path, bool editing)
{
    uint64_t size = 0;
    if (!file_size_of(path, &size)) {
        return false;
    }

    FILE *file = fopen_utf8(path, "rb");
    if (file == NULL) {
        return false;
    }

    bool wrap = viewer->wrap;
    viewer_close(viewer);
    viewer->wrap = wrap;
    viewer->file = file;
    viewer->file_size = size;
    viewer->open = true;
    viewer->editing = editing;
    snprintf(viewer->path, sizeof(viewer->path), "%s", path);

    if (editing) {
        if (!viewer_load_edit_buf(viewer)) {
            viewer_close(viewer);
            return false;
        }
    } else {
        viewer->window_offset = 0;
        if (!viewer_load_window(viewer, 0)) {
            viewer_close(viewer);
            return false;
        }
    }

    viewer->top_offset = 0;
    viewer->left_column = 0;
    viewer->preferred_col = 0;
    viewer->crlf = viewer_detect_crlf(viewer);
    if (editing) {
        (void)viewer_load_line_at(viewer, 0);
    }
    return true;
}

bool viewer_draw(Viewer *viewer, Terminal *terminal, Screen *screen, Scratch *scratch)
{
    scratch_reset(scratch);

    int columns = 0;
    int rows = 0;
    terminal_get_size(terminal, &columns, &rows);
    if (screen->width != columns || screen->height != rows) {
        if (!screen_resize(screen, columns, rows)) {
            return false;
        }
    }
    if (columns < MIN_COLUMNS || rows < MIN_ROWS) {
        screen_clear(screen, ' ', (uint8_t)STYLE_PANEL.foreground, (uint8_t)STYLE_PANEL.background);
        screen_fit_text(screen, 0, 0, "Terminal too small", columns, STYLE_PANEL);
        terminal_set_cursor(terminal, 0, 0, false);
        return terminal_present(terminal, screen, scratch);
    }

    screen_clear(screen, ' ', (uint8_t)STYLE_PANEL.foreground, (uint8_t)STYLE_PANEL.background);
    draw_viewer_status(screen, viewer, columns, rows);

    int content_rows = viewer_content_rows(rows);
    uint64_t line_offset = viewer->top_offset;
    int cursor_x = 0;
    int cursor_y = 1;
    bool cursor_visible = viewer->editing;

    for (int row = 1; row <= content_rows && line_offset <= viewer->file_size; ) {
        if (line_offset == viewer->file_size && viewer->file_size > 0) {
            break;
        }
        uint64_t this_line = line_offset;
        uint64_t next_line = viewer_next_line_start(viewer, this_line);

        if (!viewer->wrap) {
            if (viewer->editing && viewer->line_loaded && this_line == viewer->line_start) {
                draw_viewer_line_from_buffer(screen, row, columns,
                                             viewer->line, viewer->line_length,
                                             viewer->left_column);
            } else {
                draw_viewer_line_from_offset(screen, row, columns, viewer, this_line,
                                             viewer->left_column);
            }
            if (viewer->editing && viewer->line_loaded && this_line == viewer->line_start) {
                size_t visual =
                    line_visual_column(viewer->line, viewer->line_length, viewer->cursor_byte);
                if (visual >= viewer->left_column) {
                    cursor_x = (int)(visual - viewer->left_column);
                    cursor_y = row;
                }
            }
            ++row;
        } else {
            bool editing_this = viewer->editing && viewer->line_loaded &&
                                this_line == viewer->line_start;
            size_t width = editing_this
                             ? buffer_display_width(viewer->line, viewer->line_length)
                             : viewer_line_display_width(viewer, this_line);
            size_t offset = 0;
            do {
                if (editing_this) {
                    draw_viewer_line_from_buffer(screen, row, columns,
                                                 viewer->line, viewer->line_length, offset);
                } else {
                    draw_viewer_line_from_offset(screen, row, columns, viewer, this_line, offset);
                }
                if (viewer->editing && viewer->line_loaded && this_line == viewer->line_start) {
                    size_t visual = line_visual_column(viewer->line, viewer->line_length,
                                                       viewer->cursor_byte);
                    if (visual >= offset && visual < offset + (size_t)columns) {
                        cursor_x = (int)(visual - offset);
                        cursor_y = row;
                    }
                }
                ++row;
                offset += (size_t)columns;
            } while (offset < width && row <= content_rows);
        }

        if (next_line <= this_line) {
            if (this_line >= viewer->file_size) {
                break;
            }
            /* Last line without trailing newline. */
            break;
        }
        line_offset = next_line;
        if (line_offset >= viewer->file_size && next_line == viewer->file_size) {
            /* Allow one empty line view at EOF only when file ends with newline. */
            int last = viewer_byte_at(viewer, viewer->file_size > 0 ? viewer->file_size - 1u : 0);
            if (viewer->file_size == 0 || last == '\n') {
                if (row <= content_rows) {
                    if (viewer->editing && viewer->line_loaded &&
                        line_offset == viewer->line_start) {
                        draw_viewer_line_from_buffer(screen, row, columns,
                                                     viewer->line, viewer->line_length,
                                                     viewer->left_column);
                        size_t visual = line_visual_column(viewer->line,
                                                           viewer->line_length,
                                                           viewer->cursor_byte);
                        if (visual >= viewer->left_column) {
                            cursor_x = (int)(visual - viewer->left_column);
                            cursor_y = row;
                        }
                    } else {
                        screen_fill_rect(screen, 0, row, columns, 1, ' ', STYLE_PANEL);
                    }
                }
            }
            break;
        }
    }

    if (viewer->editing && viewer->file_size == 0) {
        cursor_x = 0;
        cursor_y = 1;
        cursor_visible = true;
    }

    viewer_draw_key_bar(screen, viewer, rows - 1, columns);
    if (cursor_x >= columns) {
        cursor_x = columns > 0 ? columns - 1 : 0;
    }
    viewer->cursor_x = cursor_x;
    viewer->cursor_row = cursor_y;
    terminal_set_cursor(terminal, cursor_x, cursor_y, cursor_visible);
    return terminal_present(terminal, screen, scratch);
}

static ViewerAction viewer_handle_edit_key(Viewer *viewer, Input input, int columns, int rows)
{
    switch (input.key) {
        case KEY_UP:
            viewer_goto_line(viewer,
                             viewer_previous_line_start(viewer, viewer->line_start),
                             columns, rows);
            return VIEWER_STAY;
        case KEY_DOWN: {
            uint64_t last = viewer_last_line_start(viewer);
            if (viewer->line_start >= last) {
                return VIEWER_STAY;
            }
            uint64_t next = viewer_next_line_start(viewer, viewer->line_start);
            if (next > last) {
                next = last;
            }
            viewer_goto_line(viewer, next, columns, rows);
            return VIEWER_STAY;
        }
        case KEY_ENTER:
            (void)viewer_split_line(viewer, rows);
            viewer_sync_preferred_col(viewer);
            viewer_ensure_cursor_visible(viewer, columns, rows);
            return VIEWER_STAY;
        case KEY_LEFT:
            if (viewer->cursor_byte > 0) {
                viewer->cursor_byte =
                    line_utf8_prev(viewer->line, viewer->line_length, viewer->cursor_byte);
            }
            viewer_sync_preferred_col(viewer);
            viewer_ensure_cursor_visible(viewer, columns, rows);
            return VIEWER_STAY;
        case KEY_RIGHT:
            if (viewer->cursor_byte < viewer->line_length) {
                viewer->cursor_byte =
                    line_utf8_next(viewer->line, viewer->line_length, viewer->cursor_byte);
            }
            viewer_sync_preferred_col(viewer);
            viewer_ensure_cursor_visible(viewer, columns, rows);
            return VIEWER_STAY;
        case KEY_HOME:
            viewer->cursor_byte = 0;
            viewer_sync_preferred_col(viewer);
            viewer_ensure_cursor_visible(viewer, columns, rows);
            return VIEWER_STAY;
        case KEY_END:
            viewer->cursor_byte = viewer->line_length;
            viewer_sync_preferred_col(viewer);
            viewer_ensure_cursor_visible(viewer, columns, rows);
            return VIEWER_STAY;
        case KEY_CTRL_HOME:
            viewer->preferred_col = 0;
            viewer_goto_line(viewer, 0, columns, rows);
            return VIEWER_STAY;
        case KEY_CTRL_END:
            viewer->preferred_col = 0;
            viewer_goto_line(viewer, viewer_last_line_start(viewer), columns, rows);
            return VIEWER_STAY;
        case KEY_PAGE_UP:
            viewer_page_vertical(viewer, false, columns, rows);
            return VIEWER_STAY;
        case KEY_PAGE_DOWN:
            viewer_page_vertical(viewer, true, columns, rows);
            return VIEWER_STAY;
        case KEY_BACKSPACE:
            if (viewer->cursor_byte == 0) {
                (void)viewer_join_previous_line(viewer, rows);
            } else {
                viewer_delete_backward(viewer);
            }
            viewer_sync_preferred_col(viewer);
            viewer_ensure_cursor_visible(viewer, columns, rows);
            return VIEWER_STAY;
        case KEY_DELETE:
            viewer_delete_forward(viewer);
            viewer_sync_preferred_col(viewer);
            viewer_ensure_cursor_visible(viewer, columns, rows);
            return VIEWER_STAY;
        case KEY_MARK:
            viewer->overwrite = !viewer->overwrite;
            return VIEWER_STAY;
        case KEY_TAB: {
            char tab = '\t';
            (void)viewer_insert_bytes(viewer, &tab, 1);
            viewer_sync_preferred_col(viewer);
            viewer_ensure_cursor_visible(viewer, columns, rows);
            return VIEWER_STAY;
        }
        case KEY_F2:
            (void)viewer_commit_line(viewer);
            (void)viewer_save(viewer);
            return VIEWER_STAY;
        case KEY_CHAR:
            if ((unsigned char)input.character >= 32u && input.character != 127) {
                char bytes[1] = {input.character};
                (void)viewer_insert_bytes(viewer, bytes, 1);
            }
            viewer_sync_preferred_col(viewer);
            viewer_ensure_cursor_visible(viewer, columns, rows);
            return VIEWER_STAY;
        case KEY_ESCAPE:
        case KEY_F10:
            if (viewer->dirty || viewer->file_dirty) {
                return VIEWER_ASK_SAVE;
            }
            viewer_close(viewer);
            return VIEWER_CLOSE;
        case KEY_QUIT:
            if (viewer->dirty || viewer->file_dirty) {
                return VIEWER_ASK_SAVE;
            }
            viewer_close(viewer);
            return VIEWER_QUIT;
        default:
            return VIEWER_STAY;
    }
}

ViewerAction viewer_handle_key(Viewer *viewer, Input input, int columns, int rows)
{
    if (!viewer->open) {
        return VIEWER_CLOSE;
    }
    if (viewer->editing) {
        return viewer_handle_edit_key(viewer, input, columns, rows);
    }

    switch (input.key) {
        case KEY_UP:
        case KEY_DOWN:
        case KEY_LEFT:
        case KEY_RIGHT:
        case KEY_HOME:
        case KEY_END:
        case KEY_PAGE_UP:
        case KEY_PAGE_DOWN:
            viewer_scroll(viewer, input.key, rows);
            break;
        case KEY_CTRL_HOME:
            viewer->top_offset = 0;
            viewer->left_column = 0;
            break;
        case KEY_CTRL_END:
            viewer->top_offset = viewer_last_screen_top(viewer, rows);
            break;
        case KEY_F2:
            viewer->wrap = !viewer->wrap;
            viewer->left_column = 0;
            break;
        case KEY_F4:
            if (!viewer_load_edit_buf(viewer)) {
                viewer_set_status(viewer, "Out of memory");
                break;
            }
            viewer->editing = true;
            viewer->line_start = viewer->top_offset;
            viewer->preferred_col = 0;
            viewer->crlf = viewer_detect_crlf(viewer);
            (void)viewer_load_line_at(viewer, viewer->line_start);
            break;
        case KEY_ESCAPE:
        case KEY_F10:
            viewer_close(viewer);
            return VIEWER_CLOSE;
        case KEY_QUIT:
            viewer_close(viewer);
            return VIEWER_QUIT;
        default:
            break;
    }
    return VIEWER_STAY;
}

bool viewer_is_editing(const Viewer *viewer)
{
    return viewer->open && viewer->editing;
}

bool viewer_is_dirty(const Viewer *viewer)
{
    return viewer->open && viewer->editing && (viewer->dirty || viewer->file_dirty);
}
