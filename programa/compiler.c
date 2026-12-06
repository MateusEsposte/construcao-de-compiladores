#include "compiler.h"

#include <ctype.h>
#include <stdarg.h>
#include <string.h>

#include "codegen.h"
#include "parser.h"

#define COPY_PATH_SIZE 1024
#define COPY_DEPTH_LIMIT 32
#define COPY_LINE_SIZE 8192

typedef struct {
    char paths[COPY_DEPTH_LIMIT][COPY_PATH_SIZE];
    int depth;
    const char *source_directory;
    const char *const *include_paths;
    size_t include_path_count;
    FILE *diagnostics;
} CopyContext;

static void report_copy_error(FILE *diagnostics, char severity,
                              const char *format, ...)
{
    va_list arguments;
    fprintf(diagnostics, "Erro %c de COPY: ", severity);
    va_start(arguments, format);
    vfprintf(diagnostics, format, arguments);
    va_end(arguments);
    fputc('\n', diagnostics);
}

static int names_equal(const char *left, const char *right)
{
    while (*left != '\0' && *right != '\0' &&
           toupper((unsigned char)*left) == toupper((unsigned char)*right)) {
        left++;
        right++;
    }
    return *left == '\0' && *right == '\0';
}

static int find_copy_name(const char *line, char name[COPY_PATH_SIZE])
{
    size_t length = strlen(line);
    if (length < 8 || line[6] == '*' || line[6] == '/' ||
        toupper((unsigned char)line[6]) == 'D') {
        return 0;
    }

    const char *cursor = line + 7;
    const char *end = line + length;
    while (cursor < end && isspace((unsigned char)*cursor)) {
        cursor++;
    }
    if ((size_t)(end - cursor) < 5) {
        return 0;
    }
    if (toupper((unsigned char)cursor[0]) != 'C' ||
        toupper((unsigned char)cursor[1]) != 'O' ||
        toupper((unsigned char)cursor[2]) != 'P' ||
        toupper((unsigned char)cursor[3]) != 'Y' ||
        !isspace((unsigned char)cursor[4])) {
        return 0;
    }
    cursor += 4;
    while (cursor < end && isspace((unsigned char)*cursor)) {
        cursor++;
    }

    size_t used = 0;
    while ((*cursor == '_' || *cursor == '-' ||
            isalnum((unsigned char)*cursor)) &&
           used + 1 < COPY_PATH_SIZE) {
        name[used++] = *cursor++;
    }
    name[used] = '\0';
    if (used == 0) {
        return 0;
    }
    while (cursor < end && isspace((unsigned char)*cursor)) {
        cursor++;
    }
    if (*cursor == '.') {
        cursor++;
    }
    while (cursor < end && isspace((unsigned char)*cursor)) {
        cursor++;
    }
    return cursor == end ||
           ((size_t)(end - cursor) >= 2 &&
            cursor[0] == '*' && cursor[1] == '>');
}

static int copybook_path(const char *directory, const char *name,
                         char path[COPY_PATH_SIZE])
{
    const char *base = directory != NULL && directory[0] != '\0'
        ? directory : ".";
    size_t length = strlen(base);
    char separator = '\\';
#ifndef _WIN32
    separator = '/';
#endif
    int has_separator = length > 0 &&
        (base[length - 1] == '\\' || base[length - 1] == '/');
    int written = snprintf(path, COPY_PATH_SIZE, "%s%s%s.cpy", base,
                           has_separator ? "" :
                               (separator == '\\' ? "\\" : "/"),
                           name);
    return written >= 0 && written < COPY_PATH_SIZE;
}

static FILE *open_copybook(const CopyContext *context, const char *name,
                           char resolved_path[COPY_PATH_SIZE])
{
    if (!copybook_path(context->source_directory, name, resolved_path)) {
        return NULL;
    }
    FILE *copybook = fopen(resolved_path, "r");
    if (copybook != NULL) {
        return copybook;
    }
    for (size_t i = 0; i < context->include_path_count; i++) {
        if (!copybook_path(context->include_paths[i], name, resolved_path)) {
            continue;
        }
        copybook = fopen(resolved_path, "r");
        if (copybook != NULL) {
            return copybook;
        }
    }
    return NULL;
}

