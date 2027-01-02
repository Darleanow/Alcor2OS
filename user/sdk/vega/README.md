# vega

The Alcor2 userland shell. Bash-flavored semantics, brace-delimited control
flow, brace-style string interpolation, and a few cleanups. Named after
Commander Véga (Goldorak villain) - four chars, fits the bash/zsh/fish
family.

Statically linked against musl, ships as `/init/shell`, that init
starts again when it ends.

---

## Quick tour

```sh
# Variables and brace interpolation
let name vega
echo "hello, {name}!"

# Command substitution
echo "you are in $(pwd)"

# Pipes and redirection
ls / | cat > /tmp.out
cat /tmp.out

# Here-strings and heredocs
cat <<< "one-shot literal"
cat << EOF
multi-line
literal
EOF

# Control flow
if cd /nope { echo no } else { echo yes }
for x in a b c { echo $x }
touch /m
while ls /m { rm /m; echo gone }

# Functions
fn greet(who) {
  echo "hi {who}"
}
greet world

# Fail-fast
cd! /nope    # if it fails, the shell exits with that status
```

---

## Language reference

### Comments and whitespace

`#` starts a line comment, runs to end-of-line. Horizontal whitespace
(`' '`, `\t`) separates tokens. Newlines act as statement separators
(equivalent to `;`) - see [Multi-line input](#multi-line-input).

### Words, quoting, escapes

| Form       | `$`   | `{name}` | `\` escapes             |
| ---------- | ----- | -------- | ----------------------- |
| `bare`     | yes   | no       | any character           |
| `'single'` | no    | no       | nothing                 |
| `"double"` | yes   | yes      | `"`, `\` and `$` only   |

Forms that touch each other are one word: `a'b c'"$d"`. A word ends at a space
or at one of `| & ; < > ( ) { }`. A `#` at the start of a word is a comment, in
the middle of one it is a character like the others.

### Commands and arguments

A command is a whitespace-separated sequence of words. The first word is
the command name; the rest are arguments. Resolution order at execution:

1. **Function table** - user-defined functions, see [Functions](#functions).
2. **Builtins** - see [Builtins](#builtins).
3. **External path lookup** - `/bin/<name>`, then `/usr/bin/<name>`. Absolute
   paths are used as-is.

If none match, vega prints `<name>: command not found` and the command
returns 127.

### Variables and expansion

```sh
let greeting hello       # set
echo $greeting            # -> hello
echo ${greeting}          # -> hello (braces disambiguate)
echo "$greeting world"    # -> hello world (in double quotes)
echo "{greeting} world"   # -> hello world (brace interp, no $ needed)
```

Special variables:

| Name  | Meaning                                              |
| ----- | ---------------------------------------------------- |
| `$?`  | Exit status of the most recently completed command   |
| `$$`  | Current shell PID                                    |

Unset variables expand to the empty string. Field splitting on expanded
values is **not** performed - `$var` always produces a single argv entry.

`{var}` brace interpolation is **only** active inside double-quoted strings.
Outside quotes, `{` is a structural token (block delimiter), so `echo {x}`
is a syntax error.

### Command substitution

```sh
echo "today is $(pwd)"
let user $(whoami)
```

`$(cmd)` runs `cmd` in a forked subshell with stdout captured; the
captured bytes (without the newlines at their end) replace the
substitution. `cmd` is itself parsed by vega - pipes, control flow, etc.
all work inside.

Like variables, substitutions produce a single argv entry; whitespace in
the captured output is preserved verbatim, never split.

Subshell limitation: variables / function definitions made inside `$(...)`
do not propagate back to the parent shell. Only the captured stdout does.

### Pipes

```sh
ls / | cat
ls | head -n 5 | tail -n 3        # if head/tail were available
```

Vega forks N children for an N-stage pipeline, plumbed by N-1 pipes. Each
stage's stdin/stdout is wired to the adjacent pipe ends; per-stage
redirections override the pipeline plumbing on the affected fd (matching
bash). Pipeline exit status is the **last stage's** status - there is no
`pipefail` mode.

Builtins inside a pipeline run in a forked subshell, so e.g. `cd /tmp | cat`
does not change the parent shell's directory.

### Redirections

| Operator | Effect                                    |
| -------- | ----------------------------------------- |
| `>`      | Truncate-write stdout to file             |
| `>>`     | Append-write stdout to file               |
| `<`      | Read stdin from file                      |
| `<<<`    | Here-string (see below)                   |
| `<<`     | Heredoc (see below)                       |

Multiple redirs targeting the same fd apply in source order - last one
wins, again matching bash. Targets are subject to expansion at apply time
(so `> $logfile` works when `$logfile` is set).

```sh
echo done > /tmp.out
echo more >> /tmp.out
cat < /tmp.out
```

Note: stderr (`2>`) is **not** supported. There is currently no way to
redirect or silence error output.

### Here-strings and heredocs

**Here-string `<<<`** - feeds a single string (with an implicit trailing
newline) onto stdin:

```sh
cat <<< "literal text"
```

**Heredoc `<<`** - feeds a multi-line body, terminated by a line whose
content equals the delimiter exactly:

```sh
cat << EOF
first line
second line
EOF
```

The delimiter is alone on its line. `$` and `{name}` are replaced in the text,
unless the delimiter has quotes: `<< 'EOF'`. The rest of the line is still part
of the command: `cat << EOF | wc -l`.

### Logical operators and sequencing

```sh
cmd1 && cmd2     # cmd2 runs only if cmd1 returned 0
cmd1 || cmd2     # cmd2 runs only if cmd1 returned non-zero
cmd1 ;  cmd2     # always run both, status is cmd2's
cmd1 \n cmd2     # newline acts as ;
```

`&&` and `||` short-circuit. `;` and newline are full statement separators
that always advance.

### Control flow: `if` / `else`

```sh
if cmd { ... }
if cmd { ... } else { ... }
if cmd { ... } else if cmd2 { ... } else { ... }
```

`cmd` is any pipeline; status 0 is "true", non-zero is "false". The body
is a brace-delimited list. Multi-line bodies need newlines or `;`
between statements.

### Control flow: `while`

```sh
while cmd { body }
```

Loops while `cmd` returns 0. There is no `break` or `continue`.

Ctrl-C ends the running command and the loops around it. The status is then
130. An interactive host calls `vega_own_terminal()`: each command then has the
terminal and gets the signal. In its own `SIGINT` handler, which ends the loops
of builtins, it calls `vega_interrupt()`.

### Control flow: `for`

```sh
for x in a b c { echo $x }
for f in "hello world" "second" { echo "{f}" }
```

Iterates over space-separated words, binding each to the loop variable.
`in` is required. Each word is expanded at iteration time - `for x in
$list` doesn't field-split, so `$list` is one iteration with the whole
value bound to `x`.

The loop variable persists after the loop in the global scope; there's
no local scope.

### Functions

```sh
fn greet(name) {
  echo "hi, {name}"
}
greet world           # -> hi, world

fn pair(a b) {
  echo "{a} and {b}"
}
pair foo bar          # -> foo and bar
```

A function exists once its definition has run. Calls bind the arguments to
the named parameters. **There is no local scope** - args clobber globals of the same name. Missing args
bind to the empty string; extra args are ignored.

Functions can call other functions (and themselves), use builtins, run
external commands, redirect, pipe, etc. Status is the body's last
command's status. There is no explicit `return` keyword.

Defining a function again replaces it.

### `cmd!` fail-fast sugar

A trailing `!` on the command name marks the command as fail-fast: if it
exits non-zero, the shell exits with that status, printing
`vega: '<name>!' failed`.

```sh
cd! /work        # if /work doesn't exist, the shell exits
pwd!             # safe - pwd never fails
```

The `!` must be glued to the name (`cmd!`, not `cmd !`). It applies only
to `argv[0]`; trailing `!` on later arguments is literal.

Limitation: fail-fast does **not** trigger when the cmd appears inside a
pipeline (the failing stage runs in a forked child and only `_exit`s the
child, not the parent shell).

### Multi-line input

The shell reads lines until they are a complete statement: no open quote,
`{` or `$(`, and no heredoc without its end. Until then the prompt is `»`.

### Syntax errors

Nothing of the script runs, and the status is 2. Errors are printed on the
error output.

---

## Builtins

| Name      | Synopsis                          | Effect                                    |
| --------- | --------------------------------- | ----------------------------------------- |
| `help`    | `help`                            | List builtins and short descriptions      |
| `version` | `version`                         | Print vega + Alcor2 versions              |
| `clear`   | `clear`                           | Clear the framebuffer console             |
| `exit`    | `exit`                            | Exit the shell (status 0)                 |
| `cd`      | `cd <path>`                       | Change directory; status is `chdir(2)`'s  |
| `pwd`     | `pwd`                             | Print the current working directory       |

Builtins run in the shell process for standalone invocation (so `cd` can
mutate parent state); inside a pipeline they run in a forked subshell.

There is no `true` / `false`. To force success, use `pwd`; to force
failure, use `cd /nonexistent` or any non-existent command.

There is no explicit `return` from a function body; use the body's last
command's status. There is no `unset` for variables - `let var ""` blanks.

---

## Grammar

```
list     := and_or? ((';' | newline) and_or?)*
and_or   := pipeline (('&&' | '||') pipeline)*
pipeline := unit ('|' unit)*
unit     := if | while | for | fn | let | command
if       := 'if' and_or block ('else' (if | block))?
while    := 'while' and_or block
for      := 'for' name 'in' word* block
fn       := 'fn' name '(' name* ')' block
let      := 'let' name word
block    := '{' list '}'
command  := (word | redirection)+
```

The keywords are ordinary words anywhere else: `echo while` prints `while`.

---

## Architecture

```
user/core/vega/       the language: text -> syntax tree
  lexer.c             tokens
  parse.c             recursive descent parser
  ast.c               life of the tree
user/sdk/vega/        the runtime
  vega.c              entry points
  exec.c              commands, pipes, functions
  expand.c            variables, quotes and $ in the words
user/apps/shell/      the interactive shell
user/apps/vega/       runs scripts without the shell
```

The words stay in the tree as they are written, with their quotes. `expand.c`
gives their value each time that a node runs, so the tree never changes and
loops can run it again.

A program that runs scripts gives its own builtins with `vega_init()`. The tests
are in `tests/unit/test_vega.c`.

---

## Differences from bash

| Feature             | Bash                              | Vega                              |
| ------------------- | --------------------------------- | --------------------------------- |
| `if`                | `if cmd; then ...; fi`            | `if cmd { ... }`                  |
| `else`              | `else ... fi`                     | `else { ... }`                    |
| `while`             | `while cmd; do ...; done`         | `while cmd { ... }`               |
| `for`               | `for x in a b; do ...; done`      | `for x in a b { ... }`            |
| Function            | `f() { ... }`                     | `fn f(a, b) { ... }` (space-sep)  |
| String interp       | `"$x and ${y}"`                   | `"$x and {y}"` (braces, no `$`)   |
| Arithmetic          | `$((a+b))`                        | (none yet)                        |
| Cmd substitution    | `` `cmd` `` and `$(cmd)`          | `$(cmd)` only                     |
| Last status         | `$?`                              | `$?`                              |
| Try-or-die          | manual `set -e`                   | `cmd!` (postfix)                  |
| Set variable        | `name=value`                      | `let name value`                  |
| Comment             | `#`                               | `#`                               |
| Field splitting     | `$var` splits on IFS              | `$var` is always one entry        |
| Pipefail            | `set -o pipefail`                 | (none)                            |
| stderr redir        | `2>file`, `2>&1`                  | (none)                            |
| Background `&`      | `cmd &`                           | (none)                            |
| `unset`             | `unset name`                      | use `let name ""`                 |

---

## Known limitations

- No redirection of the error output (`2>`), no background jobs (`&`).
- No `return`, `break`, `continue`, `unset` or arithmetic.
- No local variables: the parameters of a function are global.
- No globbing, and no splitting: `$var` is always one argument.
- A redirection is for one command, not for a block.
- `cmd!` in a pipeline only ends its own stage.
