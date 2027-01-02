/**
 * @file include/alcor2/arch/fpu.h
 * @brief The x87, SSE and AVX registers. The kernel does not use them.
 */

#ifndef ALCOR2_ARCH_FPU_H
#define ALCOR2_ARCH_FPU_H

#include <alcor2/types.h>

/** @brief FXSAVE area, XSAVE header and upper halves of the AVX registers. */
typedef struct
{
  _Alignas(64) u8 bytes[512 + 64 + 256];
} fpu_state_t;

/** @brief Keep the current registers as the ones of a new program. */
void fpu_init(bool avx);

/** @brief Write the registers of a new program to @p state. */
void fpu_state_init(fpu_state_t *state);

/** @brief Make a state written by a program safe for fpu_restore(). */
void fpu_state_sanitize(fpu_state_t *state);

void fpu_save(fpu_state_t *state);
void fpu_restore(const fpu_state_t *state);

#endif
