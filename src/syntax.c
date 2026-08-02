#include "syntax.h"

#include <string.h>

static const char C_KEYWORDS[] =
    "alignas\0alignof\0asm\0auto\0bool\0break\0case\0catch\0char\0class\0"
    "concept\0const\0consteval\0constexpr\0constinit\0continue\0co_await\0"
    "co_return\0co_yield\0default\0delete\0do\0double\0else\0enum\0explicit\0"
    "extern\0false\0float\0for\0friend\0goto\0if\0inline\0int\0"
    "long\0namespace\0new\0noexcept\0nullptr\0operator\0private\0protected\0"
    "public\0register\0requires\0return\0short\0signed\0sizeof\0static\0"
    "static_assert\0struct\0switch\0template\0this\0thread_local\0throw\0true\0"
    "try\0typedef\0typename\0union\0unsigned\0"
    "using\0virtual\0void\0volatile\0while\0";

static const char PYTHON_KEYWORDS[] =
    "False\0None\0True\0and\0as\0assert\0async\0await\0break\0class\0"
    "case\0continue\0def\0del\0elif\0else\0except\0finally\0for\0from\0"
    "global\0if\0import\0in\0is\0lambda\0match\0nonlocal\0not\0or\0pass\0"
    "raise\0return\0try\0type\0while\0with\0yield\0";

static const char SHELL_KEYWORDS[] =
    "case\0coproc\0do\0done\0elif\0else\0esac\0fi\0for\0function\0if\0in\0"
    "select\0then\0time\0until\0while\0";

static const char GENERIC_KEYWORDS[] =
    "async\0await\0break\0case\0catch\0class\0const\0continue\0def\0do\0"
    "else\0enum\0false\0for\0function\0if\0import\0let\0new\0null\0private\0"
    "protected\0public\0return\0static\0struct\0switch\0true\0try\0var\0"
    "while\0yield\0";

static const char JSON_KEYWORDS[] = "false\0null\0true\0";
static const char INI_KEYWORDS[] = "false\0no\0off\0on\0true\0yes\0";

static bool ascii_equal(char left, char right)
{
    if (left >= 'A' && left <= 'Z') {
        left = (char)(left - 'A' + 'a');
    }
    if (right >= 'A' && right <= 'Z') {
        right = (char)(right - 'A' + 'a');
    }
    return left == right;
}

static bool path_has_suffix(const char *path, const char *suffix)
{
    size_t path_length = strlen(path);
    size_t suffix_length = strlen(suffix);
    if (path_length < suffix_length) {
        return false;
    }
    size_t start = path_length - suffix_length;
    for (size_t index = 0; index < suffix_length; ++index) {
        if (!ascii_equal(path[start + index], suffix[index])) {
            return false;
        }
    }
    return true;
}

SyntaxLanguage syntax_language_for_path(const char *path)
{
    static const char *const c_suffixes[] = {
        ".c", ".h", ".cc", ".cpp", ".cxx", ".hh", ".hpp", ".hxx"
    };
    static const char *const python_suffixes[] = {".py", ".pyw", ".pyi"};
    static const char *const shell_suffixes[] = {
        ".sh", ".bash", ".zsh", ".bashrc", ".zshrc", ".profile"
    };
    static const char *const markup_suffixes[] = {".html", ".htm", ".xhtml", ".xml"};

    for (size_t index = 0; index < sizeof(c_suffixes) / sizeof(c_suffixes[0]); ++index) {
        if (path_has_suffix(path, c_suffixes[index])) {
            return SYNTAX_C_LIKE;
        }
    }
    for (size_t index = 0;
         index < sizeof(python_suffixes) / sizeof(python_suffixes[0]);
         ++index) {
        if (path_has_suffix(path, python_suffixes[index])) {
            return SYNTAX_PYTHON;
        }
    }
    for (size_t index = 0;
         index < sizeof(shell_suffixes) / sizeof(shell_suffixes[0]);
         ++index) {
        if (path_has_suffix(path, shell_suffixes[index])) {
            return SYNTAX_SHELL;
        }
    }
    if (path_has_suffix(path, ".json")) {
        return SYNTAX_JSON;
    }
    for (size_t index = 0;
         index < sizeof(markup_suffixes) / sizeof(markup_suffixes[0]);
         ++index) {
        if (path_has_suffix(path, markup_suffixes[index])) {
            return SYNTAX_MARKUP;
        }
    }
    if (path_has_suffix(path, ".ini")) {
        return SYNTAX_INI;
    }
    return SYNTAX_GENERIC;
}

