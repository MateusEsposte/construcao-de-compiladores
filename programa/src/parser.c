#include "parser.h"

#include <ctype.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>

#include "lexer.h"

#define SEMANTIC_NAME_SIZE 128
#define SEMANTIC_PATH_SIZE 512

typedef struct {
    char name[SEMANTIC_NAME_SIZE];
    char parent_path[SEMANTIC_PATH_SIZE];
    char fd_owner[SEMANTIC_NAME_SIZE];
    char picture_kind;
    int level;
    int section;
    int line;
    int column;
} DataSymbol;

typedef struct {
    char name[SEMANTIC_NAME_SIZE];
    int selected;
    int has_fd;
} FileSymbol;

typedef struct {
    char name[SEMANTIC_NAME_SIZE];
    int line;
    int column;
    int is_write;
} FileUse;

typedef struct {
    char name[SEMANTIC_NAME_SIZE];
    int line;
    int column;
} NamedReference;

typedef struct {
    Lexer lexer;
    Token current;
    Token next;
    FILE *diagnostics;
    int errors;
    int decimal_point_is_comma;
    DataSymbol *data_symbols;
    size_t data_symbol_count;
    size_t data_symbol_capacity;
    FileSymbol *file_symbols;
    size_t file_symbol_count;
    size_t file_symbol_capacity;
    FileUse *file_uses;
    size_t file_use_count;
    size_t file_use_capacity;
    NamedReference *procedure_targets;
    size_t procedure_target_count;
    size_t procedure_target_capacity;
    NamedReference *procedure_labels;
    size_t procedure_label_count;
    size_t procedure_label_capacity;
    char current_fd_name[SEMANTIC_NAME_SIZE];
} Parser;

static void advance(Parser *parser)
{
    token_free(&parser->current);
    parser->current = parser->next;
    parser->next = lexer_next_token(&parser->lexer);
}

static void report(Parser *parser, const char *format, ...)
{
    va_list arguments;

    fprintf(parser->diagnostics,
            "Erro E sintatico na linha %d, coluna %d: ",
            parser->current.line, parser->current.column);
    va_start(arguments, format);
    vfprintf(parser->diagnostics, format, arguments);
    va_end(arguments);
    fputc('\n', parser->diagnostics);
    parser->errors++;
}

static void report_semantic(Parser *parser, int line, int column,
                            const char *format, ...)
{
    va_list arguments;

    fprintf(parser->diagnostics,
            "Erro E semantico na linha %d, coluna %d: ", line, column);
    va_start(arguments, format);
    vfprintf(parser->diagnostics, format, arguments);
    va_end(arguments);
    fputc('\n', parser->diagnostics);
    parser->errors++;
}

static int reserve_array(void **array, size_t *capacity, size_t count,
                         size_t item_size)
{
    if (count < *capacity) {
        return 1;
    }

    size_t new_capacity = *capacity == 0 ? 16 : *capacity * 2;
    if (new_capacity < *capacity || new_capacity > (size_t)-1 / item_size) {
        return 0;
    }
    void *new_array = realloc(*array, new_capacity * item_size);
    if (new_array == NULL) {
        return 0;
    }
    *array = new_array;
    *capacity = new_capacity;
    return 1;
}

static void copy_name(char destination[SEMANTIC_NAME_SIZE],
                      const char *source)
{
    if (source == NULL) {
        destination[0] = '\0';
        return;
    }
    snprintf(destination, SEMANTIC_NAME_SIZE, "%s", source);
}

static int semantic_names_equal(const char *left, const char *right)
{
    if (left == NULL || right == NULL) {
        return 0;
    }
    while (*left != '\0' && *right != '\0' &&
           toupper((unsigned char)*left) == toupper((unsigned char)*right)) {
        left++;
        right++;
    }
    return *left == '\0' && *right == '\0';
}

static int add_named_reference(Parser *parser, NamedReference **items,
                               size_t *count, size_t *capacity,
                               const char *name, int line, int column)
{
    if (!reserve_array((void **)items, capacity, *count,
                       sizeof(**items))) {
        report_semantic(parser, line, column,
                        "memoria insuficiente ao registrar identificador");
        return 0;
    }
    copy_name((*items)[*count].name, name);
    (*items)[*count].line = line;
    (*items)[*count].column = column;
    (*count)++;
    return 1;
}

static void report_lexical_error(Parser *parser)
{
    fprintf(parser->diagnostics,
            "Erro lexico na linha %d, coluna %d: token invalido \"%s\"\n",
            parser->current.line, parser->current.column,
            parser->current.lexeme != NULL ? parser->current.lexeme : "");
    parser->errors++;
}

static int words_equal(const char *text, const char *word)
{
    if (text == NULL) {
        return 0;
    }

    const unsigned char *left =
        (const unsigned char *)text;
    const unsigned char *right = (const unsigned char *)word;

    while (*left != '\0' && *right != '\0' &&
           toupper(*left) == toupper(*right)) {
        left++;
        right++;
    }

    return *left == '\0' && *right == '\0';
}

static int word_is(const Parser *parser, const char *word)
{
    return words_equal(parser->current.lexeme, word);
}

static int next_word_is(const Parser *parser, const char *word)
{
    return words_equal(parser->next.lexeme, word);
}

static int is_type(const Parser *parser, TokenType type)
{
    return parser->current.type == type;
}

static int accept_type(Parser *parser, TokenType type)
{
    if (!is_type(parser, type)) {
        return 0;
    }
    advance(parser);
    return 1;
}

static int accept_word(Parser *parser, const char *word)
{
    if (!word_is(parser, word)) {
        return 0;
    }
    advance(parser);
    return 1;
}

static int expect_type(Parser *parser, TokenType type, const char *expected)
{
    if (accept_type(parser, type)) {
        return 1;
    }
    report(parser, "esperado %s, encontrado %s \"%s\"",
           expected, token_type_to_string(parser->current.type),
           parser->current.lexeme != NULL ? parser->current.lexeme : "");
    return 0;
}

static int expect_word(Parser *parser, const char *word)
{
    if (accept_word(parser, word)) {
        return 1;
    }
    report(parser, "esperado %s, encontrado %s \"%s\"",
           word, token_type_to_string(parser->current.type),
           parser->current.lexeme != NULL ? parser->current.lexeme : "");
    return 0;
}

static int is_name(const Parser *parser)
{
    return parser->current.type == TOK_IDENTIFIER ||
           parser->current.type == TOK_KEYWORD ||
           parser->current.type == TOK_UPPER_CASE;
}

static int parse_name(Parser *parser)
{
    if (!is_name(parser)) {
        report(parser, "esperado um identificador");
        return 0;
    }

    advance(parser);
    return 1;
}

static int is_statement_start(const Parser *parser)
{
    switch (parser->current.type) {
        case TOK_DISPLAY:
        case TOK_ACCEPT:
        case TOK_PERFORM:
        case TOK_STOP:
        case TOK_IF:
        case TOK_MOVE:
        case TOK_ADD:
        case TOK_SUBTRACT:
        case TOK_MULTIPLY:
        case TOK_DIVIDE:
        case TOK_COMPUTE:
        case TOK_INSPECT:
        case TOK_SEARCH:
        case TOK_SET:
        case TOK_OPEN:
        case TOK_CLOSE:
        case TOK_READ:
        case TOK_WRITE:
        case TOK_START:
            return 1;
        default:
            return word_is(parser, "EVALUATE") ||
                   word_is(parser, "ALTER") ||
                   word_is(parser, "EXEC") ||
                   word_is(parser, "SORT") ||
                   word_is(parser, "UNSTRING") ||
                   word_is(parser, "EXIT") ||
                   word_is(parser, "CONTINUE") ||
                   word_is(parser, "INITIALIZE") ||
                   word_is(parser, "GO") ||
                   word_is(parser, "CALL") ||
                   word_is(parser, "GOBACK");
    }
}

static int is_relation(const Parser *parser)
{
    return parser->current.type == TOK_EQUAL ||
           parser->current.type == TOK_LESS ||
           parser->current.type == TOK_GREATER ||
           parser->current.type == TOK_LESS_EQUAL ||
           parser->current.type == TOK_GREATER_EQUAL ||
           parser->current.type == TOK_NOT_EQUAL ||
           (word_is(parser, "NOT") &&
            (next_word_is(parser, "EQUAL") ||
             next_word_is(parser, "GREATER") ||
             next_word_is(parser, "LESS") ||
             parser->next.type == TOK_EQUAL)) ||
           word_is(parser, "IS") || word_is(parser, "EQUAL") ||
           word_is(parser, "GREATER") || word_is(parser, "LESS");
}

static int parse_expression(Parser *parser);
static int is_procedure_header(const Parser *parser);

static int parse_data_reference_detail(Parser *parser,
                                       char name[SEMANTIC_NAME_SIZE],
                                       char qualifiers[SEMANTIC_PATH_SIZE])
{
    if (is_procedure_header(parser)) {
        report(parser, "esperado operando antes do proximo cabecalho");
        return 0;
    }

    if (name != NULL) {
        copy_name(name, parser->current.lexeme);
    }
    if (qualifiers != NULL) {
        qualifiers[0] = '\0';
    }
    if (!parse_name(parser)) {
        return 0;
    }

    while (word_is(parser, "OF") || word_is(parser, "IN")) {
        advance(parser);
        char qualifier[SEMANTIC_NAME_SIZE];
        copy_name(qualifier, parser->current.lexeme);
        if (!parse_name(parser)) {
            return 0;
        }
        if (qualifiers != NULL) {
            size_t used = strlen(qualifiers);
            if (used + strlen(qualifier) + 2 < SEMANTIC_PATH_SIZE) {
                if (used != 0) {
                    qualifiers[used++] = '/';
                    qualifiers[used] = '\0';
                }
                strncat(qualifiers, qualifier,
                        SEMANTIC_PATH_SIZE - used - 1);
            }
        }
    }

    if (accept_type(parser, TOK_LPAREN)) {
        if (!parse_expression(parser)) {
            return 0;
        }
        while (accept_type(parser, TOK_COMMA)) {
            if (!parse_expression(parser)) {
                return 0;
            }
        }
        if (accept_type(parser, TOK_COLON) &&
            !parse_expression(parser)) {
            return 0;
        }
        if (!expect_type(parser, TOK_RPAREN, "\")\"")) {
            return 0;
        }
    }

    return 1;
}

