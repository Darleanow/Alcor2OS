# Grendizer

The library that parses the command line of the Alcor2 programs. It allocates
nothing: the values point into `argv`.

```c
#include <grendizer.h>
#include <stdio.h>

int main(int argc, char **argv)
{
  int         verbose = 0;
  const char *output  = NULL;
  long        lines   = 10;

  const gr_opt opts[] = {
      GR_FLAG('v', "verbose", &verbose, "Say what happens"),
      GR_STR('o', "output", &output, "PATH", "Write to PATH"),
      GR_INT('n', NULL, &lines, "COUNT", "Number of lines"),
      GR_END,
  };
  const gr_spec spec = {
      .program = "mytool",
      .usage   = "[options] [file...]",
      .options = opts,
  };

  gr_rest rest;
  int     rc = gr_parse(&spec, argc, argv, &rest, NULL, 0);
  if(rc != GR_OK)
    return rc == GR_HELP ? 0 : 1;

  for(int i = 0; i < rest.argc; i++)
    printf("%s\n", rest.argv[i]);
  return 0;
}
```

`gr_parse` prints the help for `-h` and `--help`, and the errors on `stderr`.
Give it a buffer instead of `NULL, 0` to print the error yourself.

| Option     | Storage           | Value                       |
| ---------- | ----------------- | --------------------------- |
| `GR_FLAG`  | `int *`           | 1 when the option is there  |
| `GR_COUNT` | `int *`           | one more each time (`-vvv`) |
| `GR_STR`   | `const char **`   | the text                    |
| `GR_INT`   | `long *`          | decimal number              |
| `GR_UINT`  | `unsigned long *` | decimal number, not below 0 |
| `GR_FLOAT` | `double *`        | what `strtod` reads         |

The short name can be `0` and the long name `NULL`. What the user can type:

- `-xvz` for three flags, `-oPATH` or `-o PATH` for a value
- `--output=PATH` or `--output PATH`
- options and files in any order, and `--` before a file that starts with `-`

The programs of `user/bin` and `user/apps` are linked with it, see
`user/programs.lua`.
