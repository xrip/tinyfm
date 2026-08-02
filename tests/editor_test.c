/* Checks the F4 line editor through its public key interface. The editor is
 * desktop-only, so the build adds this check only for that profile.
 *
 * The main case is the one that used to corrupt files: the editor holds the
 * line under the cursor in its own buffer, so any key that moves off that
 * line must write it back before it works out where to go. Otherwise the
 * change in line length shifts every offset below it and the cursor lands
 * inside the wrong line. */

#include "../src/fileio.h"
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

static void write_text_file(const char *path, const char *text)
{
    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        perror(path);
        ++failures;
        return;
    }
    fputs(text, file);
    fclose(file);
}

static bool file_has_text(const char *path, const char *text)
{
    char buffer[256] = "";
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return false;
    }
    size_t read_count = fread(buffer, 1, sizeof(buffer) - 1u, file);
    buffer[read_count] = '\0';
    fclose(file);
    return strcmp(buffer, text) == 0;
}

static void send(Viewer *viewer, Key key)
{
    Input input = {.key = key, .character = '\0', .alt = false, .ctrl = false};
    (void)viewer_handle_key(viewer, input, 80, 25);
}

static void type(Viewer *viewer, char character)
{
    Input input = {.key = KEY_CHAR, .character = character, .alt = false, .ctrl = false};
    (void)viewer_handle_key(viewer, input, 80, 25);
}

static void check_line(Viewer *viewer, const char *text, const char *what)
{
    size_t length = strlen(text);
    check(viewer->line_length == length && memcmp(viewer->line, text, length) == 0, what);
    if (viewer->line_length != length || memcmp(viewer->line, text, length) != 0) {
        printf("  wanted \"%s\", got \"%.*s\"\n", text, (int)viewer->line_length, viewer->line);
    }
}

/* Growing a line then stepping down must land on the next line, not on the
 * newline left behind by the old, shorter line. */
static void check_down_after_growing_a_line(const char *path)
{
    Viewer viewer = {0};
    write_text_file(path, "aaa\nbbb\nccc\n");
    check(viewer_open(&viewer, path, true), "open for editing");

    check_line(&viewer, "aaa", "first line loaded");
    send(&viewer, KEY_END);
    type(&viewer, 'X');
    check_line(&viewer, "aaaX", "typed at the end of the first line");

    send(&viewer, KEY_DOWN);
    check_line(&viewer, "bbb", "down after growing lands on the second line");
    send(&viewer, KEY_DOWN);
    check_line(&viewer, "ccc", "down again lands on the third line");
    send(&viewer, KEY_UP);
    check_line(&viewer, "bbb", "up lands back on the second line");

    viewer_close(&viewer);
}

/* Shrinking is the dangerous direction: a stale offset used to land in the
 * middle of the next line, and editing there ate its first bytes. */
static void check_down_after_shrinking_a_line(const char *path)
{
    Viewer viewer = {0};
    write_text_file(path, "aaa\nbbb\nccc\n");
    check(viewer_open(&viewer, path, true), "open for editing");

    send(&viewer, KEY_END);
    send(&viewer, KEY_BACKSPACE);
    check_line(&viewer, "aa", "backspace shortened the first line");

    send(&viewer, KEY_DOWN);
    check_line(&viewer, "bbb", "down after shrinking lands on the second line");

    viewer_close(&viewer);
}

/* Page down has the same problem, and clamps to the last line. */
static void check_page_down_after_an_edit(const char *path)
{
    Viewer viewer = {0};
    write_text_file(path, "aaa\nbbb\nccc\n");
    check(viewer_open(&viewer, path, true), "open for editing");

    send(&viewer, KEY_END);
    type(&viewer, 'X');
    send(&viewer, KEY_PAGE_DOWN);
    check(viewer.line_start <= viewer.file_size, "page down stays inside the file");
    check(!viewer.dirty, "page down wrote the line back");

    viewer_close(&viewer);
}