static int parse_data_reference(Parser *parser)
{
    return parse_data_reference_detail(parser, NULL, NULL);
}

static int path_has_qualifiers(const char *parent_path, const char *qualifiers)
{
    if (parent_path == NULL || qualifiers == NULL || qualifiers[0] == '\0') {
        return 0;
    }
    while (*parent_path != '\0' && *qualifiers != '\0' &&
           toupper((unsigned char)*parent_path) ==
               toupper((unsigned char)*qualifiers)) {
        parent_path++;
        qualifiers++;
    }
    return *qualifiers == '\0' &&
           (*parent_path == '\0' || *parent_path == '/');
}

static DataSymbol *find_data_symbol(Parser *parser, const char *name,
                                    const char *qualifiers)
{
    DataSymbol *match = NULL;
    for (size_t i = 0; i < parser->data_symbol_count; i++) {
        DataSymbol *symbol = &parser->data_symbols[i];
        if (!semantic_names_equal(symbol->name, name) ||
            (qualifiers != NULL && qualifiers[0] != '\0' &&
             !path_has_qualifiers(symbol->parent_path, qualifiers))) {
            continue;
        }
        if (match != NULL) {
            return NULL;
        }
        match = symbol;
    }
    return match;
}

static FileSymbol *find_file_symbol(Parser *parser, const char *name,
                                    int create)
{
    for (size_t i = 0; i < parser->file_symbol_count; i++) {
        if (semantic_names_equal(parser->file_symbols[i].name, name)) {
            return &parser->file_symbols[i];
        }
    }
    if (!create ||
        !reserve_array((void **)&parser->file_symbols,
                       &parser->file_symbol_capacity,
                       parser->file_symbol_count,
                       sizeof(*parser->file_symbols))) {
        return NULL;
    }
    FileSymbol *file = &parser->file_symbols[parser->file_symbol_count++];
    memset(file, 0, sizeof(*file));
    copy_name(file->name, name);
    return file;
}

static int add_file_use(Parser *parser, const char *name, int line, int column,
                        int is_write)
{
    if (!reserve_array((void **)&parser->file_uses,
                       &parser->file_use_capacity, parser->file_use_count,
                       sizeof(*parser->file_uses))) {
        report_semantic(parser, line, column,
                        "memoria insuficiente ao registrar operacao de arquivo");
        return 0;
    }
    FileUse *use = &parser->file_uses[parser->file_use_count++];
    copy_name(use->name, name);
    use->line = line;
    use->column = column;
    use->is_write = is_write;
    return 1;
}

static int parse_file_reference(Parser *parser, int is_write)
{
    char name[SEMANTIC_NAME_SIZE];
    int line = parser->current.line;
    int column = parser->current.column;
    copy_name(name, parser->current.lexeme);

    if (!parse_data_reference(parser)) {
        return 0;
    }
    return add_file_use(parser, name, line, column, is_write);
}

static int parse_procedure_target(Parser *parser)
{
    char name[SEMANTIC_NAME_SIZE];
    int line = parser->current.line;
    int column = parser->current.column;
    copy_name(name, parser->current.lexeme);
    if (!parse_name(parser)) {
        return 0;
    }
    return add_named_reference(parser, &parser->procedure_targets,
                               &parser->procedure_target_count,
                               &parser->procedure_target_capacity,
                               name, line, column);
}

static int parse_primary(Parser *parser)
{
    if (accept_type(parser, TOK_NUMERIC_LITERAL)) {
        if (parser->decimal_point_is_comma &&
            is_type(parser, TOK_COMMA) &&
            parser->next.type == TOK_NUMERIC_LITERAL) {
            advance(parser);
            advance(parser);
        }
        return 1;
    }

    if (accept_type(parser, TOK_ALPHANUMERIC_LITERAL) ||
        accept_type(parser, TOK_SPACES) ||
        accept_type(parser, TOK_ZERO) ||
        accept_type(parser, TOK_ZEROS) ||
        accept_type(parser, TOK_LOW_VALUES)) {
        return 1;
    }

    if (accept_type(parser, TOK_LPAREN)) {
        if (!parse_expression(parser)) {
            return 0;
        }
        return expect_type(parser, TOK_RPAREN, "\")\"");
    }

    if (accept_word(parser, "FUNCTION")) {
        if (!parse_name(parser)) {
            return 0;
        }
        if (accept_type(parser, TOK_LPAREN)) {
            if (!parse_expression(parser)) {
                return 0;
            }
            while (accept_type(parser, TOK_COMMA)) {
                if (!parse_expression(parser)) {
                    return 0;
                }
            }
            return expect_type(parser, TOK_RPAREN, "\")\"");
        }
        return 1;
    }

    return parse_data_reference(parser);
}

static int parse_unary(Parser *parser)
{
    if (accept_type(parser, TOK_PLUS) || accept_type(parser, TOK_MINUS) ||
        accept_type(parser, TOK_NOT)) {
        return parse_unary(parser);
    }
    return parse_primary(parser);
}

static int parse_binary(Parser *parser, int minimum_precedence)
{
    if (!parse_unary(parser)) {
        return 0;
    }

    for (;;) {
        int precedence;
        TokenType type = parser->current.type;

        if (type == TOK_POWER) {
            precedence = 3;
        } else if (type == TOK_ASTERISK || type == TOK_SLASH) {
            precedence = 2;
        } else if (type == TOK_PLUS || type == TOK_MINUS) {
            precedence = 1;
        } else {
            break;
        }

        if (precedence < minimum_precedence) {
            break;
        }

        advance(parser);
        if (!parse_binary(parser, precedence + (type == TOK_POWER ? 0 : 1))) {
            return 0;
        }
    }

    return 1;
}

static int parse_expression(Parser *parser)
{
    return parse_binary(parser, 1);
}

static int parse_condition(Parser *parser, int stop_at_statement)
{
    int leading_relation = word_is(parser, "EQUAL") ||
                           word_is(parser, "GREATER") ||
                           word_is(parser, "LESS") ||
                           word_is(parser, "IS") ||
                           (word_is(parser, "NOT") &&
                            (next_word_is(parser, "EQUAL") ||
                             next_word_is(parser, "GREATER") ||
                             next_word_is(parser, "LESS") ||
                             parser->next.type == TOK_EQUAL));

    if (leading_relation) {
        advance(parser);
        if (word_is(parser, "EQUAL") || word_is(parser, "GREATER") ||
            word_is(parser, "LESS")) {
            advance(parser);
        }
        accept_word(parser, "NOT");
        accept_word(parser, "THAN");
        accept_word(parser, "TO");
        if (!parse_expression(parser)) {
            return 0;
        }
    } else if (accept_type(parser, TOK_LPAREN)) {
        if (!parse_condition(parser, 0) ||
            !expect_type(parser, TOK_RPAREN, "\")\"")) {
            return 0;
        }
    } else {
        if (!parse_expression(parser)) {
            return 0;
        }
    }

    if (is_relation(parser)) {
        if (word_is(parser, "NOT")) {
            advance(parser);
            if (!is_type(parser, TOK_EQUAL) &&
                !word_is(parser, "EQUAL") &&
                !word_is(parser, "GREATER") &&
                !word_is(parser, "LESS")) {
                report(parser, "esperado operador relacional apos NOT");
                return 0;
            }
            advance(parser);
        } else if (word_is(parser, "IS") || word_is(parser, "EQUAL") ||
            word_is(parser, "GREATER") || word_is(parser, "LESS")) {
            advance(parser);
            if (word_is(parser, "NOT") || word_is(parser, "THAN")) {
                advance(parser);
            }
        } else {
            advance(parser);
        }

        if (word_is(parser, "THAN") || word_is(parser, "TO")) {
            advance(parser);
        }
        if (!parse_expression(parser)) {
            return 0;
        }
    }

    while (is_type(parser, TOK_AND) || is_type(parser, TOK_OR)) {
        advance(parser);
        if (word_is(parser, "NOT")) {
            advance(parser);
        }
        if (!parse_condition(parser, 0)) {
            return 0;
        }
        if (stop_at_statement && is_statement_start(parser)) {
            break;
        }
    }

    return 1;
}

static int parse_operand_list(Parser *parser, int required)
{
    int count = 0;

    while (parser->current.type != TOK_EOF &&
           !is_statement_start(parser) &&
           !is_type(parser, TOK_PERIOD) &&
           !is_type(parser, TOK_ELSE) &&
           !is_type(parser, TOK_END_IF) &&
           !is_type(parser, TOK_END_SEARCH) &&
           !is_type(parser, TOK_END_EVALUATE) &&
           !is_type(parser, TOK_WHEN) &&
           !is_type(parser, TOK_AT) &&
           !is_type(parser, TOK_END) &&
           !is_type(parser, TOK_INVALID) &&
           !is_procedure_header(parser) &&
           !word_is(parser, "END-PERFORM") &&
           !word_is(parser, "END-WRITE") &&
           !word_is(parser, "TO") && !word_is(parser, "FROM") &&
           !word_is(parser, "BY") && !word_is(parser, "GIVING") &&
           !word_is(parser, "REMAINDER") &&
           !is_type(parser, TOK_INTO) &&
           !word_is(parser, "UNTIL") &&
           !word_is(parser, "INVALID") &&
           !word_is(parser, "NOT") &&
           !word_is(parser, "ON") &&
           !word_is(parser, "WITH")) {
        if (!parse_primary(parser)) {
            return 0;
        }
        count++;
        accept_type(parser, TOK_COMMA);
    }

    if (required && count == 0) {
        report(parser, "esperado ao menos um operando");
        return 0;
    }
    return 1;
}

