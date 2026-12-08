CC = gcc
CFLAGS = -std=c11 -Wall -Wextra -Wpedantic
INCLUDES = -Iinclude

SRC = src/main.c src/compiler.c src/codegen.c \
      src/parser.c src/lexer.c src/token.c

ifeq ($(OS),Windows_NT)
EXE = .exe
RUN_TEST = .\build\bin\teste.exe
else
EXE =
RUN_TEST = ./build/bin/teste
endif

COMPILER = build/bin/compilador$(EXE)
GENERATED = build/generated/teste_gerado.c
TEST_EXEC = build/bin/teste$(EXE)

.PHONY: all generate run clean

all: $(COMPILER)

$(COMPILER): $(SRC)
ifeq ($(OS),Windows_NT)
	if not exist build\bin mkdir build\bin
	if not exist build\generated mkdir build\generated
else
	mkdir -p build/bin build/generated
endif
	$(CC) $(CFLAGS) $(INCLUDES) $(SRC) -o $(COMPILER)

generate: $(COMPILER)
	$(COMPILER) tests/cobol/teste.cob -I tests/cobol/copybooks -o $(GENERATED)

$(TEST_EXEC): generate
	$(CC) $(CFLAGS) $(GENERATED) -o $(TEST_EXEC)

run: $(TEST_EXEC)
	$(RUN_TEST)

clean:
ifeq ($(OS),Windows_NT)
	if exist build rmdir /s /q build
else
	rm -rf build
endif
