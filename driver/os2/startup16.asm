; SPDX-License-Identifier: GPL-2.0-only
;
; startup16.asm - 16-bit device headers, Ring-3 INIT bounce into Ring 0, strategy stubs,
; IRQ/context-hook/timer entry stubs and the DevHlp 32->16 trampoline (Open Watcom WASM).
;
; Trimmed from the iwlwifi mixed 16/32-bit driver skeleton: all NDIS, PROTOCOL.INI and
; firmware loading code has been removed.
;
;   DATA16 offset 0 holds two chained PDD headers:
;     1. I2CHLP$ - internal helper used only during CONFIG.SYS CMD_INIT to bounce from
;                  Ring 3 (IOPL) to Ring 0 so the 32-bit code can be entered and locked.
;     2. I2CTP$  - the public device (diagnostic log is readable from it).
;   Must be linked FIRST so help_header starts at DATA16:0000.

        .386p

        include segments.inc

ATTR_CHAR         equ 08000h
ATTR_OPENCLOSE    equ 00800h
ATTR_LEVEL3       equ 00180h
ATTR_DRV          equ ATTR_CHAR + ATTR_OPENCLOSE + ATTR_LEVEL3

CAP_IOCTL2        equ 00001h
CAP_16MB          equ 00002h
CAP_INITCOMPLETE  equ 00010h
CAP_DRV_LO        equ CAP_IOCTL2 + CAP_16MB + CAP_INITCOMPLETE

STDON             equ 00100h
STERR             equ 08000h
ERR_BAD_CMD       equ 00003h
ERR_GEN_FAIL      equ 0000Ch

CMD_INIT          equ 00h
CMD_OPEN          equ 0Dh
CMD_CLOSE         equ 0Eh

RP_CMD            equ 2
RP_STATUS         equ 3
RP_INIT_DEVHLP    equ 14
RP_INIT_CODEEND   equ 14
RP_INIT_DATAEND   equ 16

OPEN_EXISTS       equ 00001h
OPEN_MODE_RO      equ 00040h

CODE32 segment
        extrn INIT32_             : far
        extrn INIT32_DONE_        : far
        extrn STRATEGY32_         : far
        extrn IRQ32_              : far
        extrn CTXHOOK32_          : far
        extrn TIMER32_            : far
        extrn thunk1632_devhelp   : far
        extrn thunk1632_psd       : far
        extrn thunk1632_rm        : far
        extrn thunk1632_mou       : far
CODE32 ends

DATA16 segment
        extrn __OffFinalDS16      : byte
DATA16 ends

CODE16 segment
        extrn __OffFinalCS16      : byte
        extrn DOSOPEN             : far
        extrn DOSCLOSE            : far
        extrn DOSWRITE            : far
        extrn DOSREAD             : far
        extrn DOSBEEP             : far
CODE16 ends

; ===========================================================================================
; DATA16 (Object 1)
; ===========================================================================================
DATA16 segment

; Header 1: I2CHLP$ (MUST be at DATA16:0000)
        public help_header
help_header:
        dw offset DATA16:main_header
        dw seg    DATA16:main_header
        dw ATTR_DRV
        dw offset CODE16:help_stub_strategy
        dw 0                            ; no IDC entry
        db 'I2CHLP$ '                   ; 8-byte helper device name
        db 8 dup (0)                    ; reserved
        dw CAP_DRV_LO
        dw 0

; Header 2: I2CTP$ (public device)
        public main_header
main_header:
        dd -1                           ; end of header chain
        dw ATTR_DRV
        dw offset CODE16:main_stub_strategy
        dw 0                            ; no IDC entry
        db 'I2CTP$  '                   ; 8-byte device name
        db 8 dup (0)                    ; reserved
        dw CAP_DRV_LO
        dw 0

        public DevHelpInit
DevHelpInit     dd 0                    ; 16:16 DevHlp entry point captured at INIT

InitPktSeg      dw 0
InitPktOff      dw 0
fOpen           dw 0

; Shared INIT data block (layout MUST match INIT16_SHARED in os2dd.h byte-for-byte!)
        public init16_base
init16_base:
init16_rc           dw 0                ; out from INIT32_: 0 = ok, else status word
init16_stop         dw 0                ; out from INIT32_: non-zero if stopped early
init16_mlen         dw 0                ; bytes accumulated in init16_mbuf for DosWrite
init16_flags        dw 0                ; bit 0: wait for a key after the messages (/W), bit 1: beep when loaded (/AA)
        public init16_gdt_sels
init16_gdt_sels     dw 16 dup (0)       ; 16:16 scratch array for AllocGDTSelector
init16_mbuf         db 1024 dup (0)     ; boot banner output buffer

