#include "syntax.h"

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

static SyntaxState roles_for_line(SyntaxLanguage language,
                                  SyntaxState state,
                                  const char *text,
                                  SyntaxRole *roles)
{
    size_t length = strlen(text);
    for (size_t index = 0; index < length; ++index) {
        roles[index] = SYNTAX_TEXT;
    }

    SyntaxLine line;
    SyntaxSpan span;
    syntax_line_begin(&line, language, state, text, length);
    while (syntax_line_next(&line, &span)) {
        for (size_t index = span.start; index < span.start + span.length; ++index) {
            roles[index] = span.role;
        }
    }
    return syntax_line_state(&line);
}

static void check_role(const char *text,
                       const SyntaxRole *roles,
                       const char *part,
                       SyntaxRole role,
                       const char *what)
{
    const char *found = strstr(text, part);
    check(found != NULL, what);
    if (found == NULL) {
        return;
    }
    size_t start = (size_t)(found - text);
    size_t length = strlen(part);
    bool correct = true;
    for (size_t index = start; index < start + length; ++index) {
        if (roles[index] != role) {
            correct = false;
            break;
        }
    }
    check(correct, what);
}

static void check_path_rules(void)
{
    check(syntax_language_for_path("main.CPP") == SYNTAX_C_LIKE,
          "C suffix match ignores ASCII case");
    check(syntax_language_for_path("module.py") == SYNTAX_PYTHON,
          "Python suffix selects Python rules");
    check(syntax_language_for_path("/home/me/.bashrc") == SYNTAX_SHELL,
          "shell dot file selects shell rules");
    check(syntax_language_for_path("data.json") == SYNTAX_JSON,
          "JSON suffix selects JSON rules");
    check(syntax_language_for_path("page.xhtml") == SYNTAX_MARKUP,
          "markup suffix selects markup rules");
    check(syntax_language_for_path("settings.ini") == SYNTAX_INI,
          "INI suffix selects INI rules");
    check(syntax_language_for_path("unknown.txt") == SYNTAX_GENERIC,
          "unknown suffix selects generic rules");
}

static void check_c_rules(void)
{
    SyntaxRole roles[128];
    const char *first = "int value = 0x2a; /* open";
    SyntaxState state = roles_for_line(SYNTAX_C_LIKE, SYNTAX_NORMAL, first, roles);
    check_role(first, roles, "int", SYNTAX_KEYWORD, "C keyword has keyword color");
    check_role(first, roles, "0x2a", SYNTAX_NUMBER, "C hex number has number color");
    check_role(first, roles, "/* open", SYNTAX_COMMENT, "C block comment has comment color");
    check(state == SYNTAX_BLOCK_COMMENT, "C block comment state crosses a line");

    const char *second = "still */ return \"//\";";
    state = roles_for_line(SYNTAX_C_LIKE, state, second, roles);
    check_role(second, roles, "still */", SYNTAX_COMMENT,
               "continued C comment ends at its close mark");
    check_role(second, roles, "return", SYNTAX_KEYWORD,
               "C keyword after a comment gets color");
    check_role(second, roles, "\"//\"", SYNTAX_STRING,
               "comment mark in a C string stays a string");
    check(state == SYNTAX_NORMAL, "closed C string leaves normal state");

    const char *escaped = "char quote = '\\\'';";
    state = roles_for_line(SYNTAX_C_LIKE, SYNTAX_NORMAL, escaped, roles);
    check_role(escaped, roles, "'\\\''", SYNTAX_STRING,
               "escaped C character quote stays in one string");
    check(state == SYNTAX_NORMAL, "escaped C character quote closes");

    const char *directive = "  #include \"x.h\"";
    (void)roles_for_line(SYNTAX_C_LIKE, SYNTAX_NORMAL, directive, roles);
    check_role(directive, roles, "#include", SYNTAX_DIRECTIVE,
               "C preprocessor word has directive color");
}

