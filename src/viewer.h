#ifndef TINYFM_VIEWER_H
#define TINYFM_VIEWER_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "config.h"
#include "scratch.h"
#include "terminal.h"
#if TINYFM_EDITOR
#include "syntax.h"
#endif

typedef enum {
    VIEWER_STAY = 0,
    VIEWER_CLOSE,
    VIEWER_QUIT,
    VIEWER_ASK_SAVE,     /* ask about unsaved changes, then leave the editor */
    VIEWER_ASK_SAVE_QUIT /* the same, and end the program after that */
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
    uint64_t match_offset;
    char search_pattern[SEARCH_PATTERN_BYTES];
    bool open : 1;
    bool wrap : 1;
    bool search_open : 1;
    bool search_failed : 1;
    bool match_valid : 1;

#if TINYFM_EDITOR
    /* Editor state. The whole file is read into edit_buf when editing
     * starts, every change stays there, and the disk is written only on an
     * explicit save. The line under the cursor lives in `line` until the
     * cursor leaves it, when it is written back into edit_buf. */
    bool editing;
    bool overwrite;
    bool crlf;
    bool dirty;      /* `line` differs from edit_buf */
    bool file_dirty; /* edit_buf differs from the file on disk */
    bool line_readonly;
    bool line_loaded;
    uint64_t line_start;
    uint64_t line_end;
    size_t line_length;
    size_t cursor_byte;
    size_t preferred_col;
    char line[EDIT_LINE_BYTES];
    char status[STATUS_CAPACITY];
    char *edit_buf;
    size_t edit_len;
    size_t edit_cap;
    SyntaxHighlighter syntax;
#endif
} Viewer;

void viewer_close(Viewer *viewer);
bool viewer_open(Viewer *viewer, const char *path, bool editing);
bool viewer_draw(Viewer *viewer,
                 Terminal *terminal,
                 Screen *screen,
                 Scratch *scratch);
ViewerAction viewer_handle_key(Viewer *viewer, Input input, int columns, int rows);
bool viewer_is_editing(const Viewer *viewer);

#if TINYFM_EDITOR
bool viewer_commit_line(Viewer *viewer);
bool viewer_save(Viewer *viewer);
#endif

#endif