void syntax_highlighter_init(SyntaxHighlighter *highlighter, const char *path)
{
    memset(highlighter, 0, sizeof(*highlighter));
    highlighter->language = syntax_language_for_path(path);
    syntax_highlighter_store(highlighter, 0, SYNTAX_NORMAL);
}

bool syntax_highlighter_find(const SyntaxHighlighter *highlighter,
                             uint64_t target,
                             uint64_t *offset,
                             SyntaxState *state)
{
    bool found = false;
    uint64_t best = 0;
    SyntaxState best_state = SYNTAX_NORMAL;
    for (uint8_t index = 0; index < highlighter->count; ++index) {
        uint64_t candidate = highlighter->offsets[index];
        if (candidate <= target && (!found || candidate > best)) {
            found = true;
            best = candidate;
            best_state = highlighter->states[index];
        }
    }
    if (found) {
        *offset = best;
        *state = best_state;
    }
    return found;
}

void syntax_highlighter_store(SyntaxHighlighter *highlighter,
                              uint64_t offset,
                              SyntaxState state)
{
    for (uint8_t index = 0; index < highlighter->count; ++index) {
        if (highlighter->offsets[index] == offset) {
            highlighter->states[index] = state;
            return;
        }
    }

    uint8_t index = highlighter->next;
    if (highlighter->count < SYNTAX_CACHE_ENTRIES) {
        index = highlighter->count;
        ++highlighter->count;
    }
    highlighter->offsets[index] = offset;
    highlighter->states[index] = state;
    highlighter->next = (uint8_t)((index + 1u) % SYNTAX_CACHE_ENTRIES);
}

void syntax_highlighter_invalidate_after(SyntaxHighlighter *highlighter,
                                         uint64_t offset)
{
    uint8_t kept = 0;
    for (uint8_t index = 0; index < highlighter->count; ++index) {
        if (highlighter->offsets[index] <= offset) {
            highlighter->offsets[kept] = highlighter->offsets[index];
            highlighter->states[kept] = highlighter->states[index];
            ++kept;
        }
    }
    highlighter->count = kept;
    highlighter->next = (uint8_t)(kept % SYNTAX_CACHE_ENTRIES);
}

static bool syntax_space(unsigned char byte)
{
    return byte == ' ' || byte == '\t' || byte == '\r' || byte == '\n';
}

static bool syntax_word_start(unsigned char byte)
{
    return byte == '_' || (byte >= 'A' && byte <= 'Z') ||
           (byte >= 'a' && byte <= 'z') || byte >= 0x80u;
}

static bool syntax_word_byte(unsigned char byte)
{
    return syntax_word_start(byte) || (byte >= '0' && byte <= '9');
}

static bool word_in_table(const char *text,
                          size_t length,
                          const char *table)
{
    const char *word = table;
    while (*word != '\0') {
        size_t word_length = strlen(word);
        if (word_length == length && memcmp(word, text, length) == 0) {
            return true;
        }
        word += word_length + 1u;
    }
    return false;
}

static bool text_starts(const SyntaxLine *line, size_t offset, const char *mark)
{
    size_t mark_length = strlen(mark);
    return mark_length <= line->length - offset &&
           memcmp(line->text + offset, mark, mark_length) == 0;
}

static SyntaxSpan make_span(size_t start, size_t end, SyntaxRole role)
{
    return (SyntaxSpan){.start = start, .length = end - start, .role = role};
}

