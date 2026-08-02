#ifndef TINYFM_TEXTUI_H
#define TINYFM_TEXTUI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "terminal.h"

typedef struct {
    Color foreground;
    Color background;
} Style;

typedef struct {
    const char *number;
    const char *label;
    bool enabled;
} KeyBarItem;

extern const Style STYLE_PANEL;
extern const Style STYLE_BORDER;
extern const Style STYLE_HEADER;
extern const Style STYLE_ACTIVE_TITLE;
extern const Style STYLE_DIRECTORY;
extern const Style STYLE_FILE;
extern const Style STYLE_EXECUTABLE;
extern const Style STYLE_ARCHIVE;
extern const Style STYLE_TEMPORARY;
extern const Style STYLE_HIDDEN;
extern const Style STYLE_SELECTED;
extern const Style STYLE_MARKED;
extern const Style STYLE_MARKED_SELECTED;
extern const Style STYLE_COMMAND;
extern const Style STYLE_KEY_NUMBER;
extern const Style STYLE_KEY_LABEL;
extern const Style STYLE_KEY_DISABLED;
extern const Style STYLE_DIALOG;
extern const Style STYLE_DIALOG_TITLE;
extern const Style STYLE_DIALOG_FIELD;

uint32_t utf8_decode(const char **cursor);
uint32_t utf8_decode_bytes(const char *text, size_t length, size_t *consumed);
int unicode_width(uint32_t codepoint);
const char *utf8_skip_columns(const char *text, int columns_to_skip);
void text_append_char(char *buffer, size_t capacity, char character);
void text_erase_last(char *buffer);
int utf8_width(const char *text);

void screen_fill_rect(Screen *screen,
                      int x,
                      int y,
                      int width,
                      int height,
                      uint32_t codepoint,
                      Style style);
int screen_put_codepoint(Screen *screen, int x, int y, uint32_t codepoint, Style style);
int screen_draw_text(Screen *screen, int x, int y, const char *text, int width_limit, Style style);
int screen_draw_text_field(Screen *screen,
                           int x,
                           int y,
                           const char *text,
                           int width,
                           Style style);
void screen_fit_text(Screen *screen, int x, int y, const char *text, int width, Style style);
void screen_repeat(Screen *screen, int x, int y, int count, uint32_t codepoint, Style style);

void format_clock(char *output, size_t capacity);
void draw_key_bar(Screen *screen, int row, int columns, const KeyBarItem *items, int item_count);
void draw_dialog_frame(Screen *screen,
                       int x,
                       int y,
                       int dialog_width,
                       int dialog_height,
                       const char *title);

#endif