; ACPI.PSD IDC (ACPICA$) record and request packet (unused by this driver so far)
        public psd_name
psd_name        db 'ACPICA$', 0
        public psd_pkt
psd_pkt         db 1Dh, 0, 10h, 0, 0, 0, 0, 0
                db 0, 0, 0, 0, 0, 88h, 9Fh, 0
                db 0, 0, 0
psd_res         db 10 dup (0)
; Resource Manager (RESMGR$) IDC record and scratch block (all RM pointers are 16:16 into DATA16)
        public rm_name
rm_name         db 'RESMGR$', 0
        public rm_sv_ds
rm_sv_ds        dw 0
        public rm_sv_es
rm_sv_es        dw 0
        public rm_blk
rm_blk          db 384 dup (0)
        public rm_att
rm_att          dw 6 dup (0)
        public psd_att
psd_att         dw 6 dup (0)
; MOUSE$ injection block: +0 IDC attach record (6 words), +16 RP_GENIOCTL (29 bytes), +48 MouseDataEx (24 bytes)
        public mou_blk
mou_blk         db 96 dup (0)
szHelpName      db 'I2CHLP$', 0

DATA16 ends

; ===========================================================================================
; CODE16 (Object 2)
; ===========================================================================================
CODE16 segment
        assume cs:CODE16, ds:DATA16

; ---- Helper device (I2CHLP$) strategy routine --------------------------------------------
; Used ONLY during CONFIG.SYS INIT to execute 32-bit Ring-0 code (INIT32_, INIT32_DONE_).
        align 2
help_stub_strategy proc far
        enter   0, 0
        and     sp, 0FFFCh
        pushad
        push    ds
        push    es
        push    fs
        push    gs

        mov     ax, DATA16
        mov     ds, ax
        movzx   ebp, bp

        movzx   eax, byte ptr es:[bx + RP_CMD]
        cmp     eax, CMD_INIT
        je      short @@h_init
        cmp     eax, CMD_OPEN
        je      short @@h_open
        cmp     eax, CMD_CLOSE
        je      short @@h_close

        mov     ax, STDON + STERR + ERR_BAD_CMD
        jmp     short @@h_ret

@@h_init:
        mov     eax, dword ptr es:[bx + RP_INIT_DEVHLP]
        mov     dword ptr DevHelpInit, eax
        mov     word ptr es:[bx + RP_INIT_CODEEND], offset CODE16:__OffFinalCS16
        mov     word ptr es:[bx + RP_INIT_DATAEND], offset DATA16:__OffFinalDS16
        mov     ax, STDON
        jmp     short @@h_ret

@@h_open:
        cmp     word ptr fOpen, 0
        je      short @@h_ok
        mov     word ptr fOpen, 0
        ; EAX = InitPktSeg:InitPktOff (16:16), DX = DATA16 selector, CX = offset init16_base
        mov     ax, word ptr InitPktSeg
        shl     eax, 16
        mov     ax, word ptr InitPktOff
        mov     dx, DATA16
        mov     cx, offset DATA16:init16_base
        call    far ptr FLAT:INIT32_
        jmp     short @@h_ok

@@h_close:
        call    far ptr FLAT:INIT32_DONE_

@@h_ok:
        mov     ax, STDON
@@h_ret:
        mov     word ptr es:[bx + RP_STATUS], ax
        pop     gs
        pop     fs
        pop     es
        pop     ds
        popad
        leave
        retf
help_stub_strategy endp

; ---- Main device (I2CTP$) strategy routine -----------------------------------------------
        align 2
main_stub_strategy proc far
        enter   0, 0
        and     sp, 0FFFCh
        pushad
        push    ds
        push    es
        push    fs
        push    gs

        mov     ax, DATA16
        mov     ds, ax
        movzx   ebp, bp

        movzx   eax, byte ptr es:[bx + RP_CMD]
        cmp     eax, CMD_INIT
        je      short @@w_init

        ; All post-INIT strategy commands run at Ring 0: pass 16:16 RP pointer in EAX
        mov     ax, es
        shl     eax, 16
        mov     ax, bx
        call    far ptr FLAT:STRATEGY32_
        mov     word ptr es:[bx + RP_STATUS], ax
        jmp     short @@w_done

@@w_init:
        mov     word ptr InitPktSeg, es
        mov     word ptr InitPktOff, bx
        mov     word ptr fOpen, 1
        call    device_init
        mov     word ptr es:[bx + RP_STATUS], ax
        mov     word ptr es:[bx + RP_INIT_CODEEND], offset CODE16:__OffFinalCS16
        mov     word ptr es:[bx + RP_INIT_DATAEND], offset DATA16:__OffFinalDS16

