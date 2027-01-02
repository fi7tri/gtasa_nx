// CShadows::StoreStaticShadow: drop additive (light pool) entries, keep the rest
.section .text.static_shadow_stub, "ax", %progbits
.align 2
.global static_shadow_stub
.hidden static_shadow_stub
static_shadow_stub:
  and w16, w1, #0xff
  cmp w16, #2                 // SHADOW_ADDITIVE
  b.eq 1f
  stp x29, x30, [sp, #-32]!   // the four instructions the hook overwrote
  str x19, [sp, #16]
  mov x29, sp
  adrp x8, static_shadow_page // the original adrp, redone from a variable
  ldr x8, [x8, #:lo12:static_shadow_page]
  adrp x17, static_shadow_cont
  ldr x17, [x17, #:lo12:static_shadow_cont]
  br x17
1:
  mov w0, #0
  ret
