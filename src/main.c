#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700

#include "scratch.h"
#include "terminal.h"
#include "tinyfm.h"
#if TINYFM_ZIP_SUPPORT
#include "zip.h"
#endif

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#if TINYFM_SHELL_SUPPORT
#include <shellapi.h>
#endif
#include <direct.h>
#include <wchar.h>
#else
#if TINYFM_SHELL_SUPPORT
#include <sys/wait.h>
#endif
#include <unistd.h>
#endif

#ifndef TINYFM_EMBEDDED_PROFILE
#define TINYFM_EMBEDDED_PROFILE 1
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
#define VIEWER_MAX_BYTES 3072u
#define PANEL_MAX_ENTRIES 64u
#define PANEL_NAME_BYTES 2048u
#define ROOT_CAPACITY 8
#define ROOT_PATH_CAPACITY 16
/* One copy buffer at a time, sized for a 6 KiB stack. A level of the tree
 * walk costs about 240 bytes there, so 12 levels stay well inside it. */
#define COPY_BUFFER_BYTES 256u
#define COPY_MAX_DEPTH 12u
#else
#ifndef PATH_MAX
#define PATH_MAX 4096
#endif
#define STATUS_CAPACITY 256u
#define COMMAND_CAPACITY 1024u
#define DIALOG_TEXT_CAPACITY 256u
#define VIEWER_MAX_BYTES (8u * 1024u * 1024u)
#define PANEL_CURSOR_MEMORY 32u
#define ROOT_CAPACITY 32
#define ROOT_PATH_CAPACITY 64
#define COPY_BUFFER_BYTES (8u * 1024u)
#define COPY_MAX_DEPTH 64u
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
#define DRIVE_ITEM_WIDTH 4
#define MIN_SCRATCH_BYTES 9600u
#define ALIGN_SIZE(size, alignment) (((size) + (alignment) - 1u) & ~((alignment) - 1u))

typedef enum {
    ENTRY_PARENT,
    ENTRY_DIRECTORY,
    ENTRY_FILE
} EntryKind;

typedef enum {
    SORT_BY_NAME = 0,
    SORT_BY_EXTENSION,
    SORT_BY_WRITE_TIME,
    SORT_BY_SIZE,
    SORT_UNSORTED,
#if !TINYFM_EMBEDDED_PROFILE
    SORT_BY_CREATION_TIME,
    SORT_BY_ACCESS_TIME
#endif
} SortMode;

typedef struct {
    char *name;
    int64_t size;
    time_t modified_at;
#if !TINYFM_EMBEDDED_PROFILE
    time_t created_at;
    time_t accessed_at;
#endif
    size_t load_index;
    EntryKind kind;
    /* Bit fields: one entry per listed file, so every byte counts in embedded. */
    bool size_known : 1;
    bool executable : 1;
    bool hidden : 1;
    bool system_file : 1;
    bool marked : 1;
} FileEntry;

#if !TINYFM_EMBEDDED_PROFILE
typedef struct {
    char *path;
    char *name;
} CursorMemory;
#endif

typedef struct {
#if TINYFM_ZIP_SUPPORT
    Scratch *scratch;
#endif
    char path[PATH_MAX];
#if TINYFM_ZIP_SUPPORT
    char zip_path[PATH_MAX];
    char zip_prefix[PATH_MAX];
#endif
#if TINYFM_EMBEDDED_PROFILE
    FileEntry entries[PANEL_MAX_ENTRIES];
    char name_arena[PANEL_NAME_BYTES];
    size_t name_arena_used;
#else
    FileEntry *entries;
    size_t entry_capacity;
#endif
    size_t entry_count;
    size_t selected;
    size_t directory_count;
    size_t file_count;
    int64_t total_file_size;
    char status[STATUS_CAPACITY];
    bool show_hidden;
    bool truncated;
    SortMode sort_mode;
    bool sort_reverse;
#if !TINYFM_EMBEDDED_PROFILE
    CursorMemory cursor_memory[PANEL_CURSOR_MEMORY];
    size_t cursor_memory_count;
#endif
} Panel;

typedef struct {
    Color foreground;
    Color background;
} Style;

typedef struct {
    const char *text;
    size_t length;
} ViewerLine;

typedef struct {
#if TINYFM_EMBEDDED_PROFILE
    char data[VIEWER_MAX_BYTES + 1u];
#else
    char *data;
    ViewerLine *lines;
#endif
    size_t byte_size;
    size_t line_count;
    size_t top_line;
    size_t left_column;
    char path[PATH_MAX];
    bool open;
    bool wrap;
} Viewer;

typedef enum {
    DIALOG_NONE = 0,
    DIALOG_MAKE_FOLDER,
    DIALOG_RENAME,
    DIALOG_DELETE,
    DIALOG_COPY,
    DIALOG_MOVE,
    DIALOG_OVERWRITE,
    DIALOG_QUIT,
    DIALOG_CHANGE_DRIVE,
    DIALOG_FAST_FIND
} DialogKind;

typedef struct {
    DialogKind kind;
    char text[DIALOG_TEXT_CAPACITY];
    int target_panel;
    char roots[ROOT_CAPACITY][ROOT_PATH_CAPACITY];
    int root_count;
    int selected;
} Dialog;

/* A copy or move in progress. It pauses whenever an overwrite needs an answer,
 * so the state must survive between key presses. */
typedef struct {
    bool move;
    size_t index;
    size_t marked_count;
    size_t done_count;
    bool overwrite_all;     /* "A": overwrite this one and every later one */
    bool overwrite_current; /* "Y": overwrite the entry at index only */
#if !TINYFM_EMBEDDED_PROFILE
    char target_directory[PATH_MAX]; /* Embedded always uses the other panel. */
#endif
} Transfer;

typedef struct {
    Scratch scratch;
    Terminal terminal;
    Screen screen;
    Panel panels[2];
    Viewer viewer;
    Dialog dialog;
    Transfer transfer;
    int active_panel;
    bool running;
#if TINYFM_SHELL_SUPPORT
    char command[COMMAND_CAPACITY];
#endif
} App;

#if TINYFM_EMBEDDED_PROFILE
_Static_assert(TINYFM_HEAP_BYTES + TINYFM_STACK_BYTES +
                   TINYFM_ALLOCATOR_OVERHEAD_BYTES == TINYFM_RAM_BYTES,
               "RAM parts must match the total RAM budget");
_Static_assert(TINYFM_RAM_BYTES <= 32768, "RAM budget must be at most 32 KiB");
_Static_assert(ALIGN_SIZE(sizeof(App), _Alignof(max_align_t)) + MIN_SCRATCH_BYTES <=
                   TINYFM_HEAP_BYTES,
               "App and scratch must fit in the app heap budget");
#endif

static const Style STYLE_PANEL = {COLOR_WHITE, COLOR_BLUE};
static const Style STYLE_BORDER = {COLOR_LIGHT_CYAN, COLOR_BLUE};
static const Style STYLE_HEADER = {COLOR_BRIGHT_YELLOW, COLOR_BLUE};
static const Style STYLE_ACTIVE_TITLE = {COLOR_BLACK, COLOR_CYAN};
/* FAR Default Highlighting (nc5pal2) on blue panels. */
static const Style STYLE_DIRECTORY = {COLOR_WHITE, COLOR_BLUE};
static const Style STYLE_FILE = {COLOR_LIGHT_CYAN, COLOR_BLUE};
static const Style STYLE_EXECUTABLE = {COLOR_LIGHT_GREEN, COLOR_BLUE};
static const Style STYLE_ARCHIVE = {COLOR_LIGHT_RED, COLOR_BLUE};
static const Style STYLE_TEMPORARY = {COLOR_YELLOW, COLOR_BLUE};
static const Style STYLE_HIDDEN = {COLOR_CYAN, COLOR_BLUE};
static const Style STYLE_SELECTED = {COLOR_BLACK, COLOR_CYAN};
/* FAR marks in yellow and keeps that yellow under the cursor. */
static const Style STYLE_MARKED = {COLOR_BRIGHT_YELLOW, COLOR_BLUE};
static const Style STYLE_MARKED_SELECTED = {COLOR_BRIGHT_YELLOW, COLOR_CYAN};
static const Style STYLE_COMMAND = {COLOR_WHITE, COLOR_BLACK};
static const Style STYLE_KEY_NUMBER = {COLOR_WHITE, COLOR_BLACK};
static const Style STYLE_KEY_LABEL = {COLOR_BLACK, COLOR_CYAN};
static const Style STYLE_KEY_DISABLED = {COLOR_DARK_GRAY, COLOR_CYAN};
static const Style STYLE_DIALOG = {COLOR_BLACK, COLOR_LIGHT_GRAY};
static const Style STYLE_DIALOG_TITLE = {COLOR_BRIGHT_YELLOW, COLOR_LIGHT_GRAY};
static const Style STYLE_DIALOG_FIELD = {COLOR_WHITE, COLOR_BLACK};

#if !TINYFM_EMBEDDED_PROFILE
static char *duplicate_string(const char *source)
{
    size_t length = strlen(source) + 1u;
    char *copy = malloc(length);
    if (copy != NULL) {
        memcpy(copy, source, length);
    }
    return copy;
}
#endif

static uint32_t utf8_decode(const char **cursor)
{
    const unsigned char *text = (const unsigned char *)*cursor;
    uint32_t codepoint = 0xfffdu;
    size_t length = 1;

    if (text[0] < 0x80u) {
        codepoint = text[0];
    } else if ((text[0] & 0xe0u) == 0xc0u &&
               text[1] != 0 && (text[1] & 0xc0u) == 0x80u) {
        codepoint = ((uint32_t)(text[0] & 0x1fu) << 6u) |
                    (uint32_t)(text[1] & 0x3fu);
        length = 2;
        if (codepoint < 0x80u) {
            codepoint = 0xfffdu;
            length = 1;
        }
    } else if ((text[0] & 0xf0u) == 0xe0u &&
               text[1] != 0 && text[2] != 0 &&
               (text[1] & 0xc0u) == 0x80u &&
               (text[2] & 0xc0u) == 0x80u) {
        codepoint = ((uint32_t)(text[0] & 0x0fu) << 12u) |
                    ((uint32_t)(text[1] & 0x3fu) << 6u) |
                    (uint32_t)(text[2] & 0x3fu);
        length = 3;
        if (codepoint < 0x800u || (codepoint >= 0xd800u && codepoint <= 0xdfffu)) {
            codepoint = 0xfffdu;
            length = 1;
        }
    } else if ((text[0] & 0xf8u) == 0xf0u &&
               text[1] != 0 && text[2] != 0 && text[3] != 0 &&
               (text[1] & 0xc0u) == 0x80u &&
               (text[2] & 0xc0u) == 0x80u &&
               (text[3] & 0xc0u) == 0x80u) {
        codepoint = ((uint32_t)(text[0] & 0x07u) << 18u) |
                    ((uint32_t)(text[1] & 0x3fu) << 12u) |
                    ((uint32_t)(text[2] & 0x3fu) << 6u) |
                    (uint32_t)(text[3] & 0x3fu);
        length = 4;
        if (codepoint < 0x10000u || codepoint > 0x10ffffu) {
            codepoint = 0xfffdu;
            length = 1;
        }
    }

    *cursor += length;
    return codepoint;
}

static int unicode_width(uint32_t codepoint)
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

static const char *utf8_skip_columns(const char *text, int columns_to_skip)
{
    while (columns_to_skip > 0 && *text != '\0') {
        columns_to_skip -= unicode_width(utf8_decode(&text));
    }
    return text;
}

static void text_append_char(char *buffer, size_t capacity, char character)
{
    size_t length = strlen(buffer);
    if (length + 1 >= capacity) {
        return;
    }
    buffer[length] = character;
    buffer[length + 1] = '\0';
}

static void text_erase_last(char *buffer)
{
    size_t length = strlen(buffer);
    if (length > 0) {
        buffer[length - 1] = '\0';
    }
}

static int utf8_width(const char *text)
{
    int width = 0;
    while (*text != '\0') {
        width += unicode_width(utf8_decode(&text));
    }
    return width;
}

