#include "tree_sitter/alloc.h"
#include "tree_sitter/parser.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define MIN_DELIMITER_LEN 3

#define FNV_OFFSET 0xcbf29ce484222325ULL
#define FNV_PRIME 0x100000001b3ULL

enum TokenType {
    HEADER_OPEN,
    HEADER_CLOSE,
    NAME_LINE,
    ATTRIBUTE_NAME,
    PREAMBLE_LINE,
    INPUT_LINE,
    DIVIDER,
    OUTPUT_LINE,
    ERROR_SENTINEL,
};

typedef struct {
    // The file's suffix, or 0 before the first header.
    uint64_t suffix_hash;
} Scanner;

typedef enum {
    // Anything else.
    LINE_OTHER,
    // Empty, or only whitespace (`is_whitespace`).
    LINE_BLANK,
    // An attribute, if the line is in a header. ':' at column 0, then a name
    // without whitespace, optionally
    // followed by '(' and a parameter. Trailing whitespace is ignored.
    LINE_ATTRIBUTE,
    // 3 or more '=' at column 0, then the suffix (if any): the shape of a
    // header's opening and
    // closing lines.
    LINE_EQUALS,
    // 3 or more '-' at column 0, then the suffix (if any): the shape of a
    // divider.
    LINE_DASHES,
} LineKind;

// Holds everything a caller may need to know about a line it has passed.
typedef struct {
    // Non-zero FNV-1a hash of the suffix for `LINE_EQUALS` and `LINE_DASHES`
    // (`FNV_OFFSET` when empty). Unused (0) for other kinds.
    uint64_t suffix_hash;
    // The number of '-'s for `LINE_DASHES`.
    uint32_t dash_count;
    LineKind kind;
} LineInfo;

static bool is_whitespace(int32_t c) { return c == ' ' || (c >= '\t' && c <= '\r'); }

static inline void advance(TSLexer *lexer) { lexer->advance(lexer, false); }

static inline void skip(TSLexer *lexer) { lexer->advance(lexer, true); }

static bool at_line_end(TSLexer *lexer) { return lexer->eof(lexer) || lexer->lookahead == '\n'; }

// Advances, and with `mark`, ends the token after the character unless it is
// whitespace.
static void consume(TSLexer *lexer, bool mark) {
    bool ws = is_whitespace(lexer->lookahead);
    advance(lexer);
    if (mark && !ws) lexer->mark_end(lexer);
}

// Reads the current line from column 0, up to but not including its '\n', and
// classifies it. With `mark`, the line is the token, which ends at the line's
// last non-whitespace character, or for an attribute, after its name.
static LineInfo scan_line(TSLexer *lexer, bool mark) {
    if (mark) lexer->mark_end(lexer);
    LineInfo line = {.kind = LINE_OTHER};

    int32_t first = lexer->lookahead;
    switch (first) {
    case '=':
    case '-': {
        uint32_t run = 0;
        for (; lexer->lookahead == first; run++) consume(lexer, mark);
        if (run >= MIN_DELIMITER_LEN) {
            if (first == '=') {
                line.kind = LINE_EQUALS;
            } else {
                line.kind = LINE_DASHES;
                line.dash_count = run;
            }
            // FNV-1a over the rest of the line, as of its last non-whitespace character.
            uint64_t hash = FNV_OFFSET;
            line.suffix_hash = FNV_OFFSET;
            for (; !at_line_end(lexer); consume(lexer, mark)) {
                hash = (hash ^ (uint32_t)lexer->lookahead) * FNV_PRIME;
                if (!is_whitespace(lexer->lookahead)) line.suffix_hash = hash;
            }
            // Reserve 0 as the "no header seen yet" sentinel on `Scanner`.
            if (line.suffix_hash == 0) line.suffix_hash = 1;
        }
        break;
    }
    case ':':
        // The name, then '(' or whitespace that ends the line.
        while (!at_line_end(lexer) && lexer->lookahead != '(' && !is_whitespace(lexer->lookahead)) {
            consume(lexer, mark);
        }
        if (lexer->lookahead == '(') {
            line.kind = LINE_ATTRIBUTE;
        } else {
            while (!at_line_end(lexer) && is_whitespace(lexer->lookahead)) advance(lexer);
            if (at_line_end(lexer)) line.kind = LINE_ATTRIBUTE;
        }
        break;
    default:
        while (!at_line_end(lexer) && is_whitespace(lexer->lookahead)) advance(lexer);
        if (at_line_end(lexer)) line.kind = LINE_BLANK;
        break;
    }

    // An attribute's token is its name. The grammar's own tokens cover a parenthesized part.
    bool mark_rest = mark && line.kind != LINE_ATTRIBUTE;
    while (!at_line_end(lexer)) consume(lexer, mark_rest);
    return line;
}

