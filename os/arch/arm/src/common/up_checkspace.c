/****************************************************************************
 *
 * Copyright 2019 Samsung Electronics All Rights Reserved.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing,
 * software distributed under the License is distributed on an
 * "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
 * either express or implied. See the License for the specific
 * language governing permissions and limitations under the License.
 *
 ****************************************************************************/

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <tinyara/config.h>
#include <stdbool.h>
#include <stdint.h>

#include <tinyara/arch.h>

#include "arm_internal.h"

/****************************************************************************
 * Public Functions
 ****************************************************************************/

/****************************************************************************
 * Name: is_kernel_text_space
 *
 * Description:
 *   Check the address is in the kernel text or not. The kernel text is the
 *   flash (XIP) range [_stext_flash, _etext_flash) on the boards that
 *   select CONFIG_ARCH_HAVE_XIP_KERNEL_TEXT and the RAM range
 *   [_stext_ram, _etext_ram) on the boards that select
 *   CONFIG_ARCH_HAVE_RAM_KERNEL_TEXT. [_stext, _etext) is only the main
 *   kernel text, one of these ranges, so it is not used here.
 *
 ****************************************************************************/

bool is_kernel_text_space(void *addr)
{
	uintptr_t va = (uintptr_t)addr;

#ifdef CONFIG_ARCH_HAVE_XIP_KERNEL_TEXT
	if (va >= (uintptr_t)_stext_flash && va < (uintptr_t)_etext_flash) {
		return true;
	}
#endif
#ifdef CONFIG_ARCH_HAVE_RAM_KERNEL_TEXT
	if (va >= (uintptr_t)_stext_ram && va < (uintptr_t)_etext_ram) {
		return true;
	}
#endif
	return false;
}

/****************************************************************************
 * Name: is_kernel_data_space
 *
 * Description:
 *   Check the address is in the kernel .data or .bss or not.
 *
 ****************************************************************************/

bool is_kernel_data_space(void *addr)
{
	uintptr_t va = (uintptr_t)addr;

	if ((va >= (uintptr_t)_sdata && va < (uintptr_t)_edata) ||
		(va >= (uintptr_t)_sbss && va < (uintptr_t)_ebss)) {
		return true;
	}
	return false;
}

#ifdef CONFIG_BUILD_PROTECTED
/****************************************************************************
 * Name: is_kernel_space
 *
 * Description:
 *   Check the address is in the kernel text, .data or .bss or not.
 *
 ****************************************************************************/

bool is_kernel_space(void *addr)
{
	if (is_kernel_text_space(addr) || is_kernel_data_space(addr)) {
		return true;
	}
	return false;
}
#endif							/* CONFIG_BUILD_PROTECTED */