static void screen_fill_rect(Screen *screen,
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

static int screen_put_codepoint(Screen *screen,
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

static int screen_draw_text(Screen *screen,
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

static void screen_fit_text(Screen *screen,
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

static void screen_repeat(Screen *screen,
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

static void panel_set_status(Panel *panel, const char *format, ...)
    __attribute__((format(printf, 2, 3)));

static void panel_set_status(Panel *panel, const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(panel->status, sizeof(panel->status), format, arguments);
    va_end(arguments);
}

static bool path_is_root(const char *path)
{
#ifdef _WIN32
    return strlen(path) == 3 && isalpha((unsigned char)path[0]) && path[1] == ':' &&
           (path[2] == '\\' || path[2] == '/');
#else
    return strcmp(path, "/") == 0;
#endif
}

static char path_separator(void)
{
#ifdef _WIN32
    return '\\';
#else
    return '/';
#endif
}

/* Adds one name to a path already in the buffer. A tree walk can push and cut
 * back the same buffer instead of carrying a fresh path down every level. */
static bool path_push(char *path, size_t capacity, const char *name)
{
    size_t length = strlen(path);
    size_t left = capacity - length;
    bool has_separator = length > 0 &&
                         (path[length - 1] == '/' || path[length - 1] == '\\');

    int written = has_separator
                ? snprintf(path + length, left, "%s", name)
                : snprintf(path + length, left, "%c%s", path_separator(), name);
    return written >= 0 && (size_t)written < left;
}

static bool path_join(char *output, size_t capacity, const char *directory, const char *name)
{
    int written = snprintf(output, capacity, "%s", directory);
    return written >= 0 && (size_t)written < capacity &&
           path_push(output, capacity, name);
}

#ifdef _WIN32
/* FILETIME is 100ns ticks from 1601-01-01; Unix time is seconds from 1970-01-01. */
#define FILETIME_UNIX_EPOCH 116444736000000000ULL
#define FILETIME_TICKS_PER_SECOND 10000000ULL

static bool utf8_to_wide(const char *utf8, wchar_t *wide, size_t capacity)
{
    return capacity > 0 &&
           MultiByteToWideChar(CP_UTF8, 0, utf8, -1, wide, (int)capacity) > 0;
}

static bool wide_to_utf8(const wchar_t *wide, char *utf8, size_t capacity)
{
    return capacity > 0 &&
           WideCharToMultiByte(CP_UTF8, 0, wide, -1, utf8, (int)capacity, NULL, NULL) > 0;
}

static time_t filetime_to_time_t(FILETIME file_time)
{
    ULARGE_INTEGER value;
    value.LowPart = file_time.dwLowDateTime;
    value.HighPart = file_time.dwHighDateTime;
    if (value.QuadPart < FILETIME_UNIX_EPOCH) {
        return 0;
    }
    return (time_t)((value.QuadPart - FILETIME_UNIX_EPOCH) / FILETIME_TICKS_PER_SECOND);
}

static bool wide_find_pattern(const wchar_t *directory, wchar_t *pattern, size_t capacity)
{
    size_t length = wcslen(directory);
    if (length + 3u >= capacity) {
        return false;
    }

    wcscpy(pattern, directory);
    if (length > 0 && pattern[length - 1] != L'\\' && pattern[length - 1] != L'/') {
        pattern[length++] = L'\\';
        pattern[length] = L'\0';
    }
    wcscat(pattern, L"*");
    return true;
}

static FILE *fopen_utf8(const char *path, const char *mode)
{
    wchar_t wide_path[PATH_MAX];
    wchar_t wide_mode[16];
    if (!utf8_to_wide(path, wide_path, PATH_MAX) ||
        !utf8_to_wide(mode, wide_mode, sizeof(wide_mode) / sizeof(wide_mode[0]))) {
        return NULL;
    }
    return _wfopen(wide_path, wide_mode);
}
#else
static FILE *fopen_utf8(const char *path, const char *mode)
{
    return fopen(path, mode);
}
#endif

static bool canonicalize_path(const char *input, char *output, size_t capacity)
{
#ifdef _WIN32
    wchar_t wide_input[PATH_MAX];
    wchar_t wide_output[PATH_MAX];
    if (!utf8_to_wide(input, wide_input, PATH_MAX)) {
        return false;
    }
    if (_wfullpath(wide_output, wide_input, PATH_MAX) == NULL) {
        return false;
    }
    return wide_to_utf8(wide_output, output, capacity);
#else
    (void)capacity;
    return realpath(input, output) != NULL;
#endif
}

static bool name_has_extension(const char *name, const char *extension)
{
    size_t name_length = strlen(name);
    size_t extension_length = strlen(extension);
    if (name_length < extension_length) {
        return false;
    }

    const char *suffix = name + name_length - extension_length;
    for (size_t index = 0; index < extension_length; ++index) {
        if (tolower((unsigned char)suffix[index]) !=
            tolower((unsigned char)extension[index])) {
            return false;
        }
    }
    return true;
}

static bool name_has_any_extension(const char *name, const char *const *extensions)
{
    for (size_t index = 0; extensions[index] != NULL; ++index) {
        if (name_has_extension(name, extensions[index])) {
            return true;
        }
    }
    return false;
}

/* FAR <arc> / common archives (FarEng.hlf + usual extras). */
static bool file_is_archive(const char *name)
{
    static const char *const extensions[] = {
        ".rar", ".zip", ".7z", ".cab", ".tar", ".gz", ".tgz", ".bz2", ".tbz",
        ".xz", ".zst", ".z", ".j", ".jar", ".iso", ".lzh", ".lha", ".arj",
        ".apk", ".whl", NULL
    };
    return name_has_any_extension(name, extensions);
}

/* FAR <temp>. */
static bool file_is_temporary(const char *name)
{
    static const char *const extensions[] = {".tmp", ".temp", ".bak", ".old", NULL};
    size_t length = strlen(name);
    return name_has_any_extension(name, extensions) ||
           (length > 0 && name[length - 1] == '~');
}

static bool file_is_executable(const char *name, mode_t mode)
{
#ifdef _WIN32
    (void)mode;
    static const char *const extensions[] = {".exe", ".com", ".bat", ".cmd", NULL};
    return name_has_any_extension(name, extensions);
#else
    /* +x alone is not enough: WSL/NTFS often sets it on every file. */
    if ((mode & (S_IXUSR | S_IXGRP | S_IXOTH)) == 0) {
        return false;
    }
    const char *dot = strrchr(name, '.');
    if (dot == NULL || dot == name) {
        return true;
    }
    static const char *const extensions[] = {
        ".sh", ".bash", ".run", ".out", ".bin", ".py", ".pl", ".rb",
        ".exe", ".com", ".bat", ".cmd", NULL
    };
    return name_has_any_extension(name, extensions);
#endif
}

static bool panel_in_zip(const Panel *panel)
{
#if TINYFM_ZIP_SUPPORT
    return panel->zip_path[0] != '\0';
#else
    (void)panel;
    return false;
#endif
}

#if TINYFM_ZIP_SUPPORT
static bool file_is_zip(const char *name)
{
    return name_has_extension(name, ".zip");
}
#endif

#if TINYFM_ZIP_SUPPORT
static void panel_clear_zip(Panel *panel)
{
    panel->zip_path[0] = '\0';
    panel->zip_prefix[0] = '\0';
}
#endif

static void panel_format_location(const Panel *panel, char *output, size_t capacity)
{
    if (capacity == 0) {
        return;
    }
#if TINYFM_ZIP_SUPPORT
    if (panel->zip_prefix[0] != '\0') {
        size_t used = 0;
        for (const char *path = panel->path; *path != '\0' && used + 1u < capacity; ++path) {
            output[used++] = *path;
        }
        if (used + 1u < capacity) {
            output[used++] = path_separator();
        }
        for (const char *prefix = panel->zip_prefix; *prefix != '\0' && used + 1u < capacity;) {
            char character = *prefix++;
            if (*prefix == '\0' && (character == '/' || character == '\\')) {
                break;
            }
            if (character == '/') {
                character = path_separator();
            }
            output[used++] = character;
        }
        output[used] = '\0';
        return;
    }
#endif

    snprintf(output, capacity, "%s", panel->path);
}

#if TINYFM_ZIP_SUPPORT
static const char *path_base_name(const char *path)
{
    const char *slash = strrchr(path, '/');
    const char *backslash = strrchr(path, '\\');
    const char *last = slash;
    if (backslash != NULL && (last == NULL || backslash > last)) {
        last = backslash;
    }
    return last == NULL ? path : last + 1;
}
#endif

static char *panel_intern_name(Panel *panel, const char *source)
{
#if TINYFM_EMBEDDED_PROFILE
    size_t length = strlen(source) + 1u;
    if (length > PANEL_NAME_BYTES - panel->name_arena_used) {
        panel->truncated = true;
        return NULL;
    }
    char *copy = panel->name_arena + panel->name_arena_used;
    memcpy(copy, source, length);
    panel->name_arena_used += length;
    return copy;
#else
    (void)panel;
    return duplicate_string(source);
#endif
}

#ifdef _WIN32
static char *panel_intern_wide_name(Panel *panel, const wchar_t *wide)
{
    char utf8[PATH_MAX];
    if (!wide_to_utf8(wide, utf8, sizeof(utf8))) {
        return NULL;
    }
    return panel_intern_name(panel, utf8);
}
#endif

static void panel_clear_entries(Panel *panel)
{
#if TINYFM_EMBEDDED_PROFILE
    panel->name_arena_used = 0;
#else
    for (size_t index = 0; index < panel->entry_count; ++index) {
        free(panel->entries[index].name);
    }
    free(panel->entries);
    panel->entries = NULL;
    panel->entry_capacity = 0;
#endif
    panel->entry_count = 0;
    panel->directory_count = 0;
    panel->file_count = 0;
    panel->total_file_size = 0;
    panel->truncated = false;
}

/* Embedded binds no marking keys, so every batch path folds away to the
 * cursor entry and the callers need no profile test of their own. */
static size_t panel_marked_count(const Panel *panel)
{
#if TINYFM_EMBEDDED_PROFILE
    (void)panel;
    return 0;
#else
    size_t count = 0;
    for (size_t index = 0; index < panel->entry_count; ++index) {
        if (panel->entries[index].kind != ENTRY_PARENT && panel->entries[index].marked) {
            ++count;
        }
    }
    return count;
#endif
}

/* FAR reports what the marked set adds up to, not just how many entries. */
static int64_t panel_marked_size(const Panel *panel)
{
#if TINYFM_EMBEDDED_PROFILE
    (void)panel;
    return 0;
#else
    int64_t total = 0;
    for (size_t index = 0; index < panel->entry_count; ++index) {
        const FileEntry *entry = &panel->entries[index];
        if (entry->kind != ENTRY_PARENT && entry->marked && entry->size_known) {
            total += entry->size;
        }
    }
    return total;
#endif
}

static bool panel_add_entry(Panel *panel, FileEntry entry)
{
#if TINYFM_EMBEDDED_PROFILE
    if (panel->entry_count >= PANEL_MAX_ENTRIES) {
        panel->truncated = true;
        return false;
    }
#else
    if (panel->entry_count == panel->entry_capacity) {
        size_t capacity = panel->entry_capacity == 0 ? 64u : panel->entry_capacity * 2u;
        if (capacity < panel->entry_capacity ||
            capacity > SIZE_MAX / sizeof(*panel->entries)) {
            return false;
        }
        FileEntry *entries = realloc(panel->entries, capacity * sizeof(*entries));
        if (entries == NULL) {
            return false;
        }
        panel->entries = entries;
        panel->entry_capacity = capacity;
    }
#endif

    entry.load_index = panel->entry_count;
    panel->entries[panel->entry_count++] = entry;
    return true;
}

static bool panel_add_content_entry(Panel *panel, FileEntry entry)
{
    if (entry.name == NULL || !panel_add_entry(panel, entry)) {
#if !TINYFM_EMBEDDED_PROFILE
        free(entry.name);
#endif
        return false;
    }

    if (entry.kind == ENTRY_DIRECTORY) {
        ++panel->directory_count;
    } else {
        ++panel->file_count;
        panel->total_file_size += entry.size;
    }
    return true;
}

static int compare_names(const char *left, const char *right)
{
    while (*left != '\0' && *right != '\0') {
        int left_character = tolower((unsigned char)*left);
        int right_character = tolower((unsigned char)*right);
        if (left_character != right_character) {
            return left_character - right_character;
        }
        ++left;
        ++right;
    }
    return (unsigned char)*left - (unsigned char)*right;
}

#ifndef _WIN32
static void file_attributes(const char *full_path,
                            const char *name,
                            bool *hidden,
                            bool *system_file)
{
    (void)full_path;
    *hidden = name[0] == '.';
    *system_file = false;
}
#endif

/* Order matches SortMode / FAR Ctrl+F3..F9 letters. */
static const char SORT_LETTERS[] = {
    'n', 'e', 'w', 's', 'u',
#if !TINYFM_EMBEDDED_PROFILE
    'c', 'a'
#endif
};
#if TINYFM_EMBEDDED_PROFILE
_Static_assert(sizeof(SORT_LETTERS) == (size_t)SORT_UNSORTED + 1u,
#else
_Static_assert(sizeof(SORT_LETTERS) == (size_t)SORT_BY_ACCESS_TIME + 1u,
#endif
               "SORT_LETTERS must match SortMode");

static const char *file_extension(const char *name)
{
    const char *dot = strrchr(name, '.');
    if (dot == NULL || dot == name) {
        return "";
    }
    return dot + 1;
}

static int compare_ordered(int64_t left, int64_t right)
{
    return (left > right) - (left < right);
}

static int compare_entries(const Panel *panel, const FileEntry *left, const FileEntry *right)
{
    if (left->kind != right->kind) {
        return (int)left->kind - (int)right->kind;
    }

    int result = 0;
    switch (panel->sort_mode) {
        case SORT_BY_EXTENSION:
            result = compare_names(file_extension(left->name), file_extension(right->name));
            break;
        case SORT_BY_WRITE_TIME:
            result = compare_ordered((int64_t)left->modified_at, (int64_t)right->modified_at);
            break;
        case SORT_BY_SIZE:
            result = compare_ordered(left->size, right->size);
            break;
        case SORT_UNSORTED:
            result = compare_ordered((int64_t)left->load_index, (int64_t)right->load_index);
            break;
#if !TINYFM_EMBEDDED_PROFILE
        case SORT_BY_CREATION_TIME:
            result = compare_ordered((int64_t)left->created_at, (int64_t)right->created_at);
            break;
        case SORT_BY_ACCESS_TIME:
            result = compare_ordered((int64_t)left->accessed_at, (int64_t)right->accessed_at);
            break;
#endif
        case SORT_BY_NAME:
            result = compare_names(left->name, right->name);
            break;
    }

    if (result == 0 && panel->sort_mode != SORT_BY_NAME &&
        panel->sort_mode != SORT_UNSORTED) {
        result = compare_names(left->name, right->name);
    }
    if (panel->sort_reverse) {
        result = -result;
    }
    return result;
}

static void panel_apply_sort(Panel *panel)
{
    if (panel->entry_count <= 1) {
        return;
    }
    for (size_t index = 1; index < panel->entry_count; ++index) {
        FileEntry entry = panel->entries[index];
        size_t insertion = index;
        while (insertion > 0 &&
               compare_entries(panel, &entry, &panel->entries[insertion - 1u]) < 0) {
            panel->entries[insertion] = panel->entries[insertion - 1u];
            --insertion;
        }
        panel->entries[insertion] = entry;
    }
}

static char panel_sort_letter(const Panel *panel)
{
    char letter = SORT_LETTERS[panel->sort_mode];
    if (panel->sort_reverse) {
        letter = (char)toupper((unsigned char)letter);
    }
    return letter;
}

static void panel_set_sort_mode(Panel *panel, SortMode mode)
{
    if (panel->sort_mode == mode) {
        panel->sort_reverse = !panel->sort_reverse;
    } else {
        panel->sort_mode = mode;
        panel->sort_reverse = mode == SORT_BY_WRITE_TIME || mode == SORT_BY_SIZE
#if !TINYFM_EMBEDDED_PROFILE
                           || mode == SORT_BY_CREATION_TIME || mode == SORT_BY_ACCESS_TIME
#endif
                           ;
    }
    panel_apply_sort(panel);
}

static SortMode sort_mode_for_key(Key key)
{
    switch (key) {
        case KEY_CTRL_F3: return SORT_BY_NAME;
        case KEY_CTRL_F4: return SORT_BY_EXTENSION;
        case KEY_CTRL_F5: return SORT_BY_WRITE_TIME;
        case KEY_CTRL_F6: return SORT_BY_SIZE;
        case KEY_CTRL_F7: return SORT_UNSORTED;
#if !TINYFM_EMBEDDED_PROFILE
        case KEY_CTRL_F8: return SORT_BY_CREATION_TIME;
        case KEY_CTRL_F9: return SORT_BY_ACCESS_TIME;
#endif
        default: return SORT_BY_NAME;
    }
}

#if !TINYFM_EMBEDDED_PROFILE
static void panel_remember_cursor(Panel *panel)
{
    char location[PATH_MAX];
    panel_format_location(panel, location, sizeof(location));
    if (location[0] == '\0' || panel->selected >= panel->entry_count) {
        return;
    }

    const char *name = panel->entries[panel->selected].name;
    for (size_t index = 0; index < panel->cursor_memory_count; ++index) {
        CursorMemory *memory = &panel->cursor_memory[index];
        if (strcmp(memory->path, location) != 0) {
            continue;
        }
        if (strcmp(memory->name, name) == 0) {
            return;
        }
        char *copy = duplicate_string(name);
        if (copy != NULL) {
            free(memory->name);
            memory->name = copy;
        }
        return;
    }

    if (panel->cursor_memory_count == PANEL_CURSOR_MEMORY) {
        free(panel->cursor_memory[0].path);
        free(panel->cursor_memory[0].name);
        memmove(panel->cursor_memory,
                panel->cursor_memory + 1,
                (PANEL_CURSOR_MEMORY - 1u) * sizeof(panel->cursor_memory[0]));
        --panel->cursor_memory_count;
    }

    char *path = duplicate_string(location);
    char *name_copy = duplicate_string(name);
    if (path == NULL || name_copy == NULL) {
        free(path);
        free(name_copy);
        return;
    }
    panel->cursor_memory[panel->cursor_memory_count++] = (CursorMemory){path, name_copy};
}

static const char *panel_recalled_cursor(const Panel *panel, const char *path)
{
    for (size_t index = 0; index < panel->cursor_memory_count; ++index) {
        if (strcmp(panel->cursor_memory[index].path, path) == 0) {
            return panel->cursor_memory[index].name;
        }
    }
    return NULL;
}
#endif

static void panel_select_name(Panel *panel, const char *name)
{
    for (size_t index = 0; index < panel->entry_count; ++index) {
        if (compare_names(panel->entries[index].name, name) == 0) {
            panel->selected = index;
            return;
        }
    }
}

static bool match_glob_ci(const char *pattern, const char *text)
{
    const char *star = NULL;
    const char *retry = NULL;

    while (*text != '\0') {
        if (*pattern == '?' ||
            tolower((unsigned char)*pattern) == tolower((unsigned char)*text)) {
            ++pattern;
            ++text;
        } else if (*pattern == '*') {
            star = pattern++;
            retry = text;
        } else if (star != NULL) {
            pattern = star + 1;
            text = ++retry;
        } else {
            return false;
        }
    }
    while (*pattern == '*') {
        ++pattern;
    }
    return *pattern == '\0';
}

static bool panel_fast_find(Panel *panel, const char *pattern, bool next)
{
    if (panel->entry_count == 0) {
        return false;
    }

    char mask[DIALOG_TEXT_CAPACITY + 2];
    if (snprintf(mask, sizeof(mask), "%s*", pattern) >= (int)sizeof(mask)) {
        return false;
    }

    const size_t count = panel->entry_count;
    size_t start = next ? (panel->selected + 1) % count : panel->selected;

    for (size_t step = 0; step < count; ++step) {
        size_t index = (start + step) % count;
        const FileEntry *entry = &panel->entries[index];
        if (entry->kind == ENTRY_PARENT) {
            continue;
        }
        if (match_glob_ci(mask, entry->name)) {
            panel->selected = index;
            return true;
        }
    }
    return false;
}

static bool fast_find_append_char(App *app, char character)
{
    char text[DIALOG_TEXT_CAPACITY];
    if (snprintf(text, sizeof(text), "%s%c", app->dialog.text, character) >=
        (int)sizeof(text)) {
        return false;
    }
    if (!panel_fast_find(&app->panels[app->active_panel], text, false)) {
        return false;
    }
    snprintf(app->dialog.text, sizeof(app->dialog.text), "%s", text);
    return true;
}

static bool panel_load(Panel *panel, const char *requested_path)
{
    char canonical_path[PATH_MAX];
    if (!canonicalize_path(requested_path, canonical_path, sizeof(canonical_path))) {
        panel_set_status(panel, "Cannot open: %s", strerror(errno));
        return false;
    }

#ifdef _WIN32
    wchar_t wide_directory[PATH_MAX];
    if (!utf8_to_wide(canonical_path, wide_directory, PATH_MAX)) {
        panel_set_status(panel, "Cannot open folder");
        return false;
    }
    DWORD directory_attributes = GetFileAttributesW(wide_directory);
    if (directory_attributes == INVALID_FILE_ATTRIBUTES ||
        (directory_attributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        panel_set_status(panel, "Cannot open folder");
        return false;
    }
#else
    DIR *directory = opendir(canonical_path);
    if (directory == NULL) {
        panel_set_status(panel, "Cannot open: %s", strerror(errno));
        return false;
    }
#endif

    const bool same_directory = panel->path[0] != '\0' &&
                                strcmp(panel->path, canonical_path) == 0;
    char selected_name[PATH_MAX] = "";
    if (same_directory) {
        if (panel->selected < panel->entry_count) {
            snprintf(selected_name, sizeof(selected_name), "%s",
                     panel->entries[panel->selected].name);
        }
#if !TINYFM_EMBEDDED_PROFILE
    } else {
        panel_remember_cursor(panel);
#endif
    }

    panel_clear_entries(panel);
#if TINYFM_ZIP_SUPPORT
    panel_clear_zip(panel);
#endif
    snprintf(panel->path, sizeof(panel->path), "%s", canonical_path);

    if (!path_is_root(panel->path)) {
        time_t parent_modified_at = 0;
#if !TINYFM_EMBEDDED_PROFILE
        time_t parent_created_at = 0;
        time_t parent_accessed_at = 0;
#endif
        char parent_path[PATH_MAX];
        if (path_join(parent_path, sizeof(parent_path), canonical_path, "..")) {
#ifdef _WIN32
            wchar_t wide_parent[PATH_MAX];
            WIN32_FILE_ATTRIBUTE_DATA parent_data;
            if (utf8_to_wide(parent_path, wide_parent, PATH_MAX) &&
                GetFileAttributesExW(wide_parent, GetFileExInfoStandard, &parent_data)) {
                parent_modified_at = filetime_to_time_t(parent_data.ftLastWriteTime);
#if !TINYFM_EMBEDDED_PROFILE
                parent_created_at = filetime_to_time_t(parent_data.ftCreationTime);
                parent_accessed_at = filetime_to_time_t(parent_data.ftLastAccessTime);
#endif
            }
#else
            struct stat parent_metadata = {0};
            if (stat(parent_path, &parent_metadata) == 0) {
                parent_modified_at = parent_metadata.st_mtime;
#if !TINYFM_EMBEDDED_PROFILE
                parent_created_at = parent_metadata.st_ctime;
                parent_accessed_at = parent_metadata.st_atime;
#endif
            }
#endif
        }

        FileEntry parent = {
            .name = panel_intern_name(panel, ".."),
            .kind = ENTRY_PARENT,
            .size = 0,
            .modified_at = parent_modified_at,
#if !TINYFM_EMBEDDED_PROFILE
            .created_at = parent_created_at,
            .accessed_at = parent_accessed_at,
#endif
            .size_known = false,
            .executable = false,
            .hidden = false,
            .system_file = false
        };
        if (parent.name == NULL || !panel_add_entry(panel, parent)) {
#if !TINYFM_EMBEDDED_PROFILE
            free(parent.name);
#endif
#ifndef _WIN32
            closedir(directory);
#endif
            panel_set_status(panel, "Out of memory");
            return false;
        }
    }

    int directory_error = 0;
#ifdef _WIN32
    wchar_t find_pattern[PATH_MAX + 2];
    if (!wide_find_pattern(wide_directory,
                           find_pattern,
                           sizeof(find_pattern) / sizeof(find_pattern[0]))) {
        panel_set_status(panel, "Path is too long");
        return false;
    }

    WIN32_FIND_DATAW find_data;
    HANDLE find_handle = FindFirstFileW(find_pattern, &find_data);
    if (find_handle == INVALID_HANDLE_VALUE) {
        DWORD find_error = GetLastError();
        if (find_error != ERROR_FILE_NOT_FOUND) {
            panel_set_status(panel, "Cannot open folder");
            return false;
        }
    } else {
        do {
            if (wcscmp(find_data.cFileName, L".") == 0 ||
                wcscmp(find_data.cFileName, L"..") == 0) {
                continue;
            }

            bool hidden = (find_data.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) != 0;
            bool system_file = (find_data.dwFileAttributes & FILE_ATTRIBUTE_SYSTEM) != 0;
            if (!panel->show_hidden && (hidden || system_file)) {
                continue;
            }

            bool is_directory =
                (find_data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            char *name = panel_intern_wide_name(panel, find_data.cFileName);
            if (name == NULL) {
                if (panel->truncated) {
                    break;
                }
                FindClose(find_handle);
                panel_set_status(panel, "Out of memory");
                return false;
            }
            FileEntry entry = {
                .name = name,
                .kind = is_directory ? ENTRY_DIRECTORY : ENTRY_FILE,
                .size = is_directory ? 0
                                     : (((int64_t)find_data.nFileSizeHigh << 32) |
                                        (int64_t)find_data.nFileSizeLow),
                .modified_at = filetime_to_time_t(find_data.ftLastWriteTime),
#if !TINYFM_EMBEDDED_PROFILE
                .created_at = filetime_to_time_t(find_data.ftCreationTime),
                .accessed_at = filetime_to_time_t(find_data.ftLastAccessTime),
#endif
                .size_known = !is_directory,
                .executable = !is_directory && file_is_executable(name, 0),
                .hidden = hidden,
                .system_file = system_file
            };

            if (!panel_add_content_entry(panel, entry)) {
                if (panel->truncated) {
                    break;
                }
                FindClose(find_handle);
                panel_set_status(panel, "Out of memory");
                return false;
            }
        } while (FindNextFileW(find_handle, &find_data));

        DWORD find_error = GetLastError();
        FindClose(find_handle);
        if (find_error != ERROR_NO_MORE_FILES) {
            directory_error = (int)find_error;
        }
    }
#else
    for (;;) {
        errno = 0;
        struct dirent *item = readdir(directory);
        if (item == NULL) {
            directory_error = errno;
            break;
        }

        if (strcmp(item->d_name, ".") == 0 || strcmp(item->d_name, "..") == 0) {
            continue;
        }

        char full_path[PATH_MAX];
        if (!path_join(full_path, sizeof(full_path), panel->path, item->d_name)) {
            continue;
        }

        bool hidden = false;
        bool system_file = false;
        file_attributes(full_path, item->d_name, &hidden, &system_file);
        if (!panel->show_hidden && (hidden || system_file)) {
            continue;
        }

        struct stat metadata;
        if (stat(full_path, &metadata) != 0) {
            continue;
        }

        bool is_directory = S_ISDIR(metadata.st_mode);
        char *name = panel_intern_name(panel, item->d_name);
        if (name == NULL) {
            if (panel->truncated) {
                break;
            }
            closedir(directory);
            panel_set_status(panel, "Out of memory");
            return false;
        }
        FileEntry entry = {
            .name = name,
            .kind = is_directory ? ENTRY_DIRECTORY : ENTRY_FILE,
            .size = is_directory ? 0 : (int64_t)metadata.st_size,
            .modified_at = metadata.st_mtime,
#if !TINYFM_EMBEDDED_PROFILE
            .created_at = metadata.st_ctime,
            .accessed_at = metadata.st_atime,
#endif
            .size_known = !is_directory,
            .executable = !is_directory && file_is_executable(item->d_name, metadata.st_mode),
            .hidden = hidden,
            .system_file = system_file
        };

        if (!panel_add_content_entry(panel, entry)) {
            if (panel->truncated) {
                break;
            }
            closedir(directory);
            panel_set_status(panel, "Out of memory");
            return false;
        }
    }

    closedir(directory);
#endif
    panel_apply_sort(panel);

    panel->selected = 0;
    const char *restore_name = selected_name[0] != '\0' ? selected_name : NULL;
#if !TINYFM_EMBEDDED_PROFILE
    if (restore_name == NULL) {
        restore_name = panel_recalled_cursor(panel, panel->path);
    }
#endif
    if (restore_name != NULL) {
        panel_select_name(panel, restore_name);
    }

    if (directory_error != 0) {
#ifdef _WIN32
        panel_set_status(panel, "Read warning: %d", directory_error);
#else
        panel_set_status(panel, "Read warning: %s", strerror(directory_error));
#endif
    } else if (panel->truncated) {
        panel_set_status(panel, "Listing truncated");
    } else {
        panel->status[0] = '\0';
    }
    return true;
}

static void panel_destroy(Panel *panel)
{
    panel_clear_entries(panel);
#if !TINYFM_EMBEDDED_PROFILE
    for (size_t index = 0; index < panel->cursor_memory_count; ++index) {
        free(panel->cursor_memory[index].path);
        free(panel->cursor_memory[index].name);
    }
    panel->cursor_memory_count = 0;
#endif
}

static FileEntry *panel_selected_entry(Panel *panel)
{
    return panel->selected < panel->entry_count ? &panel->entries[panel->selected] : NULL;
}

#if !TINYFM_EMBEDDED_PROFILE
static void panel_toggle_marked(Panel *panel)
{
    FileEntry *entry = panel_selected_entry(panel);
    if (entry == NULL) {
        return;
    }
    if (entry->kind != ENTRY_PARENT) {
        entry->marked = !entry->marked;
    }
    /* FAR steps down even on "..", so a held Insert runs down the list. */
    if (panel->selected + 1u < panel->entry_count) {
        ++panel->selected;
    }
}

/* Marks the same set Insert can reach, so both keys agree. */
static void panel_set_all_marked(Panel *panel, bool marked)
{
    for (size_t index = 0; index < panel->entry_count; ++index) {
        if (panel->entries[index].kind != ENTRY_PARENT) {
            panel->entries[index].marked = marked;
        }
    }
}
#endif

static bool panel_join_name(Panel *panel, const char *name, char *output, size_t capacity)
{
    if (!path_join(output, capacity, panel->path, name)) {
        panel_set_status(panel, "Path is too long");
        return false;
    }
    return true;
}

static bool panel_open_directory(Panel *panel, const char *name)
{
    char joined[PATH_MAX];
    if (!panel_join_name(panel, name, joined, sizeof(joined))) {
        return false;
    }
    return panel_load(panel, joined);
}

#if TINYFM_ZIP_SUPPORT
static bool host_zip_read_at(void *context,
                             uint32_t offset,
                             void *buffer,
                             size_t size)
{
    FILE *file = context;
    if (offset > (uint32_t)LONG_MAX || fseek(file, (long)offset, SEEK_SET) != 0) {
        return false;
    }
    return fread(buffer, 1, size, file) == size;
}

static bool panel_reload_zip(Panel *panel)
{
    ScratchMark mark = scratch_mark(panel->scratch);
#if !TINYFM_EMBEDDED_PROFILE
    char previous_location[PATH_MAX];
    panel_format_location(panel, previous_location, sizeof(previous_location));
#endif
    FILE *file = fopen_utf8(panel->zip_path, "rb");
    if (file == NULL || fseek(file, 0, SEEK_END) != 0) {
        if (file != NULL) {
            fclose(file);
        }
        panel_set_status(panel, "Cannot open zip: %s", strerror(errno));
        return false;
    }
    long file_size = ftell(file);
    if (file_size < 0 || (uint64_t)file_size > UINT32_MAX) {
        fclose(file);
        errno = EFBIG;
        panel_set_status(panel, "Cannot open zip: %s", strerror(errno));
        return false;
    }
    const ZipReader reader = {
        .context = file,
        .size = (uint32_t)file_size,
        .read_at = host_zip_read_at
    };
    ZipArchive archive;
    bool archive_opened = zip_open(&archive, &reader, panel->scratch);
    fclose(file);
    if (!archive_opened) {
        scratch_rewind(panel->scratch, mark);
        panel_set_status(panel, "Cannot open zip: %s", strerror(errno));
        return false;
    }

    ZipListing listing;
    if (!zip_list_directory(&archive, panel->zip_prefix, &listing, panel->scratch)) {
        zip_close(&archive);
        scratch_rewind(panel->scratch, mark);
        panel_set_status(panel, "Cannot read zip: %s", strerror(errno));
        return false;
    }
    zip_close(&archive);

    char selected_name[PATH_MAX] = "";
    if (panel->entry_count > 0 && panel->selected < panel->entry_count &&
        strcmp(panel->path, panel->zip_path) == 0) {
        snprintf(selected_name, sizeof(selected_name), "%s",
                 panel->entries[panel->selected].name);
    }

    panel_clear_entries(panel);
    snprintf(panel->path, sizeof(panel->path), "%s", panel->zip_path);

    FileEntry parent = {
        .name = panel_intern_name(panel, ".."),
        .kind = ENTRY_PARENT,
        .size = 0,
        .modified_at = 0,
#if !TINYFM_EMBEDDED_PROFILE
        .created_at = 0,
        .accessed_at = 0,
#endif
        .size_known = false,
        .executable = false,
        .hidden = false,
        .system_file = false
    };
    if (parent.name == NULL || !panel_add_entry(panel, parent)) {
#if !TINYFM_EMBEDDED_PROFILE
        free(parent.name);
#endif
        zip_listing_free(&listing);
        scratch_rewind(panel->scratch, mark);
        panel_set_status(panel, "Out of memory");
        return false;
    }

    for (size_t index = 0; index < listing.count; ++index) {
        const ZipEntry *zip_entry = &listing.entries[index];
        char *name = panel_intern_name(panel, zip_entry->name);
        if (name == NULL) {
            if (panel->truncated) {
                break;
            }
            zip_listing_free(&listing);
            scratch_rewind(panel->scratch, mark);
            panel_set_status(panel, "Out of memory");
            return false;
        }
        FileEntry entry = {
            .name = name,
            .kind = zip_entry->is_directory ? ENTRY_DIRECTORY : ENTRY_FILE,
            .size = zip_entry->is_directory ? 0 : (int64_t)zip_entry->size,
#if TINYFM_EMBEDDED_PROFILE
            .modified_at = 0,
#else
            .modified_at = zip_entry->modified_at,
            .created_at = zip_entry->modified_at,
            .accessed_at = zip_entry->modified_at,
#endif
            .size_known = !zip_entry->is_directory,
            .executable = false,
            .hidden = false,
            .system_file = false
        };
        if (!panel_add_content_entry(panel, entry)) {
            if (panel->truncated) {
                break;
            }
            zip_listing_free(&listing);
            scratch_rewind(panel->scratch, mark);
            panel_set_status(panel, "Out of memory");
            return false;
        }
    }

    zip_listing_free(&listing);
    scratch_rewind(panel->scratch, mark);
    panel_apply_sort(panel);

    panel->selected = 0;
    const char *restore_name = selected_name[0] != '\0' ? selected_name : NULL;
#if !TINYFM_EMBEDDED_PROFILE
    if (restore_name == NULL) {
        restore_name = panel_recalled_cursor(panel, previous_location);
    }
#endif
    if (restore_name != NULL) {
        panel_select_name(panel, restore_name);
    }
    if (panel->truncated) {
        panel_set_status(panel, "Listing truncated");
    } else {
        panel->status[0] = '\0';
    }
    return true;
}

static bool panel_enter_zip(Panel *panel, const char *zip_file_path)
{
    char canonical_path[PATH_MAX];
    if (!canonicalize_path(zip_file_path, canonical_path, sizeof(canonical_path))) {
        return false;
    }

#if !TINYFM_EMBEDDED_PROFILE
    panel_remember_cursor(panel);
#endif
    snprintf(panel->zip_path, sizeof(panel->zip_path), "%s", canonical_path);
    panel->zip_prefix[0] = '\0';

    if (!panel_reload_zip(panel)) {
        panel_clear_zip(panel);
        return false;
    }
    return true;
}

static bool panel_open_zip_directory(Panel *panel, const char *name)
{
    char new_prefix[PATH_MAX];
    int written = snprintf(new_prefix,
                           sizeof(new_prefix),
                           "%s%s/",
                           panel->zip_prefix,
                           name);
    if (written < 0 || (size_t)written >= sizeof(new_prefix)) {
        panel_set_status(panel, "Path is too long");
        return false;
    }

#if !TINYFM_EMBEDDED_PROFILE
    panel_remember_cursor(panel);
#endif
    snprintf(panel->zip_prefix, sizeof(panel->zip_prefix), "%s", new_prefix);
    panel_clear_entries(panel);
    return panel_reload_zip(panel);
}

static bool panel_zip_go_parent(Panel *panel)
{
    if (panel->zip_prefix[0] == '\0') {
        char zip_path[PATH_MAX];
        snprintf(zip_path, sizeof(zip_path), "%s", panel->zip_path);
        char selected_name[PATH_MAX];
        snprintf(selected_name, sizeof(selected_name), "%s", path_base_name(zip_path));

        char parent_path[PATH_MAX];
        if (!path_join(parent_path, sizeof(parent_path), zip_path, "..") ||
            !canonicalize_path(parent_path, parent_path, sizeof(parent_path))) {
            panel_set_status(panel, "Cannot leave zip: %s", strerror(errno));
            return false;
        }

        panel_clear_zip(panel);
        if (!panel_load(panel, parent_path)) {
            return false;
        }
        panel_select_name(panel, selected_name);
        return true;
    }

#if !TINYFM_EMBEDDED_PROFILE
    panel_remember_cursor(panel);
#endif
    char left_name[PATH_MAX];
    size_t length = strlen(panel->zip_prefix);
    if (length > 0 && panel->zip_prefix[length - 1] == '/') {
        panel->zip_prefix[--length] = '\0';
    }
    char *slash = strrchr(panel->zip_prefix, '/');
    snprintf(left_name,
             sizeof(left_name),
             "%s",
             slash == NULL ? panel->zip_prefix : slash + 1);
    if (slash == NULL) {
        panel->zip_prefix[0] = '\0';
    } else {
        slash[1] = '\0';
    }

    panel_clear_entries(panel);
    if (!panel_reload_zip(panel)) {
        return false;
    }
    panel_select_name(panel, left_name);
    return true;
}
#endif

static void format_compact_size(int64_t size, char *output, size_t capacity)
{
    static const char *units[] = {"", "K", "M", "G", "T"};
    uint64_t value = size > 0 ? (uint64_t)size : 0;
    uint64_t divisor = 1;
    size_t unit = 0;

    while (value / divisor >= 1024u &&
           unit + 1u < sizeof(units) / sizeof(units[0])) {
        divisor *= 1024u;
        ++unit;
    }

    if (unit == 0) {
        snprintf(output, capacity, "%" PRId64, size);
        return;
    }

    uint64_t whole = value / divisor;
    uint64_t tenth = ((value % divisor) * 10u) / divisor;
    if (whole >= 100u || tenth == 0) {
        snprintf(output, capacity, "%" PRIu64 " %s", whole, units[unit]);
    } else {
        snprintf(output,
                 capacity,
                 "%" PRIu64 ".%" PRIu64 " %s",
                 whole,
                 tenth,
                 units[unit]);
    }
}

static bool fill_local_time(time_t value, struct tm *local_time)
{
#ifdef _WIN32
    return localtime_s(local_time, &value) == 0;
#else
    return localtime_r(&value, local_time) != NULL;
#endif
}

static void format_clock(char *output, size_t capacity)
{
    struct tm local_time;
    if (!fill_local_time(time(NULL), &local_time)) {
        snprintf(output, capacity, "--:--");
        return;
    }
    strftime(output, capacity, "%H:%M", &local_time);
}

static void format_time(time_t value, char *output, size_t capacity)
{
    if (value == 0) {
        output[0] = '\0';
        return;
    }

    struct tm local_time;
    if (!fill_local_time(value, &local_time)) {
        output[0] = '\0';
        return;
    }
    strftime(output, capacity, "%d.%m.%y %H:%M", &local_time);
}

static Style entry_style(const FileEntry *entry)
{
    if (entry->kind == ENTRY_PARENT || entry->kind == ENTRY_DIRECTORY) {
        return STYLE_DIRECTORY;
    }
    if (entry->hidden || entry->system_file) {
        return STYLE_HIDDEN;
    }
    if (file_is_archive(entry->name)) {
        return STYLE_ARCHIVE;
    }
    if (file_is_temporary(entry->name)) {
        return STYLE_TEMPORARY;
    }
    if (entry->executable) {
        return STYLE_EXECUTABLE;
    }
    return STYLE_FILE;
}

/* FAR's panel rule: a mark stays yellow even with the cursor on it, so the
 * mark outranks the cursor and the cursor outranks the type colour. */
static Style entry_row_style(const FileEntry *entry, bool selected)
{
    if (entry->marked) {
        return selected ? STYLE_MARKED_SELECTED : STYLE_MARKED;
    }
    return selected ? STYLE_SELECTED : entry_style(entry);
}

static int panel_column_count(int panel_width)
{
    return panel_width >= 54 ? 2 : 1;
}

static int panel_entry_rows(int panel_height)
{
    int rows = panel_height - 5;
    return rows > 0 ? rows : 1;
}

static void panel_column_layout(int width,
                                int column_count,
                                int *base_width,
                                int *remainder)
{
    int usable_width = width - 2 - (column_count - 1);
    *base_width = usable_width / column_count;
    *remainder = usable_width % column_count;
}

static int panel_cell_start(int panel_column, int width, int column_count)
{
    int base_width;
    int remainder;
    panel_column_layout(width, column_count, &base_width, &remainder);

    int offset = 1;
    for (int index = 0; index < panel_column; ++index) {
        offset += base_width + (index < remainder ? 1 : 0) + 1;
    }
    return offset;
}

static int panel_cell_width(int panel_column, int width, int column_count)
{
    int base_width;
    int remainder;
    panel_column_layout(width, column_count, &base_width, &remainder);
    return base_width + (panel_column < remainder ? 1 : 0);
}

static void draw_border_line(Screen *screen,
                             int row,
                             int column,
                             int width,
                             int column_count,
                             uint32_t left,
                             uint32_t join,
                             uint32_t right,
                             uint32_t horizontal)
{
    int base_width;
    int remainder;
    panel_column_layout(width, column_count, &base_width, &remainder);

    int cursor = column;
    screen_put_codepoint(screen, cursor++, row, left, STYLE_BORDER);
    for (int cell_index = 0; cell_index < column_count; ++cell_index) {
        int cell_width = base_width + (cell_index < remainder ? 1 : 0);
        screen_repeat(screen, cursor, row, cell_width, horizontal, STYLE_BORDER);
        cursor += cell_width;
        screen_put_codepoint(screen,
                             cursor++,
                             row,
                             cell_index + 1 < column_count ? join : right,
                             STYLE_BORDER);
    }
}

static void draw_panel_header(Screen *screen,
                              const Panel *panel,
                              int x,
                              int y,
                              int width,
                              int column_count,
                              bool active)
{
    draw_border_line(screen, y, x, width, column_count, U'╔', U'╤', U'╗', U'═');

    char location[PATH_MAX];
    panel_format_location(panel, location, sizeof(location));

    int title_limit = width - 5;
    int title_width = utf8_width(location) + 2;
    if (title_width > title_limit) {
        title_width = title_limit;
    }
    int title_x = x + (width - title_width) / 2;
    Style title_style = active ? STYLE_ACTIVE_TITLE : STYLE_BORDER;
    screen_fit_text(screen, title_x, y, "", title_width, title_style);
    screen_put_codepoint(screen, title_x, y, ' ', title_style);
    screen_draw_text(screen, title_x + 1, y, location, title_width - 2, title_style);
    screen_put_codepoint(screen, title_x + title_width - 1, y, ' ', title_style);

    screen_put_codepoint(screen,
                         x + 1,
                         y + 1,
                         (uint32_t)(unsigned char)panel_sort_letter(panel),
                         STYLE_HEADER);

    screen_put_codepoint(screen, x, y + 1, U'║', STYLE_BORDER);
    for (int panel_column = 0; panel_column < column_count; ++panel_column) {
        int cell_start = x + panel_cell_start(panel_column, width, column_count);
        int cell_width = panel_cell_width(panel_column, width, column_count);
        bool last_column = panel_column + 1 >= column_count;

        int name_width = 4;
        int name_x = cell_start + (cell_width - name_width) / 2;
        screen_draw_text(screen, name_x, y + 1, "Name", name_width, STYLE_HEADER);
        screen_put_codepoint(screen,
                             cell_start + cell_width,
                             y + 1,
                             last_column ? U'║' : U'│',
                             STYLE_BORDER);
    }
}

static void draw_panel_entries(Screen *screen,
                               const Panel *panel,
                               int x,
                               int y,
                               int width,
                               int panel_height,
                               bool active)
{
    int column_count = panel_column_count(width);
    int visible_rows = panel_entry_rows(panel_height);
    size_t page_size = (size_t)visible_rows * (size_t)column_count;
    size_t page_start = page_size == 0 ? 0 : (panel->selected / page_size) * page_size;

    for (int row = 0; row < visible_rows; ++row) {
        int screen_row = y + 2 + row;
        screen_put_codepoint(screen, x, screen_row, U'║', STYLE_BORDER);

        for (int panel_column = 0; panel_column < column_count; ++panel_column) {
            int cell_start = x + panel_cell_start(panel_column, width, column_count);
            int cell_width = panel_cell_width(panel_column, width, column_count);
            size_t entry_index = page_start +
                                 (size_t)panel_column * (size_t)visible_rows +
                                 (size_t)row;

            if (entry_index < panel->entry_count) {
                const FileEntry *entry = &panel->entries[entry_index];
                bool selected = active && entry_index == panel->selected;
                screen_fit_text(screen,
                                cell_start,
                                screen_row,
                                entry->name,
                                cell_width,
                                entry_row_style(entry, selected));
            } else {
                screen_fill_rect(screen,
                                 cell_start,
                                 screen_row,
                                 cell_width,
                                 1,
                                 ' ',
                                 STYLE_PANEL);
            }

            bool last_column = panel_column + 1 >= column_count;
            screen_put_codepoint(screen,
                                 cell_start + cell_width,
                                 screen_row,
                                 last_column ? U'║' : U'│',
                                 STYLE_BORDER);
        }
    }
}

static void format_selected_metadata(const FileEntry *entry,
                                     char *output,
                                     size_t capacity)
{
    if (entry == NULL) {
        output[0] = '\0';
        return;
    }

    char modified[32] = "";
    format_time(entry->modified_at, modified, sizeof(modified));

    const char *separator = modified[0] == '\0' ? "" : " ";
    if (entry->size_known) {
        snprintf(output,
                 capacity,
                 "%" PRId64 "%s%s",
                 entry->size,
                 separator,
                 modified);
    } else if (entry->kind == ENTRY_DIRECTORY) {
        snprintf(output, capacity, "<DIR>%s%s", separator, modified);
    } else {
        snprintf(output, capacity, "<UP>%s%s", separator, modified);
    }
}

/* True when the line describes the marked set, which FAR paints yellow. */
static bool format_panel_summary(const Panel *panel, char *output, size_t capacity)
{
    if (panel->status[0] != '\0') {
        snprintf(output, capacity, "%s", panel->status);
        return false;
    }

    char total_size[32];
    size_t marked = panel_marked_count(panel);
    if (marked > 0) {
        format_compact_size(panel_marked_size(panel), total_size, sizeof(total_size));
        snprintf(output, capacity, "%s in %zu marked", total_size, marked);
        return true;
    }

    format_compact_size(panel->total_file_size, total_size, sizeof(total_size));
    snprintf(output,
             capacity,
             "%s (%zu files %zu folders)",
             total_size,
             panel->file_count,
             panel->directory_count);
    return false;
}

static void draw_panel_footer(Screen *screen,
                              const Panel *panel,
                              int x,
                              int y,
                              int width,
                              int panel_height)
{
    int separator_row = y + panel_height - 3;
    int info_row = y + panel_height - 2;
    int bottom_row = y + panel_height - 1;
    int column_count = panel_column_count(width);

    draw_border_line(screen,
                     separator_row,
                     x,
                     width,
                     column_count,
                     U'╟',
                     U'┴',
                     U'╢',
                     U'─');

    const FileEntry *selected = panel->selected < panel->entry_count
                              ? &panel->entries[panel->selected]
                              : NULL;
    const char *selected_name = selected == NULL ? "" : selected->name;

    char metadata[STATUS_CAPACITY];
    format_selected_metadata(selected, metadata, sizeof(metadata));

    int inner_width = width - 2;
    int metadata_width = utf8_width(metadata);
    if (metadata_width > inner_width) {
        metadata_width = inner_width;
    }

    int name_limit = inner_width - metadata_width;
    if (selected_name[0] != '\0' && metadata[0] != '\0' && name_limit > 0) {
        --name_limit;
    }

    screen_put_codepoint(screen, x, info_row, U'║', STYLE_BORDER);
    screen_fill_rect(screen, x + 1, info_row, inner_width, 1, ' ', STYLE_PANEL);
    screen_draw_text(screen, x + 1, info_row, selected_name, name_limit, STYLE_PANEL);
    screen_draw_text(screen,
                     x + 1 + inner_width - metadata_width,
                     info_row,
                     metadata,
                     metadata_width,
                     STYLE_PANEL);
    screen_put_codepoint(screen, x + width - 1, info_row, U'║', STYLE_BORDER);

    draw_border_line(screen, bottom_row, x, width, 1, U'╚', U'═', U'╝', U'═');

    char summary[STATUS_CAPACITY];
    const bool summary_is_marked = format_panel_summary(panel, summary, sizeof(summary));
    const Style summary_style = summary_is_marked ? STYLE_MARKED : STYLE_BORDER;
    int summary_limit = width - 4;
    int summary_width = utf8_width(summary);
    if (summary_width > summary_limit) {
        summary_width = summary_limit;
    }

    int summary_field_width = summary_width + 2;
    int summary_x = x + (width - summary_field_width) / 2;
    screen_fill_rect(screen,
                     summary_x,
                     bottom_row,
                     summary_field_width,
                     1,
                     ' ',
                     summary_style);
    screen_draw_text(screen,
                     summary_x + 1,
                     bottom_row,
                     summary,
                     summary_width,
                     summary_style);
}

static void draw_panel(Screen *screen,
                       const Panel *panel,
                       int x,
                       int y,
                       int width,
                       int height,
                       bool active)
{
    int column_count = panel_column_count(width);
    draw_panel_header(screen, panel, x, y, width, column_count, active);
    draw_panel_entries(screen, panel, x, y, width, height, active);
    draw_panel_footer(screen, panel, x, y, width, height);
}

typedef struct {
    const char *number;
    const char *label;
    bool enabled;
} KeyBarItem;

static void draw_key_bar(Screen *screen, int row, int columns, const Viewer *viewer)
{
    const bool in_viewer = viewer != NULL;
    const KeyBarItem items[] = {
        {"1", "Help", false},
        {"2", in_viewer ? (viewer->wrap ? "UnWrap" : "Wrap") : "User", in_viewer},
        {"3", "View", !in_viewer},
        {"4", "Edit…", false},
        {"5", "Copy", !in_viewer},
        {"6", "Move", !in_viewer},
        {"7", "MkFolder", !in_viewer},
        {"8", "Delete", !in_viewer},
        {"9", "Menu", false},
        {"10", "Quit", true}
    };
    const int item_count = (int)(sizeof(items) / sizeof(items[0]));

    if (columns <= 0 || item_count <= 0) {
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

static int draw_command_line(Screen *screen, const App *app, int row, int columns)
{
    screen_fill_rect(screen, 0, row, columns, 1, ' ', STYLE_COMMAND);
    if (columns <= 0) {
        return 0;
    }

    const Panel *panel = &app->panels[app->active_panel];
    char location[PATH_MAX];
    panel_format_location(panel, location, sizeof(location));
#if TINYFM_SHELL_SUPPORT
    char line[PATH_MAX + COMMAND_CAPACITY + 2];
    snprintf(line, sizeof(line), "%s>%s", location, app->command);
#else
    char line[PATH_MAX];
    snprintf(line, sizeof(line), "%s", location);
#endif

    int line_width = utf8_width(line);
    const char *visible = line;
    if (line_width >= columns) {
        visible = utf8_skip_columns(visible, line_width - columns + 1);
    }

    return screen_draw_text(screen, 0, row, visible, columns, STYLE_COMMAND);
}

static void draw_small_terminal_message(Screen *screen, int columns, int rows)
{
    screen_clear(screen, ' ', (uint8_t)STYLE_PANEL.foreground, (uint8_t)STYLE_PANEL.background);
    screen_fit_text(screen, 0, 0, "tinyfm", columns, STYLE_PANEL);

    char message[128];
    snprintf(message,
             sizeof(message),
             "Terminal is too small: %dx%d. Minimum: %dx%d.",
             columns,
             rows,
             MIN_COLUMNS,
             MIN_ROWS);
    int message_row = rows > 2 ? rows / 2 : rows - 1;
    screen_fit_text(screen, 0, message_row, message, columns, STYLE_PANEL);
}

static bool ensure_screen_size(App *app, int *columns, int *rows)
{
    terminal_get_size(&app->terminal, columns, rows);
    if (app->screen.width == *columns && app->screen.height == *rows) {
        return true;
    }
    return screen_resize(&app->screen, *columns, *rows);
}

static void draw_clock(Screen *screen, int columns)
{
    char clock[8];
    format_clock(clock, sizeof(clock));
    int clock_width = utf8_width(clock) + 2;
    if (clock_width > columns) {
        return;
    }

    int clock_x = columns - clock_width;
    screen_fill_rect(screen, clock_x, 0, clock_width, 1, ' ', STYLE_SELECTED);
    screen_draw_text(screen, clock_x + 1, 0, clock, clock_width - 2, STYLE_SELECTED);
}

static int dialog_width_for(int columns)
{
    return columns > DIALOG_PREFERRED_WIDTH + 4 ? DIALOG_PREFERRED_WIDTH : columns - 4;
}

static int drive_items_per_row(int dialog_width)
{
    int per_row = (dialog_width - 4) / DRIVE_ITEM_WIDTH;
    return per_row < 1 ? 1 : per_row;
}

/* FAR always names what it is about to act on, so the prompt does too. */
static void format_transfer_prompt(const App *app,
                                   const char *verb,
                                   char *output,
                                   size_t capacity)
{
    const Panel *panel = &app->panels[app->active_panel];
    size_t marked = panel_marked_count(panel);
    if (marked > 0) {
        snprintf(output, capacity, "%s %zu marked items to", verb, marked);
    } else if (panel->selected < panel->entry_count) {
        snprintf(output, capacity, "%s %s to", verb, panel->entries[panel->selected].name);
    } else {
        snprintf(output, capacity, "%s to", verb);
    }
}

/* Only some dialogs take typed text. Embedded copy and move do not: they
 * always use the other panel, which keeps a whole path out of RAM. */
static bool dialog_takes_text(DialogKind kind)
{
    if (kind == DIALOG_MAKE_FOLDER || kind == DIALOG_RENAME) {
        return true;
    }
#if TINYFM_EMBEDDED_PROFILE
    return false;
#else
    return kind == DIALOG_COPY || kind == DIALOG_MOVE;
#endif
}

static void draw_dialog_frame(Screen *screen,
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

static void root_label(const char *root, char *output, size_t capacity)
{
#ifdef _WIN32
    if (root[0] != '\0' && root[1] == ':') {
        snprintf(output, capacity, "%c:", (char)toupper((unsigned char)root[0]));
        return;
    }
#endif
    snprintf(output, capacity, "%s", root);
}

static void draw_change_drive_dialog(Screen *screen, const App *app, int columns, int rows)
{
    const Dialog *dialog = &app->dialog;
    if (dialog->root_count <= 0) {
        return;
    }

    const int dialog_width = dialog_width_for(columns);
    if (dialog_width < DIALOG_MIN_WIDTH) {
        return;
    }

    const int inner_width = dialog_width - 2;
    const int per_row = drive_items_per_row(dialog_width);
    const int drive_rows = (dialog->root_count + per_row - 1) / per_row;
    const int dialog_height = 4 + drive_rows;
    if (rows < dialog_height + 2) {
        return;
    }

    const int x = (columns - dialog_width) / 2;
    const int y = (rows - dialog_height) / 2;
    const char *title = dialog->target_panel == 0 ? "Left drive" : "Right drive";
    draw_dialog_frame(screen, x, y, dialog_width, dialog_height, title);

    for (int index = 0; index < dialog->root_count; ++index) {
        char label[ROOT_PATH_CAPACITY];
        root_label(dialog->roots[index], label, sizeof(label));

        int row = index / per_row;
        int column = index % per_row;
        int item_x = x + 2 + column * DRIVE_ITEM_WIDTH;
        int item_y = y + 2 + row;
        Style style = index == dialog->selected ? STYLE_SELECTED : STYLE_DIALOG;
        screen_fill_rect(screen, item_x, item_y, DRIVE_ITEM_WIDTH - 1, 1, ' ', style);
        screen_draw_text(screen, item_x, item_y, label, DRIVE_ITEM_WIDTH - 1, style);
    }

    screen_fit_text(screen,
                    x + 2,
                    y + dialog_height - 2,
                    "Enter/letter - OK   Esc - Cancel",
                    inner_width - 2,
                    STYLE_DIALOG);
}

static void draw_fast_find_dialog(Screen *screen,
                                  const App *app,
                                  int columns,
                                  int rows,
                                  int *cursor_x,
                                  int *cursor_y,
                                  bool *cursor_visible)
{
    if (columns < FAST_FIND_WIDTH || rows < FAST_FIND_HEIGHT + 2) {
        return;
    }

    int left_width = columns / 2;
    int panel_x = app->active_panel == 0 ? 0 : left_width;
    int x = panel_x + 9;
    if (x + FAST_FIND_WIDTH > columns) {
        x = columns - FAST_FIND_WIDTH;
    }
    if (x < 0) {
        x = 0;
    }
    int y = rows > 4 ? rows - 4 : 0;

    draw_dialog_frame(screen, x, y, FAST_FIND_WIDTH, FAST_FIND_HEIGHT, "Search");

    int field_x = x + 2;
    int field_y = y + 1;
    screen_fill_rect(screen, field_x, field_y, FAST_FIND_FIELD_WIDTH, 1, ' ', STYLE_DIALOG_FIELD);

    const char *text = app->dialog.text;
    int text_width = utf8_width(text);
    const char *visible = text;
    if (text_width >= FAST_FIND_FIELD_WIDTH) {
        visible = utf8_skip_columns(visible, text_width - FAST_FIND_FIELD_WIDTH + 1);
    }
    int drawn = screen_draw_text(screen,
                                 field_x,
                                 field_y,
                                 visible,
                                 FAST_FIND_FIELD_WIDTH,
                                 STYLE_DIALOG_FIELD);
    if (drawn < FAST_FIND_FIELD_WIDTH) {
        *cursor_x = field_x + drawn;
        *cursor_y = field_y;
        *cursor_visible = true;
    }
}

static void draw_dialog(Screen *screen,
                        const App *app,
                        int columns,
                        int rows,
                        int *cursor_x,
                        int *cursor_y,
                        bool *cursor_visible)
{
    if (app->dialog.kind == DIALOG_CHANGE_DRIVE) {
        draw_change_drive_dialog(screen, app, columns, rows);
        return;
    }
    if (app->dialog.kind == DIALOG_FAST_FIND) {
        draw_fast_find_dialog(screen, app, columns, rows, cursor_x, cursor_y, cursor_visible);
        return;
    }

    const char *title;
    const char *prompt;
    const char *hint;
    char transfer_prompt[DIALOG_TEXT_CAPACITY];
    const bool has_input = dialog_takes_text(app->dialog.kind);
    const bool has_detail = !has_input &&
                            (app->dialog.kind == DIALOG_DELETE ||
                             app->dialog.kind == DIALOG_OVERWRITE ||
                             app->dialog.kind == DIALOG_COPY ||
                             app->dialog.kind == DIALOG_MOVE);

    switch (app->dialog.kind) {
        case DIALOG_MAKE_FOLDER:
            title = "Make folder";
            prompt = "Create the folder";
            hint = "Enter - Create   Esc - Cancel";
            break;
        case DIALOG_RENAME:
            title = "Rename";
            prompt = "New name";
            hint = "Enter - Rename   Esc - Cancel";
            break;
        case DIALOG_DELETE:
            title = "Delete";
            prompt = "Delete";
            hint = "Enter - Delete   Esc - Cancel";
            break;
        case DIALOG_COPY:
        case DIALOG_MOVE: {
            const bool move = app->dialog.kind == DIALOG_MOVE;
            title = move ? "Move" : "Copy";
            hint = move ? "Enter - Move   Esc - Cancel" : "Enter - Copy   Esc - Cancel";
            if (has_input) {
                format_transfer_prompt(app, title, transfer_prompt, sizeof(transfer_prompt));
                prompt = transfer_prompt;
            } else {
                /* No input, so the detail line below names the entry. */
                prompt = move ? "Move to the other panel" : "Copy to the other panel";
            }
            break;
        }
        case DIALOG_OVERWRITE:
            title = "Overwrite";
            prompt = "File already exists";
            hint = "Y - Yes   N - No   A - All   Esc - Cancel";
            break;
        case DIALOG_QUIT:
            title = "Quit";
            prompt = "Do you want to quit tinyfm?";
            hint = "Enter - Quit   Esc - Cancel";
            break;
        default:
            return;
    }

    const int dialog_width = dialog_width_for(columns);
    const int dialog_height = has_input || has_detail ? DIALOG_HEIGHT_WITH_BODY
                                                      : DIALOG_HEIGHT_SIMPLE;
    if (dialog_width < DIALOG_MIN_WIDTH || rows < dialog_height + 2) {
        return;
    }

    const int x = (columns - dialog_width) / 2;
    const int y = (rows - dialog_height) / 2;
    const int inner_width = dialog_width - 2;
    draw_dialog_frame(screen, x, y, dialog_width, dialog_height, title);

    screen_fit_text(screen, x + 2, y + 1, prompt, inner_width - 2, STYLE_DIALOG);

    if (has_input) {
        int field_width = inner_width - 2;
        int field_x = x + 2;
        int field_y = y + 3;
        screen_fill_rect(screen, field_x, field_y, field_width, 1, ' ', STYLE_DIALOG_FIELD);

        const char *text = app->dialog.text;
        int text_width = utf8_width(text);
        const char *visible = text;
        if (text_width >= field_width) {
            visible = utf8_skip_columns(visible, text_width - field_width + 1);
        }

        int drawn = screen_draw_text(screen, field_x, field_y, visible, field_width, STYLE_DIALOG_FIELD);
        if (drawn < field_width) {
            *cursor_x = field_x + drawn;
            *cursor_y = field_y;
            *cursor_visible = true;
        }
    } else if (has_detail) {
        screen_fit_text(screen, x + 2, y + 3, app->dialog.text, inner_width - 2, STYLE_DIALOG);
    }

    screen_fit_text(screen, x + 2, y + dialog_height - 2, hint, inner_width - 2, STYLE_DIALOG);
}

static bool draw_app(App *app)
{
    scratch_reset(&app->scratch);

    int columns;
    int rows;
    if (!ensure_screen_size(app, &columns, &rows)) {
        return false;
    }

    screen_clear(&app->screen, ' ', (uint8_t)STYLE_PANEL.foreground, (uint8_t)STYLE_PANEL.background);
    if (columns < MIN_COLUMNS || rows < MIN_ROWS) {
        draw_small_terminal_message(&app->screen, columns, rows);
        terminal_set_cursor(&app->terminal, 0, 0, false);
        return terminal_present(&app->terminal, &app->screen, &app->scratch);
    }

    int left_width = columns / 2;
    int right_width = columns - left_width;
    int panel_height = rows - 2;

    draw_panel(&app->screen,
               &app->panels[0],
               0,
               0,
               left_width,
               panel_height,
               app->active_panel == 0);
    draw_panel(&app->screen,
               &app->panels[1],
               left_width,
               0,
               right_width,
               panel_height,
               app->active_panel == 1);

    int cursor_x = draw_command_line(&app->screen, app, rows - 2, columns);
    int cursor_y = rows - 2;
#if TINYFM_SHELL_SUPPORT
    bool cursor_visible = cursor_x < columns;
#else
    bool cursor_visible = false;
#endif

    draw_key_bar(&app->screen, rows - 1, columns, NULL);
    draw_clock(&app->screen, columns);
    if (app->dialog.kind != DIALOG_NONE) {
        cursor_visible = false;
        draw_dialog(&app->screen, app, columns, rows, &cursor_x, &cursor_y, &cursor_visible);
    }

    terminal_set_cursor(&app->terminal, cursor_x, cursor_y, cursor_visible);
    return terminal_present(&app->terminal, &app->screen, &app->scratch);
}

static bool show_panels(App *app)
{
    if (!terminal_enter_ui(&app->terminal)) {
        fprintf(stderr, "tinyfm: cannot restore terminal UI\n");
        app->running = false;
        return false;
    }
    return true;
}

static void show_user_screen(App *app)
{
    terminal_leave_ui(&app->terminal);
    terminal_enable_raw_input(&app->terminal);
}

#if TINYFM_SHELL_SUPPORT
static void launch_selected_file(App *app, Panel *panel, const FileEntry *entry)
{
    char full_path[PATH_MAX];
    if (!panel_join_name(panel, entry->name, full_path, sizeof(full_path))) {
        return;
    }

    terminal_leave_ui(&app->terminal);

#ifdef _WIN32
    HINSTANCE result = ShellExecuteA(NULL, "open", full_path, NULL, panel->path, SW_SHOWNORMAL);
    bool launched = (INT_PTR)result > 32;
    int launch_error = launched ? 0 : (int)(INT_PTR)result;
#else
    pid_t child = fork();
    if (child == 0) {
        if (chdir(panel->path) != 0) {
            _exit(126);
        }

        if (entry->executable) {
            execl(full_path, entry->name, (char *)NULL);
        } else {
            execlp("xdg-open", "xdg-open", full_path, (char *)NULL);
        }
        _exit(127);
    }

    bool launched = child >= 0;
    int launch_error = errno;
    int child_status = 0;
    if (child > 0 && waitpid(child, &child_status, 0) < 0) {
        launched = false;
        launch_error = errno;
    }
#endif

    if (!show_panels(app)) {
        return;
    }

#ifdef _WIN32
    if (launched) {
        panel_set_status(panel, "Launched: %s", entry->name);
    } else {
        panel_set_status(panel, "Launch failed (ShellExecute error %d)", launch_error);
    }
#else
    if (!launched) {
        panel_set_status(panel, "Launch failed: %s", strerror(launch_error));
    } else if (WIFEXITED(child_status) && WEXITSTATUS(child_status) == 126) {
        panel_set_status(panel, "Cannot enter working directory");
    } else if (WIFEXITED(child_status) && WEXITSTATUS(child_status) == 127) {
        panel_set_status(panel,
                         "%s",
                         entry->executable ? "Cannot execute file" : "xdg-open is unavailable");
    } else if (entry->executable && WIFEXITED(child_status)) {
        panel_set_status(panel, "Program exited with code %d", WEXITSTATUS(child_status));
    } else {
        panel_set_status(panel, "Launched: %s", entry->name);
    }
#endif
}
#endif

static void move_selection(Panel *panel, Key key, int panel_width, int panel_height)
{
    if (panel->entry_count == 0) {
        return;
    }

    int visible_rows = panel_entry_rows(panel_height);
    int columns = panel_column_count(panel_width);
    size_t page_size = (size_t)visible_rows * (size_t)columns;
    size_t last = panel->entry_count - 1;

    switch (key) {
        case KEY_UP:
            if (panel->selected > 0) {
                --panel->selected;
            }
            break;

        case KEY_DOWN:
            if (panel->selected < last) {
                ++panel->selected;
            }
            break;

        case KEY_LEFT:
            if (panel->selected >= (size_t)visible_rows) {
                panel->selected -= (size_t)visible_rows;
                break;
            }
            [[fallthrough]]; /* wall: same as PageUp */
        case KEY_PAGE_UP:
            panel->selected = panel->selected > page_size ? panel->selected - page_size : 0;
            break;

        case KEY_RIGHT:
            if (panel->selected + (size_t)visible_rows <= last) {
                panel->selected += (size_t)visible_rows;
                break;
            }
            [[fallthrough]]; /* wall: same as PageDown */
        case KEY_PAGE_DOWN:
            panel->selected = panel->selected + page_size < last
                            ? panel->selected + page_size
                            : last;
            break;

        case KEY_HOME:
            panel->selected = 0;
            break;

        case KEY_END:
            panel->selected = last;
            break;

        default:
            break;
    }
}

static void activate_selection(App *app, Panel *panel)
{
#if !TINYFM_SHELL_SUPPORT
    (void)app;
#endif
    FileEntry *entry = panel_selected_entry(panel);
    if (entry == NULL) {
        return;
    }

#if TINYFM_ZIP_SUPPORT
    if (panel_in_zip(panel)) {
        if (entry->kind == ENTRY_PARENT) {
            panel_zip_go_parent(panel);
        } else if (entry->kind == ENTRY_DIRECTORY) {
            panel_open_zip_directory(panel, entry->name);
        }
        return;
    }
#endif

    if (entry->kind == ENTRY_PARENT || entry->kind == ENTRY_DIRECTORY) {
        panel_open_directory(panel, entry->name);
        return;
    }

#if TINYFM_ZIP_SUPPORT
    if (file_is_zip(entry->name)) {
        char archive_path[PATH_MAX];
        if (panel_join_name(panel, entry->name, archive_path, sizeof(archive_path)) &&
            panel_enter_zip(panel, archive_path)) {
            return;
        }
    }
#endif

#if TINYFM_SHELL_SUPPORT
    launch_selected_file(app, panel, entry);
#else
    panel_set_status(panel, "File launch is not available in low-memory mode");
#endif
}

static void go_to_parent(Panel *panel)
{
#if TINYFM_ZIP_SUPPORT
    if (panel_in_zip(panel)) {
        panel_zip_go_parent(panel);
        return;
    }
#endif
    if (!path_is_root(panel->path)) {
        panel_open_directory(panel, "..");
    }
}

static void refresh_panel(Panel *panel)
{
#if TINYFM_ZIP_SUPPORT
    if (panel_in_zip(panel)) {
        panel_reload_zip(panel);
        return;
    }
#endif
    char current_path[PATH_MAX];
    snprintf(current_path, sizeof(current_path), "%s", panel->path);
    panel_load(panel, current_path);
}

static void toggle_show_hidden(Panel *panel)
{
    panel->show_hidden = !panel->show_hidden;
    refresh_panel(panel);
    panel_set_status(panel,
                     panel->show_hidden ? "Hidden/system files: shown"
                                        : "Hidden/system files: hidden");
}

static void viewer_close(Viewer *viewer)
{
    bool wrap = viewer->wrap;
#if !TINYFM_EMBEDDED_PROFILE
    free(viewer->data);
    free(viewer->lines);
#endif
    memset(viewer, 0, sizeof(*viewer));
    viewer->wrap = wrap;
}

static ViewerLine viewer_line_at(const Viewer *viewer, size_t line_index)
{
    ViewerLine line = {.text = "", .length = 0};
    if (line_index >= viewer->line_count) {
        return line;
    }

#if !TINYFM_EMBEDDED_PROFILE
    return viewer->lines[line_index];
#else
    size_t current = 0;
    size_t start = 0;
    for (size_t index = 0; index <= viewer->byte_size; ++index) {
        if (index == viewer->byte_size || viewer->data[index] == '\n') {
            if (current == line_index) {
                size_t end = index;
                if (end > start && viewer->data[end - 1u] == '\r') {
                    --end;
                }
                line.text = viewer->data + start;
                line.length = end - start;
                return line;
            }
            ++current;
            start = index + 1u;
        }
    }
    return line;
#endif
}

static bool viewer_open(Viewer *viewer, const char *path)
{
    FILE *file = fopen_utf8(path, "rb");
    if (file == NULL) {
        return false;
    }

    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return false;
    }
    long file_size = ftell(file);
    if (file_size < 0 || (unsigned long)file_size > VIEWER_MAX_BYTES) {
        fclose(file);
        errno = file_size < 0 ? EIO : EFBIG;
        return false;
    }
    if (fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return false;
    }

    size_t size = (size_t)file_size;
#if TINYFM_EMBEDDED_PROFILE
    if (size > 0 && fread(viewer->data, 1, size, file) != size) {
        fclose(file);
        return false;
    }
    fclose(file);
    viewer->data[size] = '\0';
#else
    char *data = malloc(size + 1u);
    if (data == NULL) {
        fclose(file);
        return false;
    }
    if (size > 0 && fread(data, 1, size, file) != size) {
        free(data);
        fclose(file);
        return false;
    }
    fclose(file);
    data[size] = '\0';
#endif

#if TINYFM_EMBEDDED_PROFILE
    const char *content = viewer->data;
#else
    const char *content = data;
#endif
    size_t line_count = 1;
    for (size_t index = 0; index < size; ++index) {
        if (content[index] == '\n') {
            ++line_count;
        }
    }

#if !TINYFM_EMBEDDED_PROFILE
    ViewerLine *lines = calloc(line_count, sizeof(*lines));
    if (lines == NULL) {
        free(data);
        return false;
    }
    size_t line_index = 0;
    size_t line_start = 0;
    for (size_t index = 0; index <= size; ++index) {
        if (index != size && data[index] != '\n') {
            continue;
        }
        size_t line_end = index;
        if (line_end > line_start && data[line_end - 1u] == '\r') {
            --line_end;
        }
        lines[line_index++] = (ViewerLine){data + line_start, line_end - line_start};
        line_start = index + 1u;
    }
    viewer_close(viewer);
    viewer->data = data;
    viewer->lines = lines;
#endif

    snprintf(viewer->path, sizeof(viewer->path), "%s", path);
    viewer->byte_size = size;
    viewer->line_count = line_count;
    viewer->top_line = 0;
    viewer->left_column = 0;
    viewer->open = true;
    return true;
}

static int viewer_content_rows(int rows)
{
    int content = rows - 2;
    return content > 0 ? content : 1;
}

static size_t viewer_max_top(const Viewer *viewer, int rows)
{
    if (viewer->line_count == 0) {
        return 0;
    }
    if (viewer->wrap) {
        return viewer->line_count - 1;
    }
    size_t content_rows = (size_t)viewer_content_rows(rows);
    return viewer->line_count > content_rows ? viewer->line_count - content_rows : 0;
}

static void viewer_move(App *app, Key key)
{
    Viewer *viewer = &app->viewer;
    if (viewer->line_count == 0) {
        return;
    }

    int rows;
    terminal_get_size(&app->terminal, NULL, &rows);
    size_t content_rows = (size_t)viewer_content_rows(rows);
    size_t max_top = viewer_max_top(viewer, rows);

    switch (key) {
        case KEY_UP:
            if (viewer->top_line > 0) {
                --viewer->top_line;
            }
            break;
        case KEY_DOWN:
            if (viewer->top_line < max_top) {
                ++viewer->top_line;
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
            viewer->top_line = viewer->top_line > content_rows ? viewer->top_line - content_rows : 0;
            break;
        case KEY_PAGE_DOWN:
            viewer->top_line = viewer->top_line + content_rows < max_top
                             ? viewer->top_line + content_rows
                             : max_top;
            break;
        case KEY_HOME:
            viewer->top_line = 0;
            viewer->left_column = 0;
            break;
        case KEY_END:
            viewer->top_line = max_top;
            break;
        default:
            break;
    }
}

static size_t viewer_line_width(const ViewerLine *line)
{
    const char *cursor = line->text;
    const char *end = line->text + line->length;
    size_t width = 0;

    while (cursor < end) {
        if (*cursor == '\t') {
            width = (width + 8) / 8 * 8;
            ++cursor;
            continue;
        }

        const char *previous = cursor;
        uint32_t codepoint = utf8_decode(&cursor);
        if (cursor == previous) {
            codepoint = (unsigned char)*previous;
            ++cursor;
        }
        if (codepoint < 32u || codepoint == 127u) {
            codepoint = '.';
        }

        int char_width = unicode_width(codepoint);
        width += char_width > 0 ? (size_t)char_width : 1u;
    }
    return width;
}

static void draw_viewer_line(Screen *screen,
                             int row,
                             int columns,
                             const ViewerLine *line,
                             size_t left_column)
{
    screen_fill_rect(screen, 0, row, columns, 1, ' ', STYLE_PANEL);
    if (columns <= 0 || line->text == NULL) {
        return;
    }

    const char *cursor = line->text;
    const char *end = line->text + line->length;
    size_t visual_column = 0;
    int x = 0;

    while (cursor < end && x < columns) {
        if (*cursor == '\t') {
            size_t tab_stop = (visual_column + 8) / 8 * 8;
            while (visual_column < tab_stop && x < columns) {
                if (visual_column >= left_column) {
                    screen_put_codepoint(screen, x++, row, ' ', STYLE_PANEL);
                }
                ++visual_column;
            }
            ++cursor;
            continue;
        }

        const char *previous = cursor;
        uint32_t codepoint = utf8_decode(&cursor);
        if (cursor == previous) {
            codepoint = (unsigned char)*previous;
            ++cursor;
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

static int viewer_percent(const Viewer *viewer, int rows)
{
    size_t max_top = viewer_max_top(viewer, rows);
    if (max_top == 0) {
        return 100;
    }
    return (int)((viewer->top_line * 100u) / max_top);
}

static void draw_viewer_status(Screen *screen, const Viewer *viewer, int columns, int rows)
{
    char clock[8];
    format_clock(clock, sizeof(clock));

    char percent_text[8];
    snprintf(percent_text, sizeof(percent_text), "%d%%", viewer_percent(viewer, rows));

    char status[128];
    snprintf(status,
             sizeof(status),
             "│t│ANSI │%-9zu│Col %-3zu│%-4s│%s",
             viewer->byte_size,
             viewer->wrap ? 0u : viewer->left_column,
             percent_text,
             clock);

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
}

static bool draw_viewer(App *app)
{
    scratch_reset(&app->scratch);

    int columns;
    int rows;
    if (!ensure_screen_size(app, &columns, &rows)) {
        return false;
    }

    screen_clear(&app->screen, ' ', (uint8_t)STYLE_PANEL.foreground, (uint8_t)STYLE_PANEL.background);
    draw_viewer_status(&app->screen, &app->viewer, columns, rows);

    int content_rows = viewer_content_rows(rows);
    size_t line_index = app->viewer.top_line;
    for (int row = 1; row <= content_rows && line_index < app->viewer.line_count; ) {
        ViewerLine line_storage = viewer_line_at(&app->viewer, line_index);
        const ViewerLine *line = &line_storage;
        if (!app->viewer.wrap) {
            draw_viewer_line(&app->screen, row, columns, line, app->viewer.left_column);
            ++row;
            ++line_index;
            continue;
        }

        size_t width = viewer_line_width(line);
        size_t offset = 0;
        do {
            draw_viewer_line(&app->screen, row, columns, line, offset);
            ++row;
            offset += (size_t)columns;
        } while (offset < width && row <= content_rows);
        ++line_index;
    }

    draw_key_bar(&app->screen, rows - 1, columns, &app->viewer);
    terminal_set_cursor(&app->terminal, 0, 0, false);
    return terminal_present(&app->terminal, &app->screen, &app->scratch);
}

#if !TINYFM_EMBEDDED_PROFILE
static bool add_directory_size(const char *path, int64_t *total)
{
    DIR *directory = opendir(path);
    if (directory == NULL) {
        return false;
    }

    for (;;) {
        struct dirent *item = readdir(directory);
        if (item == NULL) {
            break;
        }
        if (strcmp(item->d_name, ".") == 0 || strcmp(item->d_name, "..") == 0) {
            continue;
        }

        char child_path[PATH_MAX];
        if (!path_join(child_path, sizeof(child_path), path, item->d_name)) {
            continue;
        }
        struct stat metadata;
        if (stat(child_path, &metadata) != 0) {
            continue;
        }
        if (S_ISDIR(metadata.st_mode)) {
            (void)add_directory_size(child_path, total);
        } else if (S_ISREG(metadata.st_mode)) {
            *total += (int64_t)metadata.st_size;
        }
    }

    closedir(directory);
    return true;
}

static void calculate_selected_directory_size(Panel *panel, FileEntry *entry)
{
    char full_path[PATH_MAX];
    if (!panel_join_name(panel, entry->name, full_path, sizeof(full_path))) {
        return;
    }
    char canonical_path[PATH_MAX];
    if (!canonicalize_path(full_path, canonical_path, sizeof(canonical_path))) {
        panel_set_status(panel, "Cannot open: %s", strerror(errno));
        return;
    }

    int64_t total = 0;
    if (!add_directory_size(canonical_path, &total)) {
        panel_set_status(panel, "Cannot count: %s", strerror(errno));
        return;
    }
    entry->size = total;
    entry->size_known = true;
    panel->status[0] = '\0';
}
#endif

static void view_selected_file(App *app, Panel *panel)
{
    FileEntry *entry = panel_selected_entry(panel);
    if (entry == NULL || panel_in_zip(panel)) {
        return;
    }

    if (entry->kind != ENTRY_FILE) {
#if TINYFM_EMBEDDED_PROFILE
        panel_set_status(panel, "Folder size is not available in low-memory mode");
#else
        calculate_selected_directory_size(panel, entry);
#endif
        return;
    }

    char full_path[PATH_MAX];
    if (!panel_join_name(panel, entry->name, full_path, sizeof(full_path))) {
        return;
    }

    if (!viewer_open(&app->viewer, full_path)) {
        panel_set_status(panel, "Cannot view: %s", strerror(errno));
    }
}

static void handle_viewer_key(App *app, Input input)
{
    switch (input.key) {
        case KEY_UP:
        case KEY_DOWN:
        case KEY_LEFT:
        case KEY_RIGHT:
        case KEY_HOME:
        case KEY_END:
        case KEY_PAGE_UP:
        case KEY_PAGE_DOWN:
            viewer_move(app, input.key);
            break;

        case KEY_F2:
            app->viewer.wrap = !app->viewer.wrap;
            app->viewer.left_column = 0;
            break;

        case KEY_ESCAPE:
        case KEY_F10:
            viewer_close(&app->viewer);
            break;

        case KEY_QUIT:
            viewer_close(&app->viewer);
            app->running = false;
            break;

        default:
            break;
    }
}

#if TINYFM_SHELL_SUPPORT
static void run_command(App *app)
{
    Panel *panel = &app->panels[app->active_panel];
    if (app->command[0] == '\0') {
        return;
    }

    char work_directory[PATH_MAX];
#if TINYFM_ZIP_SUPPORT
    if (panel_in_zip(panel)) {
        if (!path_join(work_directory, sizeof(work_directory), panel->zip_path, "..") ||
            !canonicalize_path(work_directory, work_directory, sizeof(work_directory))) {
            panel_set_status(panel, "Cannot change directory: %s", strerror(errno));
            return;
        }
    } else {
#endif
        snprintf(work_directory, sizeof(work_directory), "%s", panel->path);
#if TINYFM_ZIP_SUPPORT
    }
#endif

    char location[PATH_MAX];
    panel_format_location(panel, location, sizeof(location));

    const bool restore_panels = app->terminal.ui_active;
    terminal_leave_ui(&app->terminal);
    printf("%s>%s\n", location, app->command);
    fflush(stdout);

#ifdef _WIN32
    bool entered = SetCurrentDirectoryA(work_directory) != 0;
#else
    bool entered = chdir(work_directory) == 0;
#endif
    if (!entered) {
        printf("tinyfm: cannot change directory: %s\n", work_directory);
        fflush(stdout);
    } else if (system(app->command) == -1) {
        printf("tinyfm: cannot run command: %s\n", strerror(errno));
        fflush(stdout);
    }

    app->command[0] = '\0';

    if (restore_panels) {
        if (show_panels(app)) {
            refresh_panel(panel);
        }
    } else {
        terminal_enable_raw_input(&app->terminal);
    }
}
#endif

static bool entry_name_is_safe(const char *name)
{
    if (name[0] == '\0' || strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
        return false;
    }

    for (const char *cursor = name; *cursor != '\0'; ++cursor) {
        if (*cursor == '/' || *cursor == '\\') {
            return false;
        }
#ifdef _WIN32
        if (strchr("<>:\"|?*", *cursor) != NULL) {
            return false;
        }
#endif
    }
    return true;
}

static bool is_dot_name(const char *name)
{
    return strcmp(name, ".") == 0 || strcmp(name, "..") == 0;
}

/* A tree deeper than the budget allows is refused rather than risking the
 * stack. ENOMEM is what ran out, so the caller's message stays true. */
static bool depth_is_left(unsigned depth)
{
    if (depth < COPY_MAX_DEPTH) {
        return true;
    }
    errno = ENOMEM;
    return false;
}

static bool remove_tree(char *path, unsigned depth);

/* Empties a directory in place: each child name is pushed onto the same
 * buffer and cut back again, so a level costs a handle, not another path. */
static bool remove_directory(char *path, unsigned depth)
{
    DIR *directory = opendir(path);
    if (directory == NULL) {
        return false;
    }

    const size_t length = strlen(path);
    bool success = true;
    for (;;) {
        struct dirent *item = readdir(directory);
        if (item == NULL) {
            break;
        }
        if (is_dot_name(item->d_name)) {
            continue;
        }

        path[length] = '\0';
        if (!path_push(path, PATH_MAX, item->d_name) || !remove_tree(path, depth + 1u)) {
            success = false;
            break;
        }
    }

    closedir(directory);
    path[length] = '\0';
    return success;
}

static bool remove_tree(char *path, unsigned depth)
{
    struct stat metadata;
    if (stat(path, &metadata) != 0) {
        return false;
    }

    if (S_ISDIR(metadata.st_mode)) {
        if (!depth_is_left(depth) || !remove_directory(path, depth)) {
            return false;
        }
#ifdef _WIN32
        return _rmdir(path) == 0;
#else
        return rmdir(path) == 0;
#endif
    }

    return remove(path) == 0;
}

/* path must be a PATH_MAX buffer; the walk writes child names into it. */
static bool remove_entry(char *path)
{
    return remove_tree(path, 0);
}

/* True when child is parent itself or sits below it. Both must be canonical.
 * Copying a path into itself would truncate the file or recurse for ever. */
static bool path_is_within(const char *parent, const char *child)
{
    size_t length = strlen(parent);
    if (length == 0) {
        return false;
    }
    while (length > 1u && (parent[length - 1u] == '/' || parent[length - 1u] == '\\')) {
        --length;
    }

    for (size_t index = 0; index < length; ++index) {
#ifdef _WIN32
        char left = (char)tolower((unsigned char)parent[index]);
        char right = (char)tolower((unsigned char)child[index]);
        left = left == '/' ? '\\' : left;
        right = right == '/' ? '\\' : right;
#else
        char left = parent[index];
        char right = child[index];
#endif
        if (right == '\0' || left != right) {
            return false;
        }
    }

    /* A parent that is just a root ("/" or "C:\") already ends on a separator. */
    return parent[length - 1u] == '/' || parent[length - 1u] == '\\' ||
           child[length] == '\0' || child[length] == '/' || child[length] == '\\';
}

static bool path_exists(const char *path)
{
    struct stat metadata;
    return stat(path, &metadata) == 0;
}

/* The only step that needs a data buffer. It must stay out of line: inlined
 * into the tree walk, its buffer would sit in every level's stack frame. */
__attribute__((noinline))
static bool copy_file(const char *source, const char *destination, int mode)
{
#ifdef _WIN32
    int source_fd = open(source, O_RDONLY | O_BINARY);
    int destination_fd = open(destination, O_WRONLY | O_CREAT | O_TRUNC | O_BINARY, mode);
#else
    int source_fd = open(source, O_RDONLY);
    int destination_fd = open(destination, O_WRONLY | O_CREAT | O_TRUNC, (mode_t)mode);
#endif
    if (source_fd < 0 || destination_fd < 0) {
        if (source_fd >= 0) {
            close(source_fd);
        }
        if (destination_fd >= 0) {
            close(destination_fd);
        }
        return false;
    }

    char buffer[COPY_BUFFER_BYTES];
    bool success = true;
    for (;;) {
        ssize_t read_count = read(source_fd, buffer, sizeof(buffer));
        if (read_count < 0) {
            success = false;
            break;
        }
        if (read_count == 0) {
            break;
        }
        ssize_t offset = 0;
        while (offset < read_count) {
            unsigned int chunk = (unsigned int)(read_count - offset);
            ssize_t written = write(destination_fd, buffer + offset, chunk);
            if (written < 0) {
                success = false;
                break;
            }
            offset += written;
        }
        if (!success) {
            break;
        }
    }

    /* A failed close can still mean lost bytes, so it counts as a failure. */
    if (close(destination_fd) != 0) {
        success = false;
    }
    close(source_fd);
    return success;
}

static bool copy_tree(char *source, char *destination, unsigned depth);

/* Copies the children one at a time, pushing each name onto both buffers and
 * cutting them back, so a level costs two handles rather than two paths. */
static bool copy_directory(char *source, char *destination, unsigned depth)
{
    DIR *directory = opendir(source);
    if (directory == NULL) {
        return false;
    }

    const size_t source_length = strlen(source);
    const size_t destination_length = strlen(destination);
    bool success = true;
    for (;;) {
        struct dirent *item = readdir(directory);
        if (item == NULL) {
            break;
        }
        if (is_dot_name(item->d_name)) {
            continue;
        }

        source[source_length] = '\0';
        destination[destination_length] = '\0';
        if (!path_push(source, PATH_MAX, item->d_name) ||
            !path_push(destination, PATH_MAX, item->d_name) ||
            !copy_tree(source, destination, depth + 1u)) {
            success = false;
            break;
        }
    }

    closedir(directory);
    source[source_length] = '\0';
    destination[destination_length] = '\0';
    return success;
}

static bool copy_tree(char *source, char *destination, unsigned depth)
{
    struct stat metadata;
    if (stat(source, &metadata) != 0) {
        return false;
    }

    if (!S_ISDIR(metadata.st_mode)) {
        return copy_file(source, destination, (int)(metadata.st_mode & 0777));
    }
    if (!depth_is_left(depth)) {
        return false;
    }

#ifdef _WIN32
    if (_mkdir(destination) != 0 && errno != EEXIST) {
#else
    if (mkdir(destination, metadata.st_mode & 0777) != 0 && errno != EEXIST) {
#endif
        return false;
    }
    return copy_directory(source, destination, depth);
}

/* Both must be PATH_MAX buffers; the walk writes child names into them. */
static bool copy_entry(char *source, char *destination)
{
    return copy_tree(source, destination, 0);
}

/* A rename must never overwrite. Windows refuses for us, and still allows a
 * change of letter case on the same file; POSIX rename would replace the
 * target without a word, so look first. */
static bool rename_entry(const char *source, const char *destination)
{
#ifdef _WIN32
    return MoveFileExA(source, destination, 0) != 0;
#else
    if (path_exists(destination)) {
        errno = EEXIST;
        return false;
    }
    return rename(source, destination) == 0;
#endif
}

static bool move_entry(char *source, char *destination)
{
#ifdef _WIN32
    if (MoveFileExA(source, destination, MOVEFILE_REPLACE_EXISTING)) {
        return true;
    }
#else
    if (rename(source, destination) == 0) {
        return true;
    }
#endif
    /* Another device: fall back to a copy, then drop the source. */
    return copy_entry(source, destination) && remove_entry(source);
}

static void refresh_panels_at_path(App *app, const char *path)
{
    for (int index = 0; index < 2; ++index) {
        if (strcmp(app->panels[index].path, path) == 0) {
            refresh_panel(&app->panels[index]);
        }
    }
}

static void dialog_close(App *app)
{
    app->dialog.kind = DIALOG_NONE;
    app->dialog.text[0] = '\0';
}

static void dialog_open(App *app, DialogKind kind)
{
    app->dialog.kind = kind;
    app->dialog.text[0] = '\0';
    app->dialog.root_count = 0;
    app->dialog.selected = 0;
}

static void dialog_open_delete(App *app, Panel *panel)
{
    if (panel_in_zip(panel)) {
        panel_set_status(panel, "Read-only inside zip");
        return;
    }

    /* Marked entries win over the cursor, so the prompt must name them. */
    size_t marked = panel_marked_count(panel);
    if (marked > 0) {
        dialog_open(app, DIALOG_DELETE);
        snprintf(app->dialog.text, sizeof(app->dialog.text), "%zu marked items", marked);
        return;
    }

    FileEntry *entry = panel_selected_entry(panel);
    if (entry == NULL || entry->kind == ENTRY_PARENT) {
        panel_set_status(panel, "Cannot delete");
        return;
    }

    dialog_open(app, DIALOG_DELETE);
    snprintf(app->dialog.text, sizeof(app->dialog.text), "%s", entry->name);
}

static bool add_root(Dialog *dialog, const char *path)
{
    if (dialog->root_count >= ROOT_CAPACITY || path == NULL || path[0] == '\0') {
        return false;
    }

    char canonical[PATH_MAX];
    if (!canonicalize_path(path, canonical, sizeof(canonical))) {
        return false;
    }

    for (int index = 0; index < dialog->root_count; ++index) {
        if (strcmp(dialog->roots[index], canonical) == 0) {
            return true;
        }
    }

    size_t length = strlen(canonical);
    if (length + 1u > ROOT_PATH_CAPACITY) {
        return false;
    }

    memcpy(dialog->roots[dialog->root_count], canonical, length + 1u);
    ++dialog->root_count;
    return true;
}

static void fill_available_roots(Dialog *dialog)
{
    dialog->root_count = 0;

#ifdef _WIN32
    DWORD mask = GetLogicalDrives();
    for (int index = 0; index < 26; ++index) {
        if ((mask & (1u << index)) == 0) {
            continue;
        }
        char root[] = {'A' + (char)index, ':', '\\', '\0'};
        add_root(dialog, root);
    }
#else
    add_root(dialog, "/");
    const char *home = getenv("HOME");
    if (home != NULL) {
        add_root(dialog, home);
    }
    add_root(dialog, "/mnt");
    add_root(dialog, "/media");
#endif
}

static void dialog_open_change_drive(App *app, int panel_index)
{
    dialog_open(app, DIALOG_CHANGE_DRIVE);
    app->dialog.target_panel = panel_index;
    fill_available_roots(&app->dialog);

    if (app->dialog.root_count == 0) {
        panel_set_status(&app->panels[panel_index], "No drives found");
        dialog_close(app);
        return;
    }

    const Panel *panel = &app->panels[panel_index];
#if TINYFM_ZIP_SUPPORT
    const char *current = panel_in_zip(panel) ? panel->zip_path : panel->path;
#else
    const char *current = panel->path;
#endif
    app->dialog.selected = 0;
#ifdef _WIN32
    for (int index = 0; index < app->dialog.root_count; ++index) {
        if (current[0] != '\0' && current[1] == ':' &&
            toupper((unsigned char)current[0]) ==
                toupper((unsigned char)app->dialog.roots[index][0])) {
            app->dialog.selected = index;
            break;
        }
    }
#else
    size_t best_length = 0;
    for (int index = 0; index < app->dialog.root_count; ++index) {
        size_t length = strlen(app->dialog.roots[index]);
        if (strncmp(current, app->dialog.roots[index], length) != 0) {
            continue;
        }
        if (current[length] != '\0' && current[length] != '/') {
            continue;
        }
        if (length >= best_length) {
            best_length = length;
            app->dialog.selected = index;
        }
    }
#endif
}

static void dialog_confirm_change_drive(App *app)
{
    Dialog *dialog = &app->dialog;
    if (dialog->selected >= dialog->root_count) {
        dialog_close(app);
        return;
    }

    int panel_index = dialog->target_panel;
    char root[ROOT_PATH_CAPACITY];
    snprintf(root, sizeof(root), "%s", dialog->roots[dialog->selected]);
    dialog_close(app);

    if (panel_load(&app->panels[panel_index], root)) {
        app->active_panel = panel_index;
    }
}

static void dialog_confirm_make_folder(App *app)
{
    Panel *panel = &app->panels[app->active_panel];
    if (!entry_name_is_safe(app->dialog.text)) {
        panel_set_status(panel, "Invalid folder name");
        dialog_close(app);
        return;
    }

    char full_path[PATH_MAX];
    if (!panel_join_name(panel, app->dialog.text, full_path, sizeof(full_path))) {
        dialog_close(app);
        return;
    }

#ifdef _WIN32
    if (_mkdir(full_path) != 0) {
#else
    if (mkdir(full_path, 0755) != 0) {
#endif
        panel_set_status(panel, "Cannot create: %s", strerror(errno));
        dialog_close(app);
        return;
    }

    char created_name[DIALOG_TEXT_CAPACITY];
    snprintf(created_name, sizeof(created_name), "%s", app->dialog.text);
    dialog_close(app);
    refresh_panels_at_path(app, panel->path);
    panel_select_name(panel, created_name);
}

/* FAR's Shift+F6: rename the entry under the cursor where it stands. */
static void dialog_open_rename(App *app, Panel *panel)
{
    if (panel_in_zip(panel)) {
        panel_set_status(panel, "Read-only inside zip");
        return;
    }

    FileEntry *entry = panel_selected_entry(panel);
    if (entry == NULL || entry->kind == ENTRY_PARENT) {
        panel_set_status(panel, "Nothing to rename");
        return;
    }

    dialog_open(app, DIALOG_RENAME);
    snprintf(app->dialog.text, sizeof(app->dialog.text), "%s", entry->name);
}

static void dialog_confirm_rename(App *app)
{
    Panel *panel = &app->panels[app->active_panel];
    FileEntry *entry = panel_selected_entry(panel);

    /* A name only, so the entry cannot leave the directory it is shown in. */
    if (entry == NULL || entry->kind == ENTRY_PARENT ||
        !entry_name_is_safe(app->dialog.text)) {
        panel_set_status(panel, "Invalid name");
        dialog_close(app);
        return;
    }

    char new_name[DIALOG_TEXT_CAPACITY];
    snprintf(new_name, sizeof(new_name), "%s", app->dialog.text);
    if (strcmp(entry->name, new_name) == 0) {
        dialog_close(app);
        return;
    }

    char source[PATH_MAX];
    char destination[PATH_MAX];
    if (!panel_join_name(panel, entry->name, source, sizeof(source)) ||
        !panel_join_name(panel, new_name, destination, sizeof(destination))) {
        dialog_close(app);
        return;
    }

    dialog_close(app);
    if (!rename_entry(source, destination)) {
        panel_set_status(panel, "Cannot rename: %s", strerror(errno));
        return;
    }
    refresh_panels_at_path(app, panel->path);
    panel_select_name(panel, new_name);
}

static void dialog_confirm_delete(App *app)
{
    Panel *panel = &app->panels[app->active_panel];

    size_t marked = panel_marked_count(panel);
    if (marked > 0) {
        char status[STATUS_CAPACITY] = "";
        size_t done = 0;
        for (size_t index = 0; index < panel->entry_count; ++index) {
            FileEntry *entry = &panel->entries[index];
            if (entry->kind == ENTRY_PARENT || !entry->marked) {
                continue;
            }
            char full_path[PATH_MAX];
            if (!path_join(full_path, sizeof(full_path), panel->path, entry->name)) {
                snprintf(status, sizeof(status), "Path is too long");
                break;
            }
            if (!remove_entry(full_path)) {
                snprintf(status, sizeof(status), "Cannot delete %s: %s",
                         entry->name, strerror(errno));
                break;
            }
            ++done;
        }
        if (status[0] == '\0') {
            snprintf(status, sizeof(status), "Deleted %zu items", done);
        }

        size_t selected_index = panel->selected;
        dialog_close(app);
        refresh_panels_at_path(app, panel->path); /* A refresh clears the status. */
        panel->selected = panel->entry_count == 0 ? 0
                        : (selected_index < panel->entry_count ? selected_index
                                                               : panel->entry_count - 1u);
        panel_set_status(panel, "%s", status);
        return;
    }

    FileEntry *entry = panel_selected_entry(panel);
    if (entry == NULL || entry->kind == ENTRY_PARENT ||
        strcmp(entry->name, app->dialog.text) != 0) {
        panel_set_status(panel, "Cannot delete");
        dialog_close(app);
        return;
    }

    char full_path[PATH_MAX];
    if (!panel_join_name(panel, entry->name, full_path, sizeof(full_path))) {
        dialog_close(app);
        return;
    }

    size_t selected_index = panel->selected;
    if (!remove_entry(full_path)) {
        panel_set_status(panel, "Cannot delete: %s", strerror(errno));
        dialog_close(app);
        return;
    }

    dialog_close(app);
    refresh_panels_at_path(app, panel->path);
    if (panel->entry_count == 0) {
        panel->selected = 0;
    } else if (selected_index >= panel->entry_count) {
        panel->selected = panel->entry_count - 1;
    } else {
        panel->selected = selected_index;
    }
}

/* Embedded has no path input, so the target is always the other panel. */
static const char *transfer_target(const App *app)
{
#if TINYFM_EMBEDDED_PROFILE
    return app->panels[1 - app->active_panel].path;
#else
    return app->transfer.target_directory;
#endif
}

static void dialog_open_copy_move(App *app, DialogKind kind)
{
    Panel *panel = &app->panels[app->active_panel];
    const Panel *target = &app->panels[1 - app->active_panel];
    if (panel_in_zip(panel) || panel_in_zip(target)) {
        panel_set_status(panel, "Read-only inside zip");
        return;
    }

    FileEntry *entry = panel_selected_entry(panel);
    if (panel_marked_count(panel) == 0 && (entry == NULL || entry->kind == ENTRY_PARENT)) {
        panel_set_status(panel, "Nothing to %s", kind == DIALOG_MOVE ? "move" : "copy");
        return;
    }

    dialog_open(app, kind);
    if (dialog_takes_text(kind)) {
        snprintf(app->dialog.text, sizeof(app->dialog.text), "%s", target->path);
    } else {
        /* Nothing to edit, so show what is about to be transferred. */
        snprintf(app->dialog.text, sizeof(app->dialog.text), "%s", entry->name);
    }
}

/* Marked entries win over the cursor, the same rule delete uses. */
static bool transfer_wants_entry(const Panel *panel, const Transfer *transfer, size_t index)
{
    if (panel->entries[index].kind == ENTRY_PARENT) {
        return false;
    }
    return transfer->marked_count > 0 ? panel->entries[index].marked
                                      : index == panel->selected;
}

/* Both panels can show a directory the transfer touched, so refresh by path.
 * The status must come last: a refresh clears it. */
static void transfer_finish(App *app, const char *status)
{
    Panel *panel = &app->panels[app->active_panel];
    char source_directory[PATH_MAX];
    char target_directory[PATH_MAX];
    snprintf(source_directory, sizeof(source_directory), "%s", panel->path);
    snprintf(target_directory, sizeof(target_directory), "%s", transfer_target(app));

    dialog_close(app);
    refresh_panels_at_path(app, source_directory);
    refresh_panels_at_path(app, target_directory);
    panel_set_status(panel, "%s", status);
}

/* Runs the transfer until it ends or an overwrite needs an answer. On a pause
 * index still points at the unfinished entry, so the answer resumes on it. */
static void transfer_run(App *app)
{
    Panel *panel = &app->panels[app->active_panel];
    Transfer *transfer = &app->transfer;
    char status[STATUS_CAPACITY] = "";

    while (transfer->index < panel->entry_count) {
        if (!transfer_wants_entry(panel, transfer, transfer->index)) {
            ++transfer->index;
            continue;
        }

        FileEntry *entry = &panel->entries[transfer->index];
        char source_path[PATH_MAX];
        char destination_path[PATH_MAX];
        if (!path_join(source_path, sizeof(source_path), panel->path, entry->name) ||
            !path_join(destination_path,
                       sizeof(destination_path),
                       transfer_target(app),
                       entry->name)) {
            snprintf(status, sizeof(status), "Path is too long");
            break;
        }

        if (path_is_within(source_path, destination_path)) {
            snprintf(status, sizeof(status), "Cannot %s %s into itself",
                     transfer->move ? "move" : "copy", entry->name);
            break;
        }

        if (!transfer->overwrite_all && !transfer->overwrite_current &&
            path_exists(destination_path)) {
            dialog_open(app, DIALOG_OVERWRITE);
            snprintf(app->dialog.text, sizeof(app->dialog.text), "%s", entry->name);
            return;
        }

        if (transfer->move ? !move_entry(source_path, destination_path)
                           : !copy_entry(source_path, destination_path)) {
            snprintf(status, sizeof(status), "Cannot %s %s: %s",
                     transfer->move ? "move" : "copy", entry->name, strerror(errno));
            break;
        }

        transfer->overwrite_current = false;
        ++transfer->done_count;
        ++transfer->index;
    }

    if (status[0] == '\0') {
        snprintf(status, sizeof(status), "%s %zu item%s to %s",
                 transfer->move ? "Moved" : "Copied",
                 transfer->done_count,
                 transfer->done_count == 1u ? "" : "s",
                 transfer_target(app));
    }
    transfer_finish(app, status);
}

/* Desktop reads the typed target and has to check it; embedded uses the other
 * panel, which is already an open directory. */
static bool transfer_take_target(App *app, Panel *panel)
{
#if TINYFM_EMBEDDED_PROFILE
    (void)panel;
    dialog_close(app);
    return true;
#else
    char requested[PATH_MAX];
    snprintf(requested, sizeof(requested), "%s", app->dialog.text);
    dialog_close(app);

    struct stat metadata;
    char *target = app->transfer.target_directory;
    if (requested[0] == '\0' ||
        !canonicalize_path(requested, target, sizeof(app->transfer.target_directory)) ||
        stat(target, &metadata) != 0 || !S_ISDIR(metadata.st_mode)) {
        panel_set_status(panel, "Target is not a directory");
        return false;
    }
    return true;
#endif
}

static void dialog_confirm_copy_move(App *app, bool move)
{
    Panel *panel = &app->panels[app->active_panel];
    Transfer *transfer = &app->transfer;

    size_t marked_count = panel_marked_count(panel);
    if (marked_count == 0) {
        FileEntry *entry = panel_selected_entry(panel);
        if (entry == NULL || entry->kind == ENTRY_PARENT) {
            dialog_close(app);
            panel_set_status(panel, "Nothing to %s", move ? "move" : "copy");
            return;
        }
    }

    memset(transfer, 0, sizeof(*transfer));
    if (!transfer_take_target(app, panel)) {
        return;
    }
    transfer->move = move;
    transfer->marked_count = marked_count;
    transfer_run(app);
}

static void transfer_cancel(App *app)
{
    char status[STATUS_CAPACITY];
    snprintf(status, sizeof(status), "%s stopped after %zu items",
             app->transfer.move ? "Move" : "Copy", app->transfer.done_count);
    transfer_finish(app, status);
}

static void dialog_confirm_overwrite(App *app, Input input)
{
    Transfer *transfer = &app->transfer;
    if (input.key != KEY_CHAR) {
        return;
    }

    switch (toupper((unsigned char)input.character)) {
        case 'A':
            transfer->overwrite_all = true;
            break;
        case 'Y':
            transfer->overwrite_current = true;
            break;
        case 'N':
            ++transfer->index; /* Skip this entry only; later clashes ask again. */
            break;
        default:
            return;
    }

    dialog_close(app);
    transfer_run(app);
}

static void handle_change_drive_key(App *app, Input input)
{
    Dialog *dialog = &app->dialog;
    int columns = 0;
    terminal_get_size(&app->terminal, &columns, NULL);
    int per_row = drive_items_per_row(dialog_width_for(columns));

    switch (input.key) {
        case KEY_ESCAPE:
            dialog_close(app);
            break;

        case KEY_ENTER:
            dialog_confirm_change_drive(app);
            break;

        case KEY_LEFT:
            if (dialog->selected > 0) {
                --dialog->selected;
            }
            break;

        case KEY_RIGHT:
            if (dialog->selected + 1 < dialog->root_count) {
                ++dialog->selected;
            }
            break;

        case KEY_UP:
            if (dialog->selected >= per_row) {
                dialog->selected -= per_row;
            }
            break;

        case KEY_DOWN:
            if (dialog->selected + per_row < dialog->root_count) {
                dialog->selected += per_row;
            } else if (dialog->root_count > 0) {
                dialog->selected = dialog->root_count - 1;
            }
            break;

        case KEY_HOME:
            dialog->selected = 0;
            break;

        case KEY_END:
            if (dialog->root_count > 0) {
                dialog->selected = dialog->root_count - 1;
            }
            break;

        case KEY_CHAR: {
            char letter = (char)toupper((unsigned char)input.character);
            for (int index = 0; index < dialog->root_count; ++index) {
                char label[ROOT_PATH_CAPACITY];
                root_label(dialog->roots[index], label, sizeof(label));
                if (label[0] == letter) {
                    dialog->selected = index;
                    dialog_confirm_change_drive(app);
                    break;
                }
            }
            break;
        }

        case KEY_F10:
        case KEY_QUIT:
            dialog_open(app, DIALOG_QUIT);
            break;

        default:
            break;
    }
}

static void handle_panel_key(App *app, Input input);

static void handle_fast_find_key(App *app, Input input)
{
    Panel *panel = &app->panels[app->active_panel];

    if (input.key == KEY_ESCAPE || input.key == KEY_F10) {
        dialog_close(app);
        return;
    }

    if (input.key == KEY_ENTER && input.ctrl) {
        panel_fast_find(panel, app->dialog.text, true);
        return;
    }

    if (input.key == KEY_BACKSPACE) {
        text_erase_last(app->dialog.text);
        if (app->dialog.text[0] != '\0') {
            panel_fast_find(panel, app->dialog.text, false);
        }
        return;
    }

    if (input.key == KEY_CHAR) {
        fast_find_append_char(app, input.character);
        return;
    }

    dialog_close(app);
    handle_panel_key(app, input);
}

static void handle_dialog_key(App *app, Input input)
{
    if (app->dialog.kind == DIALOG_CHANGE_DRIVE) {
        handle_change_drive_key(app, input);
        return;
    }
    if (app->dialog.kind == DIALOG_FAST_FIND) {
        handle_fast_find_key(app, input);
        return;
    }
    if (app->dialog.kind == DIALOG_OVERWRITE) {
        if (input.key == KEY_ESCAPE || input.key == KEY_F10) {
            transfer_cancel(app); /* Already-copied entries still need a refresh. */
            return;
        }
        dialog_confirm_overwrite(app, input);
        return;
    }

    switch (input.key) {
        case KEY_ESCAPE:
            dialog_close(app);
            break;

        case KEY_ENTER:
            switch (app->dialog.kind) {
                case DIALOG_MAKE_FOLDER:
                    dialog_confirm_make_folder(app);
                    break;
                case DIALOG_RENAME:
                    dialog_confirm_rename(app);
                    break;
                case DIALOG_DELETE:
                    dialog_confirm_delete(app);
                    break;
                case DIALOG_COPY:
                    dialog_confirm_copy_move(app, false);
                    break;
                case DIALOG_MOVE:
                    dialog_confirm_copy_move(app, true);
                    break;
                case DIALOG_QUIT:
                    dialog_close(app);
                    app->running = false;
                    break;
                default:
                    break;
            }
            break;

        case KEY_BACKSPACE:
            if (dialog_takes_text(app->dialog.kind)) {
                text_erase_last(app->dialog.text);
            }
            break;

        case KEY_CHAR:
            if (dialog_takes_text(app->dialog.kind)) {
                text_append_char(app->dialog.text, DIALOG_TEXT_CAPACITY, input.character);
            }
            break;

        case KEY_F10:
        case KEY_QUIT:
            if (app->dialog.kind == DIALOG_QUIT) {
                dialog_close(app);
                app->running = false;
            } else {
                dialog_open(app, DIALOG_QUIT);
            }
            break;

        default:
            break;
    }
}

static void handle_panel_key(App *app, Input input)
{
    Panel *active = &app->panels[app->active_panel];

    int columns;
    int rows;
    terminal_get_size(&app->terminal, &columns, &rows);
    int left_width = columns / 2;
    int active_width = app->active_panel == 0 ? left_width : columns - left_width;
    int panel_height = rows - 2;

    switch (input.key) {
        case KEY_UP:
        case KEY_DOWN:
        case KEY_LEFT:
        case KEY_RIGHT:
        case KEY_HOME:
        case KEY_END:
        case KEY_PAGE_UP:
        case KEY_PAGE_DOWN:
            move_selection(active, input.key, active_width, panel_height);
            break;

        case KEY_TAB:
            app->active_panel = 1 - app->active_panel;
            break;

        case KEY_ENTER:
#if TINYFM_SHELL_SUPPORT
            if (app->command[0] != '\0') {
                run_command(app);
            } else {
                activate_selection(app, active);
            }
#else
            activate_selection(app, active);
#endif
            break;

        case KEY_BACKSPACE:
#if TINYFM_SHELL_SUPPORT
            if (app->command[0] != '\0') {
                text_erase_last(app->command);
            } else {
                go_to_parent(active);
            }
#else
            go_to_parent(active);
#endif
            break;

        case KEY_CHAR:
            if (input.alt) {
#if TINYFM_SHELL_SUPPORT
                if (input.character == 'h' || input.character == 'H') {
                    toggle_show_hidden(active);
                    break;
                }
#endif
                dialog_open(app, DIALOG_FAST_FIND);
                fast_find_append_char(app, input.character);
                break;
            }
#if TINYFM_SHELL_SUPPORT
            text_append_char(app->command, COMMAND_CAPACITY, input.character);
#else
            if (input.character == 'h' || input.character == 'H') {
                toggle_show_hidden(active);
            }
#endif
            break;

        case KEY_REFRESH:
            refresh_panel(active);
            break;

        case KEY_TOGGLE_USER_SCREEN:
            show_user_screen(app);
            break;

        case KEY_F3:
            view_selected_file(app, active);
            break;

#if !TINYFM_EMBEDDED_PROFILE
        case KEY_MARK:
            panel_toggle_marked(active);
            break;

        case KEY_MARK_ALL:
            panel_set_all_marked(active, true);
            break;

        case KEY_UNMARK_ALL:
            panel_set_all_marked(active, false);
            break;
#endif

        case KEY_F5:
            dialog_open_copy_move(app, DIALOG_COPY);
            break;

        case KEY_F6:
            dialog_open_copy_move(app, DIALOG_MOVE);
            break;

        case KEY_SHIFT_F6:
            dialog_open_rename(app, active);
            break;

        case KEY_CTRL_F3:
        case KEY_CTRL_F4:
        case KEY_CTRL_F5:
        case KEY_CTRL_F6:
        case KEY_CTRL_F7:
#if !TINYFM_EMBEDDED_PROFILE
        case KEY_CTRL_F8:
        case KEY_CTRL_F9:
#endif
            panel_set_sort_mode(active, sort_mode_for_key(input.key));
            break;

        case KEY_F7:
            if (panel_in_zip(active)) {
                panel_set_status(active, "Read-only inside zip");
            } else {
                dialog_open(app, DIALOG_MAKE_FOLDER);
            }
            break;

        case KEY_F8:
            dialog_open_delete(app, active);
            break;

        case KEY_ALT_F1:
            dialog_open_change_drive(app, 0);
            break;

        case KEY_ALT_F2:
            dialog_open_change_drive(app, 1);
            break;

        case KEY_F10:
        case KEY_QUIT:
            dialog_open(app, DIALOG_QUIT);
            break;

        case KEY_ESCAPE:
#if TINYFM_SHELL_SUPPORT
            app->command[0] = '\0';
#endif
            break;

        case KEY_F2:
#if TINYFM_EMBEDDED_PROFILE
        case KEY_MARK: /* No marking in embedded: one entry at a time. */
        case KEY_MARK_ALL:
        case KEY_UNMARK_ALL:
        case KEY_CTRL_F8:
        case KEY_CTRL_F9:
#endif
        case KEY_NONE:
            break;
    }
}

static void handle_key(App *app, Input input)
{
    if (app->dialog.kind != DIALOG_NONE) {
        handle_dialog_key(app, input);
        return;
    }
    handle_panel_key(app, input);
}

static bool get_current_directory(char *output, size_t capacity)
{
#ifdef _WIN32
    wchar_t wide_path[PATH_MAX];
    DWORD length = GetCurrentDirectoryW(PATH_MAX, wide_path);
    if (length == 0 || length >= PATH_MAX) {
        return false;
    }
    return wide_to_utf8(wide_path, output, capacity);
#else
    return getcwd(output, capacity) != NULL;
#endif
}

static const char *default_second_panel_path(const char *fallback,
                                             char *storage,
                                             size_t storage_size)
{
#ifdef _WIN32
    const wchar_t *home_wide = _wgetenv(L"USERPROFILE");
    if (home_wide == NULL || !wide_to_utf8(home_wide, storage, storage_size)) {
        return fallback;
    }
    return storage[0] != '\0' ? storage : fallback;
#else
    (void)storage;
    (void)storage_size;
    const char *home = getenv("HOME");
    return home != NULL && home[0] != '\0' ? home : fallback;
#endif
}

static bool initialize_panel(Panel *panel,
                             const char *path,
                             const char *fallback,
                             Scratch *scratch)
{
    memset(panel, 0, sizeof(*panel));
#if TINYFM_ZIP_SUPPORT
    panel->scratch = scratch;
#else
    (void)scratch;
#endif
    if (panel_load(panel, path)) {
        return true;
    }
    return strcmp(path, fallback) != 0 && panel_load(panel, fallback);
}

size_t tinyfm_allocation_bytes(void)
{
#if TINYFM_EMBEDDED_PROFILE
    return TINYFM_HEAP_BYTES;
#else
    return ALIGN_SIZE(sizeof(App), _Alignof(max_align_t)) + MIN_SCRATCH_BYTES;
#endif
}

int tinyfm_run(int argument_count,
               char **arguments,
               const TinyfmAllocator *allocator,
               uint8_t *framebuffer)
{
    if (allocator == NULL || allocator->allocate == NULL || allocator->release == NULL) {
        return EXIT_FAILURE;
    }
#if TINYFM_DOS_FRAMEBUFFER
    if (framebuffer == NULL) {
        return EXIT_FAILURE;
    }
#else
    (void)framebuffer;
#endif

    size_t allocation_bytes = tinyfm_allocation_bytes();
    App *app = allocator->allocate(allocator->context, allocation_bytes);
    if (app == NULL) {
        fprintf(stderr, "tinyfm: cannot get %zu bytes of RAM\n", allocation_bytes);
        return EXIT_FAILURE;
    }
    memset(app, 0, allocation_bytes);
    screen_set_framebuffer(&app->screen, framebuffer);

    size_t app_bytes = ALIGN_SIZE(sizeof(*app), _Alignof(max_align_t));
    scratch_init(&app->scratch,
                 (unsigned char *)app + app_bytes,
                 allocation_bytes - app_bytes);
    app->running = true;
    int exit_code = EXIT_FAILURE;
    bool draw_failed = false;

    char current_directory[PATH_MAX];
    if (!get_current_directory(current_directory, sizeof(current_directory))) {
        fprintf(stderr, "tinyfm: cannot determine current directory: %s\n", strerror(errno));
        goto shutdown;
    }

    char second_panel_storage[PATH_MAX];
    const char *left_path = argument_count > 1 ? arguments[1] : current_directory;
    const char *right_path = argument_count > 2
                           ? arguments[2]
                           : default_second_panel_path(current_directory,
                                                       second_panel_storage,
                                                       sizeof(second_panel_storage));

    if (!initialize_panel(&app->panels[0], left_path, current_directory, &app->scratch) ||
        !initialize_panel(&app->panels[1], right_path, current_directory, &app->scratch)) {
        fprintf(stderr, "tinyfm: cannot initialize file panels\n");
        goto shutdown;
    }

    if (!terminal_initialize(&app->terminal)) {
        fprintf(stderr, "tinyfm: stdin/stdout must be an interactive terminal\n");
        goto shutdown;
    }

    if (!terminal_enter_ui(&app->terminal)) {
        fprintf(stderr, "tinyfm: cannot enter terminal UI\n");
        goto shutdown;
    }
    exit_code = EXIT_SUCCESS;

    while (app->running) {
        if (!app->terminal.ui_active) {
            Input input = terminal_read_input(-1);
            if (input.key == KEY_TOGGLE_USER_SCREEN) {
                if (show_panels(app)) {
                    refresh_panel(&app->panels[app->active_panel]);
                }
            } else if (input.key == KEY_QUIT || input.key == KEY_F10) {
                app->running = false;
            }
            continue;
        }

        if (app->viewer.open) {
            if (!draw_viewer(app)) {
                app->running = false;
                draw_failed = true;
                break;
            }
            Input input = terminal_read_input(CLOCK_UPDATE_MS);
            if (input.key != KEY_NONE) {
                handle_viewer_key(app, input);
            }
            continue;
        }

        if (!draw_app(app)) {
            app->running = false;
            draw_failed = true;
            break;
        }

        Input input = terminal_read_input(CLOCK_UPDATE_MS);
        if (input.key == KEY_NONE) {
            continue;
        }

        handle_key(app, input);
    }

shutdown:
    viewer_close(&app->viewer);
    terminal_shutdown(&app->terminal);
    if (draw_failed) {
        fprintf(stderr, "tinyfm: cannot draw terminal UI\n");
        exit_code = EXIT_FAILURE;
    }
    screen_destroy(&app->screen);
    panel_destroy(&app->panels[0]);
    panel_destroy(&app->panels[1]);
    allocator->release(allocator->context, app);
    return exit_code;
}

#ifndef TINYFM_NO_MAIN
#if TINYFM_DOS_FRAMEBUFFER
static uint8_t host_framebuffer[TINYFM_FRAMEBUFFER_BYTES];
#endif

static void *host_allocate(void *context, size_t size)
{
    (void)context;
    return malloc(size);
}

static void host_release(void *context, void *memory)
{
    (void)context;
    free(memory);
}

int main(int argc, char **argv)
{
    const TinyfmAllocator allocator = {
        .context = NULL,
        .allocate = host_allocate,
        .release = host_release
    };
    uint8_t *framebuffer = NULL;
#if TINYFM_DOS_FRAMEBUFFER
    framebuffer = host_framebuffer;
#endif
    return tinyfm_run(argc, argv, &allocator, framebuffer);
}
#endif