/* F2 writes the whole buffer, including the line still under the cursor. */
static void check_save_keeps_every_change(const char *path)
{
    Viewer viewer = {0};
    write_text_file(path, "aaa\nbbb\nccc\n");
    check(viewer_open(&viewer, path, true), "open for editing");

    send(&viewer, KEY_END);
    type(&viewer, 'X');
    send(&viewer, KEY_DOWN);
    send(&viewer, KEY_END);
    type(&viewer, 'Y');
    send(&viewer, KEY_F2);

    check(file_has_text(path, "aaaX\nbbbY\nccc\n"), "saved file holds both edits");
    check(!viewer.file_dirty, "the buffer is clean after a save");

    viewer_close(&viewer);
}

/* Enter splits and Backspace at column 0 joins, both through the buffer. */
static void check_split_and_join(const char *path)
{
    Viewer viewer = {0};
    write_text_file(path, "abcd\n");
    check(viewer_open(&viewer, path, true), "open for editing");

    send(&viewer, KEY_RIGHT);
    send(&viewer, KEY_RIGHT);
    send(&viewer, KEY_ENTER);
    check_line(&viewer, "cd", "enter split the line and moved to the right half");
    send(&viewer, KEY_F2);
    check(file_has_text(path, "ab\ncd\n"), "split was saved");

    send(&viewer, KEY_HOME);
    send(&viewer, KEY_BACKSPACE);
    check_line(&viewer, "abcd", "backspace at column 0 joined the lines back");
    send(&viewer, KEY_F2);
    check(file_has_text(path, "abcd\n"), "join was saved");

    viewer_close(&viewer);
}

/* Windows stat() reads the path in the ANSI code page and so cannot see a
 * name with letters outside it. Paths here are UTF-8, so opening must go
 * through the wide calls all the way. */
static void check_opens_a_non_ascii_name(const char *directory)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/тест-editor.txt", directory);

    FILE *file = fopen_utf8(path, "wb");
    check(file != NULL, "make a file with a non-ASCII name");
    if (file == NULL) {
        return;
    }
    fputs("aaa\n", file);
    fclose(file);

    Viewer viewer = {0};
    check(viewer_open(&viewer, path, false), "open a file with a non-ASCII name");
    check(viewer.file_size == 4, "its size was read");
    viewer_close(&viewer);

    file_remove(path);
}

static void check_edit_invalidates_later_syntax_state(const char *directory)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/syntax-editor-test.c", directory);
    write_text_file(path, "int value;\nreturn;\n");

    Viewer viewer = {0};
    check(viewer_open(&viewer, path, true), "open C file for syntax state check");
    check(viewer.syntax.language == SYNTAX_C_LIKE, "editor selected C syntax rules");

    syntax_highlighter_store(&viewer.syntax, 11, SYNTAX_BLOCK_COMMENT);
    send(&viewer, KEY_END);
    type(&viewer, 'X');

    uint64_t offset = UINT64_MAX;
    SyntaxState state = UINT8_MAX;
    check(syntax_highlighter_find(&viewer.syntax, 11, &offset, &state) &&
              offset == 0 && state == SYNTAX_NORMAL,
          "editing a line dropped later syntax state");

    viewer_close(&viewer);
    file_remove(path);
}

int main(int argument_count, char **arguments)
{
    const char *directory = argument_count > 1 ? arguments[1] : ".";
    char path[512];
    snprintf(path, sizeof(path), "%s/editor-test.txt", directory);

    check_down_after_growing_a_line(path);
    check_down_after_shrinking_a_line(path);
    check_page_down_after_an_edit(path);
    check_save_keeps_every_change(path);
    check_split_and_join(path);
    check_opens_a_non_ascii_name(directory);
    check_edit_invalidates_later_syntax_state(directory);

    remove(path);
    if (failures > 0) {
        printf("%d editor check(s) failed\n", failures);
        return 1;
    }
    printf("editor checks passed\n");
    return 0;
}