static int parse_move_operand_list(Parser *parser, int required,
                                   int is_target, int *has_alpha_source)
{
    int count = 0;
    while (parser->current.type != TOK_EOF &&
           !is_statement_start(parser) &&
           !is_type(parser, TOK_PERIOD) &&
           !is_type(parser, TOK_ELSE) &&
           !is_type(parser, TOK_END_IF) &&
           !is_type(parser, TOK_END_SEARCH) &&
           !is_type(parser, TOK_END_EVALUATE) &&
           !is_type(parser, TOK_WHEN) &&
           !is_type(parser, TOK_AT) &&
           !is_type(parser, TOK_END) &&
           !is_type(parser, TOK_INVALID) &&
           !is_procedure_header(parser) &&
           !word_is(parser, "END-PERFORM") &&
           !word_is(parser, "END-WRITE") &&
           !word_is(parser, "TO") && !word_is(parser, "FROM") &&
           !word_is(parser, "BY") && !word_is(parser, "GIVING") &&
           !word_is(parser, "REMAINDER") &&
           !is_type(parser, TOK_INTO) &&
           !word_is(parser, "UNTIL") &&
           !word_is(parser, "INVALID") &&
           !word_is(parser, "NOT") &&
           !word_is(parser, "ON") &&
           !word_is(parser, "WITH")) {
        char name[SEMANTIC_NAME_SIZE];
        char qualifiers[SEMANTIC_PATH_SIZE];
        int is_reference = is_name(parser) && !word_is(parser, "FUNCTION");
        int line = parser->current.line;
        int column = parser->current.column;
        if (is_reference) {
            copy_name(name, parser->current.lexeme);
            if (!parse_data_reference_detail(parser, name, qualifiers)) {
                return 0;
            }
            DataSymbol *symbol =
                find_data_symbol(parser, name, qualifiers);
            if (!is_target && symbol != NULL &&
                symbol->picture_kind == 'A') {
                *has_alpha_source = 1;
            } else if (is_target && *has_alpha_source &&
                       symbol != NULL && symbol->picture_kind == 'N') {
                report_semantic(parser, line, column,
                                "MOVE de dado PIC A para destino numerico PIC 9");
            }
        } else if (!parse_primary(parser)) {
            return 0;
        }
        count++;
        accept_type(parser, TOK_COMMA);
    }

    if (required && count == 0) {
        report(parser, "esperado ao menos um operando");
        return 0;
    }
    return 1;
}

static int parse_statements(Parser *parser, int stop_else,
                            int stop_end_if, int stop_end_search,
                            int stop_end_evaluate);
static int is_paragraph_header(const Parser *parser);
static int parse_io_handlers(Parser *parser, int enclosing_stop_else);

static int parse_exec_block(Parser *parser, int require_sql)
{
    if (!expect_word(parser, "EXEC")) {
        return 0;
    }

    if (require_sql) {
        if (!expect_word(parser, "SQL")) {
            return 0;
        }
    } else {
        advance(parser);
    }

    while (!is_type(parser, TOK_EOF) && !word_is(parser, "END-EXEC")) {
        advance(parser);
    }
    return expect_word(parser, "END-EXEC");
}

