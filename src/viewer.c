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

#define TAB_WIDTH 8u

static int viewer_content_rows(int rows)
{
    int content = rows - 2;
    return content > 0 ? content : 1;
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
#if TINYFM_EDITOR
    if (viewer->editing && viewer->edit_buf != NULL) {
        if (offset >= viewer->edit_len) {
            return -1;
        }
        return (unsigned char)viewer->edit_buf[offset];
    }
#endif
    if (offset >= viewer->file_size) {
        return -1;
    }
    if (!viewer_ensure_byte(viewer, offset)) {
        return -1;
    }
    return (unsigned char)viewer->window[offset - viewer->window_offset];
}

static unsigned char search_fold(int byte)
{
    unsigned char value = (unsigned char)byte;
    return value >= 'A' && value <= 'Z' ? (unsigned char)(value + ('a' - 'A')) : value;
}

static bool viewer_match_at(Viewer *viewer, uint64_t offset, size_t pattern_length)
{
    if (pattern_length > viewer->file_size - offset) {
        return false;
    }
    for (size_t index = 0; index < pattern_length; ++index) {
        int byte = viewer_byte_at(viewer, offset + (uint64_t)index);
        if (byte < 0 || search_fold(byte) !=
                            search_fold((unsigned char)viewer->search_pattern[index])) {
            return false;
        }
    }
    return true;
}

/* A direct scan needs no table or second buffer and can cross viewer windows. */
static bool viewer_find_range(Viewer *viewer,
                              uint64_t begin,
                              uint64_t end,
                              size_t pattern_length,
                              uint64_t *match)
{
    for (uint64_t offset = begin; offset < end; ++offset) {
        if (viewer_match_at(viewer, offset, pattern_length)) {
            *match = offset;
            return true;
        }
    }
    return false;
}

static bool viewer_search_from(Viewer *viewer, uint64_t start, uint64_t *match)
{
    size_t pattern_length = strlen(viewer->search_pattern);
    if (pattern_length == 0 || viewer->file_size == 0) {
        return false;
    }
    if (start > viewer->file_size) {
        start = viewer->file_size;
    }
    return viewer_find_range(viewer, start, viewer->file_size, pattern_length, match) ||
           (start > 0 && viewer_find_range(viewer, 0, start, pattern_length, match));
}

