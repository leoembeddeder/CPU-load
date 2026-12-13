# Build and flash

## 1. CMSIS headers

The firmware uses only the CMSIS core and device headers (no HAL). They are
expected in:

```
firmware/cmsis/core/Include/      core_cm4.h, cmsis_gcc.h, cmsis_compiler.h,
                                  cmsis_version.h, mpu_armv7.h
firmware/cmsis/device/Include/    stm32f4xx.h, stm32f446xx.h, system_stm32f4xx.h
```

Two ways to get them:

- **From STM32CubeIDE:** *Help > Manage Embedded Software Packages > STM32F4 >
  install the latest STM32Cube_FW_F4*. Then copy the files from
  `%USERPROFILE%\STM32Cube\Repository\STM32Cube_FW_F4_V1.xx.x\Drivers\CMSIS\Include`
  and `...\Drivers\CMSIS\Device\ST\STM32F4xx\Include`.
- **From GitHub:** ST's [cmsis-device-f4](https://github.com/STMicroelectronics/cmsis-device-f4)
  (`Include/`) and ARM's [CMSIS_5](https://github.com/ARM-software/CMSIS_5)
  (`CMSIS/Core/Include/`).

Both sets are Apache-2.0, so they are committed in the repo along with their
license files.

## 2. STM32CubeIDE (main workflow)

`firmware/` is a native STM32CubeIDE project (`.project`, `.cproject`,
`.settings/`). It targets STM32F446RETx / NUCLEO-F446RE, uses the hard-float
FPU (fpv4-sp-d16), and has Debug (-O0 -g3) and Release (-Os) configurations.
It doesn't use an `.ioc` file or HAL. All peripheral setup is in `drivers/`.

1. *File > Import > General > Existing Projects into Workspace*, then
   *Select root directory* = `<repo>/firmware`. **Leave "Copy projects into
   workspace" unticked**, so you edit the files that are in git.
2. Build with the hammer icon (Debug). Output goes to `firmware/Debug/stm32-diag-manager.elf`,
   and the Build Analyzer view shows Flash/RAM usage.
3. Debug: right-click the project > *Debug As > STM32 C/C++ Application*,
   then accept the defaults (ST-LINK GDB server, SWD). CubeIDE writes a
   `.launch` file on the first run. That file is per-user and ignored by git.
4. The SFRs view (*Window > Show View > SFRs*) shows live peripheral registers.
   It's handy for checking RCC, GPIOA and USART2 against the tables in the
   module notes.

Project settings that matter (*Properties > C/C++ Build > Settings*):

| Setting | Value |
|---|---|
| Source folders | `app`, `bsp`, `cli`, `comm`, `drivers`, `services`, `startup`, `cmsis` |
| Include paths | `../app`, `../bsp`, `../cli`, `../comm`, `../drivers`, `../services`, `../cmsis/core/Include`, `../cmsis/device/Include` |
| Defines | `STM32F446xx` (selects the CMSIS device header), plus CubeIDE's `STM32`, `STM32F4`, `STM32F446RETx`, `NUCLEO_F446RE` |
| Extra warnings | `-Wextra -Wshadow -Wdouble-promotion -Wundef -Wstrict-prototypes -fno-common` |
| Linker script | `STM32F446RETX_FLASH.ld` (hand-written, see Module 1 notes) |

Headless build, the same thing a CI job would run:

```powershell
& "C:\ST\STM32CubeIDE_2.2.0\STM32CubeIDE\headless-build.bat" -data "$env:TEMP\cubews" -import "S:\Claude\stm32-diag-manager\firmware" -build all
```

## 3. Command-line build with the Makefile (alternative)

The same sources also build with a plain Makefile, which is useful for CI or
for building outside the IDE. STM32CubeIDE ships GCC and make, so you can
use those instead of installing them separately (Git Bash):

```bash
IDE=/c/ST/STM32CubeIDE_2.2.0/STM32CubeIDE/plugins
export PATH="$(ls -d $IDE/*gnu-tools-for-stm32*/tools/bin):$(ls -d $IDE/*externaltools.make*/tools/bin):$(ls -d $IDE/*cubeprogrammer.win32*/tools/bin):$PATH"

cd firmware
make            # build
make flash      # program the board over ST-LINK and reset it

make RTOS=1         # FreeRTOS version -> build-rtos/stm32-diag-rtos.elf
make RTOS=1 flash
```

The FreeRTOS version is built only by the Makefile. `rtos/` is not one of
the CubeIDE project's source folders, so the IDE keeps building the
bare-metal version.

`make` prints Flash/RAM usage at the end (`--print-memory-usage`). The map
file `build/stm32-diag.map` shows where every symbol ended up. The Makefile
writes to `build/` and CubeIDE writes to `Debug/` / `Release/`, so the two
builds don't interfere. If you add a source file, add it to `SRCS` in the
Makefile too. CubeIDE picks new files up automatically.

## 4. Serial console

The ST-LINK virtual COM port appears as *STMicroelectronics STLink Virtual COM
Port (COMx)* in Device Manager. Settings: **115200 8N1, no flow control**.

```powershell
pip install pyserial
python tools/serial_term.py --list
python tools/serial_term.py COM5
```

PuTTY or Tera Term work too. Set them to send CR on Enter.