static int parse_statement(Parser *parser, int enclosing_stop_else)
{
    if (accept_word(parser, "EXIT")) {
        if (accept_word(parser, "PERFORM")) {
            return 1;
        }
        if (!accept_word(parser, "PARAGRAPH")) {
            accept_word(parser, "SECTION");
        }
        return 1;
    }

    if (accept_word(parser, "GOBACK")) {
        return 1;
    }

    if (accept_word(parser, "GO")) {
        return expect_type(parser, TOK_TO, "TO") &&
               parse_procedure_target(parser);
    }

    if (word_is(parser, "EXEC")) {
        return parse_exec_block(parser, 0);
    }

    if (accept_word(parser, "CALL")) {
        if (is_type(parser, TOK_ALPHANUMERIC_LITERAL)) {
            advance(parser);
        } else if (!parse_data_reference(parser)) {
            return 0;
        }
        if (accept_word(parser, "USING")) {
            do {
                if (accept_type(parser, TOK_BY) &&
                    !accept_word(parser, "REFERENCE") &&
                    !accept_word(parser, "CONTENT") &&
                    !accept_word(parser, "VALUE")) {
                    report(parser,
                           "esperado REFERENCE, CONTENT ou VALUE apos BY");
                    return 0;
                }
                if (!parse_primary(parser)) {
                    return 0;
                }
            } while (accept_type(parser, TOK_COMMA) ||
                     is_type(parser, TOK_BY));
        }
        return 1;
    }

    if (accept_word(parser, "CONTINUE")) {
        return 1;
    }

    if (accept_word(parser, "INITIALIZE")) {
        if (!parse_data_reference(parser)) {
            return 0;
        }
        while (!is_type(parser, TOK_EOF) && !is_type(parser, TOK_PERIOD) &&
               !is_statement_start(parser)) {
            advance(parser);
        }
        return 1;
    }

    if (accept_type(parser, TOK_DISPLAY)) {
        if (!parse_operand_list(parser, 1)) {
            return 0;
        }
        if (accept_type(parser, TOK_AT)) {
            accept_word(parser, "LINE");
            if (!parse_expression(parser) ||
                !expect_word(parser, "COLUMN") ||
                !parse_expression(parser)) {
                return 0;
            }
            if (!parse_operand_list(parser, 0)) {
                return 0;
            }
        }
        if (accept_word(parser, "WITH")) {
            accept_word(parser, "NO");
            accept_word(parser, "ADVANCING");
        }
        return 1;
    }

    if (accept_type(parser, TOK_ACCEPT)) {
        if (!parse_data_reference(parser)) {
            return 0;
        }
        if (accept_type(parser, TOK_FROM)) {
            if (!parse_name(parser)) {
                return 0;
            }
            if (word_is(parser, "YYYYMMDD") || word_is(parser, "YYYYDDD")) {
                advance(parser);
            }
        }
        return 1;
    }

    if (accept_type(parser, TOK_MOVE)) {
        int has_alpha_source = 0;
        if (!parse_move_operand_list(parser, 1, 0, &has_alpha_source) ||
            !expect_type(parser, TOK_TO, "TO") ||
            !parse_move_operand_list(parser, 1, 1, &has_alpha_source)) {
            return 0;
        }
        return 1;
    }

    if (is_type(parser, TOK_ADD) || is_type(parser, TOK_SUBTRACT) ||
        is_type(parser, TOK_MULTIPLY) || is_type(parser, TOK_DIVIDE)) {
        TokenType operation = parser->current.type;
        advance(parser);

        if (!parse_operand_list(parser, 1)) {
            return 0;
        }

        if (operation == TOK_ADD) {
            if (accept_type(parser, TOK_TO)) {
                if (!parse_operand_list(parser, 1)) {
                    return 0;
                }
            } else if (!word_is(parser, "GIVING")) {
                report(parser, "esperado TO ou GIVING em ADD");
                return 0;
            }
        } else if (operation == TOK_SUBTRACT) {
            if (!expect_type(parser, TOK_FROM, "FROM") ||
                !parse_operand_list(parser, 1)) {
                return 0;
            }
        } else if (operation == TOK_DIVIDE) {
            if (accept_type(parser, TOK_INTO)) {
                if (!parse_operand_list(parser, 1)) {
                    return 0;
                }
                if (accept_word(parser, "GIVING") &&
                    !parse_operand_list(parser, 1)) {
                    return 0;
                }
            } else if (!expect_type(parser, TOK_BY, "BY") ||
                       !parse_operand_list(parser, 1) ||
                       !expect_type(parser, TOK_GIVING, "GIVING") ||
                       !parse_operand_list(parser, 1)) {
                return 0;
            }
        } else if (!expect_type(parser, TOK_BY, "BY") ||
                   !parse_operand_list(parser, 1)) {
            return 0;
        }

        if (accept_word(parser, "GIVING") &&
            !parse_operand_list(parser, 1)) {
            return 0;
        }
        if (operation == TOK_DIVIDE && accept_word(parser, "REMAINDER") &&
            !parse_operand_list(parser, 1)) {
            return 0;
        }
        if (accept_type(parser, TOK_ON)) {
            accept_word(parser, "SIZE");
            accept_type(parser, TOK_ERROR_WORD);
            while (!is_type(parser, TOK_EOF) &&
                   !is_type(parser, TOK_PERIOD) &&
                   !is_type(parser, TOK_NOT)) {
                if (!is_statement_start(parser) ||
                    !parse_statement(parser, enclosing_stop_else)) {
                    return 0;
                }
            }
        }
        if (accept_type(parser, TOK_NOT)) {
            if (!expect_type(parser, TOK_SIZE, "SIZE")) {
                return 0;
            }
            accept_type(parser, TOK_ERROR_WORD);
            if (!parse_statements(parser, enclosing_stop_else, 1, 1, 1)) {
                return 0;
            }
        }
        return 1;
    }

    if (accept_type(parser, TOK_COMPUTE)) {
        if (!parse_data_reference(parser)) {
            return 0;
        }
        accept_word(parser, "ROUNDED");
        if (!expect_type(parser, TOK_EQUAL, "\"=\"") ||
            !parse_expression(parser)) {
            return 0;
        }
        return 1;
    }

    if (accept_type(parser, TOK_IF)) {
        if (!parse_condition(parser, 1)) {
            return 0;
        }
        accept_word(parser, "THEN");
        if (!parse_statements(parser, 1, 1, 0, 0)) {
            return 0;
        }
        int has_else = accept_type(parser, TOK_ELSE);
        if (has_else &&
            !parse_statements(parser, enclosing_stop_else, 1, 0, 0)) {
            return 0;
        }
        if (!accept_type(parser, TOK_END_IF) &&
            !(is_type(parser, TOK_PERIOD) ||
              (enclosing_stop_else && is_type(parser, TOK_ELSE)) ||
              word_is(parser, "END-PERFORM") ||
              is_paragraph_header(parser))) {
            report(parser, "esperado END-IF para encerrar IF");
            return 0;
        }
        return 1;
    }

    if (accept_type(parser, TOK_PERFORM)) {
        if (accept_word(parser, "VARYING")) {
            if (!parse_data_reference(parser) ||
                !expect_type(parser, TOK_FROM, "FROM") ||
                !parse_expression(parser) ||
                !expect_type(parser, TOK_BY, "BY") ||
                !parse_expression(parser) ||
                !expect_type(parser, TOK_UNTIL, "UNTIL") ||
                !parse_condition(parser, 1)) {
                return 0;
            }
            while (!is_type(parser, TOK_EOF) &&
                   !is_type(parser, TOK_PERIOD) &&
                   !word_is(parser, "END-PERFORM")) {
                if (!is_statement_start(parser) ||
                    !parse_statement(parser, enclosing_stop_else)) {
                    return 0;
                }
            }
            if (!accept_word(parser, "END-PERFORM")) {
                report(parser, "esperado END-PERFORM para encerrar PERFORM");
                return 0;
            }
            return 1;
        } else if (accept_type(parser, TOK_UNTIL)) {
            if (!parse_condition(parser, 1)) {
                return 0;
            }
            while (!is_type(parser, TOK_EOF) &&
                   !is_type(parser, TOK_PERIOD) &&
                   !word_is(parser, "END-PERFORM")) {
                if (!is_statement_start(parser) ||
                    !parse_statement(parser, enclosing_stop_else)) {
                    return 0;
                }
            }
            return expect_word(parser, "END-PERFORM");
        } else if (is_name(parser)) {
            if (!parse_procedure_target(parser)) {
                return 0;
            }
        } else if (!parse_statements(parser, enclosing_stop_else, 0, 0, 0)) {
            return 0;
        }
        if (accept_type(parser, TOK_UNTIL) &&
            !parse_condition(parser, 1)) {
            return 0;
        }
        return 1;
    }

    if (accept_type(parser, TOK_STOP)) {
        return expect_type(parser, TOK_RUN, "RUN");
    }

    if (accept_word(parser, "EVALUATE")) {
        if (!parse_expression(parser)) {
            return 0;
        }
        while (accept_type(parser, TOK_WHEN)) {
            if (accept_word(parser, "OTHER")) {
                if (!parse_statements(parser, enclosing_stop_else, 0, 0, 1)) {
                    return 0;
                }
            } else {
                if (!parse_condition(parser, 1) ||
                    !parse_statements(parser, enclosing_stop_else, 0, 0, 1)) {
                    return 0;
                }
            }
        }
        if (!accept_type(parser, TOK_END_EVALUATE)) {
            report(parser, "esperado END-EVALUATE para encerrar EVALUATE");
            return 0;
        }
        return 1;
    }

    if (accept_type(parser, TOK_SEARCH)) {
        accept_word(parser, "ALL");
        if (!parse_data_reference(parser)) {
            return 0;
        }
        while (!is_type(parser, TOK_EOF) &&
               !is_type(parser, TOK_END_SEARCH)) {
            if (accept_type(parser, TOK_AT)) {
                accept_type(parser, TOK_END);
                while (!is_type(parser, TOK_EOF) &&
                       !is_type(parser, TOK_WHEN) &&
                       !is_type(parser, TOK_END_SEARCH) &&
                       !is_type(parser, TOK_PERIOD)) {
                    if (!is_statement_start(parser) ||
                        !parse_statement(parser, enclosing_stop_else)) {
                        return 0;
                    }
                }
            } else if (accept_type(parser, TOK_WHEN)) {
                if (!parse_condition(parser, 1)) {
                    return 0;
                }
                while (!is_type(parser, TOK_EOF) &&
                       !is_type(parser, TOK_WHEN) &&
                       !is_type(parser, TOK_END_SEARCH) &&
                       !is_type(parser, TOK_PERIOD)) {
                    if (!is_statement_start(parser) ||
                        !parse_statement(parser, enclosing_stop_else)) {
                        return 0;
                    }
                }
            } else {
                report(parser, "esperado AT END ou WHEN em SEARCH");
                return 0;
            }
        }
        return expect_type(parser, TOK_END_SEARCH, "END-SEARCH");
    }

    if (accept_type(parser, TOK_SET)) {
        if (!parse_data_reference(parser) ||
            !expect_type(parser, TOK_TO, "TO") ||
            !parse_operand_list(parser, 1)) {
            return 0;
        }
        return 1;
    }

    if (accept_type(parser, TOK_INSPECT)) {
        if (!parse_primary(parser)) {
            return 0;
        }
        while (!is_type(parser, TOK_EOF) && !is_type(parser, TOK_PERIOD) &&
               !is_statement_start(parser)) {
            advance(parser);
        }
        return 1;
    }

    if (accept_word(parser, "SORT")) {
        if (!parse_name(parser) || !expect_word(parser, "ON") ||
            (!accept_word(parser, "ASCENDING") &&
             !accept_word(parser, "DESCENDING")) ||
            !expect_type(parser, TOK_KEY, "KEY")) {
            return 0;
        }
        do {
            if (!parse_name(parser)) {
                return 0;
            }
        } while (accept_type(parser, TOK_COMMA));

        if (accept_word(parser, "USING")) {
            do {
                if (!parse_name(parser)) {
                    return 0;
                }
            } while (accept_type(parser, TOK_COMMA));
        }
        if (accept_type(parser, TOK_GIVING)) {
            do {
                if (!parse_name(parser)) {
                    return 0;
                }
            } while (accept_type(parser, TOK_COMMA));
        }
        return 1;
    }

    if (accept_word(parser, "UNSTRING")) {
        if (!parse_data_reference(parser) ||
            !expect_word(parser, "DELIMITED") ||
            !expect_type(parser, TOK_BY, "BY")) {
            return 0;
        }
        accept_type(parser, TOK_ALL);
        if (!parse_primary(parser) ||
            !expect_type(parser, TOK_INTO, "INTO")) {
            return 0;
        }
        for (;;) {
            if (!parse_data_reference(parser)) {
                return 0;
            }
            int has_comma = accept_type(parser, TOK_COMMA);
            if (has_comma &&
                (is_type(parser, TOK_EOF) ||
                 is_type(parser, TOK_PERIOD) ||
                 word_is(parser, "END-UNSTRING"))) {
                report(parser, "esperado operando apos virgula em UNSTRING");
                return 0;
            }
            if (is_type(parser, TOK_EOF) || is_type(parser, TOK_PERIOD) ||
                word_is(parser, "END-UNSTRING") ||
                is_statement_start(parser)) {
                break;
            }
        }
        accept_word(parser, "END-UNSTRING");
        return 1;
    }

    if (accept_type(parser, TOK_OPEN)) {
        do {
            if (!accept_word(parser, "INPUT") &&
                !accept_word(parser, "OUTPUT") &&
                !accept_word(parser, "I-O") &&
                !accept_word(parser, "EXTEND")) {
                report(parser,
                       "esperado modo INPUT, OUTPUT, I-O ou EXTEND em OPEN");
                return 0;
            }
            if (!parse_file_reference(parser, 0)) {
                return 0;
            }
            while (is_name(parser) && !is_statement_start(parser) &&
                   parse_data_reference(parser)) {
            }
        } while (word_is(parser, "INPUT") || word_is(parser, "OUTPUT") ||
                 word_is(parser, "I-O") || word_is(parser, "EXTEND"));
        return 1;
    }

    if (accept_word(parser, "ALTER")) {
        if (!parse_name(parser) || !expect_word(parser, "TO") ||
            !expect_word(parser, "PROCEED") || !expect_word(parser, "TO") ||
            !parse_name(parser)) {
            return 0;
        }
        return 1;
    }

    if (accept_type(parser, TOK_CLOSE)) {
        if (!parse_file_reference(parser, 0)) {
            return 0;
        }
        while (is_name(parser) && !is_statement_start(parser) &&
               parse_file_reference(parser, 0)) {
        }
        return 1;
    }

    if (accept_type(parser, TOK_READ)) {
        if (!parse_file_reference(parser, 0)) {
            return 0;
        }
        accept_type(parser, TOK_RECORD);
        if (accept_type(parser, TOK_INTO) &&
            !parse_data_reference(parser)) {
            return 0;
        }
        if (accept_type(parser, TOK_KEY)) {
            accept_word(parser, "IS");
            if (!parse_data_reference(parser)) {
                return 0;
            }
        }
        while (!is_type(parser, TOK_EOF) && !is_type(parser, TOK_PERIOD) &&
               !word_is(parser, "END-READ") &&
               !(enclosing_stop_else && is_type(parser, TOK_ELSE))) {
            if (accept_type(parser, TOK_AT)) {
                if (!expect_type(parser, TOK_END, "END")) {
                    return 0;
                }
            } else if (accept_type(parser, TOK_NOT)) {
                if (!expect_type(parser, TOK_AT, "AT") ||
                    !expect_type(parser, TOK_END, "END")) {
                    return 0;
                }
            } else if (is_type(parser, TOK_INVALID) ||
                       (is_type(parser, TOK_NOT) &&
                        next_word_is(parser, "INVALID"))) {
                if (!parse_io_handlers(parser, enclosing_stop_else)) {
                    return 0;
                }
            } else if (is_statement_start(parser)) {
                if (!parse_statement(parser, enclosing_stop_else)) {
                    return 0;
                }
            } else {
                report(parser, "clausula inesperada em READ: %s \"%s\"",
                       token_type_to_string(parser->current.type),
                       parser->current.lexeme != NULL
                           ? parser->current.lexeme : "");
                return 0;
            }
        }
        accept_word(parser, "END-READ");
        return 1;
    }

    if (accept_type(parser, TOK_WRITE)) {
        if (!is_name(parser)) {
            report(parser, "esperado nome de registro em WRITE");
            return 0;
        }
        char record_name[SEMANTIC_NAME_SIZE];
        int line = parser->current.line;
        int column = parser->current.column;
        copy_name(record_name, parser->current.lexeme);
        if (!parse_name(parser) ||
            !add_file_use(parser, record_name, line, column, 1)) {
            return 0;
        }
        if (accept_word(parser, "FROM") && !parse_data_reference(parser)) {
            return 0;
        }
        if (is_type(parser, TOK_INVALID) || is_type(parser, TOK_NOT)) {
            if (!parse_io_handlers(parser, enclosing_stop_else)) {
                return 0;
            }
        }
        accept_word(parser, "END-WRITE");
        return 1;
    }

    if (accept_type(parser, TOK_START)) {
        if (!parse_name(parser)) {
            return 0;
        }
        while (!is_type(parser, TOK_EOF) && !is_type(parser, TOK_PERIOD) &&
               !is_statement_start(parser)) {
            advance(parser);
        }
        if (accept_type(parser, TOK_INVALID)) {
            accept_type(parser, TOK_KEY);
            return parse_statements(parser, 0, 0, 0, 0);
        }
        return 1;
    }

    if (is_type(parser, TOK_ERROR)) {
        report_lexical_error(parser);
        advance(parser);
        return 1;
    }

    report(parser, "instrucao inesperada %s \"%s\"",
           token_type_to_string(parser->current.type),
           parser->current.lexeme != NULL ? parser->current.lexeme : "");
    return 0;
}

