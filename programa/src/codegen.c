#include "codegen.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "lexer.h"

#define CG_TEXT_SIZE 4096
#define CG_NAME_SIZE 128
typedef struct {
    char name[CG_NAME_SIZE];
    int token_index;
    int section;
    int boundary;
} CGLabel;

typedef struct {
    char name[CG_NAME_SIZE];
    char path[CG_TEXT_SIZE];
    char record[CG_NAME_SIZE];
    size_t record_length;
    int has_fd;
} CGFile;

typedef struct {
    int file_index;
    char name[CG_NAME_SIZE];
    size_t offset;
    size_t length;
} CGRecordField;

typedef struct {
    char group[CG_NAME_SIZE];
    char field[CG_NAME_SIZE];
    char initial_value[CG_TEXT_SIZE];
    size_t offset;
    size_t length;
    int filler;
} CGGroupField;

typedef struct {
    char key[CG_TEXT_SIZE];
    char initial_value[CG_TEXT_SIZE];
    int numeric;
} CGVariable;

typedef struct {
    Token *tokens;
    size_t token_count;
    size_t token_capacity;
    size_t position;
    CGLabel *labels;
    size_t label_count;
    size_t label_capacity;
    CGFile *files;
    size_t file_count;
    size_t file_capacity;
    CGVariable *variables;
    size_t variable_count;
    size_t variable_capacity;
    CGRecordField *record_fields;
    size_t record_field_count;
    size_t record_field_capacity;
    CGGroupField *group_fields;
    size_t group_field_count;
    size_t group_field_capacity;
    FILE *output;
    FILE *diagnostics;
    int errors;
    int warnings;
    int indent;
    int return_site_count;
    int read_site_count;
    int decimal_point_is_comma;
} Codegen;

typedef struct {
    char text[CG_TEXT_SIZE];
    int is_string;
} CGExpression;

static int cg_words_equal(const char *left, const char *right)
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

static void cg_error(Codegen *codegen, const Token *token, const char *format, ...)
{
    va_list arguments;
    fprintf(codegen->diagnostics, "Erro E de geracao na linha %d, coluna %d: ",
            token != NULL ? token->line : 0,
            token != NULL ? token->column : 0);
    va_start(arguments, format);
    vfprintf(codegen->diagnostics, format, arguments);
    va_end(arguments);
    fputc('\n', codegen->diagnostics);
    codegen->errors++;
}

static void cg_warning(Codegen *codegen, const Token *token, const char *format, ...)
{
    va_list arguments;
    fprintf(codegen->diagnostics,
            "Aviso W de geracao na linha %d, coluna %d: ",
            token != NULL ? token->line : 0,
            token != NULL ? token->column : 0);
    va_start(arguments, format);
    vfprintf(codegen->diagnostics, format, arguments);
    va_end(arguments);
    fputc('\n', codegen->diagnostics);
    codegen->warnings++;
}

static int cg_reserve(void **items, size_t *capacity, size_t count, size_t item_size)
{
    if (count < *capacity) {
        return 1;
    }
    size_t next = *capacity == 0 ? 16 : *capacity * 2;
    if (next < *capacity || next > (size_t)-1 / item_size) {
        return 0;
    }
    void *resized = realloc(*items, next * item_size);
    if (resized == NULL) {
        return 0;
    }
    *items = resized;
    *capacity = next;
    return 1;
}

static const Token *cg_token(const Codegen *codegen)
{
    if (codegen->position >= codegen->token_count) {
        return &codegen->tokens[codegen->token_count - 1];
    }
    return &codegen->tokens[codegen->position];
}

static const Token *cg_lookahead(const Codegen *codegen)
{
    size_t index = codegen->position + 1;
    if (index >= codegen->token_count) {
        index = codegen->token_count - 1;
    }
    return &codegen->tokens[index];
}

static void cg_advance(Codegen *codegen)
{
    if (codegen->position + 1 < codegen->token_count) {
        codegen->position++;
    }
}

static int cg_is_type(const Codegen *codegen, TokenType type)
{
    return cg_token(codegen)->type == type;
}

static int cg_is_word(const Codegen *codegen, const char *word)
{
    return cg_words_equal(cg_token(codegen)->lexeme, word);
}

static int cg_accept_type(Codegen *codegen, TokenType type)
{
    if (!cg_is_type(codegen, type)) {
        return 0;
    }
    cg_advance(codegen);
    return 1;
}

static int cg_accept_word(Codegen *codegen, const char *word)
{
    if (!cg_is_word(codegen, word)) {
        return 0;
    }
    cg_advance(codegen);
    return 1;
}

static int cg_is_name(const Codegen *codegen)
{
    return cg_is_type(codegen, TOK_IDENTIFIER) ||
           cg_is_type(codegen, TOK_KEYWORD) ||
           cg_is_type(codegen, TOK_UPPER_CASE);
}

static int cg_emit(Codegen *codegen, const char *format, ...)
{
    va_list arguments;
    for (int i = 0; i < codegen->indent; i++) {
        if (fputs("    ", codegen->output) == EOF) {
            return 0;
        }
    }
    va_start(arguments, format);
    int result = vfprintf(codegen->output, format, arguments);
    va_end(arguments);
    return result >= 0 && fputc('\n', codegen->output) != EOF;
}

static void cg_copy_text(char *destination, size_t size, const char *source)
{
    if (size == 0) {
        return;
    }
    snprintf(destination, size, "%s", source != NULL ? source : "");
}

static int cg_format_text(char *destination, size_t size, const char *format, ...)
{
    if (size == 0) {
        return 0;
    }

    va_list arguments;
    va_start(arguments, format);

    int length = vsnprintf(destination, size, format, arguments);

    va_end(arguments);

    return length >= 0 && (size_t)length < size;
}

static void cg_uppercase(char *text)
{
    for (unsigned char *cursor = (unsigned char *)text;
         *cursor != '\0'; cursor++) {
        *cursor = (unsigned char)toupper(*cursor);
    }
}

static int cg_add_label(Codegen *codegen, const Token *token, int index, int is_section)
{
    if (!cg_reserve((void **)&codegen->labels, &codegen->label_capacity,
                    codegen->label_count, sizeof(*codegen->labels))) {
        cg_error(codegen, token, "memoria insuficiente para rotulos");
        return 0;
    }
    CGLabel *label = &codegen->labels[codegen->label_count];
    cg_copy_text(label->name, sizeof(label->name), token->lexeme);
    cg_uppercase(label->name);
    label->token_index = index;
    label->section = is_section;
    label->boundary = (int)codegen->label_count + 1;
    codegen->label_count++;
    return 1;
}

static int cg_add_file(Codegen *codegen, const char *name, const char *path)
{
    for (size_t i = 0; i < codegen->file_count; i++) {
        if (cg_words_equal(codegen->files[i].name, name)) {
            if (path != NULL && path[0] != '\0') {
                cg_copy_text(codegen->files[i].path,
                             sizeof(codegen->files[i].path), path);
            }
            return (int)i;
        }
    }
    if (!cg_reserve((void **)&codegen->files, &codegen->file_capacity,
                    codegen->file_count, sizeof(*codegen->files))) {
        return -1;
    }
    CGFile *file = &codegen->files[codegen->file_count];
    memset(file, 0, sizeof(*file));
    cg_copy_text(file->name, sizeof(file->name), name);
    cg_uppercase(file->name);
    cg_copy_text(file->path, sizeof(file->path),
                 path != NULL && path[0] != '\0' ? path : name);
    return (int)codegen->file_count++;
}

static int cg_file_index(const Codegen *codegen, const char *name)
{
    for (size_t i = 0; i < codegen->file_count; i++) {
        if (cg_words_equal(codegen->files[i].name, name) ||
            cg_words_equal(codegen->files[i].record, name)) {
            return (int)i;
        }
    }
    return -1;
}

static int cg_add_variable(Codegen *codegen, const char *key, const char *initial_value, int numeric)
{
    if (!cg_reserve((void **)&codegen->variables,
                    &codegen->variable_capacity,
                    codegen->variable_count, sizeof(*codegen->variables))) {
        return 0;
    }
    CGVariable *variable = &codegen->variables[codegen->variable_count++];
    cg_copy_text(variable->key, sizeof(variable->key), key);
    cg_uppercase(variable->key);
    cg_copy_text(variable->initial_value, sizeof(variable->initial_value),
                 initial_value);
    variable->numeric = numeric;
    return 1;
}

static int cg_add_record_field(Codegen *codegen, int file_index, const char *name, size_t length)
{
    CGFile *file = &codegen->files[file_index];
    if (length == 0 || length >= CG_TEXT_SIZE ||
        file->record_length > CG_TEXT_SIZE - 1 - length ||
        !cg_reserve((void **)&codegen->record_fields,
                    &codegen->record_field_capacity,
                    codegen->record_field_count,
                    sizeof(*codegen->record_fields))) {
        return 0;
    }

    CGRecordField *field =
        &codegen->record_fields[codegen->record_field_count++];
    field->file_index = file_index;
    cg_copy_text(field->name, sizeof(field->name), name);
    field->offset = file->record_length;
    field->length = length;
    file->record_length += length;
    return 1;
}

static int cg_add_group_field(Codegen *codegen, const char *group, const char *field, size_t offset, size_t length, int filler, const char *initial_value)
{
    if (length == 0 || offset > CG_TEXT_SIZE - 1 - length ||
        !cg_reserve((void **)&codegen->group_fields,
                    &codegen->group_field_capacity,
                    codegen->group_field_count,
                    sizeof(*codegen->group_fields))) {
        return 0;
    }

    CGGroupField *group_field =
        &codegen->group_fields[codegen->group_field_count++];
    cg_copy_text(group_field->group, sizeof(group_field->group), group);
    cg_uppercase(group_field->group);
    cg_copy_text(group_field->field, sizeof(group_field->field), field);
    cg_uppercase(group_field->field);
    cg_copy_text(group_field->initial_value,
                 sizeof(group_field->initial_value), initial_value);
    group_field->offset = offset;
    group_field->length = length;
    group_field->filler = filler;
    return 1;
}

static int cg_load_tokens(Codegen *codegen, FILE *source)
{
    Lexer lexer;
    lexer_init(&lexer, source);
    for (;;) {
        Token token = lexer_next_token(&lexer);
        if (!cg_reserve((void **)&codegen->tokens, &codegen->token_capacity,
                        codegen->token_count, sizeof(*codegen->tokens))) {
            token_free(&token);
            cg_error(codegen, NULL, "memoria insuficiente para tokens");
            return 0;
        }
        codegen->tokens[codegen->token_count++] = token;
        if (token.type == TOK_EOF) {
            for (size_t i = 0; i + 2 < codegen->token_count; i++) {
                if (cg_words_equal(codegen->tokens[i].lexeme,
                                   "DECIMAL-POINT") &&
                    cg_words_equal(codegen->tokens[i + 1].lexeme, "IS") &&
                    cg_words_equal(codegen->tokens[i + 2].lexeme, "COMMA")) {
                    codegen->decimal_point_is_comma = 1;
                    break;
                }
            }
            return 1;
        }
    }
}

static int cg_find_procedure_start(Codegen *codegen, size_t *start)
{
    for (size_t i = 0; i + 1 < codegen->token_count; i++) {
        if (codegen->tokens[i].type == TOK_PROCEDURE &&
            codegen->tokens[i + 1].type == TOK_DIVISION) {
            size_t cursor = i + 2;
            while (cursor < codegen->token_count &&
                   codegen->tokens[cursor].type != TOK_PERIOD) {
                cursor++;
            }
            if (cursor >= codegen->token_count) {
                return 0;
            }
            *start = cursor + 1;
            return 1;
        }
    }
    return 0;
}

static int cg_is_level(const Token *token)
{
    if (token->type != TOK_NUMERIC_LITERAL || token->lexeme == NULL ||
        strlen(token->lexeme) != 2 || token->line == 0 ||
        token->column > 16) {
        return 0;
    }
    int level = (token->lexeme[0] - '0') * 10 + token->lexeme[1] - '0';
    return (level >= 1 && level <= 49) || level == 77 || level == 88;
}

static int cg_picture_has_numeric(const Token *tokens, size_t start, size_t end)
{
    for (size_t i = start; i < end; i++) {
        if (tokens[i].type == TOK_PIC ||
            cg_words_equal(tokens[i].lexeme, "PICTURE")) {
            for (size_t j = i + 1; j < end; j++) {
                if (tokens[j].type == TOK_PERIOD &&
                    (j + 1 >= end || tokens[j + 1].line != tokens[j].line ||
                     tokens[j + 1].column != tokens[j].column + 1)) {
                    break;
                }
                if (tokens[j].lexeme != NULL &&
                    strchr(tokens[j].lexeme, '9') != NULL) {
                    return 1;
                }
            }
            break;
        }
    }
    return 0;
}

static size_t cg_picture_storage(const Token *tokens, size_t start, size_t end)
{
    for (size_t i = start; i < end; i++) {
        if (tokens[i].type != TOK_PIC &&
            !cg_words_equal(tokens[i].lexeme, "PICTURE")) {
            continue;
        }

        size_t width = 0;
        int previous_symbol_stores_byte = 0;
        for (size_t j = i + 1; j < end; j++) {
            if (tokens[j].type == TOK_VALUE ||
                tokens[j].type == TOK_VALUES) {
                break;
            }
            if (tokens[j].type == TOK_LPAREN && j + 1 < end &&
                tokens[j + 1].type == TOK_NUMERIC_LITERAL) {
                unsigned long repetitions =
                    strtoul(tokens[j + 1].lexeme, NULL, 10);
                if (previous_symbol_stores_byte && repetitions > 0 &&
                    repetitions - 1 <= CG_TEXT_SIZE - 1 - width) {
                    width += (size_t)repetitions - 1;
                }
                j++;
                if (j + 1 < end && tokens[j + 1].type == TOK_RPAREN) {
                    j++;
                }
                continue;
            }
            const char *lexeme = tokens[j].lexeme;
            if (lexeme == NULL) {
                continue;
            }
            for (const unsigned char *cursor =
                     (const unsigned char *)lexeme;
                 *cursor != '\0'; cursor++) {
                int stores_byte = strchr("XA9Z*B0/", toupper(*cursor)) != NULL;
                if (stores_byte && width < CG_TEXT_SIZE - 1) {
                    width++;
                }
                if (stores_byte || toupper(*cursor) == 'S' ||
                    toupper(*cursor) == 'V') {
                    previous_symbol_stores_byte = stores_byte;
                }
            }
        }
        return width;
    }
    return 0;
}

