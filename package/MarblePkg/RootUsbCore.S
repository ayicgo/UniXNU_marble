// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <AsmMacroLib.h>
.text
.balign 4096
.macro USB_STAGE value
  mov w10, #\value
  str w10, [x19, #104]
  dsb sy
.endm
ASM_FUNC(MarbleRootUsbCore)
  msr daifset, #15
  msr spsel, #1
  adrp x19, MarbleRootUsbContext
  add x19, x19, :lo12:MarbleRootUsbContext
  USB_STAGE 1
  mrs x11, mpidr_el1
  str x11, [x19, #112]
  mrs x11, CurrentEL
  str x11, [x19, #120]
  dsb sy
  ldr x9, [x19, #8]
  msr ttbr0_el1, x9
  ldr x9, [x19, #16]
  msr ttbr1_el1, x9
  ldr x9, [x19, #24]
  msr tcr_el1, x9
  ldr x9, [x19, #32]
  msr mair_el1, x9
  ldr x9, [x19, #40]
  msr vbar_el1, x9
  ldr x9, [x19, #48]
  msr cpacr_el1, x9
  ldr x9, [x19, #80]
  msr tpidr_el1, x9
  ldr x9, [x19, #88]
  msr tpidr_el0, x9
  ldr x9, [x19, #96]
  msr tpidrro_el0, x9
  ldr x18, [x19, #72]
  ldr x9, [x19, #56]
  mov sp, x9
  USB_STAGE 2
  dsb sy
  isb
  tlbi vmalle1
  dsb sy
  isb
  ldr x9, [x19]
  msr sctlr_el1, x9
  isb
  USB_STAGE 3
  ldr x9, [x19, #64]
  br x9

