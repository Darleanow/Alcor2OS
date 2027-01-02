/**
 * @file src/kernel/process/internal.h
 * @brief What the files of this directory share.
 */

#ifndef ALCOR2_PROCESS_INTERNAL_H
#define ALCOR2_PROCESS_INTERNAL_H

#include <alcor2/proc/proc.h>

extern proc_t  proc_table[PROC_MAX];
extern proc_t *current_proc;

/** @brief Let go of the executable file of @p p. */
void proc_release_image(proc_t *p);

/** @brief Give a vfork child its own memory, never the one of its parent. */
void proc_detach_vfork_mm(proc_t *p);

/** @brief Resume the parent that vfork holds until @p child lets it go. */
void proc_vfork_wake_parent(const proc_t *child);

/** @brief Free the kernel stack in use, once another one replaced it. */
void proc_retire_stack(void *stack);

#endif /* ALCOR2_PROCESS_INTERNAL_H */
