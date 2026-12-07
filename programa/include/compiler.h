#ifndef COMPILER_H
#define COMPILER_H

#include <stdio.h>

int compiler_compile(FILE *source, const char *source_path,
                     const char *const *include_paths,
                     size_t include_path_count,
                     FILE *generated_c, FILE *diagnostics);

#endif