static size_t find_mark(const SyntaxLine *line, size_t start, const char *mark)
{
    size_t mark_length = strlen(mark);
    for (size_t offset = start; mark_length <= line->length - offset; ++offset) {
        if (memcmp(line->text + offset, mark, mark_length) == 0) {
            return offset;
        }
    }
    return line->length;
}

static size_t scan_number(const SyntaxLine *line, size_t start)
{
    size_t offset = start;
    if (line->text[offset] == '-') {
        ++offset;
    }
    if (offset + 1u < line->length && line->text[offset] == '0' &&
        (line->text[offset + 1u] == 'x' || line->text[offset + 1u] == 'X' ||
         line->text[offset + 1u] == 'b' || line->text[offset + 1u] == 'B' ||
         line->text[offset + 1u] == 'o' || line->text[offset + 1u] == 'O')) {
        offset += 2u;
        while (offset < line->length) {
            unsigned char byte = (unsigned char)line->text[offset];
            if (!((byte >= '0' && byte <= '9') ||
                  (byte >= 'A' && byte <= 'F') ||
                  (byte >= 'a' && byte <= 'f') || byte == '_')) {
                break;
            }
            ++offset;
        }
        return offset;
    }

    while (offset < line->length) {
        unsigned char byte = (unsigned char)line->text[offset];
        if (!((byte >= '0' && byte <= '9') || byte == '_')) {
            break;
        }
        ++offset;
    }
    if (offset < line->length && line->text[offset] == '.') {
        ++offset;
        while (offset < line->length &&
               ((line->text[offset] >= '0' && line->text[offset] <= '9') ||
                line->text[offset] == '_')) {
            ++offset;
        }
    }
    if (offset < line->length &&
        (line->text[offset] == 'e' || line->text[offset] == 'E')) {
        ++offset;
        if (offset < line->length &&
            (line->text[offset] == '+' || line->text[offset] == '-')) {
            ++offset;
        }
        while (offset < line->length &&
               line->text[offset] >= '0' && line->text[offset] <= '9') {
            ++offset;
        }
    }
    while (offset < line->length &&
           (line->text[offset] == 'u' || line->text[offset] == 'U' ||
            line->text[offset] == 'l' || line->text[offset] == 'L' ||
            line->text[offset] == 'f' || line->text[offset] == 'F')) {
        ++offset;
    }
    return offset;
}

static SyntaxSpan scan_quote(SyntaxLine *line,
                             char quote,
                             SyntaxState open_state,
                             SyntaxState close_state)
{
    size_t start = line->offset;
    size_t offset = start;
    if (line->state != open_state) {
        line->state = open_state;
        ++offset;
    }
    bool escaped = false;
    while (offset < line->length) {
        char byte = line->text[offset++];
        if (escaped) {
            escaped = false;
        } else if (byte == '\\' &&
                   !(line->language == SYNTAX_SHELL && quote == '\'')) {
            escaped = true;
        } else if (byte == quote) {
            line->state = close_state;
            break;
        }
    }
    line->offset = offset;
    return make_span(start, offset, SYNTAX_STRING);
}

static SyntaxSpan scan_triple_quote(SyntaxLine *line,
                                    char quote,
                                    SyntaxState open_state)
{
    size_t start = line->offset;
    size_t offset = start;
    if (line->state != open_state) {
        line->state = open_state;
        offset += 3u;
    }
    while (offset < line->length) {
        if (offset + 2u < line->length && line->text[offset] == quote &&
            line->text[offset + 1u] == quote && line->text[offset + 2u] == quote) {
            offset += 3u;
            line->state = SYNTAX_NORMAL;
            break;
        }
        if (line->text[offset] == '\\' && offset + 1u < line->length) {
            offset += 2u;
        } else {
            ++offset;
        }
    }
    line->offset = offset;
    return make_span(start, offset, SYNTAX_STRING);
}

