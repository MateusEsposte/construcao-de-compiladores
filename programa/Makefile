CC = gcc
CFLAGS = -std=c11 -Wall -Wextra -Wpedantic
INCLUDES = -Iinclude

SRC = src/main.c src/compiler.c src/codegen.c \
      src/parser.c src/lexer.c src/token.c

COMPILER = build/bin/compilador
GENERATED = build/generated/teste_gerado.c
TEST_EXEC = build/bin/teste

.PHONY: all generate run clean

all: $(COMPILER)

$(COMPILER): $(SRC)
	mkdir -p build/bin build/generated
	$(CC) $(CFLAGS) $(INCLUDES) $(SRC) -o $(COMPILER)

generate: $(COMPILER)
	$(COMPILER) tests/cobol/teste.cob -I tests/cobol/copybooks -o $(GENERATED)

$(TEST_EXEC): generate
	$(CC) $(CFLAGS) $(GENERATED) -o $(TEST_EXEC)

run: $(TEST_EXEC)
	./$(TEST_EXEC)

clean:
	rm -rf build
