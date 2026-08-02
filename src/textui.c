#include "textui.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

const Style STYLE_PANEL = {COLOR_LIGHT_CYAN, COLOR_BLUE};
const Style STYLE_BORDER = {COLOR_LIGHT_CYAN, COLOR_BLUE};
const Style STYLE_HEADER = {COLOR_BRIGHT_YELLOW, COLOR_BLUE};
const Style STYLE_ACTIVE_TITLE = {COLOR_BLACK, COLOR_CYAN};
/* FAR Default Highlighting (nc5pal2) on blue panels. */
const Style STYLE_DIRECTORY = {COLOR_WHITE, COLOR_BLUE};
const Style STYLE_FILE = {COLOR_LIGHT_CYAN, COLOR_BLUE};
const Style STYLE_EXECUTABLE = {COLOR_LIGHT_GREEN, COLOR_BLUE};
const Style STYLE_ARCHIVE = {COLOR_LIGHT_RED, COLOR_BLUE};
const Style STYLE_TEMPORARY = {COLOR_YELLOW, COLOR_BLUE};
const Style STYLE_HIDDEN = {COLOR_CYAN, COLOR_BLUE};
const Style STYLE_SELECTED = {COLOR_BLACK, COLOR_CYAN};
/* FAR marks in yellow and keeps that yellow under the cursor. */
const Style STYLE_MARKED = {COLOR_BRIGHT_YELLOW, COLOR_BLUE};
const Style STYLE_MARKED_SELECTED = {COLOR_BRIGHT_YELLOW, COLOR_CYAN};
const Style STYLE_COMMAND = {COLOR_LIGHT_GRAY, COLOR_BLACK};
const Style STYLE_KEY_NUMBER = {COLOR_WHITE, COLOR_BLACK};
const Style STYLE_KEY_LABEL = {COLOR_BLACK, COLOR_CYAN};
const Style STYLE_KEY_DISABLED = {COLOR_DARK_GRAY, COLOR_CYAN};
const Style STYLE_DIALOG = {COLOR_BLACK, COLOR_LIGHT_GRAY};
const Style STYLE_DIALOG_TITLE = {COLOR_BRIGHT_YELLOW, COLOR_LIGHT_GRAY};
const Style STYLE_DIALOG_FIELD = {COLOR_WHITE, COLOR_BLACK};

static uint32_t decode_utf8_bytes(const unsigned char *bytes,
                                  size_t length,
                                  size_t *consumed)
{
    if (length == 0) {
        *consumed = 0;
        return 0;
    }

    uint32_t codepoint = 0xfffdu;
    size_t used = 1;

    if (bytes[0] < 0x80u) {
        codepoint = bytes[0];
    } else if ((bytes[0] & 0xe0u) == 0xc0u && length >= 2u &&
               (bytes[1] & 0xc0u) == 0x80u) {
        codepoint = ((uint32_t)(bytes[0] & 0x1fu) << 6u) |
                    (uint32_t)(bytes[1] & 0x3fu);
        used = 2;
        if (codepoint < 0x80u) {
            codepoint = 0xfffdu;
            used = 1;
        }
    } else if ((bytes[0] & 0xf0u) == 0xe0u && length >= 3u &&
               (bytes[1] & 0xc0u) == 0x80u &&
               (bytes[2] & 0xc0u) == 0x80u) {
        codepoint = ((uint32_t)(bytes[0] & 0x0fu) << 12u) |
                    ((uint32_t)(bytes[1] & 0x3fu) << 6u) |
                    (uint32_t)(bytes[2] & 0x3fu);
        used = 3;
        if (codepoint < 0x800u || (codepoint >= 0xd800u && codepoint <= 0xdfffu)) {
            codepoint = 0xfffdu;
            used = 1;
        }
    } else if ((bytes[0] & 0xf8u) == 0xf0u && length >= 4u &&
               (bytes[1] & 0xc0u) == 0x80u &&
               (bytes[2] & 0xc0u) == 0x80u &&
               (bytes[3] & 0xc0u) == 0x80u) {
        codepoint = ((uint32_t)(bytes[0] & 0x07u) << 18u) |
                    ((uint32_t)(bytes[1] & 0x3fu) << 12u) |
                    ((uint32_t)(bytes[2] & 0x3fu) << 6u) |
                    (uint32_t)(bytes[3] & 0x3fu);
        used = 4;
        if (codepoint < 0x10000u || codepoint > 0x10ffffu) {
            codepoint = 0xfffdu;
            used = 1;
        }
    }

    *consumed = used;
    return codepoint;
}