static int expand_copybooks(FILE *source, FILE *output, CopyContext *context)
{
    char line[COPY_LINE_SIZE];
    while (fgets(line, sizeof(line), source) != NULL) {
        size_t length = strlen(line);
        if (length == sizeof(line) - 1 && line[length - 1] != '\n' &&
            !feof(source)) {
            report_copy_error(context->diagnostics, 'S',
                              "linha de fonte excede o limite suportado");
            return 0;
        }

        char copy_name[COPY_PATH_SIZE];
        if (!find_copy_name(line, copy_name)) {
            if (fputs(line, output) == EOF) {
                report_copy_error(context->diagnostics, 'S',
                                  "falha ao gravar fonte expandido");
                return 0;
            }
            continue;
        }

        if (context->depth >= COPY_DEPTH_LIMIT) {
            report_copy_error(context->diagnostics, 'E',
                              "profundidade maxima de COPY excedida");
            return 0;
        }
        char path[COPY_PATH_SIZE];
        for (int i = 0; i < context->depth; i++) {
            char nested_path[COPY_PATH_SIZE];
            if (copybook_path(context->source_directory, copy_name,
                              nested_path) &&
                names_equal(context->paths[i], nested_path)) {
                report_copy_error(context->diagnostics, 'E',
                                  "inclusao circular do copybook '%s'",
                                  copy_name);
                return 0;
            }
        }

        FILE *copybook = open_copybook(context, copy_name, path);
        if (copybook == NULL) {
            report_copy_error(context->diagnostics, 'E',
                              "copybook '%s' nao encontrado no diretorio do fonte ou nos caminhos -I",
                              copy_name);
            return 0;
        }
        for (int i = 0; i < context->depth; i++) {
            if (names_equal(context->paths[i], path)) {
                fclose(copybook);
                report_copy_error(context->diagnostics, 'E',
                                  "inclusao circular do copybook '%s'",
                                  copy_name);
                return 0;
            }
        }
        snprintf(context->paths[context->depth],
                 sizeof(context->paths[context->depth]), "%s", path);
        context->depth++;
        int expanded = expand_copybooks(copybook, output, context);
        context->depth--;
        fclose(copybook);
        if (!expanded) {
            return 0;
        }
    }

    if (ferror(source)) {
        report_copy_error(context->diagnostics, 'S',
                          "falha ao ler fonte COBOL ou copybook");
        return 0;
    }
    return 1;
}

static void source_directory_from_path(const char *source_path,
                                       char directory[COPY_PATH_SIZE])
{
    const char *separator = strrchr(source_path, '\\');
    const char *forward_separator = strrchr(source_path, '/');
    if (forward_separator != NULL &&
        (separator == NULL || forward_separator > separator)) {
        separator = forward_separator;
    }
    if (separator == NULL) {
        snprintf(directory, COPY_PATH_SIZE, ".");
        return;
    }
    size_t length = (size_t)(separator - source_path);
    if (length >= COPY_PATH_SIZE) {
        length = COPY_PATH_SIZE - 1;
    }
    memcpy(directory, source_path, length);
    directory[length] = '\0';
}

static int copy_stream(FILE *source, FILE *destination)
{
    char buffer[8192];
    size_t count;
    while ((count = fread(buffer, 1, sizeof(buffer), source)) > 0) {
        if (fwrite(buffer, 1, count, destination) != count) {
            return 0;
        }
    }
    return !ferror(source) && !ferror(destination);
}

int compiler_compile(FILE *source, const char *source_path,
                     const char *const *include_paths,
                     size_t include_path_count,
                     FILE *generated_c, FILE *diagnostics)
{
    if (include_path_count > 0 && include_paths == NULL) {
        fprintf(diagnostics,
                "Erro E de compilacao: lista de caminhos -I invalida\n");
        return 0;
    }
    for (size_t i = 0; i < include_path_count; i++) {
        if (include_paths[i] == NULL) {
            fprintf(diagnostics,
                    "Erro E de compilacao: diretorio -I invalido\n");
            return 0;
        }
    }

    FILE *expanded = tmpfile();
    FILE *generated = tmpfile();
    if (expanded == NULL || generated == NULL) {
        fprintf(diagnostics, "Erro S de compilacao: nao foi possivel criar arquivos temporarios\n");
        if (expanded != NULL) {
            fclose(expanded);
        }
        if (generated != NULL) {
            fclose(generated);
        }
        return 0;
    }

    char source_directory[COPY_PATH_SIZE];
    source_directory_from_path(source_path, source_directory);
    CopyContext context;
    memset(&context, 0, sizeof(context));
    context.source_directory = source_directory;
    context.include_paths = include_paths;
    context.include_path_count = include_path_count;
    context.diagnostics = diagnostics;

    int success = expand_copybooks(source, expanded, &context);
    if (success && fseek(expanded, 0, SEEK_SET) != 0) {
        fprintf(diagnostics, "Erro S de compilacao: nao foi possivel reposicionar fonte expandido\n");
        success = 0;
    }
    if (success) {
        success = parser_parse(expanded, diagnostics);
    }
    if (success && fseek(expanded, 0, SEEK_SET) != 0) {
        fprintf(diagnostics, "Erro S de compilacao: nao foi possivel reler fonte expandido\n");
        success = 0;
    }
    if (success) {
        success = codegen_generate(expanded, generated, diagnostics);
    }
    if (success && fseek(generated, 0, SEEK_SET) != 0) {
        fprintf(diagnostics, "Erro S de compilacao: nao foi possivel reler codigo C\n");
        success = 0;
    }
    if (success && !copy_stream(generated, generated_c)) {
        fprintf(diagnostics, "Erro S de compilacao: falha ao gravar codigo C gerado\n");
        success = 0;
    }

    fclose(expanded);
    fclose(generated);
    return success;
}