static int cg_is_sentence_period(const Token *tokens, size_t index, size_t end)
{
    if (tokens[index].type != TOK_PERIOD) {
        return 0;
    }
    return index + 1 >= end || tokens[index + 1].line != tokens[index].line ||
           tokens[index + 1].column != tokens[index].column + 1;
}

static void cg_scan_declarations(Codegen *codegen, size_t procedure_start)
{
    struct {
        int level;
        char name[CG_NAME_SIZE];
        size_t storage;
    } parents[50];
    int depth = 0;
    char current_fd[CG_NAME_SIZE] = "";

    for (size_t i = 0; i < procedure_start; i++) {
        const Token *token = &codegen->tokens[i];
        if (token->type == TOK_SELECT && i + 1 < procedure_start &&
            (codegen->tokens[i + 1].type == TOK_IDENTIFIER ||
             codegen->tokens[i + 1].type == TOK_KEYWORD)) {
            const char *name = codegen->tokens[i + 1].lexeme;
            const char *path = name;
            for (size_t j = i + 2; j < procedure_start &&
                 codegen->tokens[j].type != TOK_PERIOD; j++) {
                if (codegen->tokens[j].type == TOK_ALPHANUMERIC_LITERAL) {
                    path = codegen->tokens[j].lexeme;
                    break;
                }
            }
            char path_text[CG_TEXT_SIZE];
            cg_copy_text(path_text, sizeof(path_text), path);
            if (path_text[0] == '\'' || path_text[0] == '"') {
                size_t length = strlen(path_text);
                if (length >= 2) {
                    path_text[length - 1] = '\0';
                    memmove(path_text, path_text + 1, length - 1);
                }
            }
            if (cg_add_file(codegen, name, path_text) < 0) {
                cg_error(codegen, token, "memoria insuficiente para arquivos");
            }
        }
        if (token->type == TOK_FD && i + 1 < procedure_start) {
            cg_copy_text(current_fd, sizeof(current_fd),
                         codegen->tokens[i + 1].lexeme);
            int file_index = cg_add_file(codegen, current_fd, NULL);
            if (file_index >= 0) {
                codegen->files[file_index].has_fd = 1;
            }
        }
        if ((token->type == TOK_WORKING_STORAGE ||
             token->type == TOK_LINKAGE ||
             cg_words_equal(token->lexeme, "SCREEN")) &&
            i + 1 < procedure_start &&
            codegen->tokens[i + 1].type == TOK_SECTION) {
            current_fd[0] = '\0';
        }
        if (!cg_is_level(token) || i + 1 >= procedure_start ||
            codegen->tokens[i + 1].lexeme == NULL) {
            continue;
        }

        int level = (token->lexeme[0] - '0') * 10 + token->lexeme[1] - '0';
        const char *name = codegen->tokens[i + 1].lexeme;
        if (level == 88) {
            continue;
        }
        while (depth > 0 && parents[depth - 1].level >= level) {
            depth--;
        }

        char key[CG_TEXT_SIZE];
        cg_copy_text(key, sizeof(key), name);
        for (int parent = depth - 1; parent >= 0; parent--) {
            if (!cg_words_equal(parents[parent].name, "FILLER")) {
                size_t used = strlen(key);
                if (used + strlen(parents[parent].name) + 5 <
                    sizeof(key)) {
                    strncat(key, " OF ", sizeof(key) - used - 1);
                    strncat(key, parents[parent].name,
                            sizeof(key) - strlen(key) - 1);
                }
            }
        }

        size_t end = i + 2;
        while (end < procedure_start &&
               !cg_is_sentence_period(codegen->tokens, end,
                                      procedure_start)) {
            end++;
        }
        if (end >= procedure_start) {
            end = procedure_start - 1;
        }
        size_t field_length =
            cg_picture_storage(codegen->tokens, i + 2, end);
        size_t group_offsets[50];
        for (int parent = 0; parent < depth; parent++) {
            if (field_length > 0) {
                group_offsets[parent] = parents[parent].storage;
                parents[parent].storage += field_length;
            }
        }
        int numeric = cg_picture_has_numeric(codegen->tokens, i + 2, end);
        char initial[CG_TEXT_SIZE] = "";
        for (size_t j = i + 2; j < end; j++) {
            if (codegen->tokens[j].type == TOK_VALUE ||
                codegen->tokens[j].type == TOK_VALUES) {
                if (j + 1 < end) {
                    const Token *value = &codegen->tokens[j + 1];
                    if (value->type == TOK_ZERO || value->type == TOK_ZEROS) {
                        cg_copy_text(initial, sizeof(initial), "0");
                    } else if (value->type == TOK_SPACES) {
                        cg_copy_text(initial, sizeof(initial), " ");
                    } else if (value->lexeme != NULL) {
                        cg_copy_text(initial, sizeof(initial), value->lexeme);
                        size_t length = strlen(initial);
                        if (length >= 2 &&
                            (initial[0] == '\'' || initial[0] == '"')) {
                            initial[length - 1] = '\0';
                            memmove(initial, initial + 1, length - 1);
                        }
                    }
                }
                break;
            }
        }
        if (initial[0] == '\0' && numeric) {
            cg_copy_text(initial, sizeof(initial), "0");
        }
        for (int parent = 0; parent < depth; parent++) {
            if (field_length > 0 &&
                !cg_add_group_field(codegen, parents[parent].name, name,
                                    group_offsets[parent], field_length,
                                    cg_words_equal(name, "FILLER"), initial)) {
                cg_error(codegen, token,
                         "nao foi possivel armazenar o layout do grupo");
            }
        }
        if (!cg_words_equal(name, "FILLER") &&
            !cg_add_variable(codegen, key, initial, numeric)) {
            cg_error(codegen, token, "memoria insuficiente para variaveis");
        }
        if (level == 1 && current_fd[0] != '\0') {
            int file_index = cg_add_file(codegen, current_fd, NULL);
            if (file_index >= 0) {
                cg_copy_text(codegen->files[file_index].record,
                             sizeof(codegen->files[file_index].record), name);
            }
        } else if (level > 1 && current_fd[0] != '\0') {
            if (field_length > 0) {
                int file_index = cg_add_file(codegen, current_fd, NULL);
                if (file_index < 0 ||
                    !cg_add_record_field(codegen, file_index, name,
                                         field_length)) {
                    cg_error(codegen, token,
                             "nao foi possivel armazenar o layout do FD");
                }
            }
        }
        if (field_length == 0 && level >= 1 && level <= 49) {
            if (depth < (int)(sizeof(parents) / sizeof(parents[0]))) {
                parents[depth].level = level;
                cg_copy_text(parents[depth].name,
                             sizeof(parents[depth].name), name);
                parents[depth].storage = 0;
                depth++;
            }
        }
    }
}

static int cg_collect_labels(Codegen *codegen, size_t start)
{
    size_t end = codegen->token_count;
    for (size_t i = start; i < end; i++) {
        const Token *token = &codegen->tokens[i];
        if (token->type == TOK_END_PROGRAM ||
            (token->type == TOK_END && i + 1 < end &&
             codegen->tokens[i + 1].type == TOK_PROGRAM)) {
            end = i;
            break;
        }
        if (token->column > 11 ||
            !(token->type == TOK_IDENTIFIER || token->type == TOK_KEYWORD ||
              token->type == TOK_UPPER_CASE)) {
            continue;
        }
        if (i + 1 < end && codegen->tokens[i + 1].type == TOK_SECTION &&
            i + 2 < end && codegen->tokens[i + 2].type == TOK_PERIOD) {
            if (!cg_add_label(codegen, token, (int)i, 1)) {
                return 0;
            }
        } else if (i + 1 < end &&
                   codegen->tokens[i + 1].type == TOK_PERIOD) {
            if (!cg_add_label(codegen, token, (int)i, 0)) {
                return 0;
            }
        }
    }
    return 1;
}

static int cg_label_index(const Codegen *codegen, const char *name)
{
    for (size_t i = 0; i < codegen->label_count; i++) {
        if (cg_words_equal(codegen->labels[i].name, name)) {
            return (int)i;
        }
    }
    return -1;
}

static int cg_label_stop(const Codegen *codegen, size_t target)
{
    if (codegen->labels[target].section) {
        for (size_t i = target + 1; i < codegen->label_count; i++) {
            if (codegen->labels[i].section) {
                return codegen->labels[i].boundary;
            }
        }
    } else if (target + 1 < codegen->label_count) {
        return codegen->labels[target + 1].boundary;
    }
    return (int)codegen->label_count + 1;
}

static void cg_make_c_string(const char *source, char *destination, size_t destination_size)
{
    size_t used = 0;
    char quote = source != NULL &&
                 (source[0] == '\'' || source[0] == '"') ? source[0] : '\0';
    const unsigned char *cursor =
        (const unsigned char *)(source != NULL ? source : "");
    if (quote != '\0') {
        cursor++;
    }
    if (destination_size < 3) {
        if (destination_size > 0) {
            destination[0] = '\0';
        }
        return;
    }
    destination[used++] = '"';
    while (*cursor != '\0' && used + 3 < destination_size) {
        if (quote != '\0' && *cursor == (unsigned char)quote &&
            cursor[1] == '\0') {
            break;
        }
        if (quote != '\0' && *cursor == (unsigned char)quote &&
            cursor[1] == (unsigned char)quote) {
            cursor++;
        }
        if (*cursor == '\\' || *cursor == '"') {
            destination[used++] = '\\';
        }
        if (*cursor == '\n') {
            destination[used++] = '\\';
            destination[used++] = 'n';
        } else if (*cursor == '\r') {
            destination[used++] = '\\';
            destination[used++] = 'r';
        } else {
            destination[used++] = (char)*cursor;
        }
        cursor++;
    }
    destination[used++] = '"';
    destination[used] = '\0';
}

static const char cg_runtime[] =
    "#include <ctype.h>\n"
    "#include <stdio.h>\n"
    "#include <stdlib.h>\n"
    "#include <string.h>\n"
    "#include <time.h>\n"
    "#define COBOL_VARS 8192\n"
    "#define COBOL_NAME 512\n"
    "#define COBOL_VALUE 4096\n"
    "#define COBOL_PERFORM_DEPTH 4096\n"
    "typedef struct { char name[COBOL_NAME]; char value[COBOL_VALUE]; } CblVar;\n"
    "typedef struct { char name[COBOL_NAME]; FILE *stream; } CblFile;\n"
    "static CblVar _cbl_vars[COBOL_VARS]; static int _cbl_var_count;\n"
    "static CblFile _cbl_files[128]; static int _cbl_file_count;\n"
    "static int _cbl_same(const char *a,const char *b){"
    "while(*a&&*b&&toupper((unsigned char)*a)==toupper((unsigned char)*b)){a++;b++;}"
    "return *a==*b;}\n"
    "static const char *_cbl_lookup(const char *name,int create){"
    "for(int i=0;i<_cbl_var_count;i++)if(_cbl_same(_cbl_vars[i].name,name))return _cbl_vars[i].value;"
    "if(!create||_cbl_var_count==COBOL_VARS)return \"\";"
    "int i=_cbl_var_count++;snprintf(_cbl_vars[i].name,COBOL_NAME,\"%s\",name);"
    "_cbl_vars[i].value[0]='\\0';return _cbl_vars[i].value;}\n"
    "static const char *cobol_get(const char *name){return _cbl_lookup(name,0);}\n"
    "static void cobol_set(const char *name,const char *value){"
    "char *slot=(char *)_cbl_lookup(name,1);"
    "snprintf(slot,COBOL_VALUE,\"%s\",value?value:\"\");}\n"
    "static double cobol_number(const char *value){"
    "char *end=NULL;double n=strtod(value?value:\"\",&end);return end==value?0.0:n;}\n"
    "static double cobol_power(double base,double exponent){"
    "int n=(int)exponent;double result=1.0;int negative=n<0;if(negative)n=-n;"
    "while(n--)result*=base;return negative?1.0/result:result;}\n"
    "static void cobol_set_number(const char *name,double value){"
    "char text[128];snprintf(text,sizeof(text),\"%.12g\",value);cobol_set(name,text);}\n"
    "static int cobol_compare(const char *left,const char *right){"
    "char *le=NULL,*re=NULL;double l=strtod(left?left:\"\",&le),r=strtod(right?right:\"\",&re);"
    "if(le!=left&&*le=='\\0'&&re!=right&&*re=='\\0')return (l>r)-(l<r);"
    "return strcmp(left?left:\"\",right?right:\"\");}\n"
    "static int cobol_truth(const char *value){"
    "return cobol_compare(value,\"0\")!=0&&_cbl_same(value,\"N\") == 0&&"
    "_cbl_same(value,\"FALSE\") == 0&&value[0]!='\\0';}\n"
    "static void cobol_display(const char *value){fputs(value?value:\"\",stdout);}\n"
    "static void cobol_accept(const char *name){char line[COBOL_VALUE];"
    "if(fgets(line,sizeof(line),stdin)){line[strcspn(line,\"\\r\\n\")]='\\0';cobol_set(name,line);}}\n"
    "static const char *cobol_index(const char *name,double index){"
    "static char key[COBOL_NAME];snprintf(key,sizeof(key),\"%s(%d)\",name,(int)index);return key;}\n"
    "static void cobol_dispatch_file_error(const char *name);\n"
    "static void cobol_open(const char *name,const char *path,const char *mode){"
    "for(int i=0;i<_cbl_file_count;i++)if(_cbl_same(_cbl_files[i].name,name)){"
    "if(_cbl_files[i].stream)fclose(_cbl_files[i].stream);"
    "_cbl_files[i].stream=fopen(path,mode);return;}"
    "if(_cbl_file_count<128){int i=_cbl_file_count++;"
    "snprintf(_cbl_files[i].name,COBOL_NAME,\"%s\",name);"
    "_cbl_files[i].stream=fopen(path,mode);if(!_cbl_files[i].stream)cobol_dispatch_file_error(name);}}\n"
    "static FILE *cobol_file(const char *name){for(int i=0;i<_cbl_file_count;i++)"
    "if(_cbl_same(_cbl_files[i].name,name))return _cbl_files[i].stream;return NULL;}\n"
    "static void cobol_close(const char *name){FILE *f=cobol_file(name);if(f)fclose(f);}\n"
    "static int cobol_read(const char *name,const char *target){FILE *f=cobol_file(name);"
    "char line[COBOL_VALUE];if(!f||!fgets(line,sizeof(line),f))return 0;"
    "line[strcspn(line,\"\\r\\n\")]='\\0';cobol_set(target,line);return 1;}\n";