// Whether the `===` line just read opens a header, with a closing line that matches `suffix_hash`.
// The lexer starts at the `===` line's '\n', or at the end of input. When `longest` is not NULL,
// it is raised to the longest run among the matching `---` lines read.
//
// When it returns false, the lexer is at the end of a line, or at the start of a line that may
// still be a delimiter, and no header starts in the lines read before it.
static bool opens_header(TSLexer *lexer, uint64_t suffix_hash, uint32_t *longest) {
    bool seen_attr = false;
    for (;;) {
        if (lexer->eof(lexer)) return false;
        advance(lexer);
        if (lexer->eof(lexer)) return false;

        LineInfo line = scan_line(lexer, false);
        switch (line.kind) {
        case LINE_EQUALS:
            if (line.suffix_hash == suffix_hash) return true;
            break;
        case LINE_DASHES:
            if (longest && line.suffix_hash == suffix_hash && line.dash_count > *longest) {
                *longest = line.dash_count;
            }
            break;
        case LINE_BLANK: {
            if (seen_attr) break;
            // Before the attributes, a blank line must be followed by an attribute line.
            for (;;) {
                if (lexer->eof(lexer)) return false;
                advance(lexer);
                bool col0 = true;
                while (!at_line_end(lexer) && is_whitespace(lexer->lookahead)) {
                    advance(lexer);
                    col0 = false;
                }
                if (lexer->eof(lexer)) return false;
                if (lexer->lookahead == '\n') continue;
                if (!col0) {
                    // Not at column 0, so not a delimiter either.
                    while (!at_line_end(lexer)) advance(lexer);
                    return false;
                }
                // Not an attribute line. Stop at its start, since it may be a delimiter.
                if (lexer->lookahead != ':') return false;
                if (scan_line(lexer, false).kind != LINE_ATTRIBUTE) return false;
                seen_attr = true;
                break;
            }
            break;
        }
        case LINE_ATTRIBUTE: seen_attr = true; break;
        case LINE_OTHER: break;
        }
    }
}

// Reads the body lines after the current one, up to the next valid header or
// the end of input, and returns the longest run among their divider candidates,
// or 0 if there are none. The lexer is at the '\n' that ends the current line.
static uint32_t body_scan(const Scanner *scanner, TSLexer *lexer) {
    uint32_t longest = 0;
    for (;;) {
        if (lexer->eof(lexer)) break;
        // Unless `opens_header` stopped at the start of a line, move to the next one.
        if (lexer->lookahead == '\n') advance(lexer);
        if (lexer->eof(lexer)) break;
        LineInfo line = scan_line(lexer, false);
        if (line.kind == LINE_EQUALS && line.suffix_hash == scanner->suffix_hash) {
            // The `---` lines it reads belong to the body only if this line opens no header.
            uint32_t skipped = 0;
            if (opens_header(lexer, scanner->suffix_hash, &skipped)) break;
            if (skipped > longest) longest = skipped;
            continue;
        }
        if (line.kind == LINE_DASHES && line.suffix_hash == scanner->suffix_hash && line.dash_count > longest) {
            longest = line.dash_count;
        }
    }
    return longest;
}

// Skips the trailing whitespace and line ending that follow the previous token.
// Returns false at the end of input.
static bool skip_line_ending(TSLexer *lexer) {
    while (!at_line_end(lexer) && is_whitespace(lexer->lookahead)) {
        skip(lexer);
    }
    if (!lexer->eof(lexer) && lexer->lookahead == '\n') skip(lexer);
    return !lexer->eof(lexer);
}

// Skips line endings, blank lines and leading whitespace. Returns whether the
// lexer ended up at column 0. `col0` says whether it starts at column 0.
static bool skip_padding(TSLexer *lexer, bool col0) {
    while (!lexer->eof(lexer)) {
        int32_t c = lexer->lookahead;
        if (c == '\n') {
            skip(lexer);
            col0 = true;
        } else if (is_whitespace(c)) {
            skip(lexer);
            col0 = false;
        } else {
            break;
        }
    }
    return col0;
}

// Marks after every remaining non-whitespace character of the line.
static bool finish_line(TSLexer *lexer, enum TokenType symbol) {
    while (!at_line_end(lexer)) {
        bool ws = is_whitespace(lexer->lookahead);
        advance(lexer);
        if (!ws) lexer->mark_end(lexer);
    }
    lexer->result_symbol = (TSSymbol)symbol;
    return true;
}

// A preamble line, output line, or a header's opening line. Blank lines are considered padding here.
static bool scan_preamble_or_output_line(Scanner *scanner, TSLexer *lexer, enum TokenType line_symbol, bool col0) {
    col0 = skip_padding(lexer, col0);
    if (lexer->eof(lexer)) return false;
    if (!col0 || lexer->lookahead != '=') return finish_line(lexer, line_symbol);
    LineInfo line = scan_line(lexer, true);
    if (line.kind == LINE_EQUALS) {
        // Until the first header, a candidate is checked against its own suffix,
        // and the first valid one decides the suffix for the whole file.
        bool first = scanner->suffix_hash == 0;
        if (first || line.suffix_hash == scanner->suffix_hash) {
            if (opens_header(lexer, line.suffix_hash, NULL)) {
                if (first) scanner->suffix_hash = line.suffix_hash;
                lexer->result_symbol = HEADER_OPEN;
                return true;
            }
        }
    }
    lexer->result_symbol = (TSSymbol)line_symbol;
    return true;
}

// A line of a test's body before the divider: an input line, the divider, or the next test's opening line.
static bool scan_body_line(Scanner *scanner, TSLexer *lexer) {
    if (!skip_line_ending(lexer)) return false;
    LineInfo line = scan_line(lexer, true);
    if (line.kind == LINE_EQUALS && line.suffix_hash == scanner->suffix_hash) {
        // In a body without a divider, the next test's opening line is not valid here, and the parser recovers by
        // inserting the missing divider.
        bool opens = opens_header(lexer, scanner->suffix_hash, NULL);
        lexer->result_symbol = opens ? HEADER_OPEN : INPUT_LINE;
        return true;
    }
    if (line.kind == LINE_DASHES && line.suffix_hash == scanner->suffix_hash) {
        // The divider is the body's longest `---` line, and the later one wins a tie. They all have the file's
        // suffix, so comparing runs is enough.
        uint32_t later = body_scan(scanner, lexer);
        if (line.dash_count > later) {
            lexer->result_symbol = DIVIDER;
            return true;
        }
    }
    lexer->result_symbol = INPUT_LINE;
    return true;
}

// Inside a header: the next line. Text left on the current line is an
// attribute's parameter part, which the grammar's internal tokens cover.
static bool scan_header(Scanner *scanner, TSLexer *lexer) {
    while (!at_line_end(lexer) && is_whitespace(lexer->lookahead)) {
        skip(lexer);
    }
    if (!at_line_end(lexer)) return false;
    bool col0 = skip_padding(lexer, false);
    if (lexer->eof(lexer)) return false;
    if (!col0) return finish_line(lexer, NAME_LINE);
    LineInfo line = scan_line(lexer, true);
    if (line.kind == LINE_EQUALS && line.suffix_hash == scanner->suffix_hash) {
        lexer->result_symbol = HEADER_CLOSE;
    } else {
        lexer->result_symbol = line.kind == LINE_ATTRIBUTE ? ATTRIBUTE_NAME : NAME_LINE;
    }
    return true;
}

// During error recovery every symbol is valid. The parser can resume at the
// next test, so the scanner returns the opening line of a valid header, and
// nothing for any other text, which the parser skips.
static bool scan_recovery(Scanner *scanner, TSLexer *lexer) {
    bool col0 = skip_padding(lexer, lexer->get_column(lexer) == 0);
    if (lexer->eof(lexer) || !col0 || lexer->lookahead != '=' || scanner->suffix_hash == 0) {
        return false;
    }
    LineInfo line = scan_line(lexer, true);
    if (line.kind != LINE_EQUALS || line.suffix_hash != scanner->suffix_hash) return false;
    if (!opens_header(lexer, scanner->suffix_hash, NULL)) return false;
    lexer->result_symbol = HEADER_OPEN;
    return true;
}

void *tree_sitter_test_external_scanner_create(void) {
    Scanner *scanner = ts_calloc(1, sizeof(Scanner));
    return scanner;
}

void tree_sitter_test_external_scanner_destroy(void *payload) { ts_free(payload); }

// Nothing before the first header, then the suffix's hash.
unsigned tree_sitter_test_external_scanner_serialize(void *payload, char *buffer) {
    Scanner *scanner = (Scanner *)payload;
    if (scanner->suffix_hash == 0) return 0;
    memcpy(buffer, &scanner->suffix_hash, sizeof(scanner->suffix_hash));
    return sizeof(scanner->suffix_hash);
}

void tree_sitter_test_external_scanner_deserialize(void *payload, const char *buffer, unsigned length) {
    Scanner *scanner = (Scanner *)payload;
    scanner->suffix_hash = 0;
    if (length == sizeof(scanner->suffix_hash)) {
        memcpy(&scanner->suffix_hash, buffer, sizeof(scanner->suffix_hash));
    }
}

// Outside of error recovery, every line is a token, even where it is not valid, since after a node reused from the
// previous tree the parser breaks it down and asks again. Only an attribute's parenthesized part is left to the
// grammar's own tokens.
bool tree_sitter_test_external_scanner_scan(void *payload, TSLexer *lexer, const bool *valid_symbols) {
    Scanner *scanner = (Scanner *)payload;
    if (valid_symbols[ERROR_SENTINEL]) return scan_recovery(scanner, lexer);
    if (valid_symbols[HEADER_CLOSE]) return scan_header(scanner, lexer);
    // At the start of the file, the first line is at column 0 without a preceding
    // newline.
    if (valid_symbols[PREAMBLE_LINE]) return scan_preamble_or_output_line(scanner, lexer, PREAMBLE_LINE, true);
    if (valid_symbols[DIVIDER]) return scan_body_line(scanner, lexer);
    enum TokenType line_symbol = scanner->suffix_hash != 0 ? OUTPUT_LINE : PREAMBLE_LINE;
    return scan_preamble_or_output_line(scanner, lexer, line_symbol, false);
}
