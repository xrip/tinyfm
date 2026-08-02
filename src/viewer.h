#ifndef TINYFM_VIEWER_H
#define TINYFM_VIEWER_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "config.h"
#include "scratch.h"
#include "terminal.h"

typedef enum {
    VIEWER_STAY = 0,
    VIEWER_CLOSE,
    VIEWER_QUIT,
    VIEWER_ASK_SAVE
} ViewerAction;

typedef struct {
    FILE *file;
    uint64_t file_size;
    uint64_t top_offset;
    uint64_t window_offset;
    size_t window_length;
    char window[VIEWER_WINDOW_BYTES];
    size_t left_column;
    char path[PATH_MAX];
    bool open;
    bool wrap;
    bool crlf;

    bool editing;
    bool overwrite;
    bool dirty;
    bool line_readonly;
    bool line_loaded;
    uint64_t line_start;
    uint64_t line_end;
    size_t line_length;
    size_t cursor_byte;
    size_t preferred_col;
    int cursor_row;
    int cursor_x;
    char line[EDIT_LINE_BYTES];
    char status[STATUS_CAPACITY];

    /* Editor-only: entire file loaded into memory. Disk is touched only
     * on explicit save (F2 or save dialog). Disabled in embedded profile. */
    char *edit_buf;
    size_t edit_len;
    size_t edit_cap;
    bool file_dirty;
} Viewer;

void viewer_close(Viewer *viewer);
bool viewer_open(Viewer *viewer, const char *path, bool editing);
bool viewer_draw(Viewer *viewer,
                 Terminal *terminal,
                 Screen *screen,
                 Scratch *scratch);
ViewerAction viewer_handle_key(Viewer *viewer, Input input, int columns, int rows);
bool viewer_commit_line(Viewer *viewer);
bool viewer_save(Viewer *viewer);
void viewer_drop_line(Viewer *viewer);
bool viewer_is_editing(const Viewer *viewer);
bool viewer_is_dirty(const Viewer *viewer);

#endif