static void check_python_rules(void)
{
    SyntaxRole roles[128];
    const char *first = "def value(): \"\"\"open";
    SyntaxState state = roles_for_line(SYNTAX_PYTHON, SYNTAX_NORMAL, first, roles);
    check_role(first, roles, "def", SYNTAX_KEYWORD, "Python keyword has color");
    check_role(first, roles, "\"\"\"open", SYNTAX_STRING,
               "Python triple quote has string color");
    check(state == SYNTAX_TRIPLE_DOUBLE_QUOTE, "Python triple quote state crosses a line");

    const char *second = "text\"\"\" return 1 # note";
    state = roles_for_line(SYNTAX_PYTHON, state, second, roles);
    check_role(second, roles, "text\"\"\"", SYNTAX_STRING,
               "Python triple quote closes on a later line");
    check_role(second, roles, "return", SYNTAX_KEYWORD,
               "Python keyword after a string has color");
    check_role(second, roles, "# note", SYNTAX_COMMENT,
               "Python line comment has color");
    check(state == SYNTAX_NORMAL, "closed Python triple quote leaves normal state");
}

static void check_shell_rules(void)
{
    SyntaxRole roles[128];
    const char *first = "if echo \"open";
    SyntaxState state = roles_for_line(SYNTAX_SHELL, SYNTAX_NORMAL, first, roles);
    check_role(first, roles, "if", SYNTAX_KEYWORD, "shell keyword has color");
    check(state == SYNTAX_DOUBLE_QUOTE, "shell quote state crosses a line");

    const char *second = "value\"; then # note";
    state = roles_for_line(SYNTAX_SHELL, state, second, roles);
    check_role(second, roles, "value\"", SYNTAX_STRING,
               "shell quote closes on a later line");
    check_role(second, roles, "then", SYNTAX_KEYWORD,
               "shell keyword after a quote has color");
    check_role(second, roles, "# note", SYNTAX_COMMENT,
               "shell word-start comment has color");
    check(state == SYNTAX_NORMAL, "closed shell quote leaves normal state");
}

static void check_json_rules(void)
{
    SyntaxRole roles[128];
    const char *text = "{\"ok\": true, \"n\": -1} // text";
    SyntaxState state = roles_for_line(SYNTAX_JSON, SYNTAX_NORMAL, text, roles);
    check_role(text, roles, "\"ok\"", SYNTAX_STRING, "JSON key has string color");
    check_role(text, roles, "true", SYNTAX_KEYWORD, "JSON literal has keyword color");
    check_role(text, roles, "-1", SYNTAX_NUMBER, "JSON negative number has number color");
    check_role(text, roles, "//", SYNTAX_TEXT, "JSON does not accept line comments");
    check(state == SYNTAX_NORMAL, "JSON line ends in normal state");
}

static void check_markup_rules(void)
{
    SyntaxRole roles[160];
    const char *first = "<node name=\"x\"";
    SyntaxState state = roles_for_line(SYNTAX_MARKUP, SYNTAX_NORMAL, first, roles);
    check_role(first, roles, "<node name=", SYNTAX_TAG, "markup tag has tag color");
    check_role(first, roles, "\"x\"", SYNTAX_STRING,
               "markup attribute value has string color");
    check(state == SYNTAX_MARKUP_TAG, "open markup tag state crosses a line");

    const char *second = " other='y'>text<!-- open";
    state = roles_for_line(SYNTAX_MARKUP, state, second, roles);
    check_role(second, roles, "'y'", SYNTAX_STRING,
               "continued markup tag colors its quote");
    check_role(second, roles, "<!-- open", SYNTAX_COMMENT,
               "markup comment has comment color");
    check(state == SYNTAX_MARKUP_COMMENT, "markup comment state crosses a line");

    const char *third = "end -->";
    state = roles_for_line(SYNTAX_MARKUP, state, third, roles);
    check_role(third, roles, "end -->", SYNTAX_COMMENT,
               "markup comment closes on a later line");
    check(state == SYNTAX_NORMAL, "closed markup comment leaves normal state");
}