static int parse_io_handlers(Parser *parser, int enclosing_stop_else)
{
    while (is_type(parser, TOK_INVALID) || is_type(parser, TOK_NOT)) {
        int not_invalid = accept_type(parser, TOK_NOT);
        if (not_invalid && !expect_type(parser, TOK_INVALID, "INVALID")) {
            return 0;
        }
        if (!not_invalid) {
            advance(parser);
        }
        if (!expect_type(parser, TOK_KEY, "KEY")) {
            return 0;
        }

        while (!is_type(parser, TOK_EOF) && !is_type(parser, TOK_PERIOD) &&
               !is_type(parser, TOK_INVALID) && !is_type(parser, TOK_NOT) &&
               !word_is(parser, "END-WRITE") &&
               !(enclosing_stop_else && is_type(parser, TOK_ELSE))) {
            if (!is_statement_start(parser) ||
                !parse_statement(parser, enclosing_stop_else)) {
                return 0;
            }
        }
    }
    return 1;
}

static int is_paragraph_header(const Parser *parser)
{
    return parser->current.column <= 11 &&
           is_name(parser) && parser->next.type == TOK_PERIOD;
}

static int is_section_header(const Parser *parser)
{
    return parser->current.column <= 11 &&
           is_name(parser) && parser->next.type == TOK_SECTION;
}

static int is_procedure_header(const Parser *parser)
{
    return is_paragraph_header(parser) || is_section_header(parser);
}

static int parse_statements(Parser *parser, int stop_else,
                            int stop_end_if, int stop_end_search,
                            int stop_end_evaluate)
{
    while (!is_type(parser, TOK_EOF) && !is_type(parser, TOK_PERIOD) &&
           !(stop_else && is_type(parser, TOK_ELSE)) &&
           !(stop_end_if && is_type(parser, TOK_END_IF)) &&
           !(stop_end_search && is_type(parser, TOK_END_SEARCH)) &&
           !(stop_end_evaluate &&
             (is_type(parser, TOK_END_EVALUATE) ||
              is_type(parser, TOK_WHEN))) &&
           !word_is(parser, "END-PERFORM") &&
           !(is_type(parser, TOK_END) && parser->next.type == TOK_PROGRAM) &&
           !is_procedure_header(parser)) {
        if (is_type(parser, TOK_ERROR)) {
            report_lexical_error(parser);
            advance(parser);
            continue;
        }

        if (is_paragraph_header(parser)) {
            break;
        }

        if (!is_statement_start(parser)) {
            report(parser, "instrucao inesperada %s \"%s\"",
                   token_type_to_string(parser->current.type),
                   parser->current.lexeme != NULL ? parser->current.lexeme : "");
            return 0;
        }

        if (!parse_statement(parser, stop_else)) {
            return 0;
        }
    }
    return 1;
}

static int parse_sentence(Parser *parser, const char *context)
{
    int depth = 0;

    while (!is_type(parser, TOK_EOF)) {
        if (is_type(parser, TOK_PERIOD) && depth == 0) {
            advance(parser);
            return 1;
        }
        if ((is_type(parser, TOK_DATA) || is_type(parser, TOK_PROCEDURE) ||
             is_type(parser, TOK_ENVIRONMENT)) &&
            parser->next.type == TOK_DIVISION) {
            report(parser, "esperado ponto final antes de %s DIVISION", context);
            return 0;
        }
        if (is_type(parser, TOK_ERROR)) {
            report_lexical_error(parser);
        }
        if (is_type(parser, TOK_LPAREN)) {
            depth++;
        } else if (is_type(parser, TOK_RPAREN) && depth > 0) {
            depth--;
        }
        advance(parser);
    }

    report(parser, "fim inesperado durante %s", context);
    return 0;
}

static int parse_clause_value(Parser *parser)
{
    if (is_name(parser) ||
        is_type(parser, TOK_NUMERIC_LITERAL) ||
        is_type(parser, TOK_ALPHANUMERIC_LITERAL) ||
        is_type(parser, TOK_INDEXED) ||
        is_type(parser, TOK_INPUT) ||
        is_type(parser, TOK_OUTPUT)) {
        advance(parser);
        return 1;
    }

    report(parser, "esperado nome ou literal");
    return 0;
}

static int parse_environment_text(Parser *parser, const char *clause,
                                  int required)
{
    int values = 0;

    while (!is_type(parser, TOK_EOF) && !is_type(parser, TOK_PERIOD)) {
        if (words_equal(clause, "SPECIAL-NAMES") &&
            word_is(parser, "DECIMAL-POINT") &&
            next_word_is(parser, "IS")) {
            advance(parser);
            advance(parser);
            if (accept_word(parser, "COMMA")) {
                parser->decimal_point_is_comma = 1;
            }
            values++;
            continue;
        }

        if (is_name(parser) || is_type(parser, TOK_NUMERIC_LITERAL) ||
            is_type(parser, TOK_ALPHANUMERIC_LITERAL) ||
            is_type(parser, TOK_STATUS) ||
            is_type(parser, TOK_COMMA) || is_type(parser, TOK_LPAREN) ||
            is_type(parser, TOK_RPAREN)) {
            advance(parser);
            values++;
        } else {
            report(parser, "conteudo inesperado em %s: %s \"%s\"",
                   clause, token_type_to_string(parser->current.type),
                   parser->current.lexeme != NULL ? parser->current.lexeme : "");
            return 0;
        }
    }

    if (required && values == 0) {
        report(parser, "esperado conteudo em %s", clause);
        return 0;
    }
    return expect_type(parser, TOK_PERIOD, "\".\"");
}

static int parse_select_clause(Parser *parser)
{
    if (!expect_type(parser, TOK_SELECT, "SELECT") || !is_name(parser)) {
        if (parser->errors == 0) {
            report(parser, "esperado nome de arquivo apos SELECT");
        }
        return 0;
    }

    char file_name[SEMANTIC_NAME_SIZE];
    copy_name(file_name, parser->current.lexeme);
    if (!parse_name(parser) ||
        !expect_type(parser, TOK_ASSIGN, "ASSIGN") ||
        !expect_type(parser, TOK_TO, "TO") ||
        !parse_clause_value(parser)) {
        return 0;
    }
    FileSymbol *file = find_file_symbol(parser, file_name, 1);
    if (file == NULL) {
        report(parser, "memoria insuficiente ao registrar SELECT");
        return 0;
    }
    file->selected = 1;

    while (!is_type(parser, TOK_PERIOD) && !is_type(parser, TOK_EOF)) {
        if (accept_type(parser, TOK_FILE)) {
            if (!expect_type(parser, TOK_STATUS, "STATUS")) {
                return 0;
            }
            accept_word(parser, "IS");
            if (!parse_name(parser)) {
                return 0;
            }
        } else if (accept_type(parser, TOK_STATUS)) {
            accept_word(parser, "IS");
            if (!parse_name(parser)) {
                return 0;
            }
        } else if (accept_type(parser, TOK_ORGANIZATION)) {
            accept_word(parser, "IS");
            if (accept_word(parser, "LINE")) {
                if (!expect_word(parser, "SEQUENTIAL")) {
                    return 0;
                }
            } else if (!parse_clause_value(parser)) {
                return 0;
            }
        } else if (accept_type(parser, TOK_ACCESS)) {
            accept_type(parser, TOK_MODE);
            accept_word(parser, "IS");
            if (!parse_clause_value(parser)) {
                return 0;
            }
        } else if (accept_type(parser, TOK_RECORD)) {
            if (!expect_type(parser, TOK_KEY, "KEY")) {
                return 0;
            }
            accept_word(parser, "IS");
            if (!parse_name(parser)) {
                return 0;
            }
        } else if (accept_word(parser, "ALTERNATE")) {
            if (!expect_type(parser, TOK_RECORD, "RECORD") ||
                !expect_type(parser, TOK_KEY, "KEY")) {
                return 0;
            }
            accept_word(parser, "IS");
            if (!parse_name(parser)) {
                return 0;
            }
            accept_word(parser, "WITH");
            if (accept_word(parser, "DUPLICATES")) {
                continue;
            }
        } else if (accept_word(parser, "RELATIVE")) {
            if (!expect_type(parser, TOK_KEY, "KEY")) {
                return 0;
            }
            accept_word(parser, "IS");
            if (!parse_name(parser)) {
                return 0;
            }
        } else if (!accept_word(parser, "OPTIONAL")) {
            report(parser, "clausula inesperada em SELECT: %s \"%s\"",
                   token_type_to_string(parser->current.type),
                   parser->current.lexeme != NULL ? parser->current.lexeme : "");
            return 0;
        }
    }

    return expect_type(parser, TOK_PERIOD, "\".\"");
}

static int parse_division_header(Parser *parser, TokenType name)
{
    if (!expect_type(parser, name, "nome da divisao") ||
        !expect_type(parser, TOK_DIVISION, "DIVISION") ||
        !expect_type(parser, TOK_PERIOD, "\".\"")) {
        return 0;
    }
    return 1;
}

static int parse_identification(Parser *parser)
{
    if (!parse_division_header(parser, TOK_IDENTIFICATION) ||
        !accept_type(parser, TOK_PROGRAM_ID) ||
        !expect_type(parser, TOK_PERIOD, "\".\"") ||
        !parse_name(parser) ||
        !expect_type(parser, TOK_PERIOD, "\".\"")) {
        if (parser->errors == 0) {
            report(parser, "esperado PROGRAM-ID. nome-do-programa.");
        }
        return 0;
    }

    while (!is_type(parser, TOK_EOF) &&
           !is_type(parser, TOK_ENVIRONMENT) &&
           !is_type(parser, TOK_DATA) &&
           !is_type(parser, TOK_PROCEDURE)) {
        if (is_type(parser, TOK_PERIOD)) {
            advance(parser);
        } else if (!parse_sentence(parser, "paragrafo de identificacao")) {
            return 0;
        }
    }
    return 1;
}

