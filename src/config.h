#ifndef TINYFM_CONFIG_H
#define TINYFM_CONFIG_H

#include <stddef.h>

#ifndef TINYFM_EMBEDDED_PROFILE
#define TINYFM_EMBEDDED_PROFILE 1
#endif

/* The line editor holds the whole file in RAM, which does not fit the
 * embedded RAM contract, so it is built only in the desktop profile. */
#if TINYFM_EMBEDDED_PROFILE
#define TINYFM_EDITOR 0
#else
#define TINYFM_EDITOR 1
#endif

#if TINYFM_EMBEDDED_PROFILE
/* Long paths cost RAM in every panel and operation. */
#if !defined(PATH_MAX) || PATH_MAX > 192
#ifdef PATH_MAX
#undef PATH_MAX
#endif
#define PATH_MAX 192
#endif
#define STATUS_CAPACITY 128u
#define COMMAND_CAPACITY 256u
#define DIALOG_TEXT_CAPACITY 128u
#define PANEL_MAX_ENTRIES 64u
#define PANEL_NAME_BYTES 2048u
#define ROOT_CAPACITY 8
#define ROOT_PATH_CAPACITY 16
/* One copy buffer at a time, sized for a 6 KiB stack. A level of the tree
 * walk costs about 240 bytes there, so 12 levels stay well inside it. */
#define COPY_BUFFER_BYTES 256u
#define COPY_MAX_DEPTH 12u
#define VIEWER_WINDOW_BYTES 512u
#else
/* Force one path width in every translation unit. Windows headers set
 * PATH_MAX to 260 before config.h is included, so a plain #ifndef would
 * give different struct sizes across files (an ODR violation that corrupts
 * the embedded App.viewer). Always override to the same value. */
#ifdef PATH_MAX
#undef PATH_MAX
#endif
#define PATH_MAX 4096
#define STATUS_CAPACITY 256u
#define COMMAND_CAPACITY 1024u
#define DIALOG_TEXT_CAPACITY 256u
#define PANEL_CURSOR_MEMORY 32u
#define ROOT_CAPACITY 32
#define ROOT_PATH_CAPACITY 64
#define COPY_BUFFER_BYTES (8u * 1024u)
#define COPY_MAX_DEPTH 64u
#define VIEWER_WINDOW_BYTES 8192u
#define EDIT_LINE_BYTES 4096u
#endif

#define CLOCK_UPDATE_MS 1000
#define MIN_COLUMNS 60
#define MIN_ROWS 14
#define DIALOG_PREFERRED_WIDTH 50
#define DIALOG_MIN_WIDTH 20
#define DIALOG_HEIGHT_WITH_BODY 7
#define DIALOG_HEIGHT_SIMPLE 5
#define FAST_FIND_WIDTH 22
#define FAST_FIND_HEIGHT 3
#define FAST_FIND_FIELD_WIDTH 18
#define SEARCH_PATTERN_BYTES 64u
#define DRIVE_ITEM_WIDTH 4
#define MIN_SCRATCH_BYTES 9600u
#define ALIGN_SIZE(size, alignment) (((size) + (alignment) - 1u) & ~((alignment) - 1u))

#endif