static void check_ini_and_generic_rules(void)
{
    SyntaxRole roles[160];
    const char *ini = "  key = \"value\"";
    (void)roles_for_line(SYNTAX_INI, SYNTAX_NORMAL, ini, roles);
    check_role(ini, roles, "key", SYNTAX_KEY, "INI key has key color");
    check_role(ini, roles, "\"value\"", SYNTAX_STRING,
               "INI value quote has string color");

    const char *section = "[main]";
    (void)roles_for_line(SYNTAX_INI, SYNTAX_NORMAL, section, roles);
    check_role(section, roles, "[main]", SYNTAX_DIRECTIVE,
               "INI section has directive color");

    const char *generic = "if value /* open";
    SyntaxState state = roles_for_line(SYNTAX_GENERIC, SYNTAX_NORMAL, generic, roles);
    check_role(generic, roles, "if", SYNTAX_KEYWORD,
               "generic control word has keyword color");
    check(state == SYNTAX_BLOCK_COMMENT, "generic block comment state crosses a line");

    const char *quote = "\"open";
    state = roles_for_line(SYNTAX_GENERIC, SYNTAX_NORMAL, quote, roles);
    check(state == SYNTAX_NORMAL, "generic quote state ends with its line");

    const char *hash = "  # note";
    (void)roles_for_line(SYNTAX_GENERIC, SYNTAX_NORMAL, hash, roles);
    check_role(hash, roles, "# note", SYNTAX_COMMENT,
               "generic first-non-space hash starts a comment");
}

static void check_cache(void)
{
    SyntaxHighlighter highlighter;
    syntax_highlighter_init(&highlighter, "main.c");
    check(highlighter.language == SYNTAX_C_LIKE, "cache keeps the selected language");

    syntax_highlighter_store(&highlighter, 10, SYNTAX_BLOCK_COMMENT);
    syntax_highlighter_store(&highlighter, 20, SYNTAX_NORMAL);
    uint64_t offset = UINT64_MAX;
    SyntaxState state = UINT8_MAX;
    check(syntax_highlighter_find(&highlighter, 15, &offset, &state) && offset == 10 &&
              state == SYNTAX_BLOCK_COMMENT,
          "cache gives the nearest earlier state");
    check(syntax_highlighter_find(&highlighter, 20, &offset, &state) && offset == 20,
          "cache gives an exact state");

    syntax_highlighter_invalidate_after(&highlighter, 10);
    check(syntax_highlighter_find(&highlighter, 20, &offset, &state) && offset == 10,
          "cache drops states after an edit");

    for (uint64_t index = 1; index <= 20; ++index) {
        syntax_highlighter_store(&highlighter, index * 100u, SYNTAX_NORMAL);
    }
    check(highlighter.count == SYNTAX_CACHE_ENTRIES, "cache has a fixed 16-entry limit");
    check(syntax_highlighter_find(&highlighter, 2000, &offset, &state) && offset == 2000,
          "cache keeps the newest state after its ring turns");
}

static void check_length_bound_input(void)
{
    const char text[] = {'i', 'f', '\0', '4', '2', (char)0xff};
    SyntaxLine line;
    SyntaxSpan span;
    size_t covered = 0;
    syntax_line_begin(&line, SYNTAX_GENERIC, SYNTAX_NORMAL, text, sizeof(text));
    while (syntax_line_next(&line, &span)) {
        check(span.start == covered && span.length > 0,
              "syntax spans cover binary input without a gap");
        covered += span.length;
    }
    check(covered == sizeof(text), "syntax scan stops at its byte length, not at NUL");

    const char continued[] = "\"open\\";
    SyntaxState state = syntax_parse_line(SYNTAX_C_LIKE,
                                          SYNTAX_NORMAL,
                                          continued,
                                          sizeof(continued) - 1u);
    check(state == SYNTAX_DOUBLE_QUOTE, "escaped C line end keeps quote state");
    state = syntax_parse_line(SYNTAX_C_LIKE, state, "close\"", 6u);
    check(state == SYNTAX_NORMAL, "continued C quote can close on the next line");
}

int main(void)
{
    check_path_rules();
    check_c_rules();
    check_python_rules();
    check_shell_rules();
    check_json_rules();
    check_markup_rules();
    check_ini_and_generic_rules();
    check_cache();
    check_length_bound_input();

    if (failures > 0) {
        printf("%d syntax check(s) failed\n", failures);
        return 1;
    }
    printf("syntax checks passed\n");
    return 0;
}
