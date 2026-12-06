#include <stdio.h>
#include <string.h>

#include "codegen.h"

static int run_case(const char *source, int should_succeed,
                    const char *expected_output)
{
    FILE *input = tmpfile();
    FILE *output = tmpfile();
    FILE *diagnostics = tmpfile();
    if (input == NULL || output == NULL || diagnostics == NULL) {
        perror("tmpfile");
        if (input != NULL) {
            fclose(input);
        }
        if (output != NULL) {
            fclose(output);
        }
        if (diagnostics != NULL) {
            fclose(diagnostics);
        }
        return 1;
    }

    int failed = fputs(source, input) == EOF ||
                 fseek(input, 0, SEEK_SET) != 0;
    if (!failed) {
        int succeeded = codegen_generate(input, output, diagnostics);
        failed = succeeded != should_succeed;
    }
    if (!failed && expected_output != NULL) {
        char generated[8192];
        size_t length;
        if (fflush(output) != 0 || fseek(output, 0, SEEK_SET) != 0) {
            failed = 1;
        } else {
            length = fread(generated, 1, sizeof(generated) - 1, output);
            generated[length] = '\0';
            failed = ferror(output) ||
                     strstr(generated, expected_output) == NULL;
        }
    }
    if (failed) {
        rewind(diagnostics);
        fputs("Falha no teste do gerador C:\n", stderr);
        int character;
        while ((character = fgetc(diagnostics)) != EOF) {
            fputc(character, stderr);
        }
    }

    fclose(input);
    fclose(output);
    fclose(diagnostics);
    return failed;
}

int main(void)
{
    int failures = 0;
    failures += run_case(
        "       IDENTIFICATION DIVISION.\n"
        "       PROGRAM-ID. TEST.\n"
        "       PROCEDURE DIVISION.\n"
        "       MAIN-PROCEDURE.\n"
        "           DISPLAY \"ok\".\n"
        "           STOP RUN.\n"
        "       END PROGRAM TEST.\n",
        1, "cobol_display(\"ok\");");
    failures += run_case(
        "       IDENTIFICATION DIVISION.\n"
        "       PROGRAM-ID. TEST.\n"
        "       PROCEDURE DIVISION.\n"
        "           UNSTRING SOURCE-VALUE.\n",
        0, NULL);
    return failures == 0 ? 0 : 1;
}