static SyntaxSpan scan_block_comment(SyntaxLine *line)
{
    size_t start = line->offset;
    size_t search = start;
    if (line->state != SYNTAX_BLOCK_COMMENT) {
        line->state = SYNTAX_BLOCK_COMMENT;
        search += 2u;
    }
    size_t close = find_mark(line, search, "*/");
    if (close < line->length) {
        line->offset = close + 2u;
        line->state = SYNTAX_NORMAL;
    } else {
        line->offset = line->length;
    }
    return make_span(start, line->offset, SYNTAX_COMMENT);
}

static SyntaxSpan scan_markup_comment(SyntaxLine *line)
{
    size_t start = line->offset;
    size_t search = start;
    if (line->state != SYNTAX_MARKUP_COMMENT) {
        line->state = SYNTAX_MARKUP_COMMENT;
        search += 4u;
    }
    size_t close = find_mark(line, search, "-->");
    if (close < line->length) {
        line->offset = close + 3u;
        line->state = SYNTAX_NORMAL;
    } else {
        line->offset = line->length;
    }
    return make_span(start, line->offset, SYNTAX_COMMENT);
}

static SyntaxSpan scan_markup_tag(SyntaxLine *line)
{
    size_t start = line->offset;
    size_t offset = start;
    if (line->state != SYNTAX_MARKUP_TAG) {
        line->state = SYNTAX_MARKUP_TAG;
        ++offset;
    }
    while (offset < line->length) {
        char byte = line->text[offset];
        if (byte == '\'' || byte == '"') {
            break;
        }
        ++offset;
        if (byte == '>') {
            line->state = SYNTAX_NORMAL;
            break;
        }
    }
    line->offset = offset;
    return make_span(start, offset, SYNTAX_TAG);
}

static bool line_ends_with_unescaped_backslash(const SyntaxLine *line)
{
    size_t count = 0;
    for (size_t offset = line->length;
         offset > 0 && line->text[offset - 1u] == '\\';
         --offset) {
        ++count;
    }
    return count % 2u != 0;
}

static void finish_line(SyntaxLine *line)
{
    if (line->state == SYNTAX_SINGLE_QUOTE ||
        line->state == SYNTAX_DOUBLE_QUOTE ||
        line->state == SYNTAX_BACKTICK_QUOTE) {
        bool keep = line->language == SYNTAX_SHELL;
        if ((line->language == SYNTAX_C_LIKE || line->language == SYNTAX_PYTHON) &&
            line_ends_with_unescaped_backslash(line)) {
            keep = true;
        }
        if (!keep) {
            line->state = SYNTAX_NORMAL;
        }
    }
    line->finished = true;
}

void syntax_line_begin(SyntaxLine *line,
                       SyntaxLanguage language,
                       SyntaxState state,
                       const char *text,
                       size_t length)
{
    *line = (SyntaxLine){
        .text = text,
        .length = length,
        .language = language,
        .state = state
    };
    while (line->first_nonspace < length &&
           syntax_space((unsigned char)text[line->first_nonspace])) {
        ++line->first_nonspace;
    }
    if (language == SYNTAX_INI && line->first_nonspace < length &&
        text[line->first_nonspace] != '#' && text[line->first_nonspace] != ';' &&
        text[line->first_nonspace] != '[') {
        size_t delimiter = line->first_nonspace;
        while (delimiter < length && text[delimiter] != '=' && text[delimiter] != ':') {
            ++delimiter;
        }
        if (delimiter < length) {
            line->ini_key_end = delimiter;
            while (line->ini_key_end > line->first_nonspace &&
                   syntax_space((unsigned char)text[line->ini_key_end - 1u])) {
                --line->ini_key_end;
            }
        }
    }
}

