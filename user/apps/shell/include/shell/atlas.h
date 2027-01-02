/**
 * @file shell/atlas.h
 * @brief Font of the console.
 */

#ifndef SHELL_ATLAS_H
#define SHELL_ATLAS_H

/** @brief Draw the characters of a TTF font and give them to the console.
 * @return -1 on error: the console keeps its own font. */
int atlas_submit(const char *font_path);

#endif /* SHELL_ATLAS_H */
