
# Analisadores Léxico, Sintático e Semântico COBOL

Projeto desenvolvido para a disciplina de Construção de Compiladores, com o
objetivo de implementar analisadores léxico e sintático em C para código-fonte
COBOL.

O programa identifica e classifica elementos léxicos do código, como palavras-chave, identificadores, literais numéricos e alfanuméricos, símbolos de pontuação e tokens inválidos.

## Tecnologias

- Linguagem C
- GCC (compilador C)

## Autores

- **Mateus da Cruz Esposte** — 13862650
- **Nazivon Santos do Nascimento** — 10266548

## Descrição

O scanner lê arquivos no formato fixo COBOL: ignora as colunas 1–6, usa a
coluna 7 como indicador e analisa o texto das colunas 8–72. Linhas de
comentário com `*` ou `/` e linhas de depuração com `D` são ignoradas. O
indicador `-` é reconhecido na continuação de literais. Comentários em linha
iniciados por `*>` também são ignorados fora de literais.

As categorias e regras básicas seguem a especificação do COBOL fornecida para o projeto: palavras reservadas, identificadores de até 30 caracteres,
literais numéricos com sinal e decimal, literais alfanuméricos e pontuação.
Foram acrescentados tokens para palavras reservadas encontradas nos exemplos,
operadores aritméticos e relacionais e o separador `:`.

`TOK_KEYWORD` identifica palavras reservadas adicionais que não têm um tipo
individual; o texto original permanece em `Token.lexeme` para que etapas
posteriores possam diferenciá-las. O scanner também aceita `_` dentro de
identificadores para cobrir os nomes de programa `PROG005_strings`,
`PROG006_files` e `PROG007_loja` do corpus. Essa é uma extensão de
compatibilidade: a especificação do projeto descreve identificadores com
letras, dígitos e hífen. Sublinhado no início ou no fim continua inválido.

O parser implementa análise sintática descendente para a estrutura das
divisões e seções e para as declarações e instruções usadas pelo corpus de
exemplos: dados e telas, expressões, operações aritméticas, entrada/saída,
condições, laços, busca, ordenação e manipulação de arquivos e strings.
Blocos `EXEC ... END-EXEC` são tratados como opacos: o parser valida seus
delimitadores, mas não analisa a sintaxe interna de SQL/CICS. Sem construir uma
AST, a análise semântica coleta declarações e referências durante o parse e
verifica incompatibilidade entre origem PIC A e destino PIC 9 em MOVE,
identificadores duplicados no mesmo escopo, destinos PERFORM/GO TO não
declarados e operações de arquivo sem SELECT e FD correspondentes.

O compilador também pode traduzir diretamente para C, sem código
intermediário. COPYbooks `.cpy` são expandidos antes das análises e procurados
na mesma pasta do fonte COBOL e nos diretórios informados com `-I`. O gerador
traduz o subconjunto implementado e emite erro explícito para instruções ainda
não suportadas; blocos `EXEC` externos são omitidos com aviso, pois não há
tradutor SQL/CICS.
Entre as formas suportadas estão condições de classe `IS [NOT] NUMERIC` e
condições relacionais em `WHEN`, operações aritméticas com `GIVING`, grupos de
dados em `ACCEPT`/`MOVE`/`DISPLAY` e `DIVIDE ... REMAINDER`. A chamada
`CALL 'PROGDATA' USING COD001A-REGISTRO` é fornecida pelo runtime C para
popular a data/hora do sistema; outras chamadas externas ainda geram erro.

## Compilar e executar

O Makefile fica na pasta `programa/`. Execute os comandos a partir dela. No
Windows com MinGW, use `mingw32-make` no PowerShell:

```powershell
cd programa
mingw32-make generate
Get-Content build/generated/teste_gerado.c
mingw32-make run
```

No Linux, macOS, WSL ou Git Bash, use `make` e `cat` no lugar de
`mingw32-make` e `Get-Content`:

```sh
cd programa
make generate
cat build/generated/teste_gerado.c
make run
```

`generate` compila o compilador em `build/bin/compilador[.exe]` e traduz
`tests/cobol/teste.cob` para `build/generated/teste_gerado.c`. `run` compila o
C gerado e executa `build/bin/teste[.exe]`. O Makefile cria as pastas de saída
e aceita os comandos nativos do Windows e de shells Unix.