@@w_done:
        pop     gs
        pop     fs
        pop     es
        pop     ds
        popad
        leave
        retf
main_stub_strategy endp

; ---- Ring-3 INIT helper (runs inside I2CTP$ CMD_INIT at CPL 3) ---------------------------
; Local frame:
;   [bp-2]  hHelp
;   [bp-4]  usAction
;   [bp-8]  cbWritten
        align 2
device_init proc near
        enter   12, 0
        push    es
        push    bx
        push    si
        push    di

        ; 1. Open I2CHLP$ -> Ring-0 INIT32_ (KernVMLock, argument parsing, PCI scan)
        push    seg DATA16
        push    offset DATA16:szHelpName
        push    ss
        lea     ax, [bp - 2]
        push    ax
        push    ss
        lea     ax, [bp - 4]
        push    ax
        push    dword ptr 0
        push    word ptr 0
        push    word ptr OPEN_EXISTS
        push    word ptr OPEN_MODE_RO
        push    dword ptr 0
        call    DOSOPEN
        cmp     ax, 0
        jne     @@open_fail

        ; 2. Close I2CHLP$ -> Ring-0 INIT32_DONE_ (builds the banner)
        push    word ptr [bp - 2]
        call    DOSCLOSE

        ; 3. Print any boot messages accumulated in init16_mbuf to stdout (handle 1)
        mov     ax, word ptr init16_mlen
        or      ax, ax
        jz      @@after_write
        push    word ptr 0001h
        push    seg DATA16
        push    offset DATA16:init16_mbuf
        push    ax
        push    ss
        lea     ax, [bp - 8]
        push    ax
        call    DOSWRITE

@@after_write:
        ; /W: wait for a key (one byte from stdin), /AA: beep when the driver loaded
        test    word ptr init16_flags, 1
        jz      short @@no_wait
        push    word ptr 0000h
        push    ss
        lea     ax, [bp - 12]
        push    ax
        push    word ptr 1
        push    ss
        lea     ax, [bp - 10]
        push    ax
        call    DOSREAD
@@no_wait:
        test    word ptr init16_flags, 2
        jz      short @@no_beep
        cmp     word ptr init16_rc, 0
        jne     short @@no_beep
        push    word ptr 1000
        push    word ptr 120
        call    DOSBEEP
@@no_beep:

@@ret_status:
        mov     ax, word ptr init16_rc
        or      ax, ax
        jnz     short @@out
        mov     ax, STDON
        jmp     short @@out

@@open_fail:
        mov     ax, STDON + STERR + ERR_GEN_FAIL
@@out:
        pop     di
        pop     si
        pop     bx
        pop     es
        leave
        ret
device_init endp

; ---- 16-bit IRQ handler stub (registered with DevHlp_SetIRQ) -----------------------------
; Aligns 16-bit SP to 4 bytes and clears EBP[31:16] for KernThunkStackTo32, while
; preserving Carry Flag (CF=0 ours, CF=1 not ours) across pop/leave/retf.
        align 2
        public irq_entry_16
irq_entry_16 proc far
        enter   0, 0
        and     sp, 0FFFCh
        push    ebp
        movzx   ebp, bp
        call    far ptr FLAT:IRQ32_
        pop     ebp
        leave
        retf
irq_entry_16 endp

; ---- 16-bit Context Hook stub (registered with DevHlp_AllocateCtxHook 63h) ---------------
; Runs as a serialized 16-bit PDD context hook (matching original 16-bit driver SMP model
; with OS/2 TCPIP/SOCKETS.SYS). Preserves all registers and returns via 16-bit RETF.
        align 2
        public ctxhook_entry_16
ctxhook_entry_16 proc far
        enter   0, 0
        and     sp, 0FFFCh
        pushad
        push    ds
        push    es
        push    fs
        push    gs
        mov     ax, DATA16
        mov     ds, ax
        movzx   ebp, bp
        cld
        call    far ptr FLAT:CTXHOOK32_
        pop     gs
        pop     fs
        pop     es
        pop     ds
        popad
        leave
        retf
ctxhook_entry_16 endp

; ---- 16-bit timer tick stub (registered with DevHlp_SetTimer 1Dh) -----------------------
; Fallback for machines where the device's interrupt line never reaches the driver: every tick
; the 32-bit side checks CSR_INT like the IRQ handler does. Preserves all registers; RETF.
        align 2
        public timer_entry_16
