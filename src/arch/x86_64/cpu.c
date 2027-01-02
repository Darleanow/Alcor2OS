/**
 * @file src/arch/x86_64/cpu.c
 * @brief CPU control and management implementation.
 */

#include <alcor2/arch/cpu.h>
#include <alcor2/arch/fpu.h>
#include <alcor2/drivers/console.h>

u64 cpu_read_msr(u32 msr)
{
  u32 lo, hi;
  __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
  return ((u64)hi << 32) | lo;
}

void cpu_write_msr(u32 msr, u64 value)
{
  __asm__ volatile(
      "wrmsr" ::"a"((u32)value), "d"((u32)(value >> 32)), "c"(msr)
  );
}

/* One memory type per byte. Only entry 4, that VMM_WC selects, differs from
 * the reset values: Limine maps the memory through the first ones. */
void cpu_init_pat(void)
{
  u64 pat = 0;
  pat |= (u64)6 << (0 * 8); /* WB  */
  pat |= (u64)4 << (1 * 8); /* WT  */
  pat |= (u64)7 << (2 * 8); /* UC- */
  pat |= (u64)0 << (3 * 8); /* UC  */
  pat |= (u64)1 << (4 * 8); /* WC  */
  pat |= (u64)6 << (5 * 8); /* WB  */
  pat |= (u64)7 << (6 * 8); /* UC- */
  pat |= (u64)0 << (7 * 8); /* UC  */
  cpu_write_msr(MSR_PAT, pat);
}

NORETURN void cpu_halt(void)
{
  cpu_disable_interrupts();
  for(;;)
    __asm__ volatile("hlt");
}

void cpu_pause(void)
{
  __asm__ volatile("pause");
}

void cpu_disable_interrupts(void)
{
  __asm__ volatile("cli");
}

void cpu_enable_interrupts(void)
{
  __asm__ volatile("sti");
}

void cpu_set_fs_base(u64 addr)
{
  cpu_write_msr(MSR_FS_BASE, addr);
}

u64 cpu_get_fs_base(void)
{
  return cpu_read_msr(MSR_FS_BASE);
}

void cpu_set_gs_base(u64 addr)
{
  cpu_write_msr(MSR_GS_BASE, addr);
}

u64 cpu_get_gs_base(void)
{
  return cpu_read_msr(MSR_GS_BASE);
}

void cpu_enable_sse(void)
{
  u64 cr0, cr4;

  __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));

  cr0 &= ~(1UL << 2); /* EM: no x87 emulation */
  cr0 |= (1UL << 1);  /* MP: monitor coprocessor */

  __asm__ volatile("mov %0, %%cr0" ::"r"(cr0));

  __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));

  u32 ecx1 = 0, ebx7 = 0, unused;
  __asm__ volatile("cpuid"
                   : "=a"(unused), "=b"(unused), "=c"(ecx1), "=d"(unused)
                   : "a"(1), "c"(0));
  __asm__ volatile("cpuid"
                   : "=a"(unused), "=b"(ebx7), "=c"(unused), "=d"(unused)
                   : "a"(7), "c"(0));

  cr4 |= (1UL << 9);  /* OSFXSR */
  cr4 |= (1UL << 10); /* OSXMMEXCPT */
  if(ebx7 & (1UL << 0))
    cr4 |= (1UL << 16); /* FSGSBASE */
  if(ecx1 & (1UL << 26))
    cr4 |= (1UL << 18); /* OSXSAVE */

  __asm__ volatile("mov %0, %%cr4" ::"r"(cr4));

  __asm__ volatile("fninit");

  if(ecx1 & (1UL << 26)) {
    u64 xcr0 = (1UL << 0) | (1UL << 1); /* x87 + SSE */
    if(ecx1 & (1UL << 28))
      xcr0 |= (1UL << 2); /* AVX */
    __asm__ volatile("xsetbv" ::"a"((u32)xcr0), "d"((u32)(xcr0 >> 32)), "c"(0));
  }

  fpu_init((ecx1 & (1UL << 26)) && (ecx1 & (1UL << 28)));

  console_print("[CPU] SSE/AVX/FPU enabled\n");
}

u64 cpu_read_cr3(void)
{
  u64 cr3;
  __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
  return cr3;
}

void cpu_write_cr3(u64 pml4_phys)
{
  __asm__ volatile("mov %0, %%cr3" : : "r"(pml4_phys) : "memory");
}

void cpu_invlpg(u64 virt)
{
  __asm__ volatile("invlpg (%0)" : : "r"(virt) : "memory");
}