static const char cg_record_runtime[] =
    "static int cobol_is_numeric(const char *value){"
    "const char *text=value?value:\"\";while(isspace((unsigned char)*text))text++;"
    "if(!*text)return 0;char *end=NULL;strtod(text,&end);"
    "if(end==text)return 0;while(isspace((unsigned char)*end))end++;"
    "return *end=='\\0';}\n"
    "static size_t cobol_count(const char *source,const char *pattern,int mode){"
    "const char *text=source?source:\"\";const char *match=pattern?pattern:\"\";"
    "size_t n=strlen(match),count=0;if(!n)return 0;"
    "if(mode==1){while(strncmp(text,match,n)==0){count++;text+=n;}return count;}"
    "if(mode==2){size_t len=strlen(text);while(len>=n&&"
    "memcmp(text+len-n,match,n)==0){count++;len-=n;}return count;}"
    "while((text=strstr(text,match))!=NULL){count++;text+=n;}return count;}\n"
    "static const char *cobol_replace_all(const char *source,"
    "const char *from,const char *to){static char result[COBOL_VALUE];"
    "const char *text=source?source:\"\",*find=from?from:\"\",*replace=to?to:\"\";"
    "size_t n=strlen(find),r=strlen(replace),used=0;"
    "if(!n){snprintf(result,sizeof(result),\"%s\",text);return result;}"
    "while(*text&&used+1<sizeof(result)){"
    "if(strncmp(text,find,n)==0){"
    "if(used+r>=sizeof(result))break;memcpy(result+used,replace,r);"
    "used+=r;text+=n;}else result[used++]=*text++;}"
    "result[used]='\\0';return result;}\n";

static const char cg_extended_runtime[] =
    "static double cobol_integer(double value){long long whole=(long long)value;"
    "if(value<0&&(double)whole>value)whole--;return (double)whole;}\n"
    "static double cobol_mod(double left,double right){"
    "if(right==0)return 0;return left-cobol_integer(left/right)*right;}\n"
    "static double cobol_ord(const char *value){"
    "return value&&value[0]?(double)(unsigned char)value[0]+1:0;}\n"
    "static const char *cobol_reverse(const char *value){"
    "static char result[COBOL_VALUE];size_t length=strlen(value?value:\"\");"
    "if(length>=COBOL_VALUE)length=COBOL_VALUE-1;"
    "for(size_t i=0;i<length;i++)result[i]=value[length-i-1];"
    "result[length]='\\0';return result;}\n"
    "static double cobol_random(double seed,int has_seed){static int initialized=0;"
    "if(has_seed){srand((unsigned)seed);initialized=1;}"
    "else if(!initialized){srand((unsigned)time(NULL));initialized=1;}"
    "return (double)rand()/((double)RAND_MAX+1.0);}\n"
    "static double cobol_integer_of_date(double value){"
    "long date=(long)value;int year=(int)(date/10000);"
    "int month=(int)(date/100%100);int day=(int)(date%100);"
    "if(year<1601||year>9999||month<1||month>12||day<1)return 0;"
    "static const int month_days[]={31,28,31,30,31,30,31,31,30,31,30,31};"
    "int limit=month_days[month-1];"
    "if(month==2&&year%4==0&&(year%100!=0||year%400==0))limit++;"
    "if(day>limit)return 0;long days=0;"
    "for(int y=1601;y<year;y++)days+=365+(y%4==0&&(y%100!=0||y%400==0));"
    "for(int m=1;m<month;m++){days+=month_days[m-1];"
    "if(m==2&&year%4==0&&(year%100!=0||year%400==0))days++;}"
    "return (double)(days+day);}\n"
    "static void cobol_record_clear(const char *record,size_t length){"
    "char value[COBOL_VALUE];if(length>=COBOL_VALUE)length=COBOL_VALUE-1;"
    "memset(value,' ',length);value[length]='\\0';cobol_set(record,value);}\n"
    "static void cobol_record_pack(const char *record,const char *field,"
    "size_t offset,size_t length){"
    "if(offset>=COBOL_VALUE-1)return;"
    "if(length>COBOL_VALUE-1-offset)length=COBOL_VALUE-1-offset;"
    "char *destination=(char *)_cbl_lookup(record,1);"
    "const char *source=cobol_get(field);size_t source_length=strlen(source);"
    "for(size_t i=0;i<length;i++)destination[offset+i]="
    "i<source_length?source[i]:' ';destination[offset+length]='\\0';}\n"
    "static void cobol_record_pack_value(const char *record,const char *value,"
    "size_t offset,size_t length){"
    "if(offset>=COBOL_VALUE-1)return;"
    "if(length>COBOL_VALUE-1-offset)length=COBOL_VALUE-1-offset;"
    "char *destination=(char *)_cbl_lookup(record,1);"
    "const char *source=value?value:\"\";size_t source_length=strlen(source);"
    "for(size_t i=0;i<length;i++)destination[offset+i]="
    "i<source_length?source[i]:' ';destination[offset+length]='\\0';}\n"
    "static void cobol_record_unpack(const char *record,const char *field,"
    "size_t offset,size_t length){"
    "char value[COBOL_VALUE];if(length>=COBOL_VALUE)length=COBOL_VALUE-1;"
    "const char *source=cobol_get(record);size_t source_length=strlen(source);"
    "for(size_t i=0;i<length;i++)value[i]="
    "offset+i<source_length?source[offset+i]:' ';"
    "value[length]='\\0';cobol_set(field,value);}\n"
    "static void cobol_write(const char *file,const char *value){FILE *f=cobol_file(file);"
    "if(f)fprintf(f,\"%s\\n\",value?value:\"\");}\n"
    "static void cobol_initialize(const char *name){cobol_set(name,\"\");}\n"
    "static void cobol_dispatch_file_error(const char *name){"
    "fprintf(stderr,\"Aviso: nao foi possivel operar no arquivo %s\\n\",name);}\n";

static const char cg_call_runtime[] =
    "static int cobol_call_progdata(const char *record){"
    "if(!_cbl_same(record,\"COD001A-REGISTRO\"))return 1;"
    "time_t now=time(NULL);struct tm *date=localtime(&now);"
    "if(!date)return 1;char value[32];"
    "snprintf(value,sizeof(value),\"%04d\",date->tm_year+1900);"
    "cobol_set(\"COD001A-DATA-ANO\",value);"
    "snprintf(value,sizeof(value),\"%02d\",date->tm_mon+1);"
    "cobol_set(\"COD001A-DATA-MES\",value);"
    "snprintf(value,sizeof(value),\"%02d\",date->tm_mday);"
    "cobol_set(\"COD001A-DATA-DIA\",value);"
    "snprintf(value,sizeof(value),\"%02d\",date->tm_wday==0?7:date->tm_wday);"
    "cobol_set(\"COD001A-DIA-SEMANA\",value);"
    "static const char *months[]={\"JANEIRO\",\"FEVEREIRO\",\"MARCO\","
    "\"ABRIL\",\"MAIO\",\"JUNHO\",\"JULHO\",\"AGOSTO\",\"SETEMBRO\","
    "\"OUTUBRO\",\"NOVEMBRO\",\"DEZEMBRO\"};"
    "static const char *weekdays[]={\"DOMINGO\",\"SEGUNDA-FEIRA\","
    "\"TERCA-FEIRA\",\"QUARTA-FEIRA\",\"QUINTA-FEIRA\","
    "\"SEXTA-FEIRA\",\"SABADO\"};"
    "cobol_set(\"COD001A-DESC-MES\",months[date->tm_mon]);"
    "cobol_set(\"COD001A-DESC-SEMANA\",weekdays[date->tm_wday]);"
    "snprintf(value,sizeof(value),\"%03d\",date->tm_yday+1);"
    "cobol_set(\"COD001A-DIAS-ANO\",value);"
    "snprintf(value,sizeof(value),\"%02d\",date->tm_hour);"
    "cobol_set(\"COD001A-HORA\",value);"
    "snprintf(value,sizeof(value),\"%02d\",date->tm_min);"
    "cobol_set(\"COD001A-MINUTO\",value);"
    "snprintf(value,sizeof(value),\"%02d\",date->tm_sec);"
    "cobol_set(\"COD001A-SEGUNDO\",value);"
    "cobol_set(\"COD001A-MILESIMO\",\"00\");"
    "cobol_set(\"COD001A-PERIODO\",date->tm_hour<12?\"MANHA\":"
    "date->tm_hour<18?\"TARDE\":\"NOITE\");return 0;}\n";

static void cg_indent(Codegen *codegen)
{
    codegen->indent++;
}

static void cg_unindent(Codegen *codegen)
{
    if (codegen->indent > 0) {
        codegen->indent--;
    }
}

static int cg_statement_start(const Codegen *codegen)
{
    switch (cg_token(codegen)->type) {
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
        case TOK_OPEN:
        case TOK_CLOSE:
        case TOK_READ:
        case TOK_WRITE:
            return 1;
        default:
            return cg_is_word(codegen, "GO") ||
                   cg_is_word(codegen, "GOBACK") ||
                   cg_is_word(codegen, "CONTINUE") ||
                   cg_is_word(codegen, "INITIALIZE") ||
                   cg_is_word(codegen, "CALL") ||
                   cg_is_word(codegen, "EXEC") ||
                   cg_is_word(codegen, "EVALUATE") ||
                   cg_is_word(codegen, "SEARCH") ||
                   cg_is_word(codegen, "SET") ||
                   cg_is_word(codegen, "INSPECT") ||
                   cg_is_word(codegen, "SORT") ||
                   cg_is_word(codegen, "UNSTRING") ||
                   cg_is_word(codegen, "START") ||
                   cg_is_word(codegen, "EXIT");
    }
}

static int cg_parse_reference(Codegen *codegen, char key[CG_TEXT_SIZE],
                              int consume_subscript);
static int cg_parse_expression(Codegen *codegen, int minimum_precedence,
                               CGExpression *expression);
static int cg_parse_condition(Codegen *codegen, CGExpression *condition);
static int cg_parse_statement(Codegen *codegen);
static int cg_parse_statements(Codegen *codegen, int stop_else,
                               int stop_end_if, int stop_end_perform,
                               int stop_io_handler, int stop_evaluate);
static int cg_is_io_handler(const Codegen *codegen);

static int cg_token_is_operator(const Codegen *codegen, int *precedence,
                                const char **operator)
{
    switch (cg_token(codegen)->type) {
        case TOK_PLUS:
            *precedence = 1;
            *operator = "+";
            return 1;
        case TOK_MINUS:
            *precedence = 1;
            *operator = "-";
            return 1;
        case TOK_ASTERISK:
            *precedence = 2;
            *operator = "*";
            return 1;
        case TOK_SLASH:
            *precedence = 2;
            *operator = "/";
            return 1;
        case TOK_POWER:
            *precedence = 3;
            *operator = "^";
            return 1;
        default:
            return 0;
    }
}

static int cg_make_numeric(CGExpression *expression)
{
    if (!expression->is_string) {
        return 1;
    }

    char wrapped[CG_TEXT_SIZE];

    if (!cg_format_text(wrapped, sizeof(wrapped),
                        "cobol_number(%s)", expression->text)) {
        return 0;
    }

    cg_copy_text(expression->text, sizeof(expression->text), wrapped);
    expression->is_string = 0;

    return 1;
}

static int cg_parse_function(Codegen *codegen, CGExpression *expression)
{
    const Token *command = cg_token(codegen);
    cg_advance(codegen);

    if (!cg_is_name(codegen)) {
        cg_error(codegen, command, "FUNCTION exige nome de funcao");
        return 0;
    }

    char name[CG_NAME_SIZE];
    cg_copy_text(name, sizeof(name), cg_token(codegen)->lexeme);
    cg_uppercase(name);
    cg_advance(codegen);

    if (strcmp(name, "RANDOM") == 0 &&
        !cg_accept_type(codegen, TOK_LPAREN)) {
        if (!cg_format_text(expression->text, sizeof(expression->text),
                            "cobol_random(0, 0)")) {
            cg_error(codegen, command, "expressao excede o limite de tamanho");
            return 0;
        }

        expression->is_string = 0;
        return 1;
    }

    if (!cg_accept_type(codegen, TOK_LPAREN)) {
        cg_error(codegen, command, "FUNCTION %s exige argumento", name);
        return 0;
    }

    int has_argument = !cg_is_type(codegen, TOK_RPAREN);

    CGExpression first;
    memset(&first, 0, sizeof(first));

    if (has_argument && !cg_parse_expression(codegen, 1, &first)) {
        return 0;
    }

    CGExpression second;
    memset(&second, 0, sizeof(second));

    if (strcmp(name, "MOD") == 0) {
        if (!has_argument || !cg_accept_type(codegen, TOK_COMMA) ||
            !cg_parse_expression(codegen, 1, &second)) {
            cg_error(codegen, command, "FUNCTION MOD exige dois argumentos");
            return 0;
        }
    }

    if (!cg_accept_type(codegen, TOK_RPAREN)) {
        cg_error(codegen, cg_token(codegen),
                 "faltou fechar argumento de FUNCTION %s", name);
        return 0;
    }

    if (!has_argument && strcmp(name, "RANDOM") != 0) {
        cg_error(codegen, command, "FUNCTION %s exige argumento", name);
        return 0;
    }

    if (strcmp(name, "REVERSE") == 0) {
        if (!cg_format_text(expression->text, sizeof(expression->text),
                            "cobol_reverse(%s)", first.text)) {
            cg_error(codegen, command, "expressao excede o limite de tamanho");
            return 0;
        }
        expression->is_string = 1;

    } else if (strcmp(name, "ORD") == 0) {
        if (!cg_format_text(expression->text, sizeof(expression->text),
                            "cobol_ord(%s)", first.text)) {
            cg_error(codegen, command, "expressao excede o limite de tamanho");
            return 0;
        }
        expression->is_string = 0;

    } else if (strcmp(name, "INTEGER") == 0) {
        if (!cg_make_numeric(&first)) {
            cg_error(codegen, command, "expressao excede o limite de tamanho");
            return 0;
        }

        if (!cg_format_text(expression->text, sizeof(expression->text),
                            "cobol_integer(%s)", first.text)) {
            cg_error(codegen, command, "expressao excede o limite de tamanho");
            return 0;
        }
        expression->is_string = 0;

    } else if (strcmp(name, "INTEGER-OF-DATE") == 0) {
        if (!cg_make_numeric(&first)) {
            cg_error(codegen, command, "expressao excede o limite de tamanho");
            return 0;
        }

        if (!cg_format_text(expression->text, sizeof(expression->text),
                            "cobol_integer_of_date(%s)", first.text)) {
            cg_error(codegen, command, "expressao excede o limite de tamanho");
            return 0;
        }
        expression->is_string = 0;

    } else if (strcmp(name, "MOD") == 0) {
        if (!cg_make_numeric(&first) || !cg_make_numeric(&second)) {
            cg_error(codegen, command, "expressao excede o limite de tamanho");
            return 0;
        }

        if (!cg_format_text(expression->text, sizeof(expression->text),
                            "cobol_mod(%s, %s)", first.text, second.text)) {
            cg_error(codegen, command, "expressao excede o limite de tamanho");
            return 0;
        }
        expression->is_string = 0;

    } else if (strcmp(name, "RANDOM") == 0) {
        if (has_argument && !cg_make_numeric(&first)) {
            cg_error(codegen, command, "expressao excede o limite de tamanho");
            return 0;
        }

        if (has_argument) {
            if (!cg_format_text(expression->text, sizeof(expression->text),
                                "cobol_random(%s, 1)", first.text)) {
                cg_error(codegen, command, "expressao excede o limite de tamanho");
                return 0;
            }
        } else {
            if (!cg_format_text(expression->text, sizeof(expression->text),
                                "cobol_random(0, 0)")) {
                cg_error(codegen, command, "expressao excede o limite de tamanho");
                return 0;
            }
        }
        expression->is_string = 0;

    } else if (strcmp(name, "LENGTH") == 0) {
        if (!cg_format_text(expression->text, sizeof(expression->text),
                            "((double)strlen(%s))", first.text)) {
            cg_error(codegen, command, "expressao excede o limite de tamanho");
            return 0;
        }
        expression->is_string = 0;

    } else {
        cg_error(codegen, command,
                 "FUNCTION %s ainda nao e suportada pela traducao para C",
                 name);
        return 0;
    }

    return 1;
}