static bool viewer_match_byte(const Viewer *viewer, uint64_t offset)
{
    size_t length = strlen(viewer->search_pattern);
    return viewer->match_valid && offset >= viewer->match_offset &&
           offset - viewer->match_offset < length;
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

    uint64_t cursor = offset;
    if (viewer_byte_at(viewer, cursor - 1u) == '\n') {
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

#if TINYFM_EDITOR
/* Only the editor works on whole lines; the viewer walks line starts. */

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
#endif /* TINYFM_EDITOR */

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

/* One line to walk over. It comes either from the file (or edit buffer) or
 * from the dirty line held in memory; both feed the same walker, so the
 * tab and control-code rules are written once. */
typedef struct {
    Viewer *viewer; /* NULL when the text comes from memory */
    uint64_t offset;
    const char *text;
    size_t length;
    size_t index;
} LineReader;

static LineReader line_from_offset(Viewer *viewer, uint64_t line_start)
{
    return (LineReader){.viewer = viewer, .offset = line_start};
}

#if TINYFM_EDITOR
static LineReader line_from_buffer(const char *text, size_t length)
{
    return (LineReader){.text = text, .length = length};
}
#endif

static uint32_t line_reader_next(LineReader *reader, bool *end_of_line)
{
    if (reader->viewer != NULL) {
        return viewer_next_codepoint(reader->viewer, &reader->offset, end_of_line);
    }

    *end_of_line = reader->index >= reader->length;
    if (*end_of_line) {
        return 0;
    }

#if TINYFM_EDITOR
    unsigned char first = (unsigned char)reader->text[reader->index];
    char bytes[5] = {(char)first, 0, 0, 0, 0};
    size_t length = 1;
    if ((first & 0xe0u) == 0xc0u) {
        length = 2;
    } else if ((first & 0xf0u) == 0xe0u) {
        length = 3;
    } else if ((first & 0xf8u) == 0xf0u) {
        length = 4;
    }
    if (length > reader->length - reader->index) {
        length = 1;
    }
    for (size_t index = 1; index < length; ++index) {
        unsigned char byte = (unsigned char)reader->text[reader->index + index];
        if ((byte & 0xc0u) != 0x80u) {
            length = 1;
            break;
        }
        bytes[index] = (char)byte;
    }

    const char *cursor = bytes;
    uint32_t codepoint = utf8_decode(&cursor);
    size_t step = (size_t)(cursor - bytes);
    if (step == 0) {
        codepoint = first;
        step = 1;
    }
#else
    const char *previous = reader->text + reader->index;
    const char *cursor = previous;
    uint32_t codepoint = utf8_decode(&cursor);
    size_t step = (size_t)(cursor - previous);
    if (step == 0) {
        codepoint = (unsigned char)*previous;
        step = 1;
    }
#endif
    reader->index += step;
    if (reader->index > reader->length) {
        reader->index = reader->length;
    }
    return codepoint;
}

/* Control codes have no glyph of their own, so FAR shows a dot. */
static uint32_t line_display_codepoint(uint32_t codepoint)
{
    return codepoint < 32u || codepoint == 127u ? '.' : codepoint;
}

static size_t line_codepoint_width(uint32_t codepoint)
{
    int width = unicode_width(line_display_codepoint(codepoint));
    return width > 0 ? (size_t)width : 1u;
}

static size_t line_display_width(LineReader reader)
{
    size_t width = 0;
    for (;;) {
        bool end_of_line = false;
        uint32_t codepoint = line_reader_next(&reader, &end_of_line);
        if (end_of_line) {
            return width;
        }
        if (codepoint == '\t') {
            width = (width + TAB_WIDTH) / TAB_WIDTH * TAB_WIDTH;
            continue;
        }
        width += line_codepoint_width(codepoint);
    }
}

typedef struct {
    uint64_t line;
    size_t column;
} ViewerPosition;

static bool viewer_positions_equal(ViewerPosition left, ViewerPosition right);
static bool viewer_position_before(ViewerPosition left, ViewerPosition right);
static ViewerPosition viewer_next_wrapped_row(Viewer *viewer,
                                               ViewerPosition position,
                                               int columns);
static ViewerPosition viewer_previous_wrapped_row(Viewer *viewer,
                                                   ViewerPosition position,
                                                   int columns);

static size_t viewer_column_at(Viewer *viewer, uint64_t line_start, uint64_t target)
{
    LineReader reader = line_from_offset(viewer, line_start);
    size_t width = 0;
    while (reader.offset < target) {
        bool end_of_line = false;
        uint32_t codepoint = line_reader_next(&reader, &end_of_line);
        if (end_of_line) {
            break;
        }
        if (codepoint == '\t') {
            width = (width + TAB_WIDTH) / TAB_WIDTH * TAB_WIDTH;
        } else {
            width += line_codepoint_width(codepoint);
        }
    }
    return width;
}

static void draw_viewer_line(Screen *screen,
                             int row,
                             int columns,
                             Viewer *viewer,
                             uint64_t line_start,
                             LineReader reader,
                             size_t left_column)
{
    screen_fill_rect(screen, 0, row, columns, 1, ' ', STYLE_PANEL);

    size_t visual_column = 0;
    int x = 0;
    while (x < columns) {
        uint64_t byte_offset = reader.viewer != NULL
                                 ? reader.offset
                                 : line_start + (uint64_t)reader.index;
        bool end_of_line = false;
        uint32_t codepoint = line_reader_next(&reader, &end_of_line);
        if (end_of_line) {
            return;
        }

        if (codepoint == '\t') {
            Style style = viewer_match_byte(viewer, byte_offset) ? STYLE_SELECTED : STYLE_PANEL;
            size_t tab_stop = (visual_column + TAB_WIDTH) / TAB_WIDTH * TAB_WIDTH;
            while (visual_column < tab_stop && x < columns) {
                if (visual_column >= left_column) {
                    screen_put_codepoint(screen, x++, row, ' ', style);
                }
                ++visual_column;
            }
            continue;
        }

        codepoint = line_display_codepoint(codepoint);
        int width = (int)line_codepoint_width(codepoint);
        if (visual_column < left_column) {
            visual_column += (size_t)width;
            continue;
        }
        if (x + width > columns) {
            return;
        }
        Style style = viewer_match_byte(viewer, byte_offset) ? STYLE_SELECTED : STYLE_PANEL;
        screen_put_codepoint(screen, x, row, codepoint, style);
        x += width;
        visual_column += (size_t)width;
    }
}

static void viewer_find_next(Viewer *viewer, bool repeat, int columns, int rows);

#if TINYFM_EDITOR

static void viewer_set_status(Viewer *viewer, const char *text)
{
    if (text == NULL) {
        viewer->status[0] = '\0';
        return;
    }
    snprintf(viewer->status, sizeof(viewer->status), "%s", text);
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
    LineReader reader = line_from_buffer(text, byte_index < length ? byte_index : length);
    return line_display_width(reader);
}

/* Find the byte offset in text whose visual column is closest to target_col.
 * Used to preserve the cursor column when navigating between lines. */
static size_t line_visual_to_byte(const char *text, size_t length, size_t target_col)
{
    LineReader reader = line_from_buffer(text, length);
    size_t width = 0;
    for (;;) {
        size_t start = reader.index;
        bool end_of_line = false;
        uint32_t codepoint = line_reader_next(&reader, &end_of_line);
        if (end_of_line) {
            return start;
        }
        size_t advance = codepoint == '\t'
                           ? (width + TAB_WIDTH) / TAB_WIDTH * TAB_WIDTH - width
                           : line_codepoint_width(codepoint);
        if (width + advance > target_col) {
            return start;
        }
        width += advance;
    }
}

static size_t viewer_cursor_column(const Viewer *viewer)
{
    return line_visual_column(viewer->line, viewer->line_length, viewer->cursor_byte);
}

static void viewer_ensure_wrapped_cursor_visible(Viewer *viewer, int columns, int rows)
{
    size_t step = columns > 0 ? (size_t)columns : 1u;
    ViewerPosition cursor = {
        .line = viewer->line_start,
        .column = viewer_cursor_column(viewer) / step * step
    };
    ViewerPosition top = {
        .line = viewer->top_offset,
        .column = viewer->left_column
    };

    if (viewer_position_before(cursor, top)) {
        top = cursor;
    } else {
        ViewerPosition bottom = top;
        int limit = viewer_content_rows(rows);
        for (int row = 1; row < limit; ++row) {
            ViewerPosition next = viewer_next_wrapped_row(viewer, bottom, columns);
            if (viewer_positions_equal(next, bottom)) {
                break;
            }
            bottom = next;
        }
        if (viewer_position_before(bottom, cursor)) {
            top = cursor;
            for (int row = 1; row < limit; ++row) {
                ViewerPosition previous = viewer_previous_wrapped_row(viewer, top, columns);
                if (viewer_positions_equal(previous, top)) {
                    break;
                }
                top = previous;
            }
        }
    }

    viewer->top_offset = top.line;
    viewer->left_column = top.column;
}

static void viewer_load_line_at(Viewer *viewer, uint64_t line_start)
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
            copy_length = index;
            break;
        }
        viewer->line[index] = (char)byte;
    }
    viewer->line_length = copy_length;
    viewer_set_status(viewer, viewer->line_readonly ? "Line too long to edit" : "");
}

/* Save the current cursor's visual column as the preferred column.
 * Called after horizontal moves and typing so vertical navigation can
 * preserve it across lines of different length (FAR Manager behaviour). */