static SyntaxSpan next_normal_span(SyntaxLine *line)
{
    size_t start = line->offset;
    unsigned char byte = (unsigned char)line->text[start];

    if (line->language == SYNTAX_MARKUP) {
        if (text_starts(line, start, "<!--")) {
            return scan_markup_comment(line);
        }
        if (byte == '<') {
            return scan_markup_tag(line);
        }
    }

    if ((line->language == SYNTAX_C_LIKE || line->language == SYNTAX_GENERIC) &&
        text_starts(line, start, "/*")) {
        return scan_block_comment(line);
    }
    if ((line->language == SYNTAX_C_LIKE || line->language == SYNTAX_GENERIC) &&
        text_starts(line, start, "//")) {
        line->offset = line->length;
        return make_span(start, line->offset, SYNTAX_COMMENT);
    }
    if (line->language == SYNTAX_PYTHON && byte == '#') {
        line->offset = line->length;
        return make_span(start, line->offset, SYNTAX_COMMENT);
    }
    if (line->language == SYNTAX_SHELL && byte == '#') {
        bool word_start = start == line->first_nonspace;
        if (start > 0) {
            char before = line->text[start - 1u];
            word_start = syntax_space((unsigned char)before) || before == ';' ||
                         before == '|' || before == '&' || before == '(' || before == ')';
        }
        if (word_start) {
            line->offset = line->length;
            return make_span(start, line->offset, SYNTAX_COMMENT);
        }
    }
    if (line->language == SYNTAX_GENERIC && start == line->first_nonspace && byte == '#') {
        line->offset = line->length;
        return make_span(start, line->offset, SYNTAX_COMMENT);
    }
    if (line->language == SYNTAX_INI && start == line->first_nonspace &&
        (byte == '#' || byte == ';')) {
        line->offset = line->length;
        return make_span(start, line->offset, SYNTAX_COMMENT);
    }

    if (line->language == SYNTAX_C_LIKE && start == line->first_nonspace && byte == '#') {
        size_t end = start + 1u;
        while (end < line->length && syntax_space((unsigned char)line->text[end])) {
            ++end;
        }
        while (end < line->length && syntax_word_byte((unsigned char)line->text[end])) {
            ++end;
        }
        line->offset = end;
        return make_span(start, end, SYNTAX_DIRECTIVE);
    }

    if (line->language == SYNTAX_INI && start == line->first_nonspace && byte == '[') {
        size_t end = start + 1u;
        while (end < line->length && line->text[end] != ']') {
            ++end;
        }
        if (end < line->length) {
            ++end;
        }
        line->offset = end;
        return make_span(start, end, SYNTAX_DIRECTIVE);
    }
    if (line->language == SYNTAX_INI && start == line->first_nonspace &&
        line->ini_key_end > start) {
        line->offset = line->ini_key_end;
        return make_span(start, line->offset, SYNTAX_KEY);
    }

    if (line->language == SYNTAX_PYTHON &&
        (byte == '\'' || byte == '"') && start + 2u < line->length &&
        line->text[start + 1u] == (char)byte && line->text[start + 2u] == (char)byte) {
        SyntaxState state = byte == '\'' ? SYNTAX_TRIPLE_SINGLE_QUOTE
                                         : SYNTAX_TRIPLE_DOUBLE_QUOTE;
        return scan_triple_quote(line, (char)byte, state);
    }
    if (byte == '\'' && line->language != SYNTAX_JSON && line->language != SYNTAX_MARKUP) {
        return scan_quote(line, '\'', SYNTAX_SINGLE_QUOTE, SYNTAX_NORMAL);
    }
    if (byte == '"' && line->language != SYNTAX_MARKUP) {
        return scan_quote(line, '"', SYNTAX_DOUBLE_QUOTE, SYNTAX_NORMAL);
    }
    if (byte == '`' &&
        (line->language == SYNTAX_SHELL || line->language == SYNTAX_GENERIC)) {
        return scan_quote(line, '`', SYNTAX_BACKTICK_QUOTE, SYNTAX_NORMAL);
    }

    bool number_start = byte >= '0' && byte <= '9';
    if (byte == '-' && start + 1u < line->length &&
        line->text[start + 1u] >= '0' && line->text[start + 1u] <= '9') {
        number_start = true;
    }
    if (number_start) {
        line->offset = scan_number(line, start);
        return make_span(start, line->offset, SYNTAX_NUMBER);
    }

    if (syntax_word_start(byte)) {
        size_t end = start + 1u;
        while (end < line->length && syntax_word_byte((unsigned char)line->text[end])) {
            ++end;
        }
        SyntaxRole role = SYNTAX_TEXT;
        const char *table = NULL;
        if (line->language == SYNTAX_C_LIKE) {
            table = C_KEYWORDS;
        } else if (line->language == SYNTAX_PYTHON) {
            table = PYTHON_KEYWORDS;
        } else if (line->language == SYNTAX_SHELL) {
            table = SHELL_KEYWORDS;
        } else if (line->language == SYNTAX_GENERIC) {
            table = GENERIC_KEYWORDS;
        } else if (line->language == SYNTAX_JSON) {
            table = JSON_KEYWORDS;
        } else if (line->language == SYNTAX_INI) {
            table = INI_KEYWORDS;
        }
        if (table != NULL && word_in_table(line->text + start, end - start, table)) {
            role = SYNTAX_KEYWORD;
        }
        line->offset = end;
        return make_span(start, end, role);
    }

    ++line->offset;
    return make_span(start, line->offset, SYNTAX_TEXT);
}