static int parse_environment(Parser *parser)
{
    if (!parse_division_header(parser, TOK_ENVIRONMENT)) {
        return 0;
    }

    int configuration_seen = 0;
    int input_output_seen = 0;
    int file_control_seen = 0;

    while (!is_type(parser, TOK_EOF) &&
           !is_type(parser, TOK_DATA) &&
           !is_type(parser, TOK_PROCEDURE)) {
        if (accept_type(parser, TOK_CONFIGURATION)) {
            if (configuration_seen || input_output_seen ||
                !expect_type(parser, TOK_SECTION, "SECTION") ||
                !expect_type(parser, TOK_PERIOD, "\".\"")) {
                if (configuration_seen || input_output_seen) {
                    report(parser, "CONFIGURATION SECTION fora de ordem ou duplicada");
                }
                return 0;
            }
            configuration_seen = 1;
        } else if (accept_type(parser, TOK_INPUT_OUTPUT)) {
            if (input_output_seen ||
                !expect_type(parser, TOK_SECTION, "SECTION") ||
                !expect_type(parser, TOK_PERIOD, "\".\"")) {
                if (input_output_seen) {
                    report(parser, "INPUT-OUTPUT SECTION duplicada");
                }
                return 0;
            }
            input_output_seen = 1;
        } else if (accept_type(parser, TOK_FILE_CONTROL)) {
            if (!input_output_seen || file_control_seen ||
                !expect_type(parser, TOK_PERIOD, "\".\"")) {
                report(parser, "FILE-CONTROL deve aparecer uma vez em INPUT-OUTPUT SECTION");
                return 0;
            }
            file_control_seen = 1;
            if (!is_type(parser, TOK_SELECT)) {
                report(parser, "esperado ao menos um SELECT em FILE-CONTROL");
                return 0;
            }
            do {
                if (!parse_select_clause(parser)) {
                    return 0;
                }
            } while (is_type(parser, TOK_SELECT));
        } else if (word_is(parser, "SOURCE-COMPUTER") ||
                   word_is(parser, "OBJECT-COMPUTER") ||
                   word_is(parser, "SPECIAL-NAMES") ||
                   word_is(parser, "I-O-CONTROL")) {
            char clause[32];
            snprintf(clause, sizeof(clause), "%s", parser->current.lexeme);
            int is_io_control = word_is(parser, "I-O-CONTROL");
            int is_special_names = word_is(parser, "SPECIAL-NAMES");
            if ((is_io_control && !input_output_seen) ||
                (!is_io_control &&
                 (!configuration_seen || input_output_seen))) {
                report(parser, "%s fora da secao correspondente", clause);
                return 0;
            }
            int requires_value = !is_special_names && !is_io_control;
            advance(parser);
            if (!expect_type(parser, TOK_PERIOD, "\".\"") ||
                !parse_environment_text(parser, clause, requires_value)) {
                return 0;
            }
        } else {
            report(parser, "clausula inesperada em ENVIRONMENT DIVISION: %s \"%s\"",
                   token_type_to_string(parser->current.type),
                   parser->current.lexeme != NULL ? parser->current.lexeme : "");
            return 0;
        }
    }
    return 1;
}

static int parse_unsigned_integer(Parser *parser, int *value)
{
    if (!is_type(parser, TOK_NUMERIC_LITERAL) ||
        parser->current.lexeme == NULL ||
        parser->current.lexeme[0] == '\0') {
        report(parser, "esperado literal inteiro positivo");
        return 0;
    }

    int result = 0;
    for (const unsigned char *c =
             (const unsigned char *)parser->current.lexeme;
         *c != '\0'; c++) {
        if (!isdigit(*c) || result > (2147483647 - (*c - '0')) / 10) {
            report(parser, "literal inteiro invalido");
            return 0;
        }
        result = result * 10 + (*c - '0');
    }

    if (result == 0) {
        report(parser, "literal inteiro deve ser maior que zero");
        return 0;
    }
    *value = result;
    advance(parser);
    return 1;
}

static int is_picture_symbol(int c)
{
    return c == '9' || c == 'X' || c == 'A' || c == 'Z' ||
           c == 'S' || c == 'V' || c == 'B' || c == '+' ||
           c == '-' || c == '/' || c == '*' || c == ',' || c == '.';
}

static void append_picture_char(int c, int *symbols, int *data_symbols,
                                int *seen_sign, int *seen_decimal,
                                int *digits_before_decimal,
                                int *digits_after_decimal, int *invalid)
{
    c = toupper((unsigned char)c);
    if (!is_picture_symbol(c)) {
        *invalid = 1;
        return;
    }

    if (c == 'S') {
        if (*symbols != 0 || *seen_sign) {
            *invalid = 1;
        }
        *seen_sign = 1;
    } else if (c == 'V') {
        if (*seen_decimal) {
            *invalid = 1;
        }
        *seen_decimal = 1;
    } else if (c == '9' || c == 'X' || c == 'A' || c == 'Z') {
        (*data_symbols)++;
        if (c == '9') {
            if (*seen_decimal) {
                (*digits_after_decimal)++;
            } else {
                (*digits_before_decimal)++;
            }
        }
    }
    (*symbols)++;
}

static int parse_picture(Parser *parser, char *picture_kind)
{
    int symbols = 0;
    int data_symbols = 0;
    int seen_sign = 0;
    int seen_decimal = 0;
    int digits_before_decimal = 0;
    int digits_after_decimal = 0;
    int invalid = 0;
    int has_alpha = 0;
    int has_numeric = 0;
    int has_other_data = 0;

    while (!is_type(parser, TOK_EOF)) {
        if (is_type(parser, TOK_IDENTIFIER) ||
            is_type(parser, TOK_NUMERIC_LITERAL)) {
            if (word_is(parser, "USING") || word_is(parser, "REDEFINES") ||
                word_is(parser, "COMP-3") || word_is(parser, "COMP") ||
                word_is(parser, "OCCURS") || word_is(parser, "ASCENDING") ||
                word_is(parser, "DESCENDING") || word_is(parser, "LINE") ||
                word_is(parser, "COLUMN")) {
                break;
            }
            const unsigned char *text =
                (const unsigned char *)parser->current.lexeme;
            while (text != NULL && *text != '\0') {
                int symbol = toupper(*text);
                has_alpha |= symbol == 'A';
                has_numeric |= symbol == '9';
                has_other_data |= symbol == 'X' || symbol == 'Z';
                append_picture_char(*text, &symbols, &data_symbols,
                                    &seen_sign, &seen_decimal,
                                    &digits_before_decimal,
                                    &digits_after_decimal, &invalid);
                text++;
            }
            advance(parser);

            if (accept_type(parser, TOK_LPAREN)) {
                int repetitions;
                if (!parse_unsigned_integer(parser, &repetitions) ||
                    !expect_type(parser, TOK_RPAREN, "\")\"")) {
                    return 0;
                }
            }
        } else if (is_type(parser, TOK_MINUS) ||
                   is_type(parser, TOK_PLUS) ||
                   is_type(parser, TOK_SLASH) ||
                   is_type(parser, TOK_ASTERISK) ||
                   is_type(parser, TOK_COMMA)) {
            int symbol = parser->current.type == TOK_MINUS ? '-' :
                         parser->current.type == TOK_PLUS ? '+' :
                         parser->current.type == TOK_SLASH ? '/' :
                         parser->current.type == TOK_ASTERISK ? '*' : ',';
            append_picture_char(symbol, &symbols, &data_symbols, &seen_sign,
                                &seen_decimal, &digits_before_decimal,
                                &digits_after_decimal, &invalid);
            advance(parser);
        } else if (is_type(parser, TOK_PERIOD) &&
                   (parser->next.type == TOK_NUMERIC_LITERAL ||
                    parser->next.type == TOK_IDENTIFIER) &&
                   parser->next.line == parser->current.line &&
                   parser->next.column == parser->current.column + 1) {
            symbols++;
            advance(parser);
        } else {
            break;
        }
    }

    if (symbols == 0 || data_symbols == 0 ||
        (seen_decimal && digits_after_decimal == 0) ||
        invalid) {
        report(parser, "cadeia PIC invalida");
        return 0;
    }
    *picture_kind = has_alpha && !has_numeric && !has_other_data ? 'A' :
                    has_numeric && !has_alpha && !has_other_data ? 'N' : '?';
    return 1;
}

typedef struct {
    int level;
    int has_picture;
    int has_children;
    int has_screen_attributes;
    char name[SEMANTIC_NAME_SIZE];
    char picture_kind;
    int line;
    int column;
} DataEntry;

static int finish_data_entry(Parser *parser, const DataEntry *entry)
{
    if (entry->has_picture && entry->has_children) {
        report(parser, "item de nivel %02d nao pode ter PIC e subcampos",
               entry->level);
        return 0;
    }
    if (!entry->has_picture && !entry->has_children &&
        !entry->has_screen_attributes) {
        report(parser, "item elementar de nivel %02d exige PIC",
               entry->level);
        return 0;
    }
    if (entry->level == 77 && entry->has_children) {
        report(parser, "item de nivel 77 nao pode ter subcampos");
        return 0;
    }
    return 1;
}

