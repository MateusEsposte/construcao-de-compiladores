#ifndef COMPILER_H
#define COMPILER_H

#include <stdio.h>

int compiler_compile(FILE *source, const char *source_path,
                     FILE *generated_c, FILE *diagnostics);

#endif
