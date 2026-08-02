/* Checks for the copy, move, and delete file operations, in both profiles.
 * Compiles the file manager internals by including main.c, so it can reach
 * the static helpers and drive the panel/dialog flow above them directly.
 * Marking is desktop-only, so the cases that need a set of files are too.
 * TINYFM_NO_MAIN is supplied by the build so main.c does not export main(). */

#include "../src/main.c"

#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef _WIN32
#define TEST_MKDIR(path) (_mkdir(path))
#else
#define TEST_MKDIR(path) (mkdir(path, 0755))
#endif

static int failures;

static void check(bool condition, const char *what)
{
    if (!condition) {
        printf("FAIL: %s\n", what);
        ++failures;
    }
}

static bool path_is_file(const char *path)
{
    struct stat metadata;
    return stat(path, &metadata) == 0 && S_ISREG(metadata.st_mode);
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

/* Content, not just presence: a truncating copy still leaves the file there. */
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

static void make_dir(const char *path)
{
    if (TEST_MKDIR(path) != 0 && errno != EEXIST) {
        perror(path);
        ++failures;
    }
}

static void join(char *output, const char *directory, const char *name)
{
    snprintf(output, PATH_MAX, "%s/%s", directory, name);
}

/* ---- the copy, move, and delete helpers ---- */

static void test_copy_move_remove(const char *base)
{
    char source_directory[PATH_MAX];
    char target_directory[PATH_MAX];
    char source_file[PATH_MAX];
    char target_file[PATH_MAX];
    char nested_directory[PATH_MAX];
    char nested_source[PATH_MAX];
    char nested_target[PATH_MAX];
    char moved_file[PATH_MAX];

    join(source_directory, base, "src");
    join(target_directory, base, "dst");
    make_dir(source_directory);
    make_dir(target_directory);

    join(source_file, source_directory, "a.txt");
    join(target_file, target_directory, "a.txt");
    join(nested_directory, source_directory, "sub");
    join(nested_source, nested_directory, "inner.txt");
    snprintf(nested_target, sizeof(nested_target), "%s/sub/inner.txt", target_directory);
    join(moved_file, target_directory, "moved.txt");

    write_text_file(source_file, "hello");
    make_dir(nested_directory);
    write_text_file(nested_source, "world");

    check(copy_entry(source_file, target_file), "copy_entry single file");
    check(file_has_text(target_file, "hello"), "copied file keeps its content");

    check(copy_entry(source_directory, target_directory), "copy_entry directory tree");
    check(file_has_text(nested_target, "world"), "nested copy keeps its content");

    check(move_entry(source_file, moved_file), "move_entry");
    check(file_has_text(moved_file, "hello"), "moved file keeps its content");
    check(!path_is_file(source_file), "move removes the source");

    check(remove_entry(moved_file), "remove_entry");
    check(!path_is_file(moved_file), "removed file is gone");

    /* A move across devices falls back to copy then remove, so remove_entry
     * has to clear a tree that still holds files. */
    check(remove_entry(target_directory), "remove_entry on a directory with files");
    check(!path_is_file(nested_target), "the whole tree is gone");

    (void)remove_entry(source_directory);
    (void)remove_entry(target_directory);
}

/* ---- the panel and dialog flow above those helpers ---- */

typedef struct {
    App app;
    char source_directory[PATH_MAX];
    char target_directory[PATH_MAX];
} Fixture;

/* A fresh src/dst pair, ready for files. */
static void fixture_open(Fixture *fixture, const char *base)
{
    join(fixture->source_directory, base, "src");
    join(fixture->target_directory, base, "dst");
    (void)remove_entry(fixture->source_directory);
    (void)remove_entry(fixture->target_directory);
    make_dir(fixture->source_directory);
    make_dir(fixture->target_directory);
}

/* Two panels over that pair, as the program has after startup. */
static void fixture_load(Fixture *fixture)
{
    memset(&fixture->app, 0, sizeof(fixture->app));
    panel_load(&fixture->app.panels[0], fixture->source_directory);
    panel_load(&fixture->app.panels[1], fixture->target_directory);
    fixture->app.active_panel = 0;
}

static void fixture_close(Fixture *fixture)
{
    panel_destroy(&fixture->app.panels[0]);
    panel_destroy(&fixture->app.panels[1]);
    (void)remove_entry(fixture->source_directory);
    (void)remove_entry(fixture->target_directory);
}

/* Desktop types the target into the dialog; embedded always uses the other
 * panel, so that panel has to be the one pointed at the target. */
static void fixture_start_transfer(Fixture *fixture, const char *target, bool move)
{
    dialog_open(&fixture->app, move ? DIALOG_MOVE : DIALOG_COPY);
#if TINYFM_EMBEDDED_PROFILE
    panel_load(&fixture->app.panels[1], target);
#else
    snprintf(fixture->app.dialog.text, sizeof(fixture->app.dialog.text), "%s", target);
#endif
    dialog_confirm_copy_move(&fixture->app, move);
}

static void fixture_start_copy(Fixture *fixture, const char *target)
{
    fixture_start_transfer(fixture, target, false);
}

static void answer_overwrite(Fixture *fixture, char character)
{
    Input input = {0};
    input.key = KEY_CHAR;
    input.character = character;
    dialog_confirm_overwrite(&fixture->app, input);
}

static void test_overwrite_yes(const char *base)
{
    Fixture fixture;
    char source_file[PATH_MAX];
    char target_file[PATH_MAX];

    fixture_open(&fixture, base);
    join(source_file, fixture.source_directory, "a.txt");
    join(target_file, fixture.target_directory, "a.txt");
    write_text_file(source_file, "NEW");
    write_text_file(target_file, "OLD");
    fixture_load(&fixture);

    panel_select_name(&fixture.app.panels[0], "a.txt");
    fixture_start_copy(&fixture, fixture.target_directory);

    check(fixture.app.dialog.kind == DIALOG_OVERWRITE, "a clash opens the overwrite dialog");
    answer_overwrite(&fixture, 'Y');
    check(fixture.app.dialog.kind == DIALOG_NONE, "answering Y closes the dialog");
    check(file_has_text(target_file, "NEW"), "answering Y overwrites the file");

    fixture_close(&fixture);
}

/* Builds src/tree/level/leaf.txt plus src/tree/top.txt. */
static void make_tree(const Fixture *fixture, char *tree)
{
    char level[PATH_MAX];
    char file[PATH_MAX];

    join(tree, fixture->source_directory, "tree");
    make_dir(tree);
    join(file, tree, "top.txt");
    write_text_file(file, "top");
    join(level, tree, "level");
    make_dir(level);
    join(file, level, "leaf.txt");
    write_text_file(file, "leaf");
}

/* A folder is transferred by walking it, one file at a time. */
static void test_directory_copy(const char *base)
{
    Fixture fixture;
    char tree[PATH_MAX];
    char copied[PATH_MAX];

    fixture_open(&fixture, base);
    make_tree(&fixture, tree);
    fixture_load(&fixture);

    panel_select_name(&fixture.app.panels[0], "tree");
    fixture_start_copy(&fixture, fixture.target_directory);

    snprintf(copied, sizeof(copied), "%s/tree/top.txt", fixture.target_directory);
    check(file_has_text(copied, "top"), "a folder copy takes the files in it");
    snprintf(copied, sizeof(copied), "%s/tree/level/leaf.txt", fixture.target_directory);
    check(file_has_text(copied, "leaf"), "a folder copy reaches nested files");
    join(copied, tree, "top.txt");
    check(path_is_file(copied), "a folder copy keeps the source");

    fixture_close(&fixture);
}

static void test_directory_move(const char *base)
{
    Fixture fixture;
    char tree[PATH_MAX];
    char moved[PATH_MAX];

    fixture_open(&fixture, base);
    make_tree(&fixture, tree);
    fixture_load(&fixture);

    panel_select_name(&fixture.app.panels[0], "tree");
    fixture_start_transfer(&fixture, fixture.target_directory, true);

    snprintf(moved, sizeof(moved), "%s/tree/level/leaf.txt", fixture.target_directory);
    check(file_has_text(moved, "leaf"), "a folder move reaches nested files");
    check(!path_is_file(tree), "a folder move drops the source");

    fixture_close(&fixture);
}

static void rename_to(Fixture *fixture, const char *name)
{
    dialog_open_rename(&fixture->app, &fixture->app.panels[0]);
    snprintf(fixture->app.dialog.text, sizeof(fixture->app.dialog.text), "%s", name);
    dialog_confirm_rename(&fixture->app);
}

/* FAR's Shift+F6 renames where the entry stands. */
static void test_rename(const char *base)
{
    Fixture fixture;
    char before[PATH_MAX];
    char after[PATH_MAX];
    char other[PATH_MAX];

    fixture_open(&fixture, base);
    join(before, fixture.source_directory, "a.txt");
    join(after, fixture.source_directory, "b.txt");
    join(other, fixture.source_directory, "taken.txt");
    write_text_file(before, "A");
    write_text_file(other, "TAKEN");
    fixture_load(&fixture);

    Panel *panel = &fixture.app.panels[0];
    panel_select_name(panel, "a.txt");
    rename_to(&fixture, "b.txt");
    check(file_has_text(after, "A"), "the entry takes the new name");
    check(!path_is_file(before), "the old name is gone");
    check(strcmp(panel->entries[panel->selected].name, "b.txt") == 0,
          "the cursor follows the renamed entry");

    /* A rename must never quietly replace another entry. */
    panel_select_name(panel, "b.txt");
    rename_to(&fixture, "taken.txt");
    check(file_has_text(other, "TAKEN"), "a rename onto an existing name is refused");
    check(path_is_file(after), "the refused rename leaves the entry alone");
    check(panel->status[0] != '\0', "the refused rename says why");

    /* A name that would leave the directory is not a name. */
    panel_select_name(panel, "b.txt");
    rename_to(&fixture, "../escaped.txt");
    check(path_is_file(after), "a name with a separator is refused");

    fixture_close(&fixture);
}

static void test_rename_directory(const char *base)
{
    Fixture fixture;
    char tree[PATH_MAX];
    char renamed[PATH_MAX];

    fixture_open(&fixture, base);
    make_tree(&fixture, tree);
    fixture_load(&fixture);

    panel_select_name(&fixture.app.panels[0], "tree");
    rename_to(&fixture, "branch");

    snprintf(renamed, sizeof(renamed), "%s/branch/level/leaf.txt",
             fixture.source_directory);
    check(file_has_text(renamed, "leaf"), "a folder renames with everything in it");

    fixture_close(&fixture);
}

/* A tree deeper than the stack budget allows must be refused, not walked.
 * Embedded only: the desktop cap sits far past what a host path allows, so
 * the tree cannot be built there to begin with. */
#if TINYFM_EMBEDDED_PROFILE
static void test_directory_depth_cap(const char *base)
{
    char deep[PATH_MAX];
    char inside[PATH_MAX];
    char copy[PATH_MAX];
    char level[8];

    join(deep, base, "deep");
    join(copy, base, "deep-copy");
    (void)remove_entry(deep);
    (void)remove_entry(copy);
    make_dir(deep);
    snprintf(inside, sizeof(inside), "%s", deep);

    for (unsigned index = 0; index < COPY_MAX_DEPTH + 2u; ++index) {
        snprintf(level, sizeof(level), "d%u", index);
        if (!path_push(deep, PATH_MAX, level)) {
            break;
        }
        make_dir(deep);
        if (index + 1u == COPY_MAX_DEPTH / 2u) {
            snprintf(inside, sizeof(inside), "%s", deep);
        }
    }

    join(deep, base, "deep");
    check(!copy_entry(deep, copy), "a tree past the depth cap is refused");

    /* The cap must not get in the way of an ordinary tree. */
    (void)remove_entry(copy);
    check(copy_entry(inside, copy), "a tree inside the cap still copies");

    (void)remove_entry(deep);
    (void)remove_entry(copy);
}
#endif

#if !TINYFM_EMBEDDED_PROFILE
static void test_overwrite_no_asks_again(const char *base)
{
    Fixture fixture;
    char source_a[PATH_MAX];
    char source_b[PATH_MAX];
    char target_a[PATH_MAX];
    char target_b[PATH_MAX];

    fixture_open(&fixture, base);
    join(source_a, fixture.source_directory, "a.txt");
    join(source_b, fixture.source_directory, "b.txt");
    join(target_a, fixture.target_directory, "a.txt");
    join(target_b, fixture.target_directory, "b.txt");
    write_text_file(source_a, "NEW-A");
    write_text_file(source_b, "NEW-B");
    write_text_file(target_a, "OLD-A");
    write_text_file(target_b, "OLD-B");
    fixture_load(&fixture);

    panel_set_mask_marked(&fixture.app.panels[0], "*", true);
    fixture_start_copy(&fixture, fixture.target_directory);

    check(fixture.app.dialog.kind == DIALOG_OVERWRITE, "the first clash asks");
    answer_overwrite(&fixture, 'N');
    check(fixture.app.dialog.kind == DIALOG_OVERWRITE, "N does not answer for later files");
    answer_overwrite(&fixture, 'Y');
    check(file_has_text(target_a, "OLD-A"), "N keeps the first file");
    check(file_has_text(target_b, "NEW-B"), "Y overwrites the second file");

    fixture_close(&fixture);
}

static void test_overwrite_all(const char *base)
{
    Fixture fixture;
    char source_a[PATH_MAX];
    char source_b[PATH_MAX];
    char target_a[PATH_MAX];
    char target_b[PATH_MAX];

    fixture_open(&fixture, base);
    join(source_a, fixture.source_directory, "a.txt");
    join(source_b, fixture.source_directory, "b.txt");
    join(target_a, fixture.target_directory, "a.txt");
    join(target_b, fixture.target_directory, "b.txt");
    write_text_file(source_a, "NEW-A");
    write_text_file(source_b, "NEW-B");
    write_text_file(target_a, "OLD-A");
    write_text_file(target_b, "OLD-B");
    fixture_load(&fixture);

    panel_set_mask_marked(&fixture.app.panels[0], "*", true);
    fixture_start_copy(&fixture, fixture.target_directory);
    answer_overwrite(&fixture, 'A');

    check(fixture.app.dialog.kind == DIALOG_NONE, "A finishes the transfer");
    check(file_has_text(target_a, "NEW-A"), "A overwrites the file it asked about");
    check(file_has_text(target_b, "NEW-B"), "A overwrites the rest without asking");

    fixture_close(&fixture);
}
#endif

static void test_copy_into_itself_is_refused(const char *base)
{
    Fixture fixture;
    char source_file[PATH_MAX];

    fixture_open(&fixture, base);
    join(source_file, fixture.source_directory, "a.txt");
    write_text_file(source_file, "KEEP");
    fixture_load(&fixture);

    panel_select_name(&fixture.app.panels[0], "a.txt");
    fixture_start_copy(&fixture, fixture.source_directory);

    check(fixture.app.dialog.kind == DIALOG_NONE, "copying onto itself opens no dialog");
    check(file_has_text(source_file, "KEEP"), "copying onto itself keeps the content");

    fixture_close(&fixture);
}

#if !TINYFM_EMBEDDED_PROFILE
static void test_unmarked_copies_only_the_cursor(const char *base)
{
    Fixture fixture;
    char source_a[PATH_MAX];
    char source_b[PATH_MAX];
    char target_a[PATH_MAX];
    char target_b[PATH_MAX];

    fixture_open(&fixture, base);
    join(source_a, fixture.source_directory, "a.txt");
    join(source_b, fixture.source_directory, "b.txt");
    join(target_a, fixture.target_directory, "a.txt");
    join(target_b, fixture.target_directory, "b.txt");
    write_text_file(source_a, "A");
    write_text_file(source_b, "B");
    fixture_load(&fixture);

    panel_select_name(&fixture.app.panels[0], "a.txt");
    fixture_start_copy(&fixture, fixture.target_directory);

    check(file_has_text(target_a, "A"), "the entry under the cursor is copied");
    check(!path_is_file(target_b), "nothing else is copied when nothing is marked");

    fixture_close(&fixture);
}
#endif

static void test_target_panel_and_status(const char *base)
{
    Fixture fixture;
    char source_file[PATH_MAX];

    fixture_open(&fixture, base);
    join(source_file, fixture.source_directory, "a.txt");
    write_text_file(source_file, "A");
    fixture_load(&fixture);

    size_t before = fixture.app.panels[1].entry_count;
    panel_select_name(&fixture.app.panels[0], "a.txt");
    fixture_start_copy(&fixture, fixture.target_directory);

    check(fixture.app.panels[1].entry_count == before + 1u, "the target panel is refreshed");
    check(fixture.app.panels[0].status[0] != '\0', "the result line survives the refresh");

    fixture_close(&fixture);
}

/* A listing far larger than a screen; embedded caps a panel at 64 entries.
 * This size does not by itself prove the transfer is a loop — a per-entry
 * stack frame needs about 20,000 entries to overflow — but it keeps the walk
 * honest at a cost CTest can pay. */
#if !TINYFM_EMBEDDED_PROFILE
static void test_large_listing(const char *base)
{
    Fixture fixture;
    char file[PATH_MAX];
    const int count = 4000;

    fixture_open(&fixture, base);
    for (int index = 0; index < count; ++index) {
        snprintf(file, sizeof(file), "%s/f%04d.txt", fixture.source_directory, index);
        write_text_file(file, "x");
    }
    fixture_load(&fixture);

    panel_select_name(&fixture.app.panels[0], "f3999.txt");
    fixture_start_copy(&fixture, fixture.target_directory);

    join(file, fixture.target_directory, "f3999.txt");
    check(file_has_text(file, "x"), "a large listing still copies the cursor entry");

    fixture_close(&fixture);
}

/* FAR paints a marked entry yellow and keeps that yellow under the cursor. */
static void test_marked_colours(void)
{
    FileEntry file = {.kind = ENTRY_FILE};
    FileEntry marked = {.kind = ENTRY_FILE, .marked = true};

    check(entry_row_style(&marked, false).foreground == COLOR_BRIGHT_YELLOW,
          "a marked entry is yellow");
    check(entry_row_style(&marked, false).background == COLOR_BLUE,
          "a marked entry keeps the panel background");
    check(entry_row_style(&marked, true).foreground == COLOR_BRIGHT_YELLOW,
          "a marked entry stays yellow under the cursor");
    check(entry_row_style(&marked, true).background == COLOR_CYAN,
          "the cursor still shows its background on a marked entry");
    check(entry_row_style(&file, true).foreground == STYLE_SELECTED.foreground,
          "an unmarked entry under the cursor is unchanged");
}

/* FAR reports the marked set in the panel footer and paints it yellow. */
static void test_marked_summary(const char *base)
{
    Fixture fixture;
    char source_a[PATH_MAX];
    char source_b[PATH_MAX];
    char summary[STATUS_CAPACITY];

    fixture_open(&fixture, base);
    join(source_a, fixture.source_directory, "a.txt");
    join(source_b, fixture.source_directory, "b.txt");
    write_text_file(source_a, "12345");
    write_text_file(source_b, "678");
    fixture_load(&fixture);

    Panel *panel = &fixture.app.panels[0];
    check(!format_panel_summary(panel, summary, sizeof(summary)),
          "an unmarked panel reports its total, not a mark total");

    panel_select_name(panel, "a.txt");
    panel_toggle_marked(panel);
    check(format_panel_summary(panel, summary, sizeof(summary)),
          "a marked panel reports the marked set");
    check(strstr(summary, "1 marked") != NULL, "the footer counts the marked set");
    check(panel_marked_size(panel) == 5, "the footer adds up the marked bytes");

    /* Insert steps down, so a second press marks the next entry. */
    panel_toggle_marked(panel);
    check(panel_marked_count(panel) == 2, "Insert steps down to the next entry");

    fixture_close(&fixture);
}

/* FAR steps the cursor down on "..", it just does not mark it. */
static void test_mark_skips_parent(const char *base)
{
    Fixture fixture;
    char source_a[PATH_MAX];

    fixture_open(&fixture, base);
    join(source_a, fixture.source_directory, "a.txt");
    write_text_file(source_a, "A");
    fixture_load(&fixture);

    Panel *panel = &fixture.app.panels[0];
    panel->selected = 0; /* ".." sits first. */
    check(panel->entries[0].kind == ENTRY_PARENT, "the first entry is the parent");

    panel_toggle_marked(panel);
    check(panel_marked_count(panel) == 0, "the parent entry cannot be marked");
    check(panel->selected == 1, "the cursor still steps down from the parent");

    fixture_close(&fixture);
}

static bool panel_name_is_marked(const Panel *panel, const char *name)
{
    for (size_t index = 0; index < panel->entry_count; ++index) {
        if (strcmp(panel->entries[index].name, name) == 0) {
            return panel->entries[index].marked;
        }
    }
    return false;
}

static void test_mark_keys_and_masks(const char *base)
{
    Fixture fixture;
    char text_file[PATH_MAX];
    char upper_text_file[PATH_MAX];
    char binary_file[PATH_MAX];
    char directory[PATH_MAX];

    fixture_open(&fixture, base);
    join(text_file, fixture.source_directory, "a.txt");
    join(upper_text_file, fixture.source_directory, "c.TXT");
    join(binary_file, fixture.source_directory, "b.bin");
    join(directory, fixture.source_directory, "folder.txt");
    write_text_file(text_file, "A");
    write_text_file(upper_text_file, "C");
    write_text_file(binary_file, "B");
    make_dir(directory);
    fixture_load(&fixture);

    Input input = {.key = KEY_INVERT_MARKS};
    handle_panel_key(&fixture.app, input);
    check(panel_marked_count(&fixture.app.panels[0]) == 3,
          "* inverts every file mark");
    check(!panel_name_is_marked(&fixture.app.panels[0], "folder.txt"),
          "* does not mark directories");
    handle_panel_key(&fixture.app, input);
    check(panel_marked_count(&fixture.app.panels[0]) == 0,
          "a second * removes every file mark");

    panel_select_name(&fixture.app.panels[0], "a.txt");
    input.key = KEY_MARK_MASK;
    input.ctrl = true;
    handle_panel_key(&fixture.app, input);
    check(panel_name_is_marked(&fixture.app.panels[0], "a.txt") &&
          panel_name_is_marked(&fixture.app.panels[0], "c.TXT") &&
          !panel_name_is_marked(&fixture.app.panels[0], "b.bin") &&
          !panel_name_is_marked(&fixture.app.panels[0], "folder.txt"),
          "Ctrl+ marks files with the current extension");

    input.key = KEY_UNMARK_MASK;
    handle_panel_key(&fixture.app, input);
    check(panel_marked_count(&fixture.app.panels[0]) == 0,
          "Ctrl- removes marks with the current extension");

    input.key = KEY_MARK_MASK;
    input.ctrl = false;
    handle_panel_key(&fixture.app, input);
    check(fixture.app.dialog.kind == DIALOG_MARK_MASK &&
          strcmp(fixture.app.dialog.text, "*.*") == 0,
          "+ opens the mark mask dialog with *.*");
    snprintf(fixture.app.dialog.text, sizeof(fixture.app.dialog.text), "*.TXT");
    input.key = KEY_ENTER;
    handle_dialog_key(&fixture.app, input);
    check(panel_name_is_marked(&fixture.app.panels[0], "a.txt") &&
          !panel_name_is_marked(&fixture.app.panels[0], "b.bin") &&
          !panel_name_is_marked(&fixture.app.panels[0], "folder.txt"),
          "+ marks the case-insensitive mask");

    input.key = KEY_UNMARK_MASK;
    handle_panel_key(&fixture.app, input);
    check(fixture.app.dialog.kind == DIALOG_UNMARK_MASK &&
          strcmp(fixture.app.dialog.text, "*.*") == 0,
          "- opens the unmark mask dialog with *.*");
    snprintf(fixture.app.dialog.text, sizeof(fixture.app.dialog.text), "*.txt");
    input.key = KEY_ENTER;
    handle_dialog_key(&fixture.app, input);
    check(panel_marked_count(&fixture.app.panels[0]) == 0,
          "- removes marks matching the mask");

    fixture_close(&fixture);
}

static void test_marked_delete(const char *base)
{
    Fixture fixture;
    char source_a[PATH_MAX];
    char source_b[PATH_MAX];

    fixture_open(&fixture, base);
    join(source_a, fixture.source_directory, "a.txt");
    join(source_b, fixture.source_directory, "b.txt");
    write_text_file(source_a, "A");
    write_text_file(source_b, "B");
    fixture_load(&fixture);

    panel_select_name(&fixture.app.panels[0], "a.txt");
    panel_toggle_marked(&fixture.app.panels[0]); /* marks a.txt, steps down */
    panel_toggle_marked(&fixture.app.panels[0]); /* marks b.txt */
    dialog_open_delete(&fixture.app, &fixture.app.panels[0]);

    check(strcmp(fixture.app.dialog.text, "2 marked items") == 0,
          "the delete prompt names the marked set");
    dialog_confirm_delete(&fixture.app);
    check(!path_is_file(source_a) && !path_is_file(source_b),
          "delete removes every marked entry");
    check(fixture.app.panels[0].status[0] != '\0',
          "the delete result line survives the refresh");

    fixture_close(&fixture);
}
#endif

int main(int argument_count, char **arguments)
{
    if (argument_count != 2) {
        return 2;
    }

    char base[PATH_MAX];
    join(base, arguments[1], "copy-test");
    (void)remove_entry(base);
    make_dir(base);

    test_copy_move_remove(base);
    test_overwrite_yes(base);
    test_directory_copy(base);
    test_directory_move(base);
    test_rename(base);
    test_rename_directory(base);
    test_copy_into_itself_is_refused(base);
    test_target_panel_and_status(base);
#if TINYFM_EMBEDDED_PROFILE
    test_directory_depth_cap(base);
#else
    test_overwrite_no_asks_again(base);
    test_overwrite_all(base);
    test_unmarked_copies_only_the_cursor(base);
    test_large_listing(base);
    test_marked_colours();
    test_marked_summary(base);
    test_mark_skips_parent(base);
    test_mark_keys_and_masks(base);
    test_marked_delete(base);
#endif

    (void)remove_entry(base);

    if (failures == 0) {
        printf("copy/move/delete checks: OK\n");
    }
    return failures == 0 ? 0 : 1;
}