static int parse_data_entry(Parser *parser, DataEntry *entry, int section)
{
    char level_text[16];
    if (!is_type(parser, TOK_NUMERIC_LITERAL) ||
        parser->current.lexeme == NULL ||
        strlen(parser->current.lexeme) >= sizeof(level_text)) {
        report(parser, "esperado numero de nivel");
        return 0;
    }
    memcpy(level_text, parser->current.lexeme,
           strlen(parser->current.lexeme) + 1);

    int level;
    if (!parse_unsigned_integer(parser, &level)) {
        return 0;
    }
    if (strlen(level_text) != 2) {
        report(parser, "numero de nivel deve conter dois digitos");
        return 0;
    }
    if (!((level >= 1 && level <= 49) || level == 77 || level == 88)) {
        report(parser, "nivel de dados invalido: %d (use 01-49, 77 ou 88)",
               level);
        return 0;
    }
    if (level == 1 && strcmp(level_text, "01") != 0) {
        report(parser, "nivel raiz deve ser escrito como 01");
        return 0;
    }
    if (level == 77 && strcmp(level_text, "77") != 0) {
        report(parser, "nivel independente deve ser 77");
        return 0;
    }
    if (level == 88 && strcmp(level_text, "88") != 0) {
        report(parser, "nivel de condicao deve ser 88");
        return 0;
    }
    entry->level = level;
    entry->has_picture = 0;
    entry->has_children = 0;
    entry->has_screen_attributes = 0;
    entry->name[0] = '\0';
    entry->picture_kind = '?';
    entry->line = parser->current.line;
    entry->column = parser->current.column;

    int position;
    if (section == 4 && accept_word(parser, "BLANK")) {
        if (!expect_word(parser, "SCREEN")) {
            return 0;
        }
        entry->has_screen_attributes = 1;
    } else if (section == 4 && accept_word(parser, "LINE")) {
        if (!parse_unsigned_integer(parser, &position)) {
            return 0;
        }
        if (accept_word(parser, "COLUMN") &&
            !parse_unsigned_integer(parser, &position)) {
            return 0;
        }
        entry->has_screen_attributes = 1;
    } else {
        entry->line = parser->current.line;
        entry->column = parser->current.column;
        copy_name(entry->name, parser->current.lexeme);
        if (!parse_name(parser)) {
            return 0;
        }
        if (semantic_names_equal(entry->name, "FILLER")) {
            entry->name[0] = '\0';
        }
    }

    int has_value = 0;
    int has_occurs = 0;
    while (!is_type(parser, TOK_PERIOD) && !is_type(parser, TOK_EOF)) {
        if (accept_type(parser, TOK_PIC) || accept_word(parser, "PICTURE")) {
            if (entry->has_picture) {
                report(parser, "PIC duplicado na declaracao");
                return 0;
            }
            accept_word(parser, "IS");
            if (!parse_picture(parser, &entry->picture_kind)) {
                return 0;
            }
            entry->has_picture = 1;
        } else if (accept_type(parser, TOK_VALUE) ||
                   accept_type(parser, TOK_VALUES)) {
            accept_word(parser, "IS");
            if (has_value ||
                (!is_type(parser, TOK_NUMERIC_LITERAL) &&
                 !is_type(parser, TOK_ALPHANUMERIC_LITERAL) &&
                 !is_type(parser, TOK_ZERO) &&
                 !is_type(parser, TOK_ZEROS) &&
                 !is_type(parser, TOK_SPACES) &&
                 !word_is(parser, "ALL") &&
                 !word_is(parser, "SPACE") &&
                 !is_type(parser, TOK_LOW_VALUES))) {
                report(parser, "literal VALUE invalido ou clausula duplicada");
                return 0;
            }
            has_value = 1;
            if (section == 4) {
                entry->has_screen_attributes = 1;
            }
            if (accept_word(parser, "SPACE")) {
                continue;
            }
            if (accept_word(parser, "ALL")) {
                if (!is_type(parser, TOK_ALPHANUMERIC_LITERAL)) {
                    report(parser, "esperado literal apos VALUE ALL");
                    return 0;
                }
                advance(parser);
                continue;
            }
            if (is_type(parser, TOK_NUMERIC_LITERAL)) {
                advance(parser);
                if (parser->decimal_point_is_comma &&
                    accept_type(parser, TOK_COMMA)) {
                    if (!is_type(parser, TOK_NUMERIC_LITERAL)) {
                        report(parser, "esperados digitos apos virgula decimal");
                        return 0;
                    }
                    advance(parser);
                }
                continue;
            }
            advance(parser);
        } else if (accept_type(parser, TOK_OCCURS)) {
            int occurrences;
            if (has_occurs ||
                !parse_unsigned_integer(parser, &occurrences) ||
                !expect_type(parser, TOK_TIMES, "TIMES")) {
                return 0;
            }
            has_occurs = 1;
            if (accept_word(parser, "ASCENDING") ||
                accept_word(parser, "DESCENDING")) {
                if (!expect_word(parser, "KEY")) {
                    return 0;
                }
                accept_word(parser, "IS");
                do {
                    if (!parse_name(parser)) {
                        return 0;
                    }
                } while (accept_type(parser, TOK_COMMA));
            }
            if (accept_type(parser, TOK_INDEXED)) {
                if (!expect_type(parser, TOK_BY, "BY") ||
                    !parse_name(parser)) {
                    return 0;
                }
            }
        } else if (accept_word(parser, "REDEFINES")) {
            if (!parse_name(parser)) {
                return 0;
            }
        } else if (accept_word(parser, "COMP")) {
            continue;
        } else if (accept_word(parser, "COMP-3")) {
            continue;
        } else if (section == 4 && accept_word(parser, "SCREEN")) {
            entry->has_screen_attributes = 1;
        } else if (section == 4 && accept_word(parser, "LINE")) {
            if (!parse_unsigned_integer(parser, &position)) {
                return 0;
            }
            if (accept_word(parser, "COLUMN") &&
                !parse_unsigned_integer(parser, &position)) {
                return 0;
            }
            entry->has_screen_attributes = 1;
        } else if (section == 4 && accept_word(parser, "COLUMN")) {
            if (!parse_unsigned_integer(parser, &position)) {
                return 0;
            }
            entry->has_screen_attributes = 1;
        } else if (section == 4 && accept_word(parser, "USING")) {
            if (!parse_name(parser)) {
                return 0;
            }
            entry->has_screen_attributes = 1;
        } else {
            report(parser, "clausula inesperada em declaracao de nivel %02d: %s \"%s\"",
                   level, token_type_to_string(parser->current.type),
                   parser->current.lexeme != NULL ? parser->current.lexeme : "");
            return 0;
        }
    }

    if (!expect_type(parser, TOK_PERIOD, "\".\"")) {
        return 0;
    }

    if (level == 88) {
        if (!has_value) {
            report(parser, "item de nivel 88 exige VALUE ou VALUES");
            return 0;
        }
        return 1;
    }
    if (level == 77 && !entry->has_picture) {
        report(parser, "item de nivel 77 exige PIC");
        return 0;
    }
    if (has_value && !entry->has_picture && level != 1 &&
        !(section == 4 && entry->has_screen_attributes)) {
        report(parser, "clausula VALUE exige item elementar");
        return 0;
    }
    return 1;
}

static int is_data_section(const Parser *parser)
{
    return is_type(parser, TOK_FILE) ||
           is_type(parser, TOK_WORKING_STORAGE) ||
           is_type(parser, TOK_LINKAGE) ||
           word_is(parser, "SCREEN");
}

static int parse_file_description(Parser *parser)
{
    int is_fd = accept_type(parser, TOK_FD);
    if (!is_fd && !accept_word(parser, "SD")) {
        report(parser, "esperado FD ou SD");
        return 0;
    }
    if (!is_name(parser)) {
        report(parser, "esperado nome apos FD ou SD");
        return 0;
    }
    copy_name(parser->current_fd_name, is_fd ? parser->current.lexeme : "");
    if (is_fd) {
        FileSymbol *file = find_file_symbol(parser, parser->current_fd_name, 1);
        if (file == NULL) {
            report(parser, "memoria insuficiente ao registrar FD");
            return 0;
        }
        file->has_fd = 1;
    }
    if (!parse_name(parser)) {
        return 0;
    }

    if (accept_type(parser, TOK_PERIOD)) {
        return 1;
    }

    int block_clause_seen = 0;
    int record_clause_seen = 0;
    while (!is_type(parser, TOK_EOF) && !is_type(parser, TOK_PERIOD)) {
        if (accept_word(parser, "BLOCK")) {
            int count;
            if (block_clause_seen ||
                !expect_word(parser, "CONTAINS") ||
                !parse_unsigned_integer(parser, &count) ||
                !expect_type(parser, TOK_RECORDS, "RECORDS")) {
                return 0;
            }
            block_clause_seen = 1;
        } else if (accept_type(parser, TOK_RECORD)) {
            int count;
            if (record_clause_seen ||
                !expect_word(parser, "CONTAINS") ||
                !parse_unsigned_integer(parser, &count) ||
                !expect_word(parser, "CHARACTERS")) {
                return 0;
            }
            record_clause_seen = 1;
        } else if (accept_type(parser, TOK_DATA)) {
            if (!expect_type(parser, TOK_RECORD, "RECORD")) {
                return 0;
            }
            accept_word(parser, "IS");
            if (!parse_name(parser)) {
                return 0;
            }
        } else {
            report(parser, "clausula inesperada em FD: %s \"%s\"",
                   token_type_to_string(parser->current.type),
                   parser->current.lexeme != NULL ? parser->current.lexeme : "");
            return 0;
        }
    }
    return expect_type(parser, TOK_PERIOD, "\".\"");
}

static int parse_data_section_header(Parser *parser, int *section)
{
    if (accept_type(parser, TOK_FILE)) {
        *section = 1;
    } else if (accept_type(parser, TOK_WORKING_STORAGE)) {
        *section = 2;
    } else if (accept_type(parser, TOK_LINKAGE)) {
        *section = 3;
    } else if (accept_word(parser, "SCREEN")) {
        *section = 4;
    } else {
        return 0;
    }

    return expect_type(parser, TOK_SECTION, "SECTION") &&
           expect_type(parser, TOK_PERIOD, "\".\"");
}

static int finish_data_stack(Parser *parser, DataEntry *entries, int *depth)
{
    while (*depth > 0) {
        if (!finish_data_entry(parser, &entries[*depth - 1])) {
            return 0;
        }
        (*depth)--;
    }
    return 1;
}

static int add_data_symbol(Parser *parser, const DataEntry *entry,
                          const DataEntry *parents, int depth, int section)
{
    if (entry->name[0] == '\0') {
        return 1;
    }
    if (!reserve_array((void **)&parser->data_symbols,
                       &parser->data_symbol_capacity,
                       parser->data_symbol_count,
                       sizeof(*parser->data_symbols))) {
        report_semantic(parser, entry->line, entry->column,
                        "memoria insuficiente ao registrar declaracao");
        return 0;
    }

    DataSymbol *symbol =
        &parser->data_symbols[parser->data_symbol_count++];
    memset(symbol, 0, sizeof(*symbol));
    copy_name(symbol->name, entry->name);
    symbol->picture_kind = entry->picture_kind;
    symbol->level = entry->level;
    symbol->section = section;
    symbol->line = entry->line;
    symbol->column = entry->column;
    for (int i = depth - 1; i >= 0; i--) {
        if (parents[i].name[0] != '\0') {
            size_t used = strlen(symbol->parent_path);
            if (used != 0 && used + 1 < sizeof(symbol->parent_path)) {
                symbol->parent_path[used++] = '/';
                symbol->parent_path[used] = '\0';
            }
            if (used < sizeof(symbol->parent_path)) {
                strncat(symbol->parent_path, parents[i].name,
                        sizeof(symbol->parent_path) - used - 1);
            }
        }
    }
    if (section == 1 && entry->level == 1) {
        copy_name(symbol->fd_owner, parser->current_fd_name);
    }
    return 1;
}

