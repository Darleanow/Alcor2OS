/**
 * @file src/arch/x86_64/syscall_arch.c
 * @brief Setup of the SYSCALL and SYSRET instructions.
 */

#include <alcor2/arch/cpu.h>
#include <alcor2/drivers/console.h>

extern void syscall_entry(void);

void        syscall_init(void)
{
  u64 efer = cpu_read_msr(MSR_EFER);
  efer |= EFER_SCE;
  cpu_write_msr(MSR_EFER, efer);

  /* STAR[47:32]=0x28: SYSCALL -> kernel CS 0x28, SS 0x30.
   * STAR[63:48]=0x33: SYSRET -> user CS base+16, SS base+8. The base carries
   * RPL 3 because SYSRET does not OR it into the selector - a base of 0x30
   * would yield SS 0x38 (RPL 0), faulting the next iretq that revalidates it.
   */
  u64 star = ((u64)0x28 << 32) | ((u64)0x33 << 48);
  cpu_write_msr(MSR_STAR, star);

  cpu_write_msr(MSR_LSTAR, (u64)syscall_entry);
  cpu_write_msr(MSR_SFMASK, 0x200);

  console_print("[SYSCALL] Initialized\n");
}
