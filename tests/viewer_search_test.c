#include "../src/viewer.h"

#include <stdio.h>
#include <string.h>

static int failures;

static void check(bool condition, const char *what)
{
    if (!condition) {
        printf("FAIL: %s\n", what);
        ++failures;
    }
}

static void send(Viewer *viewer, Key key)
{
    Input input = {.key = key};
    (void)viewer_handle_key(viewer, input, 80, 25);
}

static void type(Viewer *viewer, const char *text)
{
    while (*text != '\0') {
        Input input = {.key = KEY_CHAR, .character = *text++};
        (void)viewer_handle_key(viewer, input, 80, 25);
    }
}

static void write_search_file(const char *path)
{
    char text[640];
    memset(text, 'x', sizeof(text));
    memcpy(text + 509, "Needle", 6);
    memcpy(text + 600, "nEeDlE", 6);

    FILE *file = fopen(path, "wb");
    check(file != NULL, "make search test file");
    if (file != NULL) {
        check(fwrite(text, 1, sizeof(text), file) == sizeof(text), "write search test file");
        fclose(file);
    }
}

static void check_streaming_search(const char *path)
{
    Viewer viewer = {0};
    write_search_file(path);
    check(viewer_open(&viewer, path, false), "open search test file");

    send(&viewer, KEY_F7);
    check(viewer.search_open, "F7 opens search");
    type(&viewer, "needle");
    send(&viewer, KEY_ENTER);
    check(viewer.match_valid && viewer.match_offset == 509,
          "case-insensitive match crosses the viewer window");

    send(&viewer, KEY_SHIFT_F7);
    check(viewer.match_valid && viewer.match_offset == 600, "Shift+F7 finds the next match");
    send(&viewer, KEY_SHIFT_F7);
    check(viewer.match_valid && viewer.match_offset == 509, "search wraps at the file end");

    viewer_close(&viewer);
}

static void check_not_found(const char *path)
{
    Viewer viewer = {0};
    check(viewer_open(&viewer, path, false), "reopen search test file");
    send(&viewer, KEY_F7);
    type(&viewer, "absent");
    send(&viewer, KEY_ENTER);
    check(viewer.search_open && viewer.search_failed && !viewer.match_valid,
          "a failed search keeps the field open");
    send(&viewer, KEY_ESCAPE);
    check(viewer.open && !viewer.search_open, "Esc closes only the search field");
    viewer_close(&viewer);
}

static void check_wrap_reaches_file_end(const char *path)
{
    char text[2405];
    memcpy(text, "head\n", 5);
    memset(text + 5, 'x', sizeof(text) - 5u);

    FILE *file = fopen(path, "wb");
    check(file != NULL, "make wrapped viewer file");
    if (file == NULL) {
        return;
    }
    check(fwrite(text, 1, sizeof(text), file) == sizeof(text), "write wrapped viewer file");
    fclose(file);

    Viewer viewer = {0};
    check(viewer_open(&viewer, path, false), "open wrapped viewer file");
    send(&viewer, KEY_F2);
    send(&viewer, KEY_END);
    check(viewer.top_offset == 5 && viewer.left_column == 560,
          "End shows the final wrapped row at the screen bottom");

    send(&viewer, KEY_HOME);
    for (int row = 0; row < 8; ++row) {
        send(&viewer, KEY_DOWN);
    }
    check(viewer.top_offset == 5 && viewer.left_column == 560,
          "Down reaches the final wrapped screen position");
    viewer_close(&viewer);
}

#if TINYFM_EDITOR
static void check_search_commits_current_line(const char *path)
{
    FILE *file = fopen(path, "wb");
    check(file != NULL, "make editor search file");
    if (file == NULL) {
        return;
    }
    fputs("one\nworld\n", file);
    fclose(file);

    Viewer viewer = {0};
    check(viewer_open(&viewer, path, true), "open editor search file");
    send(&viewer, KEY_END);
    type(&viewer, " NEEDLE");
    send(&viewer, KEY_F7);
    type(&viewer, "needle");
    send(&viewer, KEY_ENTER);
    check(viewer.match_valid && viewer.match_offset == 4,
          "editor search sees the current changed line");
    check(viewer.line_start == 0 && viewer.cursor_byte == 4,
          "editor cursor moves to the match");
    viewer_close(&viewer);
}
#endif

int main(int argument_count, char **arguments)
{
    const char *directory = argument_count > 1 ? arguments[1] : ".";
    char path[512];
    snprintf(path, sizeof(path), "%s/viewer-search-test.txt", directory);

    check_streaming_search(path);
    check_not_found(path);
    check_wrap_reaches_file_end(path);
#if TINYFM_EDITOR
    check_search_commits_current_line(path);
#endif
    remove(path);

    if (failures > 0) {
        printf("%d search check(s) failed\n", failures);
        return 1;
    }
    printf("viewer and editor search checks passed\n");
    return 0;
}