static int parse_data(Parser *parser)
{
    if (!parse_division_header(parser, TOK_DATA)) {
        return 0;
    }

    DataEntry entries[50];
    int depth = 0;
    int section = 0;
    int previous_entry = 0;

    while (!is_type(parser, TOK_EOF) && !is_type(parser, TOK_PROCEDURE)) {
        if (is_data_section(parser)) {
            if (!finish_data_stack(parser, entries, &depth) ||
                !parse_data_section_header(parser, &section)) {
                return 0;
            }
            if (section != 1) {
                parser->current_fd_name[0] = '\0';
            }
            previous_entry = 0;
            continue;
        }

        if (is_type(parser, TOK_FD) || word_is(parser, "SD")) {
            if (!finish_data_stack(parser, entries, &depth) || section != 1 ||
                !parse_file_description(parser)) {
                if (section != 1) {
                    report(parser, "FD e SD so sao permitidos em FILE SECTION");
                }
                return 0;
            }
            previous_entry = 0;
            continue;
        }

        if (word_is(parser, "EXEC")) {
            if (!parse_exec_block(parser, 0)) {
                return 0;
            }
            accept_type(parser, TOK_PERIOD);
            continue;
        }

        if (accept_word(parser, "COPY")) {
            if (!parse_name(parser) ||
                !expect_type(parser, TOK_PERIOD, "\".\"")) {
                return 0;
            }
            continue;
        }

        if (is_type(parser, TOK_NUMERIC_LITERAL)) {
            DataEntry entry;
            if (!parse_data_entry(parser, &entry, section)) {
                return 0;
            }

            if (entry.level == 88) {
                if (!previous_entry || depth == 0 ||
                    !entries[depth - 1].has_picture) {
                    report(parser, "item de nivel 88 deve seguir um item de dados");
                    return 0;
                }
                continue;
            }

            while (depth > 0 &&
                   entries[depth - 1].level >= entry.level) {
                if (!finish_data_entry(parser, &entries[depth - 1])) {
                    return 0;
                }
                depth--;
            }

            if (entry.level >= 2 && entry.level <= 49) {
                if (depth == 0 || entries[depth - 1].level == 77) {
                    report(parser, "nivel %02d exige um item de grupo anterior",
                           entry.level);
                    return 0;
                }
                if (entries[depth - 1].has_picture) {
                    report(parser, "item de nivel %02d nao pode conter subcampos",
                           entries[depth - 1].level);
                    return 0;
                }
                entries[depth - 1].has_children = 1;
            }
            if (!add_data_symbol(parser, &entry, entries, depth, section)) {
                return 0;
            }
            if (depth == (int)(sizeof(entries) / sizeof(entries[0]))) {
                report(parser, "hierarquia de dados excede o limite suportado");
                return 0;
            }
            entries[depth++] = entry;
            previous_entry = 1;
            continue;
        }

        report(parser, "declaracao de dados inesperada %s \"%s\"",
               token_type_to_string(parser->current.type),
               parser->current.lexeme != NULL ? parser->current.lexeme : "");
        return 0;
    }
    return finish_data_stack(parser, entries, &depth);
}

static int parse_procedure(Parser *parser)
{
    if (!expect_type(parser, TOK_PROCEDURE, "PROCEDURE") ||
        !expect_type(parser, TOK_DIVISION, "DIVISION")) {
        return 0;
    }

    if (accept_word(parser, "USING")) {
        do {
            if (accept_type(parser, TOK_BY) &&
                !accept_word(parser, "REFERENCE") &&
                !accept_word(parser, "CONTENT") &&
                !accept_word(parser, "VALUE")) {
                report(parser, "esperado REFERENCE, CONTENT ou VALUE apos BY");
                return 0;
            }
            if (!parse_data_reference(parser)) {
                return 0;
            }
        } while (accept_type(parser, TOK_COMMA));
    }

    if (!expect_type(parser, TOK_PERIOD, "\".\"")) {
        return 0;
    }

    while (!is_type(parser, TOK_EOF) && !is_type(parser, TOK_END_PROGRAM) &&
           !(is_type(parser, TOK_END) &&
             parser->next.type == TOK_PROGRAM)) {
        if (is_type(parser, TOK_PERIOD)) {
            report(parser, "frase vazia em PROCEDURE DIVISION");
            return 0;
        }
        if (is_section_header(parser)) {
            char name[SEMANTIC_NAME_SIZE];
            int line = parser->current.line;
            int column = parser->current.column;
            copy_name(name, parser->current.lexeme);
            if (!add_named_reference(parser, &parser->procedure_labels,
                                     &parser->procedure_label_count,
                                     &parser->procedure_label_capacity,
                                     name, line, column)) {
                return 0;
            }
            advance(parser);
            advance(parser);
            if (!expect_type(parser, TOK_PERIOD, "\".\"")) {
                return 0;
            }
            continue;
        }
        if (is_paragraph_header(parser)) {
            char name[SEMANTIC_NAME_SIZE];
            int line = parser->current.line;
            int column = parser->current.column;
            copy_name(name, parser->current.lexeme);
            if (!add_named_reference(parser, &parser->procedure_labels,
                                     &parser->procedure_label_count,
                                     &parser->procedure_label_capacity,
                                     name, line, column)) {
                return 0;
            }
            advance(parser);
            if (!expect_type(parser, TOK_PERIOD, "\".\"")) {
                return 0;
            }
            continue;
        }
        if (!parse_statements(parser, 0, 0, 0, 0)) {
            return 0;
        }
        if (!expect_type(parser, TOK_PERIOD, "ponto final para encerrar a frase")) {
            return 0;
        }
    }
    return 1;
}

static int file_has_select_and_fd(Parser *parser, const char *name)
{
    FileSymbol *file = find_file_symbol(parser, name, 0);
    return file != NULL && file->selected && file->has_fd;
}

static void check_semantics(Parser *parser)
{
    for (size_t i = 0; i < parser->data_symbol_count; i++) {
        const DataSymbol *symbol = &parser->data_symbols[i];
        for (size_t j = 0; j < i; j++) {
            const DataSymbol *previous = &parser->data_symbols[j];
            if (semantic_names_equal(symbol->name, previous->name) &&
                semantic_names_equal(symbol->parent_path,
                                     previous->parent_path)) {
                report_semantic(parser, symbol->line, symbol->column,
                                "identificador '%s' duplicado no mesmo escopo",
                                symbol->name);
                break;
            }
        }
    }

    for (size_t i = 0; i < parser->procedure_target_count; i++) {
        const NamedReference *target = &parser->procedure_targets[i];
        int found = 0;
        for (size_t j = 0; j < parser->procedure_label_count; j++) {
            if (semantic_names_equal(target->name,
                                     parser->procedure_labels[j].name)) {
                found = 1;
                break;
            }
        }
        if (!found) {
            report_semantic(parser, target->line, target->column,
                            "paragrafo ou secao '%s' nao declarado",
                            target->name);
        }
    }

    for (size_t i = 0; i < parser->file_use_count; i++) {
        const FileUse *use = &parser->file_uses[i];
        int declared = file_has_select_and_fd(parser, use->name);
        if (!declared && use->is_write) {
            for (size_t j = 0; j < parser->data_symbol_count; j++) {
                const DataSymbol *record = &parser->data_symbols[j];
                if (record->section == 1 && record->level == 1 &&
                    semantic_names_equal(record->name, use->name) &&
                    record->fd_owner[0] != '\0' &&
                    file_has_select_and_fd(parser, record->fd_owner)) {
                    declared = 1;
                    break;
                }
            }
        }
        if (!declared) {
            report_semantic(parser, use->line, use->column,
                            "arquivo '%s' exige declaracao SELECT em FILE-CONTROL e descritor FD",
                            use->name);
        }
    }
}

int parser_parse(FILE *source, FILE *diagnostics)
{
    Parser parser;
    lexer_init(&parser.lexer, source);
    parser.current = lexer_next_token(&parser.lexer);
    parser.next = lexer_next_token(&parser.lexer);
    parser.diagnostics = diagnostics;
    parser.errors = 0;
    parser.decimal_point_is_comma = 0;
    parser.data_symbols = NULL;
    parser.data_symbol_count = 0;
    parser.data_symbol_capacity = 0;
    parser.file_symbols = NULL;
    parser.file_symbol_count = 0;
    parser.file_symbol_capacity = 0;
    parser.file_uses = NULL;
    parser.file_use_count = 0;
    parser.file_use_capacity = 0;
    parser.procedure_targets = NULL;
    parser.procedure_target_count = 0;
    parser.procedure_target_capacity = 0;
    parser.procedure_labels = NULL;
    parser.procedure_label_count = 0;
    parser.procedure_label_capacity = 0;
    parser.current_fd_name[0] = '\0';

    if (!parse_identification(&parser)) {
        goto done;
    }
    if (is_type(&parser, TOK_ENVIRONMENT) && !parse_environment(&parser)) {
        goto done;
    }
    if (is_type(&parser, TOK_DATA) && !parse_data(&parser)) {
        goto done;
    }
    if (!is_type(&parser, TOK_PROCEDURE) || !parse_procedure(&parser)) {
        if (parser.errors == 0) {
            report(&parser, "esperado PROCEDURE DIVISION");
        }
        goto done;
    }

    int has_end_program = accept_type(&parser, TOK_END_PROGRAM);
    if (!has_end_program && accept_type(&parser, TOK_END)) {
        if (!expect_type(&parser, TOK_PROGRAM, "PROGRAM apos END")) {
            goto done;
        }
        has_end_program = 1;
    }
    if (has_end_program) {
        if (!parse_name(&parser) ||
            !expect_type(&parser, TOK_PERIOD, "\".\"")) {
            goto done;
        }
    }
    if (!is_type(&parser, TOK_EOF)) {
        report(&parser, "conteudo inesperado apos o fim do programa");
    }
    if (is_type(&parser, TOK_EOF)) {
        check_semantics(&parser);
    }

done:
    token_free(&parser.current);
    token_free(&parser.next);
    free(parser.data_symbols);
    free(parser.file_symbols);
    free(parser.file_uses);
    free(parser.procedure_targets);
    free(parser.procedure_labels);
    return parser.errors == 0;
}