uint32_t utf8_decode(const char **cursor)
{
    size_t consumed = 0;
    uint32_t codepoint = decode_utf8_bytes((const unsigned char *)*cursor,
                                           SIZE_MAX,
                                           &consumed);
    *cursor += consumed;
    return codepoint;
}

uint32_t utf8_decode_bytes(const char *text, size_t length, size_t *consumed)
{
    size_t used = 0;
    uint32_t codepoint = decode_utf8_bytes((const unsigned char *)text, length, &used);
    if (consumed != NULL) {
        *consumed = used;
    }
    return codepoint;
}

int unicode_width(uint32_t codepoint)
{
    if (codepoint == 0 || codepoint < 32u ||
        (codepoint >= 0x7fu && codepoint < 0xa0u)) {
        return 0;
    }

    if ((codepoint >= 0x0300u && codepoint <= 0x036fu) ||
        (codepoint >= 0x1ab0u && codepoint <= 0x1affu) ||
        (codepoint >= 0x1dc0u && codepoint <= 0x1dffu) ||
        (codepoint >= 0x20d0u && codepoint <= 0x20ffu) ||
        (codepoint >= 0xfe20u && codepoint <= 0xfe2fu)) {
        return 0;
    }

    if ((codepoint >= 0x1100u && codepoint <= 0x115fu) ||
        codepoint == 0x2329u || codepoint == 0x232au ||
        (codepoint >= 0x2e80u && codepoint <= 0xa4cfu) ||
        (codepoint >= 0xac00u && codepoint <= 0xd7a3u) ||
        (codepoint >= 0xf900u && codepoint <= 0xfaffu) ||
        (codepoint >= 0xfe10u && codepoint <= 0xfe19u) ||
        (codepoint >= 0xfe30u && codepoint <= 0xfe6fu) ||
        (codepoint >= 0xff00u && codepoint <= 0xff60u) ||
        (codepoint >= 0xffe0u && codepoint <= 0xffe6u) ||
        (codepoint >= 0x1f300u && codepoint <= 0x1faffu)) {
        return 2;
    }

    return 1;
}

const char *utf8_skip_columns(const char *text, int columns_to_skip)
{
    while (columns_to_skip > 0 && *text != '\0') {
        columns_to_skip -= unicode_width(utf8_decode(&text));
    }
    return text;
}

void text_append_char(char *buffer, size_t capacity, char character)
{
    size_t length = strlen(buffer);
    if (length + 1 >= capacity) {
        return;
    }
    buffer[length] = character;
    buffer[length + 1] = '\0';
}

void text_erase_last(char *buffer)
{
    size_t length = strlen(buffer);
    if (length > 0) {
        buffer[length - 1] = '\0';
    }
}

int utf8_width(const char *text)
{
    int width = 0;
    while (*text != '\0') {
        width += unicode_width(utf8_decode(&text));
    }
    return width;
}

void screen_fill_rect(Screen *screen,
                             int x,
                             int y,
                             int width,
                             int height,
                             uint32_t codepoint,
                             Style style)
{
    for (int row = 0; row < height; ++row) {
        for (int column = 0; column < width; ++column) {
            screen_write(screen,
                         x + column,
                         y + row,
                         codepoint,
                         (uint8_t)style.foreground,
                         (uint8_t)style.background);
        }
    }
}

int screen_put_codepoint(Screen *screen,
                                int x,
                                int y,
                                uint32_t codepoint,
                                Style style)
{
    int width = unicode_width(codepoint);
    if (width <= 0 || x < 0 || y < 0 || y >= screen->height || x >= screen->width) {
        return 0;
    }

    if (width == 2 && x + 1 >= screen->width) {
        codepoint = '?';
        width = 1;
    }

    screen_write(screen,
                 x,
                 y,
                 codepoint,
                 (uint8_t)style.foreground,
                 (uint8_t)style.background);

    if (width == 2) {
        screen_write(screen,
                     x + 1,
                     y,
                     CELL_WIDE_CONTINUATION,
                     (uint8_t)style.foreground,
                     (uint8_t)style.background);
    }
    return width;
}

