#pragma once

/* Keep compile-time guest capacity available to the framebuffer code in both
 * desktop and diagnostic kernels. The diagnostic Pi kernel omits runtime.h,
 * but still compiles shared framebuffer text helpers. */
#define ZC_GUEST_APP_TASKS 13
#define ZC_GUEST_TASKS (ZC_GUEST_APP_TASKS + 2)
