/* Desktop-only smoke test for the copy, move, and delete file operations.
 * Compiles the file manager internals by including main.c, so it can reach
 * the static copy_entry / move_entry / remove_entry helpers directly.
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

static int path_is_file(const char *path)
{
    struct stat metadata;
    return stat(path, &metadata) == 0 && S_ISREG(metadata.st_mode);
}

static int write_text_file(const char *path, const char *text)
{
    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        return 0;
    }
    fputs(text, file);
    fclose(file);
    return 1;
}

int main(int argument_count, char **arguments)
{
    if (argument_count != 2) {
        return 2;
    }
    int failures = 0;
    char base[PATH_MAX];
    char src_dir[PATH_MAX];
    char dst_dir[PATH_MAX];
    snprintf(base, sizeof(base), "%s/copy-test", arguments[1]);
    snprintf(src_dir, sizeof(src_dir), "%s/copy-test/src", arguments[1]);
    snprintf(dst_dir, sizeof(dst_dir), "%s/copy-test/dst", arguments[1]);

    /* Fresh tree. */
    (void)remove_entry(base);
    if (TEST_MKDIR(base) != 0 && errno != EEXIST) {
        perror("mkdir base");
        return 1;
    }
    if (TEST_MKDIR(src_dir) != 0 && errno != EEXIST) {
        perror("mkdir src");
        return 1;
    }
    if (TEST_MKDIR(dst_dir) != 0 && errno != EEXIST) {
        perror("mkdir dst");
        return 1;
    }

    /* A small file and a nested file to copy. */
    char src_file[PATH_MAX];
    char dst_file[PATH_MAX];
    char nested[PATH_MAX];
    char nested_src[PATH_MAX];
    char nested_dst[PATH_MAX];
    snprintf(src_file, sizeof(src_file), "%s/a.txt", src_dir);
    snprintf(dst_file, sizeof(dst_file), "%s/a.txt", dst_dir);
    snprintf(nested, sizeof(nested), "%s/sub", src_dir);
    snprintf(nested_src, sizeof(nested_src), "%s/inner.txt", nested);
    snprintf(nested_dst, sizeof(nested_dst), "%s/sub/inner.txt", dst_dir);

    if (!write_text_file(src_file, "hello")) {
        perror("fopen src_file");
        return 1;
    }
    if (TEST_MKDIR(nested) != 0 && errno != EEXIST) {
        perror("mkdir nested");
        return 1;
    }
    if (!write_text_file(nested_src, "world")) {
        perror("fopen nested_src");
        return 1;
    }

    /* Copy a single file. */
    if (!copy_entry(src_file, dst_file)) {
        printf("FAIL: copy_entry single file\n");
        ++failures;
    }
    if (!path_is_file(dst_file)) {
        printf("FAIL: copied file missing\n");
        ++failures;
    }

    /* Copy a directory tree. */
    if (!copy_entry(src_dir, dst_dir)) {
        printf("FAIL: copy_entry dir\n");
        ++failures;
    }
    if (!path_is_file(nested_dst)) {
        printf("FAIL: nested copy missing\n");
        ++failures;
    }

    /* Move the single file (copy then delete). */
    char moved_file[PATH_MAX];
    snprintf(moved_file, sizeof(moved_file), "%s/moved.txt", dst_dir);
    if (!move_entry(src_file, moved_file)) {
        printf("FAIL: move_entry\n");
        ++failures;
    }
    if (!path_is_file(moved_file)) {
        printf("FAIL: moved file missing\n");
        ++failures;
    }
    if (path_is_file(src_file)) {
        printf("FAIL: source not removed after move\n");
        ++failures;
    }

    /* Delete the moved file. */
    if (!remove_entry(moved_file)) {
        printf("FAIL: remove_entry\n");
        ++failures;
    }
    if (path_is_file(moved_file)) {
        printf("FAIL: removed file still present\n");
        ++failures;
    }

    /* Cleanup. */
    (void)remove_entry(dst_dir);
    (void)remove_entry(src_dir);
    (void)remove_entry(base);

    if (failures == 0) {
        printf("copy/move/delete smoke test: OK\n");
    }
    return failures == 0 ? 0 : 1;
}
