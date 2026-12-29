/**
 * @file
 * @brief Command-line entry point for Fleed.
 */

#include <fleed/Editor.hpp>

#include <cstdio>
#include <grendizer.h>
#include <iostream>

/**
 * @brief Parse the file argument and run one editing session.
 * @param argc  Number of command-line arguments, including the program name.
 * @param argv  Argument vector. The first operand names the file to edit.
 * @return Zero for help or a clean exit, one on error.
 */
int main(int argc, char **argv)
{
  gr_opt        opts[] = {GR_END};
  const gr_spec spec   = {"fleed", "<file>", opts, nullptr};
  gr_rest       rest {};
  char          errbuf[128] {};

  const int     rc = gr_parse(&spec, argc, argv, &rest, errbuf, sizeof errbuf);
  if(rc == GR_HELP)
    return 0;
  if(rc != GR_OK) {
    std::cerr << errbuf << '\n';
    return 1;
  }
  if(rest.argc < 1) {
    gr_usage(&spec, stderr);
    return 1;
  }

  return fleed::Editor(rest.argv[0]).run();
}