static int cg_parse_primary(Codegen *codegen, CGExpression *expression)
{
    const Token *token = cg_token(codegen);

    if (cg_accept_type(codegen, TOK_PLUS)) {
        return cg_parse_primary(codegen, expression);
    }

    if (cg_accept_type(codegen, TOK_MINUS)) {
        if (!cg_parse_primary(codegen, expression)) {
            return 0;
        }

        if (!cg_make_numeric(expression)) {
            cg_error(codegen, token, "expressao excede o limite de tamanho");
            return 0;
        }

        char wrapped[CG_TEXT_SIZE];

        if (!cg_format_text(wrapped, sizeof(wrapped),
                            "(-(%s))", expression->text)) {
            cg_error(codegen, token, "expressao excede o limite de tamanho");
            return 0;
        }

        cg_copy_text(expression->text, sizeof(expression->text), wrapped);
        return 1;
    }

    if (cg_accept_type(codegen, TOK_LPAREN)) {
        if (!cg_parse_expression(codegen, 1, expression) ||
            !cg_accept_type(codegen, TOK_RPAREN)) {
            cg_error(codegen, cg_token(codegen),
                     "parenteses invalidos em expressao C");
            return 0;
        }

        char wrapped[CG_TEXT_SIZE];

        if (!cg_format_text(wrapped, sizeof(wrapped),
                            "(%s)", expression->text)) {
            cg_error(codegen, token, "expressao excede o limite de tamanho");
            return 0;
        }

        cg_copy_text(expression->text, sizeof(expression->text), wrapped);
        return 1;
    }

    if (cg_is_type(codegen, TOK_NUMERIC_LITERAL)) {
        char number[256];
        cg_copy_text(number, sizeof(number), token->lexeme);
        cg_advance(codegen);

        const Token *comma = cg_token(codegen);
        const Token *fraction = cg_lookahead(codegen);

        if (codegen->decimal_point_is_comma &&
            comma->type == TOK_COMMA &&
            fraction->type == TOK_NUMERIC_LITERAL &&
            fraction->line == token->line &&
            (size_t)comma->column ==
                (size_t)token->column + strlen(token->lexeme) &&
            fraction->column == comma->column + 1) {

            size_t length = strlen(number);
            size_t fraction_length = strlen(fraction->lexeme);

            if (length + fraction_length + 2 < sizeof(number)) {
                number[length++] = '.';
                number[length] = '\0';

                strncat(number, fraction->lexeme,
                        sizeof(number) - length - 1);

                cg_advance(codegen);
                cg_advance(codegen);
            }
        }

        if (!cg_format_text(expression->text, sizeof(expression->text),
                            "\"%s\"", number)) {
            cg_error(codegen, token, "literal numerico excede o limite de tamanho");
            return 0;
        }

        expression->is_string = 1;
        return 1;
    }

    if (cg_is_type(codegen, TOK_ALPHANUMERIC_LITERAL)) {
        cg_make_c_string(token->lexeme, expression->text,
                         sizeof(expression->text));
        expression->is_string = 1;
        cg_advance(codegen);
        return 1;
    }

    if (cg_is_type(codegen, TOK_ZERO) || cg_is_type(codegen, TOK_ZEROS)) {
        cg_advance(codegen);
        cg_copy_text(expression->text, sizeof(expression->text), "\"0\"");
        expression->is_string = 1;
        return 1;
    }

    if (cg_is_type(codegen, TOK_SPACES) || cg_is_word(codegen, "SPACE")) {
        cg_advance(codegen);
        cg_copy_text(expression->text, sizeof(expression->text), "\" \"");
        expression->is_string = 1;
        return 1;
    }

    if (cg_is_type(codegen, TOK_LOW_VALUES)) {
        cg_advance(codegen);
        cg_copy_text(expression->text, sizeof(expression->text), "\"\"");
        expression->is_string = 1;
        return 1;
    }

    if (cg_is_word(codegen, "FUNCTION")) {
        return cg_parse_function(codegen, expression);
    }

    if (cg_is_name(codegen)) {
        char key[CG_TEXT_SIZE];

        if (!cg_parse_reference(codegen, key, 1)) {
            return 0;
        }

        if (!cg_format_text(expression->text, sizeof(expression->text),
                            "cobol_get(%s)", key)) {
            cg_error(codegen, token, "expressao excede o limite de tamanho");
            return 0;
        }

        expression->is_string = 1;
        return 1;
    }

    cg_error(codegen, token, "operando nao suportado em expressao");
    return 0;
}

static int cg_parse_expression(Codegen *codegen, int minimum_precedence,
                               CGExpression *expression)
{
    if (!cg_parse_primary(codegen, expression)) {
        return 0;
    }
    for (;;) {
        int precedence = 0;
        const char *operator = NULL;
        if (!cg_token_is_operator(codegen, &precedence, &operator) ||
            precedence < minimum_precedence) {
            break;
        }
        cg_advance(codegen);
        CGExpression right;
        if (!cg_parse_expression(codegen, precedence + 1, &right)) {
            return 0;
        }
        if (!cg_make_numeric(expression) ||
            !cg_make_numeric(&right)) {
            cg_error(codegen, cg_token(codegen),
                    "expressao excede o limite de tamanho");
            return 0;
        }

        char combined[CG_TEXT_SIZE];

        int formatted;

        if (strcmp(operator, "^") == 0) {
            formatted = cg_format_text(
                combined, sizeof(combined), "cobol_power(%s,%s)",
                expression->text, right.text);
        } else {
            formatted = cg_format_text(
                combined, sizeof(combined), "(%s %s %s)",
                expression->text, operator, right.text);
        }

        if (!formatted) {
            cg_error(codegen, cg_token(codegen),
                    "expressao excede o limite de tamanho");
            return 0;
        }

        cg_copy_text(expression->text, sizeof(expression->text), combined);
        expression->is_string = 0;
    }
    return 1;
}

static int cg_parse_reference(Codegen *codegen, char key[CG_TEXT_SIZE],
                              int consume_subscript)
{
    if (!cg_is_name(codegen)) {
        cg_error(codegen, cg_token(codegen), "esperado nome de variavel");
        return 0;
    }

    char name[CG_NAME_SIZE];
    cg_copy_text(name, sizeof(name), cg_token(codegen)->lexeme);
    cg_uppercase(name);
    cg_advance(codegen);

    char qualifiers[CG_TEXT_SIZE] = "";

    while (cg_is_word(codegen, "OF") || cg_is_word(codegen, "IN")) {
        cg_advance(codegen);

        if (!cg_is_name(codegen)) {
            cg_error(codegen, cg_token(codegen), "esperado qualificador");
            return 0;
        }

        size_t used = strlen(qualifiers);
        size_t part_length = strlen(cg_token(codegen)->lexeme);

        if (used + part_length + 2 >= sizeof(qualifiers)) {
            cg_error(codegen, cg_token(codegen),
                     "qualificadores excedem o limite de tamanho");
            return 0;
        }

        if (used != 0) {
            qualifiers[used++] = '/';
            qualifiers[used] = '\0';
        }

        strncat(qualifiers, cg_token(codegen)->lexeme,
                sizeof(qualifiers) - used - 1);

        cg_advance(codegen);
    }

    char resolved[CG_TEXT_SIZE];
    cg_copy_text(resolved, sizeof(resolved), name);

    if (qualifiers[0] != '\0') {
        char *part = qualifiers;

        while (part != NULL && *part != '\0') {
            char *separator = strchr(part, '/');

            if (separator != NULL) {
                *separator = '\0';
            }

            size_t used = strlen(resolved);
            size_t part_length = strlen(part);

            if (used + part_length + 5 >= sizeof(resolved)) {
                cg_error(codegen, cg_token(codegen),
                         "referencia qualificada excede o limite de tamanho");
                return 0;
            }

            strncat(resolved, " OF ", sizeof(resolved) - used - 1);
            strncat(resolved, part,
                    sizeof(resolved) - strlen(resolved) - 1);

            part = separator != NULL ? separator + 1 : NULL;
        }
    }

    char quoted[CG_TEXT_SIZE];

    if (!cg_format_text(quoted, sizeof(quoted), "\"%s\"", resolved)) {
        cg_error(codegen, cg_token(codegen),
                 "referencia excede o limite de tamanho");
        return 0;
    }

    if (consume_subscript && cg_accept_type(codegen, TOK_LPAREN)) {
        CGExpression index;

        if (!cg_parse_expression(codegen, 1, &index)) {
            cg_error(codegen, cg_token(codegen),
                     "indice de tabela invalido");
            return 0;
        }

        if (!cg_make_numeric(&index)) {
            cg_error(codegen, cg_token(codegen),
                     "indice excede o limite de tamanho");
            return 0;
        }

        if (cg_accept_type(codegen, TOK_COLON)) {
            CGExpression length;

            if (!cg_parse_expression(codegen, 1, &length)) {
                return 0;
            }
        }

        if (!cg_accept_type(codegen, TOK_RPAREN)) {
            cg_error(codegen, cg_token(codegen),
                     "faltou fechar indice de tabela");
            return 0;
        }

        if (!cg_format_text(key, CG_TEXT_SIZE,
                            "cobol_index(%s,%s)", quoted, index.text)) {
            cg_error(codegen, cg_token(codegen),
                     "referencia indexada excede o limite de tamanho");
            return 0;
        }

    } else {
        cg_copy_text(key, CG_TEXT_SIZE, quoted);
    }

    return 1;
}

static int cg_parse_relation(Codegen *codegen, const char **operator)
{
    int has_is = cg_accept_word(codegen, "IS");
    int negate = has_is && cg_accept_type(codegen, TOK_NOT);
    if (!negate) {
        negate = cg_accept_type(codegen, TOK_NOT);
    }
    if (cg_accept_word(codegen, "NUMERIC")) {
        *operator = negate ? "IS NOT NUMERIC" : "IS NUMERIC";
        return 1;
    }
    if (cg_accept_type(codegen, TOK_EQUAL) ||
        cg_accept_word(codegen, "EQUAL")) {
        *operator = negate ? "!=" : "==";
        cg_accept_word(codegen, "TO");
        cg_accept_word(codegen, "THAN");
        return 1;
    }
    if (cg_accept_type(codegen, TOK_GREATER) ||
        cg_accept_word(codegen, "GREATER")) {
        *operator = negate ? "<=" : ">";
        cg_accept_word(codegen, "THAN");
        cg_accept_word(codegen, "TO");
        return 1;
    }
    if (cg_accept_type(codegen, TOK_LESS) ||
        cg_accept_word(codegen, "LESS")) {
        *operator = negate ? ">=" : "<";
        cg_accept_word(codegen, "THAN");
        cg_accept_word(codegen, "TO");
        return 1;
    }
    if (negate) {
        cg_error(codegen, cg_token(codegen), "NOT sem operador relacional");
        return 0;
    }
    if (cg_accept_type(codegen, TOK_GREATER_EQUAL)) {
        *operator = ">=";
        return 1;
    }
    if (cg_accept_type(codegen, TOK_LESS_EQUAL)) {
        *operator = "<=";
        return 1;
    }
    if (cg_accept_type(codegen, TOK_NOT_EQUAL)) {
        *operator = "!=";
        return 1;
    }
    if (cg_accept_type(codegen, TOK_EQUAL)) {
        *operator = "==";
        return 1;
    }
    return 0;
}

