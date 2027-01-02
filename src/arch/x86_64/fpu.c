/**
 * @file src/arch/x86_64/fpu.c
 * @brief Saves and restores the x87, SSE and AVX registers.
 */

#include <alcor2/arch/fpu.h>
#include <alcor2/kstdlib.h>

#define MXCSR          24
#define MXCSR_MASK     28
#define MXCSR_ALL_BITS 0xFFBF /* when the CPU reports no mask */
#define XSAVE_HEADER   512
#define XSAVE_PARTS    7 /* x87, SSE, AVX */

static bool        use_xsave;
static fpu_state_t initial;

void               fpu_init(bool avx)
{
  use_xsave = avx;
  fpu_save(&initial);
}

void fpu_state_init(fpu_state_t *state)
{
  kmemcpy(state, &initial, sizeof(*state));
}

void fpu_save(fpu_state_t *state)
{
  if(use_xsave)
    __asm__ volatile("xsave64 %0" : "+m"(*state) : "a"(XSAVE_PARTS), "d"(0));
  else
    __asm__ volatile("fxsave64 %0" : "=m"(*state));
}

void fpu_restore(const fpu_state_t *state)
{
  if(use_xsave)
    __asm__ volatile("xrstor64 %0" ::"m"(*state), "a"(XSAVE_PARTS), "d"(0));
  else
    __asm__ volatile("fxrstor64 %0" ::"m"(*state));
}

/* The restore instructions fault on a reserved bit. */
void fpu_state_sanitize(fpu_state_t *state)
{
  u32 mask = *(const u32 *)&initial.bytes[MXCSR_MASK];
  *(u32 *)&state->bytes[MXCSR] &= mask ? mask : MXCSR_ALL_BITS;

  u64 *header = (u64 *)&state->bytes[XSAVE_HEADER];
  header[0] &= XSAVE_PARTS;
  kzero(&header[1], 7 * sizeof(u64));
}
