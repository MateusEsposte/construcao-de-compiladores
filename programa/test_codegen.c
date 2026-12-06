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
        if (failed) {
            fprintf(stderr, "Expected generation result %d, received %d.\n",
                    should_succeed, succeeded);
        }
    }
    if (!failed && expected_output != NULL) {
        char generated[65536];
        size_t length;
        if (fflush(output) != 0 || fseek(output, 0, SEEK_SET) != 0) {
            failed = 1;
        } else {
            length = fread(generated, 1, sizeof(generated) - 1, output);
            generated[length] = '\0';
            failed = ferror(output) ||
                     strstr(generated, expected_output) == NULL;
            if (failed) {
                fprintf(stderr, "Generated output did not contain: %s\n",
                        expected_output);
            }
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
        "       PROGRAM-ID. EVALUATE-TEST.\n"
        "       PROCEDURE DIVISION.\n"
        "           EVALUATE 1\n"
        "               WHEN 1 DISPLAY \"one\"\n"
        "               WHEN OTHER DISPLAY \"other\"\n"
        "           END-EVALUATE.\n"
        "           STOP RUN.\n",
        1, "cobol_display(\"one\");");
    failures += run_case(
        "       IDENTIFICATION DIVISION.\n"
        "       PROGRAM-ID. SCOPE-TEST.\n"
        "       PROCEDURE DIVISION.\n"
        "           PERFORM UNTIL 1 = 1\n"
        "               IF 1 = 1 DISPLAY \"one\"\n"
        "               ELSE CONTINUE\n"
        "           END-PERFORM.\n"
        "           STOP RUN.\n",
        1, "cobol_display(\"one\");");
    failures += run_case(
        "       IDENTIFICATION DIVISION.\n"
        "       PROGRAM-ID. EXIT-TEST.\n"
        "       PROCEDURE DIVISION.\n"
        "           EXIT.\n"
        "           DISPLAY \"after\".\n"
        "           STOP RUN.\n",
        1, "cobol_display(\"after\");");
    failures += run_case(
        "       IDENTIFICATION DIVISION.\n"
        "       PROGRAM-ID. CONDITION-TEST.\n"
        "       PROCEDURE DIVISION.\n"
        "           IF (1 = 1) OR (0 = 1)\n"
        "               DISPLAY \"true\"\n"
        "           END-IF.\n"
        "           STOP RUN.\n",
        1, "if (((cobol_compare(\"1\",\"1\") == 0) || "
           "(cobol_compare(\"0\",\"1\") == 0))) {");
    failures += run_case(
        "       IDENTIFICATION DIVISION.\n"
        "       PROGRAM-ID. RECORD-TEST.\n"
        "       ENVIRONMENT DIVISION.\n"
        "       INPUT-OUTPUT SECTION.\n"
        "       FILE-CONTROL.\n"
        "           SELECT OUT-FILE ASSIGN TO \"out.dat\".\n"
        "       DATA DIVISION.\n"
        "       FILE SECTION.\n"
        "       FD OUT-FILE.\n"
        "       01 OUT-REC.\n"
        "          05 OUT-NAME PIC X(3).\n"
        "          05 OUT-PHONE PIC X(2).\n"
        "       PROCEDURE DIVISION.\n"
        "           OPEN OUTPUT OUT-FILE.\n"
        "           MOVE \"ABC\" TO OUT-NAME.\n"
        "           MOVE \"12\" TO OUT-PHONE.\n"
        "           WRITE OUT-REC.\n"
        "           CLOSE OUT-FILE.\n"
        "           STOP RUN.\n",
        1, "cobol_record_pack(\"OUT-REC\", \"OUT-NAME\", 0, 3);");
    failures += run_case(
        "       IDENTIFICATION DIVISION.\n"
        "       PROGRAM-ID. OPEN-MODE-TEST.\n"
        "       ENVIRONMENT DIVISION.\n"
        "       INPUT-OUTPUT SECTION.\n"
        "       FILE-CONTROL.\n"
        "           SELECT IN-FILE ASSIGN TO \"in.dat\".\n"
        "           SELECT OUT-FILE ASSIGN TO \"out.dat\".\n"
        "       DATA DIVISION.\n"
        "       FILE SECTION.\n"
        "       FD IN-FILE.\n"
        "       01 IN-REC PIC X.\n"
        "       FD OUT-FILE.\n"
        "       01 OUT-REC PIC X.\n"
        "       PROCEDURE DIVISION.\n"
        "           OPEN INPUT IN-FILE EXTEND OUT-FILE.\n"
        "           READ IN-FILE INTO IN-REC\n"
        "               AT END DISPLAY \"eof\"\n"
        "               NOT AT END DISPLAY \"read\"\n"
        "           END-READ.\n"
        "           CLOSE IN-FILE OUT-FILE.\n"
        "           STOP RUN.\n",
        1, "cobol_open_status(\"OUT-FILE\", \"out.dat\", \"a\", \"\");");
    failures += run_case(
        "       IDENTIFICATION DIVISION.\n"
        "       PROGRAM-ID. NUMERIC-CONDITION-TEST.\n"
        "       PROCEDURE DIVISION.\n"
        "           IF COUNT > (LIMIT - 1)\n"
        "               DISPLAY \"above\"\n"
        "           END-IF.\n"
        "           STOP RUN.\n",
        1, "cobol_number(cobol_get(\"COUNT\")) >");
    failures += run_case(
        "       IDENTIFICATION DIVISION.\n"
        "       PROGRAM-ID. FUNCTION-TEST.\n"
        "       PROCEDURE DIVISION.\n"
        "           COMPUTE REMAINDER-VALUE = FUNCTION MOD(8, 3).\n"
        "           COMPUTE ORDINAL-VALUE = FUNCTION ORD(\"A\").\n"
        "           COMPUTE INTEGER-VALUE = FUNCTION INTEGER(2.8).\n"
        "           COMPUTE RANDOM-VALUE = FUNCTION RANDOM.\n"
        "           DISPLAY FUNCTION REVERSE(\"AB\").\n"
        "           STOP RUN.\n",
        1, "cobol_mod(cobol_number(\"8\"), cobol_number(\"3\"))");
    failures += run_case(
        "       IDENTIFICATION DIVISION.\n"
        "       PROGRAM-ID. CLASS-TEST.\n"
        "       PROCEDURE DIVISION.\n"
        "           IF INPUT-VALUE IS NUMERIC\n"
        "               DISPLAY \"numeric\"\n"
        "           ELSE\n"
        "               DISPLAY \"not numeric\"\n"
        "           END-IF.\n"
        "           STOP RUN.\n",
        1, "cobol_is_numeric(cobol_get(\"INPUT-VALUE\"))");
    failures += run_case(
        "       IDENTIFICATION DIVISION.\n"
        "       PROGRAM-ID. DIVIDE-TEST.\n"
        "       PROCEDURE DIVISION.\n"
        "           DIVIDE DIVISOR INTO NUMERATOR\n"
        "               GIVING QUOTIENT REMAINDER REMAINDER-VALUE.\n"
        "           STOP RUN.\n",
        1, "cobol_set_number(\"QUOTIENT\"");
    failures += run_case(
        "       IDENTIFICATION DIVISION.\n"
        "       PROGRAM-ID. DIVIDE-TEST.\n"
        "       PROCEDURE DIVISION.\n"
        "           DIVIDE DIVISOR INTO NUMERATOR\n"
        "               GIVING QUOTIENT REMAINDER REMAINDER-VALUE.\n"
        "           STOP RUN.\n",
        1, "cobol_set_number(\"REMAINDER-VALUE\"");
    failures += run_case(
        "       IDENTIFICATION DIVISION.\n"
        "       PROGRAM-ID. EVALUATE-RELATION-TEST.\n"
        "       PROCEDURE DIVISION.\n"
        "           EVALUATE DAY-VALUE\n"
        "               WHEN GREATER 31 DISPLAY \"invalid\"\n"
        "               WHEN IS NOT NUMERIC DISPLAY \"not numeric\"\n"
        "               WHEN OTHER DISPLAY \"valid\"\n"
        "           END-EVALUATE.\n"
        "           STOP RUN.\n",
        1, "cobol_number(cobol_get(\"DAY-VALUE\")) > cobol_number(\"31\")");
    failures += run_case(
        "       IDENTIFICATION DIVISION.\n"
        "       PROGRAM-ID. PROGDATA-CALL-TEST.\n"
        "       PROCEDURE DIVISION.\n"
        "           CALL 'PROGDATA' USING COD001A-REGISTRO.\n"
        "           STOP RUN.\n",
        1, "cobol_call_progdata(\"COD001A-REGISTRO\")");
    failures += run_case(
        "       IDENTIFICATION DIVISION.\n"
        "       PROGRAM-ID. GROUP-ACCEPT-TEST.\n"
        "       DATA DIVISION.\n"
        "       WORKING-STORAGE SECTION.\n"
        "       01 INPUT-DATE.\n"
        "          05 DAY-VALUE PIC 9(02).\n"
        "          05 FILLER PIC X.\n"
        "          05 MONTH-VALUE PIC 9(02).\n"
        "       PROCEDURE DIVISION.\n"
        "           ACCEPT INPUT-DATE.\n"
        "           DISPLAY DAY-VALUE.\n"
        "           STOP RUN.\n",
        1, "cobol_record_unpack(\"INPUT-DATE\", \"MONTH-VALUE\", 3, 2);");
    failures += run_case(
        "       IDENTIFICATION DIVISION.\n"
        "       PROGRAM-ID. GROUP-MOVE-TEST.\n"
        "       DATA DIVISION.\n"
        "       WORKING-STORAGE SECTION.\n"
        "       01 DATE-GROUP.\n"
        "          05 DATE-DAY PIC 9(02).\n"
        "          05 FILLER PIC X VALUE '/'.\n"
        "          05 DATE-MONTH PIC 9(02).\n"
        "       01 DATE-TEXT PIC X(5).\n"
        "       PROCEDURE DIVISION.\n"
        "           MOVE DATE-DAY TO DATE-DAY.\n"
        "           MOVE DATE-GROUP TO DATE-TEXT.\n"
        "           STOP RUN.\n",
        1, "cobol_record_pack_value(\"DATE-GROUP\", \"/\", 2, 1);");
    failures += run_case(
        "       IDENTIFICATION DIVISION.\n"
        "       PROGRAM-ID. LENGTH-OF-TEST.\n"
        "       DATA DIVISION.\n"
        "       WORKING-STORAGE SECTION.\n"
        "       01 INPUT-FIELD PIC X(40).\n"
        "       01 FIELD-LENGTH PIC 9(02).\n"
        "       PROCEDURE DIVISION.\n"
        "           MOVE LENGTH OF INPUT-FIELD TO FIELD-LENGTH.\n"
        "           COMPUTE FIELD-LENGTH = LENGTH OF INPUT-FIELD.\n"
        "           STOP RUN.\n",
        1, "cobol_set_number(\"FIELD-LENGTH\", 40);");
    failures += run_case(
        "       IDENTIFICATION DIVISION.\n"
        "       PROGRAM-ID. REFERENCE-MODIFICATION-TEST.\n"
        "       DATA DIVISION.\n"
        "       WORKING-STORAGE SECTION.\n"
        "       01 SOURCE-FIELD PIC X(10).\n"
        "       01 TARGET-FIELD PIC X(10).\n"
        "       PROCEDURE DIVISION.\n"
        "           MOVE SOURCE-FIELD(2:1) TO TARGET-FIELD(3:1).\n"
        "           STOP RUN.\n",
        1, "cobol_set(cobol_refmod(\"TARGET-FIELD\",cobol_number(\"3\"),"
           "cobol_number(\"1\")), cobol_get(cobol_refmod(\"SOURCE-FIELD\","
           "cobol_number(\"2\"),cobol_number(\"1\"))));");
    failures += run_case(
        "       IDENTIFICATION DIVISION.\n"
        "       PROGRAM-ID. UNKNOWN-CALL-TEST.\n"
        "       PROCEDURE DIVISION.\n"
        "           CALL 'UNAVAILABLE-SUBPROGRAM'.\n"
        "           STOP RUN.\n",
        0, NULL);
    failures += run_case(
        "       IDENTIFICATION DIVISION.\n"
        "       PROGRAM-ID. TEST.\n"
        "       PROCEDURE DIVISION.\n"
        "           UNSTRING SOURCE-VALUE.\n",
        0, NULL);
    return failures == 0 ? 0 : 1;
}