timer_entry_16 proc far
        enter   0, 0
        and     sp, 0FFFCh
        pushad
        push    ds
        push    es
        push    fs
        push    gs
        mov     ax, DATA16
        mov     ds, ax
        movzx   ebp, bp
        cld
        call    far ptr FLAT:TIMER32_
        pop     gs
        pop     fs
        pop     es
        pop     ds
        popad
        leave
        retf
timer_entry_16 endp

; ---- ACPI.PSD IDC call (entered via far jmp from CODE32:PsdCall, stack already thunked to 16-bit) ----
; Returns EAX = function-table pointer written by the PSD at psd_pkt+13h (0 = no PSD / failure).
        align 2
        public psd_idc_16
psd_idc_16 proc far
        push    ds
        push    es
        pushad
        mov     ax, DATA16
        mov     ds, ax
        mov     es, ax
        xor     eax, eax
        mov     dword ptr psd_res, eax
        cmp     dword ptr psd_att + 4, eax
        je      short @@pi_done
        push    dword ptr psd_att + 4        ; PSD IDC entry (off:cs)
        mov     bp, sp
        mov     ax, word ptr psd_att + 0Ah   ; PSD data selector
        push    es
        mov     bx, offset DATA16:psd_pkt
        push    bx
        mov     ds, ax
        call    dword ptr ss:[bp]
        add     sp, 8
        mov     ax, DATA16
        mov     ds, ax
        mov     es, ax
@@pi_done:
        mov     eax, dword ptr psd_res
        mov     bp, sp
        mov     dword ptr ss:[bp + 28], eax  ; into the saved EAX slot of PUSHAD
        popad
        pop     es
        pop     ds
        jmp     far ptr FLAT:thunk1632_psd
psd_idc_16 endp

; ---- MOUSE$ IDC call (entered via far jmp from CODE32:MouCallT, stack already thunked to 16-bit) -------------
; Calls the MOUSE$ IDC entry with AX=150h and a far pointer to the request packet at mou_blk+16, the sequence MOUSE.SYS expects.
; Nothing is called when mou_blk+4 (the IDC offset:selector) is zero.
        align 2
        public mou_idc_16
mou_idc_16 proc far
        push    ds
        push    es
        pushad
        mov     ax, DATA16
        mov     ds, ax
        mov     es, ax
        cmp     dword ptr mou_blk + 4, 0
        je      short @@mi_done
        push    dword ptr mou_blk + 4         ; IDC entry (off:cs)
        mov     bp, sp
        mov     dx, word ptr mou_blk + 0Ah    ; MOUSE$ data selector
        push    es
        mov     bx, offset DATA16:mou_blk + 16
        push    bx
        mov     ds, dx
        mov     ax, 150h
        call    dword ptr ss:[bp]
        add     sp, 8
@@mi_done:
        popad
        pop     es
        pop     ds
        jmp     far ptr FLAT:thunk1632_mou
mou_idc_16 endp

; ---- Resource Manager IDC call (entered via far jmp from CODE32:RmCallT) ---------------------------------------
; AX = RM function number; SP points at the C-style argument block. Reproduces the call frame the OS/2 RM entry expects
; (the same sequence Drv32's CallRM uses). Returns EAX = RM return code (AX zero-extended).
        align 2
        public rm_idc_16
rm_idc_16 proc far
        mov     bx, es                          ; keep the caller's (flat) DS/ES: the stack thunk back needs them
        mov     cx, DATA16
        mov     es, cx
        mov     es:rm_sv_es, bx
        mov     bx, ds
        mov     es:rm_sv_ds, bx
        mov     ds, cx
        push    cs
        push    offset CODE16:@@rm_ret
        enter   0, 0
        sub     sp, 4
        enter   0, 0
        push    ax
        call    dword ptr rm_att + 4
@@rm_ret:
        mov     cx, DATA16
        mov     ds, cx
        mov     bx, rm_sv_es
        mov     cx, rm_sv_ds
        mov     es, bx
        mov     ds, cx
        movzx   eax, ax
        jmp     far ptr FLAT:thunk1632_rm
rm_idc_16 endp

; ---- DevHlp 32->16 trampoline ------------------------------------------------------------
; Entered via far jmp from CODE32:DevHlp with stack already thunked to 16-bit.
; Loads both DS and ES with DATA16 so 16-bit OS2KRNL DevHlp never sees flat 32-bit ES (0160).
; Preserves all DevHlp input/output registers and Carry Flag.
        align 2
        public thunk3216_devhelp
thunk3216_devhelp:
        push    ds
        push    es
        push    DATA16
        pop     ds
        push    DATA16
        pop     es
        call    dword ptr DevHelpInit
        pop     es
        pop     ds
        jmp     far ptr FLAT:thunk1632_devhelp

CODE16 ends

        end
