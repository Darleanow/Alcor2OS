/**
 * @file grendizer.h
 * @brief Command line parsing for the programs of Alcor2.
 *
 * @code
 * int         verbose = 0;
 * const char *output  = NULL;
 * gr_opt      opts[]  = {
 *     GR_FLAG('v', "verbose", &verbose, "Enable verbose output"),
 *     GR_STR('o', "output", &output, "PATH", "Write output to PATH"),
 *     GR_END
 * };
 * gr_spec spec = {.program = "mytool", .usage = "[options] <input>",
 *                 .options = opts};
 * gr_rest rest;
 * int     rc = gr_parse(&spec, argc, argv, &rest, NULL, 0);
 * if(rc != GR_OK)
 *   return rc == GR_HELP ? 0 : 1;
 * @endcode
 *
 * Short flags may be grouped (-xvz), a value is glued or the next argument
 * (-oPATH, --output=PATH, --output PATH) and "--" ends the options. --help and
 * -h are built in. For a program with subcommands, see ::gr_dispatch.
 */

#ifndef GRENDIZER_H
#define GRENDIZER_H

#include <stddef.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C"
{
#endif

/**
 * @defgroup gr_rc Return codes
 * @{
 */

/** Parsing succeeded; positional args are ready in ::gr_rest. */
#define GR_OK 0

/**
 * Built-in help was triggered (@c --help or @c -h with no caller definition).
 * Usage has been printed; the caller should exit with code 0.
 */
#define GR_HELP 1

/** A parse error occurred; an error message was written to the caller buffer.
 */
#define GR_ERR (-1)

  /** @} */

  /**
   * @brief Kind of a single ::gr_opt entry.
   *
   * Select the appropriate kind when declaring options with ::gr_opt or the
   * helper macros (::GR_FLAG, ::GR_STR, ...).
   */
  typedef enum
  {
    /** Sentinel: terminates a ::gr_opt array.  Use ::GR_END . */
    GR_KIND_END = 0,

    /** @c int set to 1. */
    GR_KIND_FLAG,

    /** @c int incremented each time (-vvv). */
    GR_KIND_COUNT,

    /** @c const @c char* that points into @p argv. */
    GR_KIND_STR,

    /** @c long, in decimal. */
    GR_KIND_INT,

    /** @c unsigned @c long, in decimal. */
    GR_KIND_UINT,

    /** @c double, as strtod() reads it. */
    GR_KIND_FLOAT,
  } gr_kind;

  /** @brief One option, built with the macros below. ::GR_END ends the table.
   */
  typedef struct gr_opt
  {
    /** Short single-character key, e.g. @c 'v' for @c -v ; @c 0 if none. */
    char short_name;

    /** Long name without leading dashes, e.g. @c "verbose" ; @c NULL if none.
     */
    const char *long_name;

    /** Typed output pointer; must match ::gr_kind as documented. */
    void *storage;

    /**
     * Hint shown in the value column for value-taking kinds
     * (::GR_KIND_STR, ::GR_KIND_INT, etc.).  E.g. @c "PATH" or @c "N" .
     * Ignored for ::GR_KIND_FLAG and ::GR_KIND_COUNT .
     */
    const char *value_hint;

    /** One-line description shown in generated help text. */
    const char *help;

    /** @private Kind tag; set by the helper macros. */
    gr_kind kind;
  } gr_opt;

/**
 * @defgroup gr_macros Option constructor macros
 *
 * Use these instead of designated initialisers for cleaner table declarations.
 * @{
 */

/** @brief Declare a ::GR_KIND_FLAG option. */
#define GR_FLAG(short, long, storage, help)                                    \
  {(short), (long), (storage), NULL, (help), GR_KIND_FLAG}

/** @brief Declare a ::GR_KIND_COUNT option. */
#define GR_COUNT(short, long, storage, help)                                   \
  {(short), (long), (storage), NULL, (help), GR_KIND_COUNT}

/** @brief Declare a ::GR_KIND_STR option. */
#define GR_STR(short, long, storage, hint, help)                               \
  {(short), (long), (storage), (hint), (help), GR_KIND_STR}

/** @brief Declare a ::GR_KIND_INT option. */
#define GR_INT(short, long, storage, hint, help)                               \
  {(short), (long), (storage), (hint), (help), GR_KIND_INT}

/** @brief Declare a ::GR_KIND_UINT option. */
#define GR_UINT(short, long, storage, hint, help)                              \
  {(short), (long), (storage), (hint), (help), GR_KIND_UINT}

/** @brief Declare a ::GR_KIND_FLOAT option. */
#define GR_FLOAT(short, long, storage, hint, help)                             \
  {(short), (long), (storage), (hint), (help), GR_KIND_FLOAT}

/** @brief Sentinel that terminates a ::gr_opt array. */
#define GR_END {0, NULL, NULL, NULL, NULL, GR_KIND_END}

  /** @} */

  /**
   * @brief Parsing context passed to ::gr_parse.
   *
   * All fields except @c options are optional (may be @c NULL or zero).
   */
  typedef struct gr_spec
  {
    /**
     * Program name shown in usage output.  When @c NULL the library uses
     * the basename of @c argv[0] .
     */
    const char *program;

    /**
     * One-line usage synopsis appended after the program name, e.g.
     * @c "[options] <input> [<output>]" .  When @c NULL the library
     * emits @c "[options]" .
     */
    const char *usage;

    /**
     * Sentinel-terminated option table.  Must not be @c NULL unless no
     * options are expected; use a table with only ::GR_END in that case.
     */
    const gr_opt *options;

    /**
     * Optional paragraph printed at the end of usage output, below the
     * options table.  Useful for examples or notes.
     */
    const char *epilog;
  } gr_spec;

  /**
   * @brief Positional arguments collected by ::gr_parse.
   *
   * On success, @c argv[0..argc-1] point into the original @p argv memory.
   * The slice is valid as long as the original @p argv is in scope.
   */
  typedef struct gr_rest
  {
    int    argc; /**< Number of positional arguments. */
    char **argv; /**< Pointer into the reordered @p argv array. */
  } gr_rest;

  /**
   * @brief Parse the options of @p argv and gather the other arguments.
   *
   * @param argv    Reordered: the positional arguments come first.
   * @param rest    Filled with the positional arguments.
   * @param errbuf  Receives the error message, cut to @p errcap bytes. Without
   *                it the message goes to stderr.
   * @return ::GR_OK, ::GR_HELP (the help was printed) or ::GR_ERR.
   */
  int gr_parse(
      const gr_spec *spec, int argc, char **argv, gr_rest *rest, char *errbuf,
      size_t errcap
  );

  /** @brief Print the help of @p spec to @p stream, stdout if @c NULL. */
  void gr_usage(const gr_spec *spec, FILE *stream);

  /**
   * @brief Leaf handler called after the subcommand path is resolved.
   *
   * @param argc      Remaining argument count (not including the subcommand
   * token).
   *
   * @return Conventional process exit code; 0 means success.
   */
  typedef int (*gr_cmd_fn)(void *userdata, int argc, char **argv);

  /**
   * @brief Node in the subcommand tree.
   *
   * Leaf nodes have @c children == @c NULL and @c child_count == 0 , and
   * must supply a non-NULL @c run handler.
   *
   * Group nodes have @c child_count @> 0 and @c run == @c NULL .
   *
   * Terminate a sibling array with ::GR_CMD_END .
   */
  typedef struct gr_cmd
  {
    /** Subcommand token, e.g. @c "push" or @c "schema" .  @c NULL = sentinel.
     */
    const char *name;

    /** One-line summary shown in the parent group's help listing. */
    const char *summary;

    /** Optional extended description shown in the command's own help output. */
    const char *details;

    /** Handler for leaf nodes; @c NULL for group nodes. */
    gr_cmd_fn run;

    /** Child command table for group nodes; @c NULL for leaf nodes. */
    const struct gr_cmd *children;

    /** Number of entries in @p children (excluding the sentinel). */
    size_t child_count;
  } gr_cmd;

/** @brief Sentinel that terminates a ::gr_cmd array. */
#define GR_CMD_END {NULL, NULL, NULL, NULL, NULL, 0}

  /**
   * @brief Application root descriptor passed to ::gr_dispatch.
   */
  typedef struct gr_app
  {
    /** Program name; @c NULL falls back to @c argv[0] basename. */
    const char *program;

    /** Short banner shown in the top-level help output. */
    const char *blurb;

    /** Top-level command table (non-NULL). */
    const gr_cmd *commands;

    /** Number of entries in @p commands (excluding the sentinel). */
    size_t command_count;

    /** Forwarded verbatim to every ::gr_cmd_fn @c userdata parameter. */
    void *userdata;
  } gr_app;

  /**
   * @brief Run the subcommand that @p argv names (tool schema dump ...).
   *
   * "help", "--help" and "-h" print the help of any level.
   *
   * @return What the handler returns, 0 after the help, 2 on a usage error.
   */
  int gr_dispatch(const gr_app *app, int argc, char **argv);

  /**
   * @brief The part of @p path after the last '/', without a copy.
   * @return "." if @p path is @c NULL, empty or ends with '/'.
   */
  const char *gr_basename(const char *path);

#ifdef __cplusplus
}
#endif

#endif /* GRENDIZER_H */
