# How to add(port) a new board

To support a new board, you should make changes on three folders, *arch*, *board* and *configs*.  

> 1. **arch** folder includes *CPU* and *chip* architectures.
> 2. **board** folder includes board support package(BSP).
> 3. **configs** folder includes build options and flash operations.

## Contents

- [Folder structure](#folder-structure)
- [Architecture](#architecture)
- [Board](#board)
- [How to include headers](#how-to-include-arch-and-board-header-files)
- [Configs](#configs)

## Folder structure

```
	.
	|- os .- arch - <cpu-familyname> .- include .- <cpu-archname>
	|     |                    |          |
	|     |                    |          `- <chip-name>
	|     |                    |
	|     |                    `- src .- <cpu-archname>
	|     |                           |
	|     |                           `- <chip-name>
	|     `- board - <board-name> .- include
	|                             |
	|                             `- src
	|
	`- build - configs - <board-name>
```

## Architecture

This includes *CPU* and *chip* architecture inside.  

### CPU

```
	.
	`- os - arch - <cpu-familyname> .- include - <cpu-archname>
	                          |
	                          `- src - <cpu-archname>
```
**CPU** has *\<cpu-familyname\>* along with *\<cpu-archname\>* in the path.  
- cpu-family : arm, mips (not supported yet), ...
- cpu-architecture : armv7-r, armv7-m, common, ...

After adding source codes under *os/arch/\<cpu-familyname\>*,  
to provide selection of new architecture, **Kconfig** on *os/arch* also need to be change like below:
```
choice
	prompt "CPU Architecture"
	default ARCH_ARM

config ARCH_ARM
	bool "ARM"
	---help---
		The ARM architectures

config ARCH_<CPU-FAMILYNAME>
	bool "<CPU-FAMILYNAME>"
	---help---
		The <CPU-FAMILYNAME> architecture

endchoice

config ARCH
	string
	default "arm"        if ARCH_ARM
	default "<cpu-familyname>  if ARCH_<CPU-FAMILYNAME>

source arch/arm/Kconfig
source arch/<cpu-familyname>/Kconfig
```

>**Note**
>Value of `config ARCH` should be same as folder name of `<cpu-familyname>`.
>Currently, TizenRT supports only ARM architecture with *armv7-m*, *armv7-r* and *common* folders.

### Chip

```
	.
	`- os - arch - <cpu-familyname> .- include .- <cpu-archname>
	                          |          |
	                          |          `- <chip-name>
	                          |
	                          `- src .- <cpu-archname>
	                                 |
	                                 `- <chip-name>
```

Currently, TizenRT includes *bcm4390x*, *s5j* and *tiva* folders for chip architecture.  
You must add new chip folders under *src* and *include* folders.  
The `<chip-name>` folders under *src* should include **Make.defs** and **Kconfig** to provide configuration and compilation.

Kconfig of *os/arch/\<cpu-familyname\>* supports selection of chip among TizenRT supported like CPU.
```
choice
	prompt "<CPU-FAMILYNAME> chip selection"
	default ARCH_CHIP_S5J

config ARCH_CHIP_S5J
	bool "Samsung S5J"
	---help---
		Samsung IoT SoC architectures (ARM Cortex R)

config ARCH_CHIP_<CHIP-NAME>
	bool "xxxxx"

endchoice

config ARCH_CHIP
	string
	default "s5j"              if ARCH_CHIP_S5J
	default "<chip-name>"      if ARCH_CHIP_<CHIP-NAME>

if ARCH_CHIP_S5J
source arch/<cpu-familyname>/src/s5j/Kconfig
endif
if ARCH_CHIP_<CHIP-NAME>
source arch/<cpu-familyname>/src/<CHIP-NAME>/Kconfig
```

Like \<cpu-familyname\>, `config ARCH_CHIP` value also should be same as folder name.

## Board

```
	.
	|- os .- arch
	      |
	      `- board - <board-name> .- include
	                              |
	                              `- src
```

After making `<board-name>` folder, put headers into *include* folder and put source codes into *src* folder.  
Same as CPU and chip selection, new board will be selected by **Kconfig** of *os/board*.

```
choice
	prompt "Select target board"
	default ARCH_BOARD_SIDK_S5JT200

config ARCH_BOARD_LM3S6965EK
	bool "Stellaris LM3S6965 Evaluation Kit"

config ARCH_BOARD_<BOARD-NAME>
	bool "XXX"

endchoice

config ARCH_BOARD
	string
	default "lm3s6965-ek"        if ARCH_BOARD_LM3S6965EK
	default "<board-name>"       if ARCH_BOARD_<BOARD-NAME>

if ARCH_BOARD_LM3S6965EK
source board/lm3s6965-ek/Kconfig
endif
if ARCH_BOARD_<BOARD-NAME>
source board/<board-name>/Kconfig
endif
```

## How to include arch and board header files

At build time, Makefile dynamically links selected chip and board folders into selected cpu folder.  
After building, you can find *chip* and *board* folders at *os/arch/\<cpu-familyname\>/src* folder.

Additionally, at that time, *include* folder is linked into *os/include/arch* folder to expose their public APIs and definitions.

For example, to use *bcm4390x* chip API which is defined in *os/arch/arm/include/bcm4390x/chip.h*, `#include <arch/chip/chip.h>` is necessary.  
For *os/board/artik05x/artik055_alc5658_i2c.h*, `#include <arch/board/artik055_alc5658_i2c.h>` can be used.

>**Note**
>If you want to unlink the chip and board folders from the linked cpu folder, you can use the *make distclean* command.

## Configs

Changes in *configs* folder includes build options and flash operations.

1. Add a new folder with board name.
	```
	mkdir build/configs/<board-name>
	```

2. Add the *scripts* folder and add the linker script file.
	```
	mkdir build/configs/<board-name>/scripts
	```

3. Add a new folder with representing main program name under \<board-name\> folder.
	```
	mkdir build/configs/<board-name>/<program-name>
	```

4. Put *defconfig* and *Make.defs* inside \<program-name\>.

### defconfig

This is a configurations set of representing folder name.  
This is moved to .config at executing configure.sh and used to build TizenRT.

### Make.defs

This is a build options set like setting of including path, ARM build options, linker script name and so on.  
There is the DOWNLOAD definition to support "make download xx" command too.

### Linker Variables

Linker script has memory configuration information.  
file path : *build/configs/<BOARD_NAME>/scripts/<SCRIPTS_NAME>.ld* 

In addition to the SECTION information, add the following variables as well to mark the following:  
1. `_sbss`: Start of .bss section
2. `_ebss`: End+1 of .bss section
3. `_sidle_stack`: Start of idle stack
4. `_sint_heap`: Start of heap in internal RAM region
5. `_sext_heap`: Start of heap in external RAM region
6. `_stext`, `_etext` and the flash and RAM kernel text symbols: see [Kernel text](#kernel-text)

For example,  

1. The remaining RAM region after bss region can be set as idle thread stack and internal heap regions(`build/configs/sidk_s5jt200/scripts/ld_s5jt200_flash.script`):
```
	.bss : {
		_sbss = ABSOLUTE(.);
		*(.bss .bss.*)
		*(.gnu.linkonce.b.*)
		*(COMMON)
		. = ALIGN(4);
		_ebss = ABSOLUTE(.);
		_sidle_stack = ABSOLUTE(.);
		. = . + CONFIG_IDLETHREAD_STACKSIZE ;
		/* Heap start address in internal RAM */
		_sint_heap = ABSOLUTE(.);
	} > sram
```
In addition to the above information, export the CONFIG_IDLETHREAD_STACKSIZE to the linker script using below statement in the board `Make.defs` for all configurations (`build/configs/sidk_s5jt200/hello/Make.defs`):  
```
LDFLAGS += --defsym=CONFIG_IDLETHREAD_STACKSIZE=$(CONFIG_IDLETHREAD_STACKSIZE)
```

#### Kernel text

TizenRT runs kernel code in place (XIP) from flash, from RAM, or from both.
Every kernel linker script marks the kernel text with the following symbol pairs.
Each end symbol is End+1, so a range is [start, end).

| Symbols | Range | When to define |
|---|---|---|
| `_stext`, `_etext` | Main kernel text, the range that holds most of the kernel code. NuttX code uses this pair. | Always |
| `_stext_flash`, `_etext_flash` | Kernel text that runs in place from flash | The board runs kernel code from XIP flash |
| `_stext_ram`, `_etext_ram` | Kernel text that runs from RAM | The board runs kernel code from RAM |

Put `_stext`/`_etext` on the same range as one of the other pairs:
the flash range when the board runs kernel code from XIP flash, and the RAM range when it runs all kernel code from RAM.
The linker script alone decides the main kernel text. There is no configuration option for it.

For example,

1. XIP flash only (`build/configs/sidk_s5jt200/scripts/ld_s5jt200_flash.script`):
```
	.text : {
		_stext_flash = ABSOLUTE(.);
		_stext = ABSOLUTE(.);
		*(.vectors)
		*(.text .text.*)
		...
		_etext_flash = ABSOLUTE(.);
		_etext = ABSOLUTE(.);
	} > flash
```

2. XIP flash and RAM (`build/configs/imxrt1020-evk/scripts/flash-ocram.ld`).
The main kernel text is the flash range. The `.ramfunc` functions are copied to RAM at boot and run there:
```
	.text : {
		_stext = ABSOLUTE(.);
		_stext_flash = ABSOLUTE(.);
		*(.vectors)
		*(.text .text.*)
		...
		_etext = ABSOLUTE(.);
		_etext_flash = ABSOLUTE(.);
	} > flash
	...
	.ramfunc ALIGN(4): {
		_sramfuncs = ABSOLUTE(.);
		_stext_ram = ABSOLUTE(.);
		*(.ramfunc .ramfunc.*)
		_etext_ram = ABSOLUTE(.);
		_eramfuncs = ABSOLUTE(.);
	} > sram AT > flash
```

3. RAM only (`build/configs/rv-virt/scripts/ld.script`):
```
	.text : {
		_stext = . ;
		_stext_ram = . ;
		*(.text)
		*(.text.*)
		...
		_etext = . ;
		_etext_ram = . ;
	}
```

Select the options that match the linker script in the board entry of *os/board/Kconfig*:
```
config ARCH_BOARD_<BOARD_NAME>
	bool "<board name>"
	...
	select ARCH_HAVE_XIP_KERNEL_TEXT
	select ARCH_HAVE_RAM_KERNEL_TEXT
```
*configure.sh* copies the defconfig to *.config* as it is, and the build does not apply the `select` lines to it.
Write the same values in every defconfig of the board, for example for a board with XIP flash and RAM kernel text:
```
CONFIG_ARCH_HAVE_XIP_KERNEL_TEXT=y
CONFIG_ARCH_HAVE_RAM_KERNEL_TEXT=y
```
For a board without one of them, write `# CONFIG_ARCH_HAVE_RAM_KERNEL_TEXT is not set` (or the XIP one).
If a board has neither option, *os/include/tinyara/arch.h* stops the build with `#error`.

Follow these rules in kernel code, including code brought from NuttX:
1. To check whether an address is in the kernel text, call `is_kernel_text_space()` (*os/include/tinyara/arch.h*).
It checks the flash range and the RAM range of the board. ARM implements it in *os/arch/arm/src/common/up_checkspace.c*.
Another architecture that needs the check implements it in the same way.
2. Do not compare an address with `_stext`/`_etext` or `_START_TEXT`/`_END_TEXT`.
They cover only the main kernel text, so the check misses the kernel code in the other range.
3. Use `_stext`/`_etext` only in code that can take one range, for example the gprof histogram in *os/libs/libbuiltin/libgcc/profile.c*.
Use `_stext_flash` only in code that needs a flash address, for example the flash MMU lookup in *os/arch/xtensa/src/esp32/esp32_spiflash.c*.
4. Keep the NuttX `_stext`/`_etext` lines in the linker scripts and the architecture headers, and add the flash and RAM symbols next to them.
