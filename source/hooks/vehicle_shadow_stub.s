// CShadows::StoreShadowForVehicle: no blob for bikes and BMX, cars keep theirs
.section .text.vehicle_shadow_stub, "ax", %progbits
.align 2
.global vehicle_shadow_stub
.hidden vehicle_shadow_stub
vehicle_shadow_stub:
  ldr x16, [x0]               // C++ type tag of the vehicle
  adrp x17, shadow_bike_type
  ldr x17, [x17, #:lo12:shadow_bike_type]
  cmp x16, x17
  b.eq 1f
  adrp x17, shadow_bmx_type
  ldr x17, [x17, #:lo12:shadow_bmx_type]
  cmp x16, x17
  b.eq 1f
  sub sp, sp, #0xd0           // the four instructions the hook overwrote
  str d8, [sp, #0x70]
  stp x29, x30, [sp, #0x80]
  stp x26, x25, [sp, #0x90]
  adrp x17, vehicle_shadow_cont
  ldr x17, [x17, #:lo12:vehicle_shadow_cont]
  br x17
1:
  ret