bool syntax_line_next(SyntaxLine *line, SyntaxSpan *span)
{
    if (line->finished) {
        return false;
    }
    if (line->offset >= line->length) {
        finish_line(line);
        return false;
    }

    if (line->state == SYNTAX_BLOCK_COMMENT) {
        *span = scan_block_comment(line);
    } else if (line->state == SYNTAX_SINGLE_QUOTE) {
        *span = scan_quote(line, '\'', SYNTAX_SINGLE_QUOTE, SYNTAX_NORMAL);
    } else if (line->state == SYNTAX_DOUBLE_QUOTE) {
        *span = scan_quote(line, '"', SYNTAX_DOUBLE_QUOTE, SYNTAX_NORMAL);
    } else if (line->state == SYNTAX_BACKTICK_QUOTE) {
        *span = scan_quote(line, '`', SYNTAX_BACKTICK_QUOTE, SYNTAX_NORMAL);
    } else if (line->state == SYNTAX_TRIPLE_SINGLE_QUOTE) {
        *span = scan_triple_quote(line, '\'', SYNTAX_TRIPLE_SINGLE_QUOTE);
    } else if (line->state == SYNTAX_TRIPLE_DOUBLE_QUOTE) {
        *span = scan_triple_quote(line, '"', SYNTAX_TRIPLE_DOUBLE_QUOTE);
    } else if (line->state == SYNTAX_MARKUP_COMMENT) {
        *span = scan_markup_comment(line);
    } else if (line->state == SYNTAX_MARKUP_SINGLE_QUOTE) {
        *span = scan_quote(line, '\'', SYNTAX_MARKUP_SINGLE_QUOTE, SYNTAX_MARKUP_TAG);
    } else if (line->state == SYNTAX_MARKUP_DOUBLE_QUOTE) {
        *span = scan_quote(line, '"', SYNTAX_MARKUP_DOUBLE_QUOTE, SYNTAX_MARKUP_TAG);
    } else if (line->state == SYNTAX_MARKUP_TAG) {
        char byte = line->text[line->offset];
        if (byte == '\'') {
            *span = scan_quote(line, '\'', SYNTAX_MARKUP_SINGLE_QUOTE, SYNTAX_MARKUP_TAG);
        } else if (byte == '"') {
            *span = scan_quote(line, '"', SYNTAX_MARKUP_DOUBLE_QUOTE, SYNTAX_MARKUP_TAG);
        } else {
            *span = scan_markup_tag(line);
        }
    } else {
        *span = next_normal_span(line);
    }
    return span->length > 0;
}

SyntaxState syntax_line_state(const SyntaxLine *line)
{
    return line->state;
}

SyntaxState syntax_parse_line(SyntaxLanguage language,
                              SyntaxState state,
                              const char *text,
                              size_t length)
{
    SyntaxLine line;
    SyntaxSpan span;
    syntax_line_begin(&line, language, state, text, length);
    while (syntax_line_next(&line, &span)) {
    }
    return syntax_line_state(&line);
}