Para compilar e analisar outro fonte manualmente, a partir de `programa/`:

```powershell
New-Item -ItemType Directory -Force build\bin, build\generated | Out-Null
gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -Iinclude src/main.c src/compiler.c src/codegen.c src/parser.c src/lexer.c src/token.c -o build/bin/compilador.exe
.\build\bin\compilador.exe tests\cobol\teste.cob -I tests\cobol\copybooks -o build\generated\teste_gerado.c
.\build\bin\compilador.exe --tokens tests\cobol\teste.cob
gcc -std=c11 -Wall -Wextra -Wpedantic -Werror build\generated\teste_gerado.c -o build\bin\teste.exe
.\build\bin\teste.exe
```

Se o caminho do fonte não for informado, o programa tenta abrir `teste.cob` no
diretório atual. Sem `-o`, o C gerado usa o mesmo caminho do fonte com extensão
`.c`. O programa informa erros léxicos, sintáticos, semânticos e de geração
com a posição no arquivo, retorna código `1` quando encontra erros e não
publica saída C parcial. A opção `--tokens` mantém a saída detalhada do
analisador léxico.
Informe uma opção `-I diretorio` para cada pasta adicional de copybooks.
Depois de gerar o C, compile-o com GCC e execute o binário no diretório de
trabalho que contém os arquivos de dados usados pelo programa.

## Testes

Execute a partir da pasta `programa/`:

```powershell
gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -Iinclude tests/unit/test_lexer.c src/lexer.c src/token.c -o test_lexer.exe
.\test_lexer.exe
gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -Iinclude tests/unit/test_parser.c src/parser.c src/lexer.c src/token.c -o test_parser.exe
.\test_parser.exe
gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -Iinclude tests/unit/test_codegen.c src/codegen.c src/lexer.c src/token.c -o test_codegen.exe
.\test_codegen.exe
gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -Iinclude tests/unit/test_compiler.c src/compiler.c src/codegen.c src/parser.c src/lexer.c src/token.c -o test_compiler.exe
.\test_compiler.exe
```

A bateria cobre palavras-chave e identificadores, operadores, números com
sinal, literais com aspas duplicadas, pontuação, comentários, limites de
identificadores, números longos e identificadores COBOL que começam por
dígitos. Os testes do parser também verificam compatibilidade de MOVE,
unicidade/qualificação de nomes, destinos PERFORM/GO TO e a associação entre
FILE-CONTROL, FD e operações de arquivo.

## Demonstração de erros léxicos

`erros_lexicos.cob` é um arquivo separado dos exemplos válidos e contém dez
casos para demonstrar `TOK_ERROR`: caracteres não reconhecidos, sublinhado
isolado, identificadores com hífen ou sublinhado no final, identificador acima
do limite de 30 caracteres e literal sem fechamento.

Na raiz do repositório, execute:

```powershell
.\programa\compilador.exe --tokens .\programa\erros_lexicos.cob
```

O scanner imprime os tokens e suas posições e retorna código de saída `1`,
como esperado para esse arquivo inválido.

## Corpus de exemplos

Os sete arquivos listados no
[repositório ebasso/cobol-exemplos](https://github.com/ebasso/cobol-exemplos)
foram executados com o lexer.
Todos terminaram com código de saída `0` e nenhum `TOK_ERROR`:

| Arquivo | Erros léxicos | Análise sintática |
|---|---:|---|
| `prog001_divisoes.cob` | 0 | OK |
| `prog002_operacoes.cob` | 0 | OK |
| `prog003_calculadora.cob` | 0 | OK |
| `prog004_folha_pgto.cob` | 0 | OK |
| `prog005_strings.cob` | 0 | OK |
| `prog006_files.cob` | 0 | OK |
| `prog007_loja.cob` | 0 | OK |

Os sete fontes COBOL originais também foram usados para validar a análise
sintática. O parser reconhece os comandos e construções presentes nesses
exemplos e aplica as verificações semânticas descritas acima, mas não cobre
toda a linguagem COBOL. A cobertura do gerador C é menor: construções ainda
não implementadas causam erro de geração em vez de produzirem uma tradução
incompleta.
