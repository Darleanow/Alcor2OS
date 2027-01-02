/**
 * @file vega/internal/expand.h
 * @brief From the words of the source to their values.
 */

#ifndef VEGA_EXPAND_H
#define VEGA_EXPAND_H

/** @brief Set $?. */
void expand_set_status(int status);

/** @brief Value of a word: its quotes are removed, its $ replaced. It is always
 * one word, even with spaces.
 * @return A string to free, or NULL if a $(...) could not run. */
char *expand_word(const char *word);

/** @brief Same for the lines of a heredoc, where quotes are ordinary. */
char *expand_heredoc(const char *text);

#endif /* VEGA_EXPAND_H */
