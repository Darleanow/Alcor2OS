;;
;; Alcor2 Process Assembly Helpers
;;

section .text
global proc_fork_child_entry

;;
;; proc_fork_child_entry
;;
;; Called after context_switch to a new process.
;; The kernel stack has a syscall_frame_t ready (with rax=0 for child return).
;; This mirrors syscall_entry's return path to restore registers and sysret.
;;
;; Stack layout (from top, same as syscall_entry):
;;   r15,r14,r13,r12,r11,r10,r9,r8,rbp,rdi,rsi,rdx,rcx,rbx,rax,rip,rflags,rsp
;;
proc_fork_child_entry:
    ;; CR3 has been switched by proc_switch

    ;; Set user data segments. Skip FS/GS - loading a selector clobbers
    ;; FS_BASE / GS_BASE MSRs (descriptor base = 0 for user data), which
    ;; would wipe the TLS pointer that proc_switch just restored.
    mov ax, 0x3B            ; User Data Segment | RPL 3
    mov ds, ax
    mov es, ax
    
    ;; Disable interrupts before restoring (will be re-enabled by sysret)
    cli
    
    ;; Restore registers from syscall_frame_t (same as syscall_entry return)
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rbp
    pop rdi
    pop rsi
    pop rdx
    add rsp, 8              ; skip rcx (restored from rip slot via sysret)
    pop rbx
    pop rax                 ; = 0 (child's fork return value)
    pop rcx                 ; user RIP (for sysret)
    pop r11                 ; user RFLAGS (for sysret)
    pop rsp                 ; user RSP
    
    ;; Return to Ring 3
    o64 sysret

section .note.GNU-stack noalloc noexec nowrite progbits
