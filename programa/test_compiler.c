#include <stdio.h>
#include <string.h>

#include "compiler.h"

#define COPYBOOK_FILE "cbl_test_compiler_copy.cpy"
#define SOURCE_FILE "cbl_test_compiler_source.cbl"

static int write_file(const char *path, const char *content)
{
    FILE *file = fopen(path, "w");
    if (file == NULL) {
        perror(path);
        return 0;
    }
    int success = fputs(content, file) != EOF;
    if (fclose(file) != 0) {
        success = 0;
    }
    if (!success) {
        remove(path);
    }
    return success;
}

static int compile_case(const char *copybook, const char *source_path,
                        const char *const *include_paths,
                        size_t include_path_count, int should_succeed,
                        const char *expected_c)
{
    static const char source_text[] =
        "       IDENTIFICATION DIVISION.\n"
        "       PROGRAM-ID. COPY-TEST.\n"
        "       DATA DIVISION.\n"
        "       WORKING-STORAGE SECTION.\n"
        "       COPY CBL_TEST_COMPILER_COPY.\n"
        "       PROCEDURE DIVISION.\n"
        "       MAIN-PROCEDURE.\n"
        "           DISPLAY \"ok\".\n"
        "           STOP RUN.\n"
        "       END PROGRAM COPY-TEST.\n";
    FILE *source = tmpfile();
    FILE *generated = tmpfile();
    FILE *diagnostics = tmpfile();
    if (source == NULL || generated == NULL || diagnostics == NULL) {
        perror("tmpfile");
        if (source != NULL) {
            fclose(source);
        }
        if (generated != NULL) {
            fclose(generated);
        }
        if (diagnostics != NULL) {
            fclose(diagnostics);
        }
        return 0;
    }

    int success = fputs(source_text, source) != EOF &&
                  fseek(source, 0, SEEK_SET) == 0;
    if (success && copybook != NULL) {
        success = write_file(COPYBOOK_FILE, copybook);
    } else if (success) {
        remove(COPYBOOK_FILE);
    }
    int result = success
        ? compiler_compile(source, source_path, include_paths,
                           include_path_count, generated, diagnostics)
        : 0;
    int passed = success && (result == should_succeed);

    if (passed && expected_c != NULL) {
        char output[65536];
        size_t length;
        if (fflush(generated) != 0 || fseek(generated, 0, SEEK_SET) != 0) {
            passed = 0;
        } else {
            length = fread(output, 1, sizeof(output) - 1, generated);
            output[length] = '\0';
            passed = !ferror(generated) &&
                     strstr(output, expected_c) != NULL;
        }
    }
    if (passed && !should_succeed) {
        passed = fseek(generated, 0, SEEK_END) == 0 &&
                 ftell(generated) == 0;
    }
    if (!passed) {
        rewind(diagnostics);
        fputs("Falha no teste do pipeline de compilacao:\n", stderr);
        int character;
        while ((character = fgetc(diagnostics)) != EOF) {
            fputc(character, stderr);
        }
    }

    fclose(source);
    fclose(generated);
    fclose(diagnostics);
    remove(COPYBOOK_FILE);
    return passed;
}

int main(void)
{
    FILE *fixture = fopen(COPYBOOK_FILE, "r");
    if (fixture != NULL) {
        fclose(fixture);
        fputs("Arquivo de fixture ja existe; teste cancelado.\n", stderr);
        return 1;
    }

    int failures = 0;
    const char *include_paths[] = {"."};
    failures += !compile_case(
        "       77 COPIED-VALUE PIC 9 VALUE 1.\n",
        SOURCE_FILE, NULL, 0, 1,
        "cobol_set(\"COPIED-VALUE\", \"1\");");
    failures += !compile_case(
        "       77 COPIED-VALUE PIC 9 VALUE 1.\n",
        "missing_source_directory\\source.cbl", include_paths, 1, 1,
        "cobol_set(\"COPIED-VALUE\", \"1\");");
    failures += !compile_case(
        NULL, SOURCE_FILE, NULL, 0, 0, NULL);
    failures += !compile_case(
        "       COPY CBL_TEST_COMPILER_COPY.\n", SOURCE_FILE, NULL, 0,
        0, NULL);
    return failures == 0 ? 0 : 1;
}