static int cg_parse_condition(Codegen *codegen, CGExpression *condition)
{
    CGExpression left;
    int left_is_condition = 0;

    if (cg_accept_type(codegen, TOK_LPAREN)) {
        if (!cg_parse_condition(codegen, &left) ||
            !cg_accept_type(codegen, TOK_RPAREN)) {
            cg_error(codegen, cg_token(codegen),
                     "condicao entre parenteses invalida");
            return 0;
        }

        left_is_condition = 1;

    } else if (!cg_parse_expression(codegen, 1, &left)) {
        return 0;
    }

    const char *operator = NULL;

    if (cg_parse_relation(codegen, &operator)) {
        char comparison[CG_TEXT_SIZE];

        if (strcmp(operator, "IS NUMERIC") == 0) {
            if (!cg_format_text(comparison, sizeof(comparison),
                                "cobol_is_numeric(%s)", left.text)) {
                cg_error(codegen, cg_token(codegen),
                         "condicao excede o limite de tamanho");
                return 0;
            }

        } else if (strcmp(operator, "IS NOT NUMERIC") == 0) {
            if (!cg_format_text(comparison, sizeof(comparison),
                                "!cobol_is_numeric(%s)", left.text)) {
                cg_error(codegen, cg_token(codegen),
                         "condicao excede o limite de tamanho");
                return 0;
            }

        } else {
            CGExpression right;

            if (!cg_parse_expression(codegen, 1, &right)) {
                return 0;
            }

            if (!left.is_string || !right.is_string) {
                if (!cg_make_numeric(&left) ||
                    !cg_make_numeric(&right)) {
                    cg_error(codegen, cg_token(codegen),
                             "condicao excede o limite de tamanho");
                    return 0;
                }

                if (!cg_format_text(comparison, sizeof(comparison),
                                    "(%s %s %s)",
                                    left.text, operator, right.text)) {
                    cg_error(codegen, cg_token(codegen),
                             "condicao excede o limite de tamanho");
                    return 0;
                }

            } else {
                if (!cg_format_text(comparison, sizeof(comparison),
                                    "(cobol_compare(%s,%s) %s 0)",
                                    left.text, right.text, operator)) {
                    cg_error(codegen, cg_token(codegen),
                             "condicao excede o limite de tamanho");
                    return 0;
                }
            }
        }

        cg_copy_text(left.text, sizeof(left.text), comparison);
        left.is_string = 0;

    } else if (!left_is_condition) {
        char truth[CG_TEXT_SIZE];

        if (!cg_format_text(truth, sizeof(truth),
                            "cobol_truth(%s)", left.text)) {
            cg_error(codegen, cg_token(codegen),
                     "condicao excede o limite de tamanho");
            return 0;
        }

        cg_copy_text(left.text, sizeof(left.text), truth);
        left.is_string = 0;
    }

    while (cg_is_type(codegen, TOK_AND) ||
           cg_is_type(codegen, TOK_OR)) {

        int is_and = cg_is_type(codegen, TOK_AND);
        cg_advance(codegen);

        CGExpression right;

        if (!cg_parse_condition(codegen, &right)) {
            return 0;
        }

        char combined[CG_TEXT_SIZE];

        if (!cg_format_text(combined, sizeof(combined),
                            "(%s %s %s)",
                            left.text,
                            is_and ? "&&" : "||",
                            right.text)) {
            cg_error(codegen, cg_token(codegen),
                     "condicao excede o limite de tamanho");
            return 0;
        }

        cg_copy_text(left.text, sizeof(left.text), combined);
    }

    *condition = left;
    return 1;
}

static int cg_emit_boundary(Codegen *codegen, int boundary)
{
    return cg_emit(codegen,
                   "if (_cbl_depth > 0 && _cbl_stop[_cbl_depth - 1] == %d) goto _cbl_dispatch;",
                   boundary);
}

static int cg_emit_record_unpack(Codegen *codegen, int file_index,
                                const char *record, int read_site)
{
    if (codegen->files[file_index].record_length == 0) {
        return 1;
    }
    if (!cg_emit(codegen, "if (_cbl_read_%d) {", read_site)) {
        return 0;
    }
    cg_indent(codegen);
    for (size_t i = 0; i < codegen->record_field_count; i++) {
        const CGRecordField *field = &codegen->record_fields[i];
        if (field->file_index != file_index) {
            continue;
        }
        char field_name[CG_TEXT_SIZE];
        cg_make_c_string(field->name, field_name, sizeof(field_name));
        if (!cg_emit(codegen,
                     "cobol_record_unpack(%s, %s, %zu, %zu);",
                     record, field_name, field->offset, field->length)) {
            return 0;
        }
    }
    cg_unindent(codegen);
    return cg_emit(codegen, "}");
}

static int cg_emit_record_pack(Codegen *codegen, int file_index,
                               const char *record)
{
    const CGFile *file = &codegen->files[file_index];
    if (file->record_length == 0) {
        return 1;
    }
    if (!cg_emit(codegen, "cobol_record_clear(%s, %zu);",
                 record, file->record_length)) {
        return 0;
    }
    for (size_t i = 0; i < codegen->record_field_count; i++) {
        const CGRecordField *field = &codegen->record_fields[i];
        if (field->file_index != file_index) {
            continue;
        }
        char field_name[CG_TEXT_SIZE];
        cg_make_c_string(field->name, field_name, sizeof(field_name));
        if (!cg_emit(codegen,
                     "cobol_record_pack(%s, %s, %zu, %zu);",
                     record, field_name, field->offset, field->length)) {
            return 0;
        }
    }
    return 1;
}

static size_t cg_group_storage(const Codegen *codegen, const char *name)
{
    size_t length = 0;
    for (size_t i = 0; i < codegen->group_field_count; i++) {
        const CGGroupField *field = &codegen->group_fields[i];
        if (cg_words_equal(field->group, name) &&
            length < field->offset + field->length) {
            length = field->offset + field->length;
        }
    }
    return length;
}

static int cg_emit_group_unpack(Codegen *codegen, const char *name,
                                const char *reference)
{
    for (size_t i = 0; i < codegen->group_field_count; i++) {
        const CGGroupField *field = &codegen->group_fields[i];
        if (!cg_words_equal(field->group, name) || field->filler) {
            continue;
        }
        char field_name[CG_TEXT_SIZE];
        cg_make_c_string(field->field, field_name, sizeof(field_name));
        if (!cg_emit(codegen, "cobol_record_unpack(%s, %s, %zu, %zu);",
                     reference, field_name, field->offset, field->length)) {
            return 0;
        }
    }
    return 1;
}

static int cg_emit_group_pack(Codegen *codegen, const char *name)
{
    char group[CG_TEXT_SIZE];
    cg_make_c_string(name, group, sizeof(group));
    size_t length = cg_group_storage(codegen, name);
    if (length == 0 ||
        !cg_emit(codegen, "cobol_record_clear(%s, %zu);", group, length)) {
        return length == 0;
    }
    for (size_t i = 0; i < codegen->group_field_count; i++) {
        const CGGroupField *field = &codegen->group_fields[i];
        if (!cg_words_equal(field->group, name)) {
            continue;
        }
        char field_name[CG_TEXT_SIZE];
        if (field->filler) {
            if (field->initial_value[0] == '\0') {
                continue;
            }
            cg_make_c_string(field->initial_value, field_name,
                             sizeof(field_name));
            if (!cg_emit(codegen,
                         "cobol_record_pack_value(%s, %s, %zu, %zu);",
                         group, field_name, field->offset, field->length)) {
                return 0;
            }
        } else {
            cg_make_c_string(field->field, field_name, sizeof(field_name));
            if (!cg_emit(codegen,
                         "cobol_record_pack(%s, %s, %zu, %zu);",
                         group, field_name, field->offset, field->length)) {
                return 0;
            }
        }
    }
    return 1;
}

static const char *cg_group_for_reference(const Codegen *codegen,
                                          const char *reference)
{
    char group[CG_TEXT_SIZE];
    for (size_t i = 0; i < codegen->group_field_count; i++) {
        cg_make_c_string(codegen->group_fields[i].group, group,
                         sizeof(group));
        if (strcmp(group, reference) == 0) {
            return codegen->group_fields[i].group;
        }
    }
    return NULL;
}

static const char *cg_group_for_expression(const Codegen *codegen,
                                           const char *expression)
{
    char group_expression[CG_TEXT_SIZE];
    char group[CG_TEXT_SIZE];

    for (size_t i = 0; i < codegen->group_field_count; i++) {
        cg_make_c_string(codegen->group_fields[i].group, group,
                         sizeof(group));

        if (!cg_format_text(group_expression, sizeof(group_expression),
                            "cobol_get(%s)", group)) {
            continue;
        }

        if (strcmp(group_expression, expression) == 0) {
            return codegen->group_fields[i].group;
        }
    }

    return NULL;
}

static int cg_parse_simple_value(Codegen *codegen, CGExpression *value)
{
    return cg_parse_expression(codegen, 1, value);
}

static int cg_parse_display(Codegen *codegen)
{
    const Token *command = cg_token(codegen);
    cg_advance(codegen);
    int count = 0;
    int no_advance = 0;
    while (!cg_is_type(codegen, TOK_EOF) &&
           !cg_is_type(codegen, TOK_PERIOD) &&
           !cg_is_type(codegen, TOK_AT) &&
           !cg_is_type(codegen, TOK_ELSE) &&
           !cg_is_type(codegen, TOK_WHEN) &&
           !cg_is_type(codegen, TOK_END_EVALUATE) &&
           !cg_is_type(codegen, TOK_END_SEARCH) &&
           !cg_is_io_handler(codegen) &&
           !(cg_is_type(codegen, TOK_AT) &&
             cg_lookahead(codegen)->type == TOK_END) &&
           !cg_is_word(codegen, "WITH") &&
           !cg_statement_start(codegen) &&
           !cg_is_word(codegen, "END-IF") &&
           !cg_is_word(codegen, "END-PERFORM")) {
        CGExpression value;
        if (!cg_parse_simple_value(codegen, &value)) {
            return 0;
        }
        const char *group = cg_group_for_expression(codegen, value.text);
        if (group != NULL && !cg_emit_group_pack(codegen, group)) {
            return 0;
        }
        if (!cg_emit(codegen, "cobol_display(%s);", value.text)) {
            cg_error(codegen, command, "falha ao gravar traducao de DISPLAY");
            return 0;
        }
        count++;
    }
    if (count == 0) {
        cg_error(codegen, command, "DISPLAY exige ao menos um operando");
        return 0;
    }
    if (cg_accept_word(codegen, "WITH")) {
        cg_accept_word(codegen, "NO");
        if (cg_accept_word(codegen, "ADVANCING")) {
            no_advance = 1;
        }
    }
    if (cg_accept_type(codegen, TOK_AT)) {
        cg_warning(codegen, command,
                   "posicionamento de tela em DISPLAY e ignorado no C");
        while (!cg_is_type(codegen, TOK_EOF) &&
               !cg_is_type(codegen, TOK_PERIOD) &&
               !cg_statement_start(codegen)) {
            cg_advance(codegen);
        }
    }
    if (!no_advance && !cg_emit(codegen, "putchar('\\n');")) {
        return 0;
    }
    return 1;
}

static int cg_parse_move(Codegen *codegen)
{
    const Token *command = cg_token(codegen);
    cg_advance(codegen);
    CGExpression source;
    if (!cg_parse_simple_value(codegen, &source)) {
        return 0;
    }
    const char *source_group =
        cg_group_for_expression(codegen, source.text);
    if (source_group != NULL &&
        !cg_emit_group_pack(codegen, source_group)) {
        return 0;
    }
    if (!cg_accept_type(codegen, TOK_TO)) {
        cg_error(codegen, cg_token(codegen), "esperado TO em MOVE");
        return 0;
    }
    int destinations = 0;
    while (!cg_is_type(codegen, TOK_EOF) &&
           !cg_is_type(codegen, TOK_PERIOD) &&
           !cg_statement_start(codegen) &&
           !cg_is_type(codegen, TOK_ELSE) &&
           !cg_is_type(codegen, TOK_WHEN) &&
           !cg_is_type(codegen, TOK_END_EVALUATE) &&
           !cg_is_io_handler(codegen) &&
           !cg_is_word(codegen, "END-IF") &&
           !cg_is_word(codegen, "END-PERFORM")) {
        char target[CG_TEXT_SIZE];
        if (!cg_parse_reference(codegen, target, 1)) {
            return 0;
        }
        if (!cg_emit(codegen, "cobol_set(%s, %s);", target, source.text)) {
            cg_error(codegen, command, "falha ao gravar traducao de MOVE");
            return 0;
        }
        const char *target_group =
            cg_group_for_reference(codegen, target);
        if (target_group != NULL &&
            !cg_emit_group_unpack(codegen, target_group, target)) {
            return 0;
        }
        destinations++;
        cg_accept_type(codegen, TOK_COMMA);
    }
    if (destinations == 0) {
        cg_error(codegen, command, "MOVE exige ao menos um destino");
        return 0;
    }
    return 1;
}

static int cg_parse_accept(Codegen *codegen)
{
    const Token *command = cg_token(codegen);
    cg_advance(codegen);
    char target[CG_TEXT_SIZE];
    if (!cg_parse_reference(codegen, target, 1)) {
        return 0;
    }
    if (!cg_emit(codegen, "cobol_accept(%s);", target)) {
        cg_error(codegen, command, "falha ao gravar traducao de ACCEPT");
        return 0;
    }
    const char *group = cg_group_for_reference(codegen, target);
    if (group != NULL && !cg_emit_group_unpack(codegen, group, target)) {
        return 0;
    }
    if (cg_accept_type(codegen, TOK_FROM)) {
        cg_warning(codegen, command,
                   "origem especial de ACCEPT nao e implementada no C");
        while (!cg_is_type(codegen, TOK_EOF) &&
               !cg_is_type(codegen, TOK_PERIOD) &&
               !cg_statement_start(codegen)) {
            cg_advance(codegen);
        }
    }
    return 1;
}

static int cg_parse_if(Codegen *codegen)
{
    const Token *command = cg_token(codegen);
    cg_advance(codegen);
    CGExpression condition;
    if (!cg_parse_condition(codegen, &condition)) {
        return 0;
    }
    cg_accept_word(codegen, "THEN");
    if (!cg_emit(codegen, "if (%s) {", condition.text)) {
        cg_error(codegen, command, "falha ao gravar traducao de IF");
        return 0;
    }
    cg_indent(codegen);
    if (!cg_parse_statements(codegen, 1, 1, 1, 1, 0)) {
        return 0;
    }
    cg_unindent(codegen);
    if (cg_accept_type(codegen, TOK_ELSE)) {
        if (!cg_emit(codegen, "} else {")) {
            return 0;
        }
        cg_indent(codegen);
        if (!cg_parse_statements(codegen, 0, 1, 1, 1, 0)) {
            return 0;
        }
        cg_unindent(codegen);
    }
    if (!cg_emit(codegen, "}")) {
        return 0;
    }
    cg_accept_type(codegen, TOK_END_IF);
    return 1;
}

static int cg_parse_return_label(Codegen *codegen, int site)
{
    return cg_emit(codegen, "_cbl_return_%d: ;", site);
}

static int cg_parse_perform_target(Codegen *codegen, int target_index)
{
    int site = ++codegen->return_site_count;
    int stop = cg_label_stop(codegen, (size_t)target_index);
    if (!cg_emit(codegen,
                 "if (_cbl_depth >= COBOL_PERFORM_DEPTH) return 1;")) {
        return 0;
    }
    if (!cg_emit(codegen, "_cbl_return_stack[_cbl_depth] = %d;", site) ||
        !cg_emit(codegen, "_cbl_stop[_cbl_depth] = %d;", stop) ||
        !cg_emit(codegen, "_cbl_depth++;") ||
        !cg_emit(codegen, "goto _cbl_label_%d;",
                 target_index)) {
        return 0;
    }
    return cg_parse_return_label(codegen, site);
}

static int cg_parse_perform(Codegen *codegen)
{
    const Token *command = cg_token(codegen);
    cg_advance(codegen);

    if (cg_accept_word(codegen, "VARYING")) {
        char counter[CG_TEXT_SIZE];

        if (!cg_parse_reference(codegen, counter, 1) ||
            !cg_accept_type(codegen, TOK_FROM)) {
            cg_error(codegen, cg_token(codegen),
                     "PERFORM VARYING exige FROM");
            return 0;
        }

        CGExpression from;

        if (!cg_parse_expression(codegen, 1, &from) ||
            !cg_accept_type(codegen, TOK_BY)) {
            cg_error(codegen, cg_token(codegen),
                     "PERFORM VARYING exige BY");
            return 0;
        }

        CGExpression step;

        if (!cg_parse_expression(codegen, 1, &step) ||
            !cg_accept_type(codegen, TOK_UNTIL)) {
            cg_error(codegen, cg_token(codegen),
                     "PERFORM VARYING exige UNTIL");
            return 0;
        }

        CGExpression condition;

        if (!cg_parse_condition(codegen, &condition)) {
            return 0;
        }

        if (!cg_make_numeric(&from) || !cg_make_numeric(&step)) {
            cg_error(codegen, command,
                     "expressao numerica de PERFORM excede o limite de tamanho");
            return 0;
        }

        if (!cg_emit(codegen, "cobol_set_number(%s, %s);", counter,
                     from.text) ||
            !cg_emit(codegen, "while (!(%s)) {", condition.text)) {
            return 0;
        }

        cg_indent(codegen);

        if (!cg_parse_statements(codegen, 0, 0, 1, 0, 0)) {
            return 0;
        }

        if (!cg_emit(codegen,
                     "cobol_set_number(%s, cobol_number(cobol_get(%s)) + (%s));",
                     counter, counter, step.text)) {
            return 0;
        }

        cg_unindent(codegen);

        if (!cg_emit(codegen, "}")) {
            return 0;
        }

        cg_accept_word(codegen, "END-PERFORM");
        return 1;
    }

    if (cg_accept_type(codegen, TOK_UNTIL)) {
        CGExpression condition;

        if (!cg_parse_condition(codegen, &condition) ||
            !cg_emit(codegen, "while (!(%s)) {", condition.text)) {
            return 0;
        }

        cg_indent(codegen);

        if (!cg_parse_statements(codegen, 0, 0, 1, 0, 0)) {
            return 0;
        }

        cg_unindent(codegen);

        if (!cg_emit(codegen, "}")) {
            return 0;
        }

        if (!cg_accept_word(codegen, "END-PERFORM")) {
            cg_error(codegen, command, "PERFORM inline exige END-PERFORM");
            return 0;
        }

        return 1;
    }

    if (cg_is_name(codegen)) {
        char target[CG_NAME_SIZE];
        cg_copy_text(target, sizeof(target), cg_token(codegen)->lexeme);
        cg_advance(codegen);

        int label_index = cg_label_index(codegen, target);

        if (label_index < 0) {
            cg_error(codegen, command,
                     "destino PERFORM '%s' nao encontrado", target);
            return 0;
        }

        if (cg_accept_type(codegen, TOK_UNTIL)) {
            CGExpression condition;

            if (!cg_parse_condition(codegen, &condition) ||
                !cg_emit(codegen, "while (!(%s)) {", condition.text)) {
                return 0;
            }

            cg_indent(codegen);

            if (!cg_parse_perform_target(codegen, label_index)) {
                return 0;
            }

            cg_unindent(codegen);
            return cg_emit(codegen, "}");
        }

        return cg_parse_perform_target(codegen, label_index);
    }

    if (!cg_emit(codegen, "{")) {
        return 0;
    }

    cg_indent(codegen);

    if (!cg_parse_statements(codegen, 0, 0, 1, 0, 0)) {
        return 0;
    }

    cg_unindent(codegen);
    return cg_emit(codegen, "}");
}

static int cg_parse_compute(Codegen *codegen)
{
    const Token *command = cg_token(codegen);
    cg_advance(codegen);

    char target[CG_TEXT_SIZE];

    if (!cg_parse_reference(codegen, target, 1)) {
        return 0;
    }

    cg_accept_word(codegen, "ROUNDED");

    if (!cg_accept_type(codegen, TOK_EQUAL)) {
        cg_error(codegen, cg_token(codegen), "esperado '=' em COMPUTE");
        return 0;
    }

    CGExpression expression;

    if (!cg_parse_expression(codegen, 1, &expression)) {
        return 0;
    }

    if (!cg_make_numeric(&expression)) {
        cg_error(codegen, command,
                 "expressao numerica de COMPUTE excede o limite de tamanho");
        return 0;
    }

    if (!cg_emit(codegen, "cobol_set_number(%s, %s);", target,
                 expression.text)) {
        cg_error(codegen, command, "falha ao gravar traducao de COMPUTE");
        return 0;
    }

    return 1;
}


static int cg_parse_arithmetic(Codegen *codegen)
{
    const Token *command = cg_token(codegen);
    TokenType operation = command->type;
    cg_advance(codegen);

    CGExpression value;
    if (!cg_parse_expression(codegen, 1, &value)) {
        return 0;
    }

    if (!cg_make_numeric(&value)) {
        cg_error(codegen, command,
                 "expressao numerica excede o limite de tamanho");
        return 0;
    }

    TokenType destination_clause =
        operation == TOK_ADD ? TOK_TO :
        operation == TOK_SUBTRACT ? TOK_FROM :
        operation == TOK_MULTIPLY ? TOK_BY : TOK_INTO;

    if (!cg_accept_type(codegen, destination_clause)) {
        cg_error(codegen, cg_token(codegen),
                 "clausula destino ausente em operacao aritmetica");
        return 0;
    }

    char receivers[16][CG_TEXT_SIZE];
    size_t receiver_count = 0;

    while (!cg_is_type(codegen, TOK_EOF) &&
           !cg_is_type(codegen, TOK_PERIOD) &&
           !cg_statement_start(codegen) &&
           !cg_is_type(codegen, TOK_ELSE) &&
           !cg_is_type(codegen, TOK_WHEN) &&
           !cg_is_type(codegen, TOK_END_EVALUATE) &&
           !cg_is_io_handler(codegen) &&
           !cg_is_word(codegen, "GIVING") &&
           !cg_is_word(codegen, "REMAINDER") &&
           !cg_is_word(codegen, "ON") &&
           !cg_is_word(codegen, "NOT") &&
           !cg_is_word(codegen, "END-IF") &&
           !cg_is_word(codegen, "END-PERFORM")) {

        if (receiver_count == sizeof(receivers) / sizeof(receivers[0])) {
            cg_error(codegen, cg_token(codegen),
                     "demasiados destinos em operacao aritmetica");
            return 0;
        }

        if (!cg_parse_reference(codegen, receivers[receiver_count], 1)) {
            return 0;
        }

        receiver_count++;
        cg_accept_type(codegen, TOK_COMMA);
    }

    if (receiver_count == 0) {
        cg_error(codegen, command, "operacao aritmetica exige destino");
        return 0;
    }

    int giving = cg_accept_word(codegen, "GIVING");
    char giving_targets[16][CG_TEXT_SIZE];
    size_t giving_count = 0;

    if (giving) {
        while (!cg_is_type(codegen, TOK_EOF) &&
               !cg_is_type(codegen, TOK_PERIOD) &&
               !cg_statement_start(codegen) &&
               !cg_is_word(codegen, "REMAINDER") &&
               !cg_is_word(codegen, "ON") &&
               !cg_is_word(codegen, "NOT") &&
               !cg_is_word(codegen, "END-IF") &&
               !cg_is_word(codegen, "END-PERFORM")) {

            if (giving_count == sizeof(giving_targets) /
                                    sizeof(giving_targets[0])) {
                cg_error(codegen, cg_token(codegen),
                         "demasiados destinos GIVING");
                return 0;
            }

            if (!cg_parse_reference(codegen, giving_targets[giving_count],
                                    1)) {
                return 0;
            }

            giving_count++;
            cg_accept_type(codegen, TOK_COMMA);
        }

        if (giving_count == 0) {
            cg_error(codegen, command, "clausula GIVING exige destino");
            return 0;
        }
    }

    char remainder_target[CG_TEXT_SIZE];
    int has_remainder = cg_accept_word(codegen, "REMAINDER");

    if (has_remainder) {
        if (operation != TOK_DIVIDE || !giving ||
            !cg_parse_reference(codegen, remainder_target, 1)) {
            cg_error(codegen, cg_token(codegen),
                     "REMAINDER exige DIVIDE GIVING e um destino");
            return 0;
        }
    }

    if (!giving) {
        const char *operator =
            operation == TOK_ADD ? "+" :
            operation == TOK_SUBTRACT ? "-" :
            operation == TOK_MULTIPLY ? "*" : "/";

        for (size_t i = 0; i < receiver_count; i++) {
            if (!cg_emit(codegen,
                         "cobol_set_number(%s, cobol_number(cobol_get(%s)) %s (%s));",
                         receivers[i], receivers[i], operator, value.text)) {
                return 0;
            }
        }
    } else {
        char expression[CG_TEXT_SIZE];
        size_t expression_length = 0;

        if (operation == TOK_ADD) {
            if (!cg_format_text(expression, sizeof(expression), "(%s",
                                value.text)) {
                goto expression_too_long;
            }
        } else if (operation == TOK_SUBTRACT) {
            if (!cg_format_text(expression, sizeof(expression),
                                "(cobol_number(cobol_get(%s))",
                                receivers[0])) {
                goto expression_too_long;
            }
        } else if (operation == TOK_MULTIPLY) {
            if (receiver_count != 1) {
                cg_error(codegen, command,
                         "MULTIPLY GIVING exige um unico destino BY");
                return 0;
            }

            if (!cg_format_text(expression, sizeof(expression),
                                "((%s) * cobol_number(cobol_get(%s)))",
                                value.text, receivers[0])) {
                goto expression_too_long;
            }
        } else {
            if (receiver_count != 1) {
                cg_error(codegen, command,
                         "DIVIDE GIVING exige um unico destino INTO");
                return 0;
            }

            if (!cg_format_text(expression, sizeof(expression),
                                "(cobol_number(cobol_get(%s)) / (%s))",
                                receivers[0], value.text)) {
                goto expression_too_long;
            }
        }

        expression_length = strlen(expression);

        if (operation == TOK_ADD || operation == TOK_SUBTRACT) {
            for (size_t i = operation == TOK_ADD ? 0 : 1;
                 i < receiver_count; i++) {

                int written = snprintf(
                    expression + expression_length,
                    sizeof(expression) - expression_length,
                    " %s cobol_number(cobol_get(%s))",
                    "+", receivers[i]);

                if (written < 0 ||
                    (size_t)written >= sizeof(expression) -
                                           expression_length) {
                    goto expression_too_long;
                }

                expression_length += (size_t)written;
            }

            if (operation == TOK_SUBTRACT) {
                int written = snprintf(
                    expression + expression_length,
                    sizeof(expression) - expression_length,
                    " - (%s)", value.text);

                if (written < 0 ||
                    (size_t)written >= sizeof(expression) -
                                           expression_length) {
                    goto expression_too_long;
                }

                expression_length += (size_t)written;
            }

            if (!cg_format_text(expression + expression_length,
                                sizeof(expression) - expression_length,
                                ")")) {
                goto expression_too_long;
            }
        }

        for (size_t i = 0; i < giving_count; i++) {
            if (!cg_emit(codegen, "cobol_set_number(%s, %s);",
                         giving_targets[i], expression)) {
                return 0;
            }
        }

        if (has_remainder &&
            !cg_emit(codegen,
                     "cobol_set_number(%s, cobol_number(cobol_get(%s)) - ((long)(%s) * (%s)));",
                     remainder_target, receivers[0], expression, value.text)) {
            return 0;
        }
    }

    return 1;

expression_too_long:
    cg_error(codegen, command,
             "expressao aritmetica GIVING excede o limite suportado");
    return 0;
}


static int cg_parse_open(Codegen *codegen)
{
    const Token *command = cg_token(codegen);
    cg_advance(codegen);
    do {
        const Token *mode_token = cg_token(codegen);
        char mode[16];
        cg_copy_text(mode, sizeof(mode), mode_token->lexeme);
        cg_uppercase(mode);
        cg_advance(codegen);
        const char *c_mode = strcmp(mode, "INPUT") == 0 ? "r" :
                             strcmp(mode, "OUTPUT") == 0 ? "w" :
                             strcmp(mode, "EXTEND") == 0 ? "a" : "r+";
        int found = 0;
        while (cg_is_name(codegen) && !cg_statement_start(codegen) &&
               !cg_is_word(codegen, "INPUT") &&
               !cg_is_word(codegen, "OUTPUT") &&
               !cg_is_word(codegen, "I-O") &&
               !cg_is_word(codegen, "EXTEND")) {
            char file_name[CG_NAME_SIZE];
            cg_copy_text(file_name, sizeof(file_name), cg_token(codegen)->lexeme);
            int file_index = cg_file_index(codegen, file_name);
            if (file_index < 0) {
                cg_error(codegen, cg_token(codegen),
                         "arquivo '%s' nao encontrado para OPEN", file_name);
                return 0;
            }
            char c_name[CG_TEXT_SIZE];
            char c_path[CG_TEXT_SIZE];
            cg_make_c_string(file_name, c_name, sizeof(c_name));
            cg_make_c_string(codegen->files[file_index].path, c_path,
                             sizeof(c_path));
            if (!cg_emit(codegen, "cobol_open(%s, %s, \"%s\");",
                         c_name, c_path, c_mode)) {
                return 0;
            }
            cg_advance(codegen);
            found++;
        }
        if (found == 0) {
            cg_error(codegen, command, "OPEN exige nome de arquivo");
            return 0;
        }
    } while (cg_is_word(codegen, "INPUT") ||
             cg_is_word(codegen, "OUTPUT") ||
             cg_is_word(codegen, "I-O") ||
             cg_is_word(codegen, "EXTEND"));
    return 1;
}

static int cg_parse_close(Codegen *codegen)
{
    const Token *command = cg_token(codegen);
    cg_advance(codegen);
    int count = 0;
    while (cg_is_name(codegen) && !cg_statement_start(codegen)) {
        char name[CG_NAME_SIZE];
        cg_copy_text(name, sizeof(name), cg_token(codegen)->lexeme);
        if (cg_file_index(codegen, name) < 0) {
            cg_error(codegen, cg_token(codegen),
                     "arquivo '%s' nao encontrado para CLOSE", name);
            return 0;
        }
        char quoted[CG_TEXT_SIZE];
        cg_make_c_string(name, quoted, sizeof(quoted));
        if (!cg_emit(codegen, "cobol_close(%s);", quoted)) {
            return 0;
        }
        cg_advance(codegen);
        count++;
    }
    if (count == 0) {
        cg_error(codegen, command, "CLOSE exige nome de arquivo");
        return 0;
    }
    return 1;
}