int screen_draw_text(Screen *screen,
                            int x,
                            int y,
                            const char *text,
                            int width_limit,
                            Style style)
{
    int used = 0;
    const char *cursor = text;

    while (*cursor != '\0' && used < width_limit) {
        uint32_t codepoint = utf8_decode(&cursor);
        int character_width = unicode_width(codepoint);
        if (character_width == 0) {
            continue;
        }
        if (used + character_width > width_limit) {
            break;
        }

        used += screen_put_codepoint(screen, x + used, y, codepoint, style);
    }
    return used;
}

int screen_draw_text_field(Screen *screen,
                           int x,
                           int y,
                           const char *text,
                           int width,
                           Style style)
{
    if (width <= 0) {
        return 0;
    }

    screen_fill_rect(screen, x, y, width, 1, ' ', style);
    int text_width = utf8_width(text);
    const char *visible = text;
    if (text_width >= width) {
        visible = utf8_skip_columns(text, text_width - width + 1);
    }
    return screen_draw_text(screen, x, y, visible, width, style);
}

void screen_fit_text(Screen *screen,
                            int x,
                            int y,
                            const char *text,
                            int width,
                            Style style)
{
    if (width <= 0) {
        return;
    }
    screen_fill_rect(screen, x, y, width, 1, ' ', style);
    screen_draw_text(screen, x, y, text, width, style);
}

void screen_repeat(Screen *screen,
                          int x,
                          int y,
                          int count,
                          uint32_t codepoint,
                          Style style)
{
    for (int index = 0; index < count; ++index) {
        screen_put_codepoint(screen, x + index, y, codepoint, style);
    }
}



void format_clock(char *output, size_t capacity)
{
    time_t now = time(NULL);
    struct tm local_time;
#ifdef _WIN32
    if (localtime_s(&local_time, &now) != 0) {
#else
    if (localtime_r(&now, &local_time) == NULL) {
#endif
        snprintf(output, capacity, "--:--");
        return;
    }
    strftime(output, capacity, "%H:%M", &local_time);
}



void draw_key_bar(Screen *screen, int row, int columns, const KeyBarItem *items, int item_count)
{
    if (columns <= 0 || item_count <= 0 || items == NULL) {
        return;
    }

    int base_width = columns / item_count;
    int remainder = columns % item_count;
    int x = 0;

    for (int index = 0; index < item_count; ++index) {
        int slot_width = base_width + (index < remainder ? 1 : 0);
        if (slot_width <= 0) {
            continue;
        }

        Style label_style = items[index].enabled ? STYLE_KEY_LABEL : STYLE_KEY_DISABLED;
        int number_width = utf8_width(items[index].number);
        if (number_width > slot_width) {
            number_width = slot_width;
        }

        screen_fill_rect(screen, x, row, number_width, 1, ' ', STYLE_KEY_NUMBER);
        screen_draw_text(screen, x, row, items[index].number, number_width, STYLE_KEY_NUMBER);

        int label_width = slot_width - number_width;
        if (label_width > 0) {
            screen_fit_text(screen,
                            x + number_width,
                            row,
                            items[index].label,
                            label_width,
                            label_style);
        }

        x += slot_width;
    }
}


void draw_dialog_frame(Screen *screen,
                              int x,
                              int y,
                              int dialog_width,
                              int dialog_height,
                              const char *title)
{
    const int inner_width = dialog_width - 2;
    screen_fill_rect(screen, x, y, dialog_width, dialog_height, ' ', STYLE_DIALOG);

    screen_put_codepoint(screen, x, y, U'┌', STYLE_DIALOG);
    screen_repeat(screen, x + 1, y, inner_width, U'─', STYLE_DIALOG);
    screen_put_codepoint(screen, x + dialog_width - 1, y, U'┐', STYLE_DIALOG);

    int title_width = utf8_width(title);
    if (title_width > inner_width - 2) {
        title_width = inner_width - 2;
    }
    screen_draw_text(screen, x + 2, y, title, title_width, STYLE_DIALOG_TITLE);

    for (int row = 1; row < dialog_height - 1; ++row) {
        screen_put_codepoint(screen, x, y + row, U'│', STYLE_DIALOG);
        screen_put_codepoint(screen, x + dialog_width - 1, y + row, U'│', STYLE_DIALOG);
    }

    screen_put_codepoint(screen, x, y + dialog_height - 1, U'└', STYLE_DIALOG);
    screen_repeat(screen, x + 1, y + dialog_height - 1, inner_width, U'─', STYLE_DIALOG);
    screen_put_codepoint(screen, x + dialog_width - 1, y + dialog_height - 1, U'┘', STYLE_DIALOG);
}