static void viewer_sync_preferred_col(Viewer *viewer)
{
    viewer->preferred_col = viewer_cursor_column(viewer);
}

/* Adjust top_offset and left_column so the cursor is visible on screen. */
static void viewer_ensure_cursor_visible(Viewer *viewer, int columns, int rows)
{
    if (viewer->wrap) {
        viewer_ensure_wrapped_cursor_visible(viewer, columns, rows);
        return;
    }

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

    size_t visual = viewer_cursor_column(viewer);
    if (visual < viewer->left_column) {
        viewer->left_column = visual;
    } else if (visual >= viewer->left_column + (size_t)columns) {
        viewer->left_column = visual - (size_t)columns + 1u;
    }
}

/* Land the cursor on the line at line_start, keeping the preferred column. */
static void viewer_place_cursor(Viewer *viewer, uint64_t line_start, int columns, int rows)
{
    if (line_start > viewer->file_size) {
        line_start = viewer->file_size;
    }
    viewer_load_line_at(viewer, line_start);
    viewer->cursor_byte =
        line_visual_to_byte(viewer->line, viewer->line_length, viewer->preferred_col);
    viewer_ensure_cursor_visible(viewer, columns, rows);
}

/* Page up/down: scroll the viewport by one screen and put the cursor on the
 * same screen row it had before, keeping its column (FAR Manager behaviour).
 * The caller must have written the dirty line back first. */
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

    uint64_t last_line = viewer_last_line_start(viewer);
    if (target > last_line) {
        target = last_line;
    }
    viewer_clamp_top(viewer, rows);
    viewer_place_cursor(viewer, target, columns, rows);
}

/* The save goes through "<name>.$$$" next to the file, the way FAR does. */
static bool viewer_build_temp_path(const Viewer *viewer, char *temp_path, size_t capacity)
{
    const char *name = path_base_name(viewer->path);
    int directory_length = (int)(name - viewer->path);
    int written =
        snprintf(temp_path, capacity, "%.*s%s.$$$", directory_length, viewer->path, name);
    return written >= 0 && (size_t)written < capacity;
}

/* Replace bytes [start, end) in edit_buf with new data. Grows the buffer
 * as needed and updates edit_len / file_size. */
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
    syntax_highlighter_invalidate_after(&viewer->syntax, (uint64_t)start);
    return true;
}

/* Copy the line ending of the current line onto the end of payload. */
static bool append_line_terminator(Viewer *viewer,
                                   uint64_t content_end,
                                   uint64_t line_end,
                                   char *payload,
                                   size_t *payload_length)
{
    for (uint64_t index = 0; index < line_end - content_end; ++index) {
        int byte = viewer_byte_at(viewer, content_end + index);
        if (byte < 0) {
            return false;
        }
        payload[(*payload_length)++] = (char)byte;
    }
    return true;
}