static int cg_is_read_end(const Codegen *codegen)
{
    return cg_is_word(codegen, "END-READ") ||
           (cg_is_type(codegen, TOK_END) &&
            cg_words_equal(cg_lookahead(codegen)->lexeme, "READ"));
}

static int cg_parse_read(Codegen *codegen)
{
    const Token *command = cg_token(codegen);
    cg_advance(codegen);
    if (!cg_is_name(codegen)) {
        cg_error(codegen, command, "READ exige nome de arquivo");
        return 0;
    }
    char file_name[CG_NAME_SIZE];
    cg_copy_text(file_name, sizeof(file_name), cg_token(codegen)->lexeme);
    cg_advance(codegen);
    int file_index = cg_file_index(codegen, file_name);
    if (file_index < 0) {
        cg_error(codegen, command, "arquivo '%s' nao encontrado para READ",
                 file_name);
        return 0;
    }
    cg_accept_type(codegen, TOK_RECORD);

    char target[CG_TEXT_SIZE];
    if (cg_accept_type(codegen, TOK_INTO)) {
        if (!cg_parse_reference(codegen, target, 1)) {
            return 0;
        }
    } else {
        const char *record = codegen->files[file_index].record;
        if (record[0] == '\0') {
            cg_error(codegen, command,
                     "FD de '%s' nao contem registro 01", file_name);
            return 0;
        }
        cg_make_c_string(record, target, sizeof(target));
    }

    int read_site = ++codegen->read_site_count;
    if (!cg_emit(codegen, "int _cbl_read_%d = cobol_read(\"%s\", %s);",
                 read_site, file_name, target)) {
        return 0;
    }
    if (codegen->files[file_index].record[0] != '\0') {
        char record[CG_TEXT_SIZE];
        cg_make_c_string(codegen->files[file_index].record, record,
                         sizeof(record));
        if (strcmp(target, record) == 0 &&
            !cg_emit_record_unpack(codegen, file_index, target, read_site)) {
            return 0;
        }
    }
    while (!cg_is_type(codegen, TOK_EOF) &&
           !cg_is_type(codegen, TOK_PERIOD) &&
           !cg_is_read_end(codegen) &&
           !cg_is_word(codegen, "END-IF")) {
        if (cg_accept_type(codegen, TOK_AT)) {
            if (!cg_accept_type(codegen, TOK_END)) {
                cg_error(codegen, cg_token(codegen),
                         "esperado END apos AT em READ");
                return 0;
            }
            if (!cg_emit(codegen, "if (!_cbl_read_%d) {", read_site)) {
                return 0;
            }
            cg_indent(codegen);
            if (!cg_parse_statements(codegen, 0, 0, 0, 1, 0)) {
                return 0;
            }
            cg_unindent(codegen);
            if (!cg_emit(codegen, "}")) {
                return 0;
            }
        } else if (cg_accept_type(codegen, TOK_NOT)) {
            if (!cg_accept_type(codegen, TOK_AT) ||
                !cg_accept_type(codegen, TOK_END)) {
                cg_error(codegen, cg_token(codegen),
                         "esperado NOT AT END em READ");
                return 0;
            }
            if (!cg_emit(codegen, "if (_cbl_read_%d) {", read_site)) {
                return 0;
            }
            cg_indent(codegen);
            if (!cg_parse_statements(codegen, 0, 0, 0, 1, 0)) {
                return 0;
            }
            cg_unindent(codegen);
            if (!cg_emit(codegen, "}")) {
                return 0;
            }
        } else if (cg_statement_start(codegen)) {
            int errors_before = codegen->errors;
            if (!cg_parse_statement(codegen)) {
                if (codegen->errors == errors_before) {
                    cg_error(codegen, cg_token(codegen),
                             "instrucao interrompida sem diagnostico");
                }
                return 0;
            }
        } else {
            cg_error(codegen, cg_token(codegen),
                     "clausula READ nao suportada");
            return 0;
        }
    }
    if (cg_accept_word(codegen, "END-READ")) {
        return 1;
    }
    if (cg_is_type(codegen, TOK_END)) {
        cg_advance(codegen);
        return cg_accept_word(codegen, "READ");
    }
    return 1;
}


static int cg_parse_write(Codegen *codegen)
{
    const Token *command = cg_token(codegen);
    cg_advance(codegen);

    if (!cg_is_name(codegen)) {
        cg_error(codegen, command, "WRITE exige nome de registro");
        return 0;
    }

    char record[CG_NAME_SIZE];
    cg_copy_text(record, sizeof(record), cg_token(codegen)->lexeme);
    cg_advance(codegen);

    CGExpression value;
    int from_supplied = cg_accept_word(codegen, "FROM");

    if (from_supplied) {
        if (!cg_parse_simple_value(codegen, &value)) {
            return 0;
        }
    } else {
        char quoted[CG_TEXT_SIZE];
        cg_make_c_string(record, quoted, sizeof(quoted));

        if (!cg_format_text(value.text, sizeof(value.text),
                            "cobol_get(%s)", quoted)) {
            cg_error(codegen, command,
                     "referencia de registro excede o limite de tamanho");
            return 0;
        }

        value.is_string = 1;
    }

    int file_index = cg_file_index(codegen, record);

    if (file_index < 0 || codegen->files[file_index].record[0] == '\0') {
        cg_error(codegen, command,
                 "registro '%s' nao associado a um FD", record);
        return 0;
    }

    if (!from_supplied && codegen->files[file_index].record[0] != '\0') {
        char record_name[CG_TEXT_SIZE];

        cg_make_c_string(codegen->files[file_index].record, record_name,
                         sizeof(record_name));

        if (!cg_emit_record_pack(codegen, file_index, record_name)) {
            return 0;
        }

        if (!cg_format_text(value.text, sizeof(value.text),
                            "cobol_get(%s)", record_name)) {
            cg_error(codegen, command,
                     "referencia de registro excede o limite de tamanho");
            return 0;
        }
    }

    char file_name[CG_TEXT_SIZE];

    cg_make_c_string(codegen->files[file_index].name, file_name,
                     sizeof(file_name));

    if (!cg_emit(codegen, "cobol_write(%s, %s);", file_name, value.text)) {
        return 0;
    }

    if (cg_is_type(codegen, TOK_INVALID) || cg_is_type(codegen, TOK_NOT)) {
        cg_warning(codegen, command,
                   "tratamento INVALID KEY de WRITE e ignorado no C");

        while (!cg_is_type(codegen, TOK_EOF) &&
               !cg_is_type(codegen, TOK_PERIOD) &&
               !cg_statement_start(codegen)) {
            cg_advance(codegen);
        }
    }

    cg_accept_word(codegen, "END-WRITE");
    return 1;
}



static int cg_parse_evaluate(Codegen *codegen)
{
    const Token *command = cg_token(codegen);
    cg_advance(codegen);

    CGExpression selector;
    if (!cg_parse_expression(codegen, 1, &selector)) {
        return 0;
    }

    int first = 1;

    while (cg_accept_type(codegen, TOK_WHEN)) {
        if (cg_accept_word(codegen, "OTHER")) {
            if (!cg_emit(codegen, first ? "{ " : "} else {")) {
                return 0;
            }
        } else {
            const char *operator = NULL;
            int errors_before = codegen->errors;
            int has_relation = cg_parse_relation(codegen, &operator);

            char condition[CG_TEXT_SIZE];

            if (has_relation &&
                (strcmp(operator, "IS NUMERIC") == 0 ||
                 strcmp(operator, "IS NOT NUMERIC") == 0)) {

                if (!cg_format_text(
                        condition, sizeof(condition),
                        strcmp(operator, "IS NUMERIC") == 0
                            ? "cobol_is_numeric(%s)"
                            : "!cobol_is_numeric(%s)",
                        selector.text)) {
                    goto condition_too_long;
                }

            } else if (has_relation) {
                CGExpression value;

                if (!cg_parse_expression(codegen, 1, &value)) {
                    return 0;
                }

                if (strcmp(operator, "==") == 0 ||
                    strcmp(operator, "!=") == 0) {

                    if (!cg_format_text(
                            condition, sizeof(condition),
                            "(cobol_compare(%s,%s) %s 0)",
                            selector.text, value.text, operator)) {
                        goto condition_too_long;
                    }

                } else {
                    if (!cg_format_text(
                            condition, sizeof(condition),
                            "(cobol_number(%s) %s cobol_number(%s))",
                            selector.text, operator, value.text)) {
                        goto condition_too_long;
                    }
                }

            } else {
                if (codegen->errors != errors_before) {
                    return 0;
                }

                CGExpression value;

                if (!cg_parse_expression(codegen, 1, &value)) {
                    return 0;
                }

                if (!cg_format_text(
                        condition, sizeof(condition),
                        "cobol_compare(%s,%s) == 0",
                        selector.text, value.text)) {
                    goto condition_too_long;
                }
            }

            if (!cg_emit(codegen, "%sif (%s) {",
                         first ? "" : "} else ", condition)) {
                return 0;
            }
        }

        cg_indent(codegen);

        if (!cg_parse_statements(codegen, 0, 0, 0, 1, 1)) {
            return 0;
        }

        cg_unindent(codegen);
        first = 0;
    }

    if (first) {
        cg_error(codegen, command, "EVALUATE exige clausula WHEN");
        return 0;
    }

    if (!cg_emit(codegen, "}")) {
        return 0;
    }

    if (!cg_accept_type(codegen, TOK_END_EVALUATE)) {
        cg_error(codegen, command, "EVALUATE exige END-EVALUATE");
        return 0;
    }

    return 1;

condition_too_long:
    cg_error(codegen, command,
             "condicao de EVALUATE excede o limite de tamanho");
    return 0;
}



static int cg_parse_inspect(Codegen *codegen)
{
    const Token *command = cg_token(codegen);
    cg_advance(codegen);

    char target[CG_TEXT_SIZE] = "";
    CGExpression source;

    if (cg_is_word(codegen, "FUNCTION")) {
        if (!cg_parse_simple_value(codegen, &source)) {
            return 0;
        }
    } else {
        if (!cg_parse_reference(codegen, target, 1)) {
            return 0;
        }

        if (!cg_format_text(source.text, sizeof(source.text),
                            "cobol_get(%s)", target)) {
            cg_error(codegen, command,
                     "referencia INSPECT excede o limite de tamanho");
            return 0;
        }

        source.is_string = 1;
    }

    if (cg_accept_word(codegen, "TALLYING")) {
        char tally_target[CG_TEXT_SIZE];

        if (!cg_parse_reference(codegen, tally_target, 1)) {
            return 0;
        }

        int clauses = 0;

        while (cg_accept_word(codegen, "FOR")) {
            int mode = 0;

            if (cg_accept_word(codegen, "LEADING")) {
                mode = 1;
            } else if (cg_accept_word(codegen, "TRAILING")) {
                mode = 2;
            } else if (!cg_accept_word(codegen, "ALL")) {
                cg_error(codegen, cg_token(codegen),
                         "INSPECT TALLYING exige ALL, LEADING ou TRAILING");
                return 0;
            }

            CGExpression pattern;

            if (!cg_parse_simple_value(codegen, &pattern) ||
                !cg_emit(codegen,
                         "cobol_set_number(%s, cobol_number(cobol_get(%s)) + "
                         "(double)cobol_count(%s, %s, %d));",
                         tally_target, tally_target, source.text,
                         pattern.text, mode)) {
                return 0;
            }

            clauses++;
        }

        if (clauses == 0) {
            cg_error(codegen, command,
                     "INSPECT TALLYING exige clausula FOR");
            return 0;
        }

    } else if (cg_accept_word(codegen, "REPLACING")) {
        if (target[0] == '\0') {
            cg_error(codegen, command,
                     "INSPECT REPLACING exige identificador");
            return 0;
        }

        if (!cg_accept_word(codegen, "ALL")) {
            cg_error(codegen, cg_token(codegen),
                     "INSPECT REPLACING suporta apenas ALL");
            return 0;
        }

        CGExpression from;
        CGExpression to;

        if (!cg_parse_simple_value(codegen, &from) ||
            !cg_accept_type(codegen, TOK_BY) ||
            !cg_parse_simple_value(codegen, &to)) {
            cg_error(codegen, command,
                     "INSPECT REPLACING exige padrao BY substituicao");
            return 0;
        }

        if (!cg_emit(codegen,
                     "cobol_set(%s, cobol_replace_all(cobol_get(%s), %s, %s));",
                     target, target, from.text, to.text)) {
            return 0;
        }

    } else {
        cg_error(codegen, command,
                 "INSPECT exige TALLYING ou REPLACING");
        return 0;
    }

    cg_accept_word(codegen, "END-INSPECT");
    return 1;
}


