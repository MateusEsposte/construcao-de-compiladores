#include <stdio.h>
#include <string.h>

#include "compiler.h"
#include "lexer.h"
#include "parser.h"

static int print_tokens(FILE *file)
{
    Lexer lexer;
    lexer_init(&lexer, file);

    int had_errors = 0;
    Token token;

    do {
        token = lexer_next_token(&lexer);
        if (token.type == TOK_ERROR) {
            had_errors = 1;
        }

        printf(
            "%-25s | %-20s | %5d | %6d\n",
            token_type_to_string(token.type),
            token.lexeme != NULL ? token.lexeme : "(vazio)",
            token.line,
            token.column
        );
        token_free(&token);
    } while (token.type != TOK_EOF);

    return had_errors ? 1 : 0;
}

int main(int argc, char *argv[])
{
    int tokens_only = argc > 1 && strcmp(argv[1], "--tokens") == 0;
    const char *filename = "teste.cob";
    const char *output_name = NULL;
    const char *include_paths[32];
    size_t include_path_count = 0;
    if (tokens_only) {
        if (argc > 3 || (argc == 3 && strcmp(argv[2], "-o") == 0)) {
            fprintf(stderr, "Uso: %s --tokens [arquivo.cob]\n", argv[0]);
            return 2;
        }
        if (argc == 3) {
            filename = argv[2];
        }
    } else {
        int source_seen = 0;
        for (int i = 1; i < argc; i++) {
            if (strcmp(argv[i], "-o") == 0) {
                if (i + 1 >= argc || output_name != NULL) {
                    fprintf(stderr,
                            "Uso: %s [arquivo.cob] [-o arquivo.c] [-I diretorio]\n",
                            argv[0]);
                    return 2;
                }
                output_name = argv[++i];
            } else if (strcmp(argv[i], "-I") == 0) {
                if (i + 1 >= argc ||
                    include_path_count ==
                        sizeof(include_paths) / sizeof(include_paths[0])) {
                    fprintf(stderr,
                            "Uso: %s [arquivo.cob] [-o arquivo.c] [-I diretorio]\n",
                            argv[0]);
                    return 2;
                }
                include_paths[include_path_count++] = argv[++i];
            } else if (argv[i][0] == '-') {
                fprintf(stderr,
                        "Uso: %s [arquivo.cob] [-o arquivo.c] [-I diretorio]\n",
                        argv[0]);
                return 2;
            } else if (!source_seen) {
                filename = argv[i];
                source_seen = 1;
            } else {
                fprintf(stderr,
                        "Uso: %s [arquivo.cob] [-o arquivo.c] [-I diretorio]\n",
                        argv[0]);
                return 2;
            }
        }
    }

    char default_output[1024];
    if (!tokens_only && output_name == NULL) {
        snprintf(default_output, sizeof(default_output), "%s", filename);
        const char *slash = strrchr(default_output, '\\');
        const char *forward_slash = strrchr(default_output, '/');
        const char *separator =
            forward_slash != NULL && (slash == NULL || forward_slash > slash)
                ? forward_slash : slash;
        char *extension = strrchr(default_output, '.');
        if (extension == NULL || (separator != NULL && extension < separator)) {
            extension = default_output + strlen(default_output);
        }
        snprintf(extension, sizeof(default_output) -
                            (size_t)(extension - default_output), ".c");
        output_name = default_output;
    }

    FILE *file = fopen(filename, "r");

    if (file == NULL) {
        perror(filename);
        return 1;
    }

    int result;
    if (tokens_only) {
        result = print_tokens(file);
    } else {
        FILE *generated = tmpfile();
        if (generated == NULL) {
            fprintf(stderr,
                    "Erro S de compilacao: nao foi possivel criar saida temporaria\n");
            fclose(file);
            return 1;
        }
        int compiled = compiler_compile(file, filename, include_paths,
                                        include_path_count, generated,
                                        stderr);
        fclose(file);
        if (compiled && fseek(generated, 0, SEEK_SET) == 0) {
            FILE *output = fopen(output_name, "w");
            if (output == NULL) {
                perror(output_name);
                compiled = 0;
            } else {
                char buffer[8192];
                size_t count;
                while ((count = fread(buffer, 1, sizeof(buffer), generated)) > 0) {
                    if (fwrite(buffer, 1, count, output) != count) {
                        fprintf(stderr,
                                "Erro S de compilacao: falha ao gravar '%s'\n",
                                output_name);
                        compiled = 0;
                        break;
                    }
                }
                int output_failed = ferror(generated);
                if (fclose(output) != 0) {
                    output_failed = 1;
                }
                if (output_failed) {
                    fprintf(stderr,
                            "Erro S de compilacao: falha ao finalizar '%s'\n",
                            output_name);
                    compiled = 0;
                }
            }
        } else {
            if (compiled) {
                fprintf(stderr,
                        "Erro S de compilacao: nao foi possivel reler C gerado\n");
            }
            compiled = 0;
        }
        fclose(generated);
        result = compiled ? 0 : 1;
    }

    if (tokens_only) {
        fclose(file);
    } else if (result == 0) {
        printf("Codigo C gerado em: %s\n", output_name);
    }
    return result;
}