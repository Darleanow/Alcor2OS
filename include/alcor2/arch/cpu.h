/**
 * @file include/alcor2/arch/cpu.h
 * @brief x86_64 CPU control and state management.
 *
 * Low-level operations: halting, interrupts, MSR access for thread-local
 * storage.
 */

#ifndef ALCOR2_CPU_H
#define ALCOR2_CPU_H

#include <alcor2/types.h>

/**
 * @brief Saved registers on syscall entry (x86_64 System V layout).
 *
 * The ASM syscall stub pushes registers in this exact order so the dispatcher
 * receives a pointer to this struct. Offsets are verified by _Static_assert.
 */
typedef struct syscall_frame
{
  u64 r15, r14, r13, r12, r11, r10, r9, r8;
  u64 rbp, rdi, rsi, rdx, rcx, rbx;
  u64 rax;
  u64 rip;
  u64 rflags;
  u64 rsp;
} syscall_frame_t;

_Static_assert(
    offsetof(syscall_frame_t, rax) == (size_t)14 * 8, "syscall_frame rax"
);
_Static_assert(
    offsetof(syscall_frame_t, rip) == (size_t)15 * 8, "syscall_frame rip"
);
_Static_assert(
    offsetof(syscall_frame_t, rflags) == (size_t)16 * 8, "syscall_frame rflags"
);
_Static_assert(
    offsetof(syscall_frame_t, rsp) == (size_t)17 * 8, "syscall_frame rsp"
);

/** @name Model-specific registers
 * @{ */
#define MSR_PAT     0x00000277
#define MSR_EFER    0xC0000080
#define MSR_STAR    0xC0000081
#define MSR_LSTAR   0xC0000082
#define MSR_SFMASK  0xC0000084
#define MSR_FS_BASE 0xC0000100
#define MSR_GS_BASE 0xC0000101
#define EFER_SCE    (1 << 0)
/** @} */

u64  cpu_read_msr(u32 msr);
void cpu_write_msr(u32 msr, u64 value);

/**
 * @brief Halt the CPU indefinitely.
 *
 * Disables interrupts and enters an infinite HLT loop.
 */
NORETURN void cpu_halt(void);

/**
 * @brief Pause instruction (hint for spinlocks).
 */
void cpu_pause(void);

/**
 * @brief Disable hardware interrupts (CLI).
 */
void cpu_disable_interrupts(void);

/**
 * @brief Enable hardware interrupts (STI).
 */
void cpu_enable_interrupts(void);

/**
 * @brief Enable SSE/AVX instructions.
 */
void cpu_enable_sse(void);

/**
 * @brief Initialize the Page Attribute Table MSR.
 *
 * Programs IA32_PAT so that the PAT bit (VMM_WC) selects Write-Combining.
 * Must be called before any WC framebuffer mapping is established.
 */
void cpu_init_pat(void);

/**
 * @brief Set the FS base MSR for thread-local storage.
 * @param addr Linear address for FS segment base.
 */
void cpu_set_fs_base(u64 addr);

/**
 * @brief Get the current FS base MSR value.
 * @return FS base address.
 */
u64 cpu_get_fs_base(void);

/**
 * @brief Set the GS base MSR.
 * @param addr Linear address for GS segment base.
 */
void cpu_set_gs_base(u64 addr);

/**
 * @brief Get the current GS base MSR value.
 * @return GS base address.
 */
u64 cpu_get_gs_base(void);

/**
 * @brief Get the current CR3 (PML4) value.
 * @return Physical address of the PML4 table.
 */
u64 cpu_read_cr3(void);

/**
 * @brief Set the current CR3 (PML4) value and flush the TLB.
 * @param pml4_phys Physical address of the new PML4 table.
 */
void cpu_write_cr3(u64 pml4_phys);

/** @brief Invalidate a single page in the TLB. */
void cpu_invlpg(u64 virt);

#endif