/* Write the dirty line back into edit_buf. No disk I/O. */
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

    char payload[EDIT_LINE_BYTES + 4u];
    memcpy(payload, viewer->line, viewer->line_length);
    size_t payload_length = viewer->line_length;
    if (!append_line_terminator(viewer, content_end, viewer->line_end,
                                payload, &payload_length)) {
        viewer_set_status(viewer, "Cannot read line ending");
        return false;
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
    viewer->match_valid = false;
    syntax_highlighter_invalidate_after(&viewer->syntax, viewer->line_start);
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
    viewer->match_valid = false;
    syntax_highlighter_invalidate_after(&viewer->syntax, viewer->line_start);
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
    viewer->match_valid = false;
    syntax_highlighter_invalidate_after(&viewer->syntax, viewer->line_start);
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
    if (!append_line_terminator(viewer, content_end, viewer->line_end,
                                payload, &payload_length)) {
        return false;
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
    viewer->match_valid = false;
    viewer_load_line_at(viewer, right_start);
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
    if (!viewer_commit_line(viewer)) {
        return false;
    }

    uint64_t previous_start = viewer_previous_line_start(viewer, viewer->line_start);
    uint64_t previous_end = viewer_line_end(viewer, previous_start);
    uint64_t previous_content = viewer_content_end(viewer, previous_start, previous_end);
    size_t previous_length = (size_t)(previous_content - previous_start);
    size_t current_length = viewer->line_length;
    uint64_t current_end = viewer->line_end;
    uint64_t current_content = viewer_content_end(viewer, viewer->line_start, current_end);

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
    if (!append_line_terminator(viewer, current_content, current_end,
                                payload, &payload_length)) {
        return false;
    }

    if (!edit_buf_replace(viewer,
                          (size_t)previous_start,
                          (size_t)current_end,
                          payload, payload_length)) {
        viewer_set_status(viewer, "Out of memory");
        return false;
    }

    viewer->file_dirty = true;
    viewer->dirty = false;
    viewer->match_valid = false;
    if (viewer->top_offset > previous_start) {
        viewer->top_offset = previous_start;
    }
    viewer_clamp_top(viewer, rows);
    viewer_load_line_at(viewer, previous_start);
    viewer->cursor_byte = previous_length;
    return true;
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

/* Read the whole file into edit_buf and close the file handle. After this
 * the editor works purely from memory. */
static bool viewer_load_edit_buf(Viewer *viewer)
{
    size_t alloc_size = viewer->file_size > 0 ? (size_t)viewer->file_size : 1u;
    viewer->edit_buf = malloc(alloc_size);
    if (viewer->edit_buf == NULL) {
        errno = ENOMEM;
        return false;
    }
    viewer->edit_cap = alloc_size;
    viewer->edit_len = (size_t)viewer->file_size;

    if (viewer->file_size > 0 && viewer->file != NULL) {
        if (!file_seek(viewer->file, 0) ||
            fread(viewer->edit_buf, 1, (size_t)viewer->file_size, viewer->file) !=
                (size_t)viewer->file_size) {
            free(viewer->edit_buf);
            viewer->edit_buf = NULL;
            viewer->edit_cap = 0;
            viewer->edit_len = 0;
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

/* Start editing at the line that holds start_offset. */
static bool viewer_start_editing(Viewer *viewer, uint64_t start_offset)
{
    if (!viewer_load_edit_buf(viewer)) {
        return false;
    }
    viewer->editing = true;
    viewer->preferred_col = 0;
    viewer->top_offset = start_offset;
    viewer->left_column = 0;
    viewer->crlf = viewer_detect_crlf(viewer);
    syntax_highlighter_init(&viewer->syntax, viewer->path);
    viewer_load_line_at(viewer, start_offset);
    return true;
}

/* Keys that move off the current line. The dirty line must be written back
 * before the target offset is worked out: changing its length shifts every
 * offset after it, so an offset picked earlier would point into the wrong
 * place. */
static bool key_leaves_line(Key key)
{
    switch (key) {
        case KEY_UP:
        case KEY_DOWN:
        case KEY_PAGE_UP:
        case KEY_PAGE_DOWN:
        case KEY_CTRL_HOME:
        case KEY_CTRL_END:
        case KEY_F7:
        case KEY_SHIFT_F7:
            return true;
        default:
            return false;
    }
}

static ViewerAction viewer_handle_edit_key(Viewer *viewer, Input input, int columns, int rows)
{
    if (key_leaves_line(input.key) && !viewer_commit_line(viewer)) {
        return VIEWER_STAY;
    }

    switch (input.key) {
        case KEY_UP:
            viewer_place_cursor(viewer,
                                viewer_previous_line_start(viewer, viewer->line_start),
                                columns, rows);
            return VIEWER_STAY;
        case KEY_DOWN: {
            uint64_t last = viewer_last_line_start(viewer);
            if (viewer->line_start >= last) {
                return VIEWER_STAY;
            }
            uint64_t next = viewer_next_line_start(viewer, viewer->line_start);
            viewer_place_cursor(viewer, next > last ? last : next, columns, rows);
            return VIEWER_STAY;
        }
        case KEY_ENTER:
            (void)viewer_split_line(viewer, rows);
            viewer_sync_preferred_col(viewer);
            viewer_ensure_cursor_visible(viewer, columns, rows);
            return VIEWER_STAY;
        case KEY_LEFT:
            viewer->cursor_byte =
                line_utf8_prev(viewer->line, viewer->line_length, viewer->cursor_byte);
            viewer_sync_preferred_col(viewer);
            viewer_ensure_cursor_visible(viewer, columns, rows);
            return VIEWER_STAY;
        case KEY_RIGHT:
            viewer->cursor_byte =
                line_utf8_next(viewer->line, viewer->line_length, viewer->cursor_byte);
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
            viewer_place_cursor(viewer, 0, columns, rows);
            return VIEWER_STAY;
        case KEY_CTRL_END:
            viewer_load_line_at(viewer, viewer_last_line_start(viewer));
            viewer->cursor_byte = viewer->line_length;
            viewer_sync_preferred_col(viewer);
            viewer_ensure_cursor_visible(viewer, columns, rows);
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
        case KEY_MARK: /* the Insert key, which picks Ins or Ovr in FAR */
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
            if (viewer_commit_line(viewer)) {
                (void)viewer_save(viewer);
            }
            return VIEWER_STAY;
        case KEY_F7:
            viewer->search_open = true;
            viewer->search_failed = false;
            return VIEWER_STAY;
        case KEY_SHIFT_F7:
            viewer_find_next(viewer, true, columns, rows);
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
                return VIEWER_ASK_SAVE_QUIT;
            }
            viewer_close(viewer);
            return VIEWER_QUIT;
        default:
            return VIEWER_STAY;
    }
}

#endif /* TINYFM_EDITOR */

static void viewer_show_match(Viewer *viewer, uint64_t match, int columns, int rows)
{
    uint64_t line_start = viewer_previous_line_start(viewer, match + 1u);
    size_t column = viewer_column_at(viewer, line_start, match);

    viewer->match_offset = match;
    viewer->match_valid = true;
    viewer->search_open = false;
    viewer->search_failed = false;
#if TINYFM_EDITOR
    if (viewer->editing) {
        viewer_load_line_at(viewer, line_start);
        size_t byte = (size_t)(match - line_start);
        viewer->cursor_byte = byte < viewer->line_length ? byte : viewer->line_length;
        viewer_sync_preferred_col(viewer);
        viewer_ensure_cursor_visible(viewer, columns, rows);
        if (viewer->wrap && columns > 0) {
            viewer->top_offset = line_start;
            viewer->left_column = column / (size_t)columns * (size_t)columns;
            viewer_clamp_top(viewer, rows);
        }
        return;
    }
#else
    (void)rows;
#endif
    viewer->top_offset = line_start;
    if (viewer->wrap && columns > 0) {
        viewer->left_column = column / (size_t)columns * (size_t)columns;
    } else {
        viewer->left_column = column;
    }
    viewer_clamp_top(viewer, rows);
}

static void viewer_find_next(Viewer *viewer, bool repeat, int columns, int rows)
{
    if (viewer->search_pattern[0] == '\0') {
        viewer->search_open = true;
        viewer->search_failed = false;
        return;
    }

    uint64_t start = viewer->top_offset;
    if (repeat && viewer->match_valid) {
        start = viewer->match_offset + 1u;
    }
#if TINYFM_EDITOR
    else if (viewer->editing) {
        start = viewer->line_start + (uint64_t)viewer->cursor_byte;
    }
#endif

    uint64_t match = 0;
    if (viewer_search_from(viewer, start, &match)) {
        viewer_show_match(viewer, match, columns, rows);
        return;
    }
    viewer->match_valid = false;
    viewer->search_open = true;
    viewer->search_failed = true;
}

static ViewerAction viewer_handle_search_key(Viewer *viewer,
                                              Input input,
                                              int columns,
                                              int rows)
{
    switch (input.key) {
        case KEY_ESCAPE:
        case KEY_F10:
            viewer->search_open = false;
            viewer->search_failed = false;
            break;
        case KEY_ENTER:
        case KEY_SHIFT_F7:
            viewer_find_next(viewer, false, columns, rows);
            break;
        case KEY_BACKSPACE:
            text_erase_last(viewer->search_pattern);
            viewer->match_valid = false;
            viewer->search_failed = false;
            break;
        case KEY_CHAR:
            if ((unsigned char)input.character >= 32u && input.character != 127) {
                text_append_char(viewer->search_pattern,
                                 sizeof(viewer->search_pattern),
                                 input.character);
                viewer->match_valid = false;
                viewer->search_failed = false;
            }
            break;
        default:
            break;
    }
    return VIEWER_STAY;
}

bool viewer_is_editing(const Viewer *viewer)
{
#if TINYFM_EDITOR
    return viewer->open && viewer->editing;
#else
    (void)viewer;
    return false;
#endif
}

#if TINYFM_EDITOR
/* True when line_start holds the line the editor keeps in memory. That line
 * has to be drawn from the line buffer, because edit_buf does not carry its
 * changes until the cursor leaves it. */
static bool viewer_editing_line(const Viewer *viewer, uint64_t line_start)
{
    return viewer->editing && viewer->line_loaded && line_start == viewer->line_start;
}

typedef struct {
    const char *text;
    size_t length;
} EditorLine;

static EditorLine viewer_editor_line(Viewer *viewer,
                                     uint64_t line_start,
                                     uint64_t line_end)
{
    if (viewer_editing_line(viewer, line_start)) {
        return (EditorLine){.text = viewer->line, .length = viewer->line_length};
    }
    uint64_t content_end = viewer_content_end(viewer, line_start, line_end);
    return (EditorLine){
        .text = viewer->edit_buf + (size_t)line_start,
        .length = (size_t)(content_end - line_start)
    };
}

static Style syntax_role_style(SyntaxRole role)
{
    switch (role) {
        case SYNTAX_COMMENT:
            return (Style){COLOR_DARK_GRAY, COLOR_BLUE};
        case SYNTAX_STRING:
            return (Style){COLOR_LIGHT_GREEN, COLOR_BLUE};
        case SYNTAX_NUMBER:
        case SYNTAX_TAG:
            return (Style){COLOR_LIGHT_CYAN, COLOR_BLUE};
        case SYNTAX_KEYWORD:
            return (Style){COLOR_BRIGHT_YELLOW, COLOR_BLUE};
        case SYNTAX_DIRECTIVE:
        case SYNTAX_KEY:
            return (Style){COLOR_LIGHT_MAGENTA, COLOR_BLUE};
        case SYNTAX_TEXT:
        default:
            return STYLE_PANEL;
    }
}

static SyntaxState draw_editor_line(Screen *screen,
                                    int row,
                                    int columns,
                                    const Viewer *viewer,
                                    uint64_t line_start,
                                    EditorLine text,
                                    size_t left_column,
                                    SyntaxLanguage language,
                                    SyntaxState state)
{
    screen_fill_rect(screen, 0, row, columns, 1, ' ', STYLE_PANEL);

    SyntaxLine syntax;
    SyntaxSpan span;
    syntax_line_begin(&syntax, language, state, text.text, text.length);
    bool have_span = syntax_line_next(&syntax, &span);

    LineReader reader = line_from_buffer(text.text, text.length);
    size_t visual_column = 0;
    int x = 0;
    for (;;) {
        size_t byte_index = reader.index;
        bool end_of_line = false;
        uint32_t codepoint = line_reader_next(&reader, &end_of_line);
        if (end_of_line) {
            break;
        }
        while (have_span && byte_index >= span.start + span.length) {
            have_span = syntax_line_next(&syntax, &span);
        }
        Style style = have_span ? syntax_role_style(span.role) : STYLE_PANEL;
        if (viewer_match_byte(viewer, line_start + (uint64_t)byte_index)) {
            style = STYLE_SELECTED;
        }

        if (codepoint == '\t') {
            size_t tab_stop = (visual_column + TAB_WIDTH) / TAB_WIDTH * TAB_WIDTH;
            while (visual_column < tab_stop) {
                if (visual_column >= left_column && x < columns) {
                    screen_put_codepoint(screen, x++, row, ' ', style);
                }
                ++visual_column;
            }
            continue;
        }

        codepoint = line_display_codepoint(codepoint);
        int width = (int)line_codepoint_width(codepoint);
        if (visual_column >= left_column && x < columns) {
            if (x + width <= columns) {
                screen_put_codepoint(screen, x, row, codepoint, style);
                x += width;
            } else {
                x = columns;
            }
        }
        visual_column += (size_t)width;
    }
    while (have_span) {
        have_span = syntax_line_next(&syntax, &span);
    }
    return syntax_line_state(&syntax);
}

static SyntaxState viewer_syntax_state_at(Viewer *viewer, uint64_t target)
{
    uint64_t offset = 0;
    SyntaxState state = SYNTAX_NORMAL;
    (void)syntax_highlighter_find(&viewer->syntax, target, &offset, &state);

    while (offset < target) {
        uint64_t next = viewer_next_line_start(viewer, offset);
        if (next <= offset || next > target) {
            break;
        }
        EditorLine line = viewer_editor_line(viewer, offset, next);
        state = syntax_parse_line(viewer->syntax.language,
                                  state,
                                  line.text,
                                  line.length);
        offset = next;
    }
    if (offset == target) {
        syntax_highlighter_store(&viewer->syntax, target, state);
    }
    return state;
}
#endif

static LineReader viewer_line_reader(Viewer *viewer, uint64_t line_start)
{
#if TINYFM_EDITOR
    if (viewer_editing_line(viewer, line_start)) {
        return line_from_buffer(viewer->line, viewer->line_length);
    }
#endif
    return line_from_offset(viewer, line_start);
}

static bool viewer_positions_equal(ViewerPosition left, ViewerPosition right)
{
    return left.line == right.line && left.column == right.column;
}

static bool viewer_position_before(ViewerPosition left, ViewerPosition right)
{
    return left.line < right.line || (left.line == right.line && left.column < right.column);
}

static ViewerPosition viewer_next_wrapped_row(Viewer *viewer,
                                               ViewerPosition position,
                                               int columns)
{
    size_t width = line_display_width(viewer_line_reader(viewer, position.line));
    size_t step = columns > 0 ? (size_t)columns : 1u;
    if (position.column < width && width - position.column > step) {
        position.column += step;
        return position;
    }

    uint64_t last_line = viewer_last_line_start(viewer);
    if (position.line >= last_line) {
        return position;
    }
    uint64_t next = viewer_next_line_start(viewer, position.line);
    if (next > position.line) {
        position.line = next;
        position.column = 0;
    }
    return position;
}

static ViewerPosition viewer_previous_wrapped_row(Viewer *viewer,
                                                   ViewerPosition position,
                                                   int columns)
{
    size_t step = columns > 0 ? (size_t)columns : 1u;
    if (position.column >= step) {
        position.column -= step;
        return position;
    }
    if (position.line == 0) {
        return position;
    }

    position.line = viewer_previous_line_start(viewer, position.line);
    size_t width = line_display_width(viewer_line_reader(viewer, position.line));
    position.column = width > 0 ? (width - 1u) / step * step : 0;
    return position;
}

static ViewerPosition viewer_last_wrapped_row(Viewer *viewer, int columns)
{
    ViewerPosition position = {.line = viewer_last_line_start(viewer)};
    size_t width = line_display_width(viewer_line_reader(viewer, position.line));
    size_t step = columns > 0 ? (size_t)columns : 1u;
    position.column = width > 0 ? (width - 1u) / step * step : 0;
    return position;
}

static ViewerPosition viewer_last_wrapped_top(Viewer *viewer, int columns, int rows)
{
    ViewerPosition position = viewer_last_wrapped_row(viewer, columns);
    int limit = viewer_content_rows(rows);
    for (int row = 1; row < limit; ++row) {
        ViewerPosition previous = viewer_previous_wrapped_row(viewer, position, columns);
        if (viewer_positions_equal(previous, position)) {
            break;
        }
        position = previous;
    }
    return position;
}

static uint64_t viewer_byte_at_column(Viewer *viewer, uint64_t line_start, size_t column)
{
    LineReader reader = viewer_line_reader(viewer, line_start);
    size_t visual = 0;
    while (visual < column) {
        bool end_of_line = false;
        uint32_t codepoint = line_reader_next(&reader, &end_of_line);
        if (end_of_line) {
            break;
        }
        if (codepoint == '\t') {
            visual = (visual + TAB_WIDTH) / TAB_WIDTH * TAB_WIDTH;
        } else {
            visual += line_codepoint_width(codepoint);
        }
    }
    return reader.viewer != NULL
             ? reader.offset
             : line_start + (uint64_t)reader.index;
}

/* The percentage follows the last visible display row, including wrapped rows. */
static uint64_t viewer_screen_bottom(Viewer *viewer, int columns, int rows)
{
    int limit = viewer_content_rows(rows);
    if (!viewer->wrap) {
        uint64_t offset = viewer->top_offset;
        for (int row = 1; row < limit; ++row) {
            uint64_t next = viewer_next_line_start(viewer, offset);
            if (next <= offset) {
                break;
            }
            offset = next;
        }
        return offset >= viewer_last_line_start(viewer) ? viewer->file_size : offset;
    }

    ViewerPosition position = {
        .line = viewer->top_offset,
        .column = viewer->left_column
    };
    for (int row = 1; row < limit; ++row) {
        ViewerPosition next = viewer_next_wrapped_row(viewer, position, columns);
        if (viewer_positions_equal(next, position)) {
            return viewer->file_size;
        }
        position = next;
    }
    if (viewer_positions_equal(viewer_next_wrapped_row(viewer, position, columns), position)) {
        return viewer->file_size;
    }
    return viewer_byte_at_column(viewer, position.line, position.column);
}

static int viewer_percent(Viewer *viewer, int columns, int rows)
{
    if (viewer->file_size == 0) {
        return 100;
    }
    uint64_t bottom = viewer_screen_bottom(viewer, columns, rows);
    return bottom >= viewer->file_size ? 100 : (int)((bottom * 100u) / viewer->file_size);
}

/* Note where the edit cursor lands while its line is drawn. */
static void viewer_track_cursor(const Viewer *viewer,
                                uint64_t line_start,
                                int row,
                                size_t left_column,
                                int columns,
                                int *cursor_x,
                                int *cursor_y)
{
#if TINYFM_EDITOR
    if (!viewer_editing_line(viewer, line_start)) {
        return;
    }
    size_t visual = viewer_cursor_column(viewer);
    if (visual >= left_column && visual < left_column + (size_t)columns) {
        *cursor_x = (int)(visual - left_column);
        *cursor_y = row;
    }
#else
    (void)viewer;
    (void)line_start;
    (void)row;
    (void)left_column;
    (void)columns;
    (void)cursor_x;
    (void)cursor_y;
#endif
}

static void draw_viewer_status(Screen *screen, Viewer *viewer, int columns, int rows)
{
    char clock[8];
    format_clock(clock, sizeof(clock));

    char percent_text[8];
    snprintf(percent_text, sizeof(percent_text), "%d%%", viewer_percent(viewer, columns, rows));

    char status[STATUS_CAPACITY];
#if TINYFM_EDITOR
    if (viewer->editing) {
        snprintf(status,
                 sizeof(status),
                 "│%s│%-9" PRIu64 "│Col %-3zu│%-4s│%s",
                 viewer->overwrite ? "Ovr" : "Ins",
                 viewer->file_size,
                 viewer_cursor_column(viewer) + 1u,
                 percent_text,
                 clock);
    } else
#endif
    {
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

#if TINYFM_EDITOR
    if (viewer->status[0] != '\0' && rows > 2) {
        screen_fit_text(screen, 0, rows - 2, viewer->status, columns, STYLE_SELECTED);
    }
#endif
}

static void viewer_draw_key_bar(Screen *screen, const Viewer *viewer, int row, int columns)
{
    if (viewer_is_editing(viewer)) {
        const KeyBarItem items[] = {
            {"1", "Help", false},
            {"2", "Save", true},
            {"3", "View", false},
            {"4", "Edit", false},
            {"5", "", false},
            {"6", "", false},
            {"7", "Search", true},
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
        {"4", "Edit", TINYFM_EDITOR},
        {"5", "", false},
        {"6", "", false},
        {"7", "Search", true},
        {"8", "", false},
        {"9", "", false},
        {"10", "Quit", true}
    };
    draw_key_bar(screen, row, columns, items, (int)(sizeof(items) / sizeof(items[0])));
}

static void viewer_draw_search_dialog(Screen *screen,
                                      const Viewer *viewer,
                                      int columns,
                                      int rows,
                                      int *cursor_x,
                                      int *cursor_y)
{
    int dialog_width = DIALOG_PREFERRED_WIDTH;
    if (dialog_width > columns - 4) {
        dialog_width = columns - 4;
    }
    int x = (columns - dialog_width) / 2;
    int y = (rows - 5) / 2;
    int field_width = dialog_width - 4;

    draw_dialog_frame(screen, x, y, dialog_width, 5, "Search");
    screen_fill_rect(screen, x + 2, y + 1, field_width, 1, ' ', STYLE_DIALOG_FIELD);

    const char *text = viewer->search_pattern;
    int text_width = utf8_width(text);
    if (text_width >= field_width) {
        text = utf8_skip_columns(text, text_width - field_width + 1);
    }
    int drawn = screen_draw_text(screen, x + 2, y + 1, text, field_width, STYLE_DIALOG_FIELD);
    if (viewer->search_failed) {
        screen_fit_text(screen, x + 2, y + 2, "Not found", field_width, STYLE_DIALOG);
    }
    screen_fit_text(screen,
                    x + 2,
                    y + 3,
                    "Enter - Find   Esc - Cancel",
                    field_width,
                    STYLE_DIALOG);
    *cursor_x = x + 2 + drawn;
    *cursor_y = y + 1;
}

void viewer_close(Viewer *viewer)
{
    bool wrap = viewer->wrap;
#if TINYFM_EDITOR
    free(viewer->edit_buf);
#endif
    if (viewer->file != NULL) {
        fclose(viewer->file);
    }
    memset(viewer, 0, sizeof(*viewer));
    viewer->wrap = wrap;
}

bool viewer_open(Viewer *viewer, const char *path, bool editing)
{
#if !TINYFM_EDITOR
    if (editing) {
        errno = ENOSYS;
        return false;
    }
#endif

    uint64_t size = 0;
    if (!file_size_of(path, &size)) {
        return false;
    }

    FILE *file = fopen_utf8(path, "rb");
    if (file == NULL) {
        return false;
    }

    viewer_close(viewer); /* keeps the wrap setting */
    viewer->file = file;
    viewer->file_size = size;
    viewer->open = true;
    snprintf(viewer->path, sizeof(viewer->path), "%s", path);

    if (!viewer_load_window(viewer, 0)) {
        viewer_close(viewer);
        return false;
    }

#if TINYFM_EDITOR
    if (editing && !viewer_start_editing(viewer, 0)) {
        viewer_close(viewer);
        return false;
    }
#endif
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
#if TINYFM_EDITOR
    SyntaxState syntax_state = SYNTAX_NORMAL;
    if (viewer->editing) {
        syntax_state = viewer_syntax_state_at(viewer, line_offset);
    }
#endif

    for (int row = 1; row <= content_rows && line_offset <= viewer->file_size; ) {
        if (line_offset == viewer->file_size && viewer->file_size > 0) {
            break;
        }
        uint64_t this_line = line_offset;
        uint64_t next_line = viewer_next_line_start(viewer, this_line);

#if TINYFM_EDITOR
        if (viewer->editing) {
            EditorLine line = viewer_editor_line(viewer, this_line, next_line);
            if (!viewer->wrap) {
                syntax_state = draw_editor_line(screen,
                                                row,
                                                columns,
                                                viewer,
                                                this_line,
                                                line,
                                                viewer->left_column,
                                                viewer->syntax.language,
                                                syntax_state);
                viewer_track_cursor(viewer, this_line, row, viewer->left_column, columns,
                                    &cursor_x, &cursor_y);
                ++row;
            } else {
                size_t width = line_display_width(line_from_buffer(line.text, line.length));
                size_t offset = this_line == viewer->top_offset ? viewer->left_column : 0;
                bool cursor_after_full_row = viewer_editing_line(viewer, this_line) &&
                                             viewer_cursor_column(viewer) == width;
                SyntaxState next_state = syntax_state;
                do {
                    next_state = draw_editor_line(screen,
                                                  row,
                                                  columns,
                                                  viewer,
                                                  this_line,
                                                  line,
                                                  offset,
                                                  viewer->syntax.language,
                                                  syntax_state);
                    viewer_track_cursor(viewer, this_line, row, offset, columns,
                                        &cursor_x, &cursor_y);
                    ++row;
                    offset += (size_t)columns;
                } while ((offset < width || (cursor_after_full_row && offset == width)) &&
                         row <= content_rows);
                syntax_state = next_state;
            }
        } else
#endif
        {
            if (!viewer->wrap) {
                draw_viewer_line(screen, row, columns, viewer, this_line,
                                 viewer_line_reader(viewer, this_line), viewer->left_column);
                viewer_track_cursor(viewer, this_line, row, viewer->left_column, columns,
                                    &cursor_x, &cursor_y);
                ++row;
            } else {
                size_t width = line_display_width(viewer_line_reader(viewer, this_line));
                size_t offset = this_line == viewer->top_offset ? viewer->left_column : 0;
                do {
                    draw_viewer_line(screen, row, columns, viewer, this_line,
                                     viewer_line_reader(viewer, this_line), offset);
                    viewer_track_cursor(viewer, this_line, row, offset, columns,
                                        &cursor_x, &cursor_y);
                    ++row;
                    offset += (size_t)columns;
                } while (offset < width && row <= content_rows);
            }
        }

        if (next_line <= this_line) {
            /* Last line, with no trailing newline. */
            break;
        }
        line_offset = next_line;
        if (line_offset >= viewer->file_size) {
            /* A file that ends with a newline has one empty line at EOF. */
            if (row <= content_rows && viewer->file_size > 0 &&
                viewer_byte_at(viewer, viewer->file_size - 1u) == '\n') {
#if TINYFM_EDITOR
                if (viewer->editing) {
                    EditorLine line = viewer_editor_line(viewer, line_offset, line_offset);
                    (void)draw_editor_line(screen,
                                           row,
                                           columns,
                                           viewer,
                                           line_offset,
                                           line,
                                           viewer->left_column,
                                           viewer->syntax.language,
                                           syntax_state);
                } else
#endif
                {
                    draw_viewer_line(screen, row, columns, viewer, line_offset,
                                     viewer_line_reader(viewer, line_offset),
                                     viewer->left_column);
                }
                viewer_track_cursor(viewer, line_offset, row, viewer->left_column, columns,
                                    &cursor_x, &cursor_y);
            }
            break;
        }
    }

    viewer_draw_key_bar(screen, viewer, rows - 1, columns);
    if (viewer->search_open) {
        viewer_draw_search_dialog(screen, viewer, columns, rows, &cursor_x, &cursor_y);
    }
    terminal_set_cursor(terminal,
                        cursor_x,
                        cursor_y,
                        viewer->search_open || viewer_is_editing(viewer));
    return terminal_present(terminal, screen, scratch);
}

static void viewer_scroll_wrapped(Viewer *viewer, Key key, int columns, int rows)
{
    ViewerPosition position = {
        .line = viewer->top_offset,
        .column = viewer->left_column
    };
    ViewerPosition last_top = viewer_last_wrapped_top(viewer, columns, rows);
    int count = 1;
    if (key == KEY_PAGE_UP || key == KEY_PAGE_DOWN) {
        count = viewer_content_rows(rows);
    }

    switch (key) {
        case KEY_UP:
        case KEY_PAGE_UP:
            for (int row = 0; row < count; ++row) {
                ViewerPosition previous = viewer_previous_wrapped_row(viewer, position, columns);
                if (viewer_positions_equal(previous, position)) {
                    break;
                }
                position = previous;
            }
            break;
        case KEY_DOWN:
        case KEY_PAGE_DOWN:
            for (int row = 0; row < count && viewer_position_before(position, last_top); ++row) {
                ViewerPosition next = viewer_next_wrapped_row(viewer, position, columns);
                position = viewer_position_before(last_top, next) ? last_top : next;
            }
            break;
        case KEY_HOME:
        case KEY_CTRL_HOME:
            position = (ViewerPosition){0};
            break;
        case KEY_END:
        case KEY_CTRL_END:
            position = last_top;
            break;
        default:
            break;
    }
    viewer->top_offset = position.line;
    viewer->left_column = position.column;
}

/* Viewer-mode navigation: scroll the viewport, no cursor. */
static void viewer_scroll(Viewer *viewer, Key key, int columns, int rows)
{
    if (viewer->wrap) {
        viewer_scroll_wrapped(viewer, key, columns, rows);
        return;
    }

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
            if (viewer->left_column > 0) {
                --viewer->left_column;
            }
            break;
        case KEY_RIGHT:
            ++viewer->left_column;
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
        case KEY_CTRL_HOME:
            viewer->top_offset = 0;
            viewer->left_column = 0;
            break;
        case KEY_END:
        case KEY_CTRL_END:
            viewer->top_offset = max_top;
            break;
        default:
            break;
    }
    viewer_clamp_top(viewer, rows);
}

ViewerAction viewer_handle_key(Viewer *viewer, Input input, int columns, int rows)
{
    if (!viewer->open) {
        return VIEWER_CLOSE;
    }
    if (viewer->search_open) {
        return viewer_handle_search_key(viewer, input, columns, rows);
    }
#if TINYFM_EDITOR
    if (viewer->editing) {
        return viewer_handle_edit_key(viewer, input, columns, rows);
    }
#else
    (void)columns;
#endif

    switch (input.key) {
        case KEY_UP:
        case KEY_DOWN:
        case KEY_LEFT:
        case KEY_RIGHT:
        case KEY_HOME:
        case KEY_END:
        case KEY_PAGE_UP:
        case KEY_PAGE_DOWN:
        case KEY_CTRL_HOME:
        case KEY_CTRL_END:
            viewer_scroll(viewer, input.key, columns, rows);
            break;
        case KEY_F2:
            viewer->wrap = !viewer->wrap;
            viewer->left_column = 0;
            break;
        case KEY_F7:
            viewer->search_open = true;
            viewer->search_failed = false;
            break;
        case KEY_SHIFT_F7:
            viewer_find_next(viewer, true, columns, rows);
            break;
#if TINYFM_EDITOR
        case KEY_F4:
            if (!viewer_start_editing(viewer, viewer->top_offset)) {
                viewer_set_status(viewer, "Cannot edit this file");
            }
            break;
#endif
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
