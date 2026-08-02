#ifndef TINYFM_SYNTAX_H
#define TINYFM_SYNTAX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SYNTAX_CACHE_ENTRIES 16u

typedef uint8_t SyntaxLanguage;

enum {
    SYNTAX_GENERIC = 0,
    SYNTAX_C_LIKE,
    SYNTAX_PYTHON,
    SYNTAX_SHELL,
    SYNTAX_JSON,
    SYNTAX_MARKUP,
    SYNTAX_INI
};

typedef uint8_t SyntaxState;

enum {
    SYNTAX_NORMAL = 0,
    SYNTAX_BLOCK_COMMENT,
    SYNTAX_SINGLE_QUOTE,
    SYNTAX_DOUBLE_QUOTE,
    SYNTAX_BACKTICK_QUOTE,
    SYNTAX_TRIPLE_SINGLE_QUOTE,
    SYNTAX_TRIPLE_DOUBLE_QUOTE,
    SYNTAX_MARKUP_TAG,
    SYNTAX_MARKUP_SINGLE_QUOTE,
    SYNTAX_MARKUP_DOUBLE_QUOTE,
    SYNTAX_MARKUP_COMMENT
};

typedef enum {
    SYNTAX_TEXT = 0,
    SYNTAX_COMMENT,
    SYNTAX_STRING,
    SYNTAX_NUMBER,
    SYNTAX_KEYWORD,
    SYNTAX_DIRECTIVE,
    SYNTAX_TAG,
    SYNTAX_KEY
} SyntaxRole;

typedef struct {
    size_t start;
    size_t length;
    SyntaxRole role;
} SyntaxSpan;

typedef struct {
    const char *text;
    size_t length;
    size_t offset;
    size_t first_nonspace;
    size_t ini_key_end;
    SyntaxLanguage language;
    SyntaxState state;
    bool finished;
} SyntaxLine;

typedef struct {
    uint64_t offsets[SYNTAX_CACHE_ENTRIES];
    SyntaxState states[SYNTAX_CACHE_ENTRIES];
    uint8_t count;
    uint8_t next;
    SyntaxLanguage language;
} SyntaxHighlighter;

_Static_assert(sizeof(SyntaxHighlighter) <= 152u,
               "syntax state must stay small");

SyntaxLanguage syntax_language_for_path(const char *path);

void syntax_highlighter_init(SyntaxHighlighter *highlighter, const char *path);
bool syntax_highlighter_find(const SyntaxHighlighter *highlighter,
                             uint64_t target,
                             uint64_t *offset,
                             SyntaxState *state);
void syntax_highlighter_store(SyntaxHighlighter *highlighter,
                              uint64_t offset,
                              SyntaxState state);
void syntax_highlighter_invalidate_after(SyntaxHighlighter *highlighter,
                                         uint64_t offset);

void syntax_line_begin(SyntaxLine *line,
                       SyntaxLanguage language,
                       SyntaxState state,
                       const char *text,
                       size_t length);
bool syntax_line_next(SyntaxLine *line, SyntaxSpan *span);
SyntaxState syntax_line_state(const SyntaxLine *line);
SyntaxState syntax_parse_line(SyntaxLanguage language,
                              SyntaxState state,
                              const char *text,
                              size_t length);

#endif
