/*
 * Export thunks: run a C callback, then tail-jump into the original export
 * with all argument registers (and the caller's stack arguments) untouched.
 */
    .intel_syntax noprefix
    .text

.macro THUNK name, callback
    .globl \name
    .globl o_\name
\name:
    push rcx
    push rdx
    push r8
    push r9
    sub rsp, 0x68              /* 0x20 shadow space + xmm0-3, keeps 16-byte alignment */
    movdqu [rsp+0x20], xmm0
    movdqu [rsp+0x30], xmm1
    movdqu [rsp+0x40], xmm2
    movdqu [rsp+0x50], xmm3
    call \callback
    movdqu xmm0, [rsp+0x20]
    movdqu xmm1, [rsp+0x30]
    movdqu xmm2, [rsp+0x40]
    movdqu xmm3, [rsp+0x50]
    add rsp, 0x68
    pop r9
    pop r8
    pop rdx
    pop rcx
    jmp [rip + o_\name]
.endm

THUNK DLL_RunTick, mp_tick
THUNK DLL_StartMultiplayerGame, mp_reset
THUNK DLL_StartMultiplayerGameSynced, mp_reset
THUNK DLL_LoadMapToPlay, mp_reset
THUNK DLL_LoadSaveGame, mp_reset

    .data
    .balign 8
o_DLL_RunTick:                     .quad 0
o_DLL_StartMultiplayerGame:        .quad 0
o_DLL_StartMultiplayerGameSynced:  .quad 0
o_DLL_LoadMapToPlay:               .quad 0
o_DLL_LoadSaveGame:                .quad 0