static int cg_parse_statement(Codegen *codegen)
{
    const Token *command = cg_token(codegen);
    if (cg_accept_type(codegen, TOK_DISPLAY)) {
        codegen->position--;
        return cg_parse_display(codegen);
    }
    if (cg_accept_type(codegen, TOK_MOVE)) {
        codegen->position--;
        return cg_parse_move(codegen);
    }
    if (cg_accept_type(codegen, TOK_ACCEPT)) {
        codegen->position--;
        return cg_parse_accept(codegen);
    }
    if (cg_accept_type(codegen, TOK_IF)) {
        codegen->position--;
        return cg_parse_if(codegen);
    }
    if (cg_accept_type(codegen, TOK_PERFORM)) {
        codegen->position--;
        return cg_parse_perform(codegen);
    }
    if (cg_accept_type(codegen, TOK_COMPUTE)) {
        codegen->position--;
        return cg_parse_compute(codegen);
    }
    if (cg_is_type(codegen, TOK_ADD) || cg_is_type(codegen, TOK_SUBTRACT) ||
        cg_is_type(codegen, TOK_MULTIPLY) || cg_is_type(codegen, TOK_DIVIDE)) {
        return cg_parse_arithmetic(codegen);
    }
    if (cg_accept_type(codegen, TOK_OPEN)) {
        codegen->position--;
        return cg_parse_open(codegen);
    }
    if (cg_accept_type(codegen, TOK_CLOSE)) {
        codegen->position--;
        return cg_parse_close(codegen);
    }
    if (cg_accept_type(codegen, TOK_READ)) {
        codegen->position--;
        return cg_parse_read(codegen);
    }
    if (cg_accept_type(codegen, TOK_WRITE)) {
        codegen->position--;
        return cg_parse_write(codegen);
    }
    if (cg_accept_word(codegen, "INSPECT")) {
        codegen->position--;
        return cg_parse_inspect(codegen);
    }
    if (cg_accept_type(codegen, TOK_STOP)) {
        cg_accept_type(codegen, TOK_RUN);
        return cg_emit(codegen, "return 0;");
    }
    if (cg_accept_word(codegen, "GOBACK")) {
        return cg_emit(codegen, "return 0;");
    }
    if (cg_accept_word(codegen, "GO")) {
        if (!cg_accept_type(codegen, TOK_TO) || !cg_is_name(codegen)) {
            cg_error(codegen, command, "GO TO exige destino");
            return 0;
        }
        char target[CG_NAME_SIZE];
        cg_copy_text(target, sizeof(target), cg_token(codegen)->lexeme);
        int label_index = cg_label_index(codegen, target);
        cg_advance(codegen);
        if (label_index < 0) {
            cg_error(codegen, command, "destino GO TO '%s' nao encontrado",
                     target);
            return 0;
        }
        return cg_emit(codegen, "goto _cbl_label_%d;", label_index);
    }
    if (cg_accept_word(codegen, "CONTINUE")) {
        return cg_emit(codegen, ";");
    }
    if (cg_accept_word(codegen, "EXIT")) {
        if (cg_accept_word(codegen, "PERFORM")) {
            return cg_emit(codegen, "break;");
        }
        int exits_paragraph = cg_accept_word(codegen, "PARAGRAPH");
        int exits_section = cg_accept_word(codegen, "SECTION");
        if (!exits_paragraph && !exits_section) {
            return cg_emit(codegen, ";");
        }
        cg_warning(codegen, command,
                   "EXIT PARAGRAPH/SECTION usa despacho de PERFORM");
        return cg_emit(codegen, "goto _cbl_dispatch;");
    }
    if (cg_accept_word(codegen, "INITIALIZE")) {
        char key[CG_TEXT_SIZE];
        if (!cg_parse_reference(codegen, key, 0)) {
            return 0;
        }
        if (!cg_emit(codegen, "cobol_initialize(%s);", key)) {
            return 0;
        }
        while (!cg_is_type(codegen, TOK_PERIOD) &&
               !cg_statement_start(codegen)) {
            cg_advance(codegen);
        }
        return 1;
    }
    if (cg_accept_word(codegen, "SET")) {
        char target[CG_TEXT_SIZE];
        if (!cg_parse_reference(codegen, target, 1) ||
            !cg_accept_type(codegen, TOK_TO)) {
            cg_error(codegen, command, "SET exige destino TO valor");
            return 0;
        }
        CGExpression value;
        if (!cg_parse_simple_value(codegen, &value)) {
            return 0;
        }
        return cg_emit(codegen, "cobol_set(%s, %s);", target, value.text);
    }
    if (cg_accept_word(codegen, "EVALUATE")) {
        codegen->position--;
        return cg_parse_evaluate(codegen);
    }
    if (cg_accept_word(codegen, "EXEC")) {
        cg_warning(codegen, command,
                   "bloco EXEC externo e omitido do codigo C");
        while (!cg_is_type(codegen, TOK_EOF) &&
               !cg_is_word(codegen, "END-EXEC")) {
            cg_advance(codegen);
        }
        return cg_accept_word(codegen, "END-EXEC");
    }
    if (cg_accept_word(codegen, "CALL")) {
        char program[CG_NAME_SIZE];
        const Token *program_token = cg_token(codegen);
        if (cg_is_type(codegen, TOK_ALPHANUMERIC_LITERAL) ||
            cg_is_name(codegen)) {
            cg_copy_text(program, sizeof(program), program_token->lexeme);
            size_t length = strlen(program);
            if (program_token->type == TOK_ALPHANUMERIC_LITERAL &&
                length >= 2) {
                program[length - 1] = '\0';
                memmove(program, program + 1, length - 1);
            }
            cg_uppercase(program);
            cg_advance(codegen);
        } else {
            cg_error(codegen, command, "CALL exige nome de subprograma");
            return 0;
        }
        if (!cg_words_equal(program, "PROGDATA")) {
            cg_error(codegen, command,
                     "subprograma CALL '%s' ainda nao e suportado",
                     program);
            return 0;
        }
        if (!cg_accept_word(codegen, "USING")) {
            cg_error(codegen, command,
                     "CALL PROGDATA exige USING COD001A-REGISTRO");
            return 0;
        }
        if (cg_accept_word(codegen, "BY") &&
            !cg_accept_word(codegen, "REFERENCE")) {
            cg_error(codegen, command,
                     "CALL PROGDATA suporta somente BY REFERENCE");
            return 0;
        }
        char argument[CG_TEXT_SIZE];
        if (!cg_parse_reference(codegen, argument, 0) ||
            strcmp(argument, "\"COD001A-REGISTRO\"") != 0) {
            cg_error(codegen, command,
                     "CALL PROGDATA exige o grupo COD001A-REGISTRO");
            return 0;
        }
        cg_accept_word(codegen, "END-CALL");
        return cg_emit(codegen,
                       "cobol_set_number(\"RETURN-CODE\", cobol_call_progdata(%s));",
                       argument);
    }

    cg_error(codegen, command, "instrucao '%s' ainda nao e suportada pelo gerador C",
             command->lexeme != NULL ? command->lexeme :
             token_type_to_string(command->type));
    return 0;
}

static int cg_is_io_handler(const Codegen *codegen)
{
    return cg_is_type(codegen, TOK_NOT) &&
           (cg_lookahead(codegen)->type == TOK_AT ||
            cg_words_equal(cg_lookahead(codegen)->lexeme, "INVALID"));
}

static int cg_is_label_header(const Codegen *codegen)
{
    if (codegen->position >= codegen->token_count) {
        return 0;
    }
    for (size_t i = 0; i < codegen->label_count; i++) {
        if (codegen->labels[i].token_index == (int)codegen->position) {
            return 1;
        }
    }
    return 0;
}

static int cg_parse_statements(Codegen *codegen, int stop_else,
                               int stop_end_if, int stop_end_perform,
                               int stop_io_handler, int stop_evaluate)
{
    while (!cg_is_type(codegen, TOK_EOF) &&
           !cg_is_type(codegen, TOK_PERIOD) &&
           !cg_is_label_header(codegen) &&
           !(stop_else && cg_is_type(codegen, TOK_ELSE)) &&
           !(stop_end_if && cg_is_type(codegen, TOK_END_IF)) &&
           !(stop_end_perform && cg_is_word(codegen, "END-PERFORM")) &&
           !(stop_io_handler && cg_is_io_handler(codegen)) &&
           !(stop_evaluate &&
             (cg_is_type(codegen, TOK_WHEN) ||
              cg_is_type(codegen, TOK_END_EVALUATE))) &&
           !cg_is_read_end(codegen)) {
        if (!cg_statement_start(codegen)) {
            cg_error(codegen, cg_token(codegen),
                     "token inesperado em corpo de procedimento: %s",
                     cg_token(codegen)->lexeme != NULL
                         ? cg_token(codegen)->lexeme : "");
            return 0;
        }
        if (!cg_parse_statement(codegen)) {
            return 0;
        }
    }
    return 1;
}

static int cg_emit_initializers(Codegen *codegen)
{
    for (size_t i = 0; i < codegen->variable_count; i++) {
        char key[CG_TEXT_SIZE];
        char value[CG_TEXT_SIZE];
        cg_make_c_string(codegen->variables[i].key, key, sizeof(key));
        cg_make_c_string(codegen->variables[i].initial_value,
                         value, sizeof(value));
        if (!cg_emit(codegen, "cobol_set(%s, %s);", key, value)) {
            return 0;
        }
    }
    return 1;
}

static int cg_emit_return_dispatch(Codegen *codegen)
{
    if (!cg_emit(codegen, "return 0;") ||
        !cg_emit(codegen, "_cbl_dispatch:") ||
        !cg_emit(codegen, "if (_cbl_depth == 0) return 0;") ||
        !cg_emit(codegen, "switch (_cbl_return_stack[--_cbl_depth]) {")) {
        return 0;
    }
    cg_indent(codegen);
    for (int site = 1; site <= codegen->return_site_count; site++) {
        if (!cg_emit(codegen, "case %d: goto _cbl_return_%d;", site, site)) {
            return 0;
        }
    }
    if (!cg_emit(codegen, "default: return 1;")) {
        return 0;
    }
    cg_unindent(codegen);
    return cg_emit(codegen, "}");
}

static int cg_parse_procedure(Codegen *codegen, size_t start)
{
    codegen->position = start;
    if (fputs("int main(void) {\n"
               "    int _cbl_depth = 0;\n"
    "    int _cbl_return_stack[COBOL_PERFORM_DEPTH] = {0};\n"
    "    int _cbl_stop[COBOL_PERFORM_DEPTH] = {0};\n"
               "    (void)cobol_power; (void)cobol_index; (void)cobol_open;\n"
               "    (void)cobol_close; (void)cobol_read; (void)cobol_write;\n"
    "    (void)cobol_initialize; (void)cobol_dispatch_file_error;\n"
    "    (void)cobol_get; (void)cobol_set_number;\n"
    "    (void)cobol_truth; (void)cobol_accept;\n"
    "    (void)cobol_number; (void)cobol_record_clear;\n"
    "    (void)cobol_record_pack; (void)cobol_record_pack_value;\n"
    "    (void)cobol_record_unpack;\n"
    "    (void)cobol_display; (void)cobol_integer;\n"
    "    (void)cobol_mod; (void)cobol_ord; (void)cobol_reverse;\n"
    "    (void)cobol_random; (void)cobol_integer_of_date;\n"
    "    (void)cobol_count; (void)cobol_replace_all;\n"
    "    (void)cobol_is_numeric; (void)cobol_call_progdata;\n",
               codegen->output) == EOF) {
        cg_error(codegen, cg_token(codegen),
                 "falha ao iniciar funcao main em C");
        return 0;
    }
    codegen->indent = 1;
    for (size_t i = 0; i < codegen->label_count; i++) {
        if (!cg_emit(codegen, "if (0) goto _cbl_label_%d;", (int)i)) {
            cg_error(codegen, cg_token(codegen),
                     "falha ao registrar rotulos de procedimento");
            return 0;
        }
    }
    if (!cg_emit_initializers(codegen)) {
        cg_error(codegen, cg_token(codegen),
                 "falha ao emitir inicializacao de dados");
        return 0;
    }

    while (!cg_is_type(codegen, TOK_EOF) &&
           !cg_is_type(codegen, TOK_END_PROGRAM) &&
           !(cg_is_type(codegen, TOK_END) &&
             cg_words_equal(cg_lookahead(codegen)->lexeme, "PROGRAM"))) {
        if (cg_is_label_header(codegen)) {
            size_t label_index = 0;
            while (label_index < codegen->label_count &&
                   codegen->labels[label_index].token_index !=
                       (int)codegen->position) {
                label_index++;
            }
            int boundary = codegen->labels[label_index].boundary;
            if (!cg_emit_boundary(codegen, boundary) ||
                !cg_emit(codegen, "_cbl_label_%d: ;", (int)label_index)) {
                cg_error(codegen, cg_token(codegen),
                         "falha ao emitir cabecalho de paragrafo");
                return 0;
            }
            cg_advance(codegen);
            if (codegen->labels[label_index].section) {
                cg_advance(codegen);
            }
            if (!cg_accept_type(codegen, TOK_PERIOD)) {
                cg_error(codegen, cg_token(codegen),
                         "cabecalho de procedimento sem ponto");
                return 0;
            }
            continue;
        }
        int errors_before = codegen->errors;
        if (!cg_parse_statements(codegen, 0, 0, 0, 0, 0)) {
            if (codegen->errors == errors_before) {
                cg_error(codegen, cg_token(codegen),
                         "falha ao traduzir corpo de procedimento");
            }
            return 0;
        }
        if (cg_is_type(codegen, TOK_PERIOD)) {
            cg_advance(codegen);
        }
    }
    if (!cg_emit_boundary(codegen, (int)codegen->label_count + 1) ||
        !cg_emit_return_dispatch(codegen)) {
        cg_error(codegen, cg_token(codegen),
                 "falha ao emitir encerramento de procedimento");
        return 0;
    }
    if (cg_is_type(codegen, TOK_END_PROGRAM)) {
        cg_advance(codegen);
    } else if (cg_is_type(codegen, TOK_END)) {
        cg_advance(codegen);
        cg_accept_type(codegen, TOK_PROGRAM);
    }
    while (!cg_is_type(codegen, TOK_EOF)) {
        cg_advance(codegen);
    }
    codegen->indent = 0;
    if (!cg_emit(codegen, "}")) {
        cg_error(codegen, cg_token(codegen), "falha ao encerrar funcao main");
        return 0;
    }
    return 1;
}

int codegen_generate(FILE *source, FILE *output, FILE *diagnostics)
{
    Codegen codegen;
    memset(&codegen, 0, sizeof(codegen));
    codegen.output = output;
    codegen.diagnostics = diagnostics;

    int success = cg_load_tokens(&codegen, source);
    size_t procedure_start = 0;
    if (success && !cg_find_procedure_start(&codegen, &procedure_start)) {
        cg_error(&codegen, cg_token(&codegen),
                 "PROCEDURE DIVISION ausente no gerador C");
        success = 0;
    }
    if (success) {
        cg_scan_declarations(&codegen, procedure_start);
        success = cg_collect_labels(&codegen, procedure_start);
    }
    if (success && (fputs(cg_runtime, output) == EOF ||
                    fputs(cg_record_runtime, output) == EOF ||
                    fputs(cg_extended_runtime, output) == EOF ||
                    fputs(cg_call_runtime, output) == EOF)) {
        cg_error(&codegen, NULL, "falha ao gravar runtime C");
        success = 0;
    }
    if (success) {
        int errors_before = codegen.errors;
        if (!cg_parse_procedure(&codegen, procedure_start)) {
            if (codegen.errors == errors_before) {
                cg_error(&codegen, cg_token(&codegen),
                         "geracao de procedimento interrompida");
            }
            success = 0;
        }
    }
    if (ferror(output)) {
        cg_error(&codegen, NULL, "falha ao gravar arquivo C");
        success = 0;
    }

    for (size_t i = 0; i < codegen.token_count; i++) {
        token_free(&codegen.tokens[i]);
    }
    free(codegen.tokens);
    free(codegen.labels);
    free(codegen.files);
    free(codegen.variables);
    free(codegen.record_fields);
    free(codegen.group_fields);
    return success && codegen.errors == 0;
}
