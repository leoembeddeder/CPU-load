# STM32 Embedded Diagnostic & Management System - firmware build
#
#   make            build build/stm32-diag.elf/.bin/.hex
#   make flash      program over ST-LINK (STM32_Programmer_CLI)
#   make clean
#
# Needs arm-none-eabi-gcc on PATH (the copy bundled with STM32CubeIDE is fine,
# see docs/build-and-flash.md).

TARGET   := stm32-diag
BUILD    := build

PREFIX   ?= arm-none-eabi-
CC       := $(PREFIX)gcc
OBJCOPY  := $(PREFIX)objcopy
SIZE     := $(PREFIX)size
PROGRAMMER ?= STM32_Programmer_CLI

LDSCRIPT := STM32F446RETX_FLASH.ld

SRCS := \
	startup/startup_stm32f446xx.c \
	startup/syscalls.c \
	drivers/rcc.c \
	drivers/gpio.c \
	drivers/systick.c \
	drivers/uart.c \
	drivers/nvic.c \
	drivers/dma.c \
	drivers/tim.c \
	drivers/flash.c \
	drivers/crc.c \
	drivers/adc.c \
	drivers/iwdg.c \
	drivers/mpu.c \
	drivers/ili948x.c \
	bsp/board.c \
	comm/ringbuf.c \
	comm/serial.c \
	cli/cli.c \
	cli/cli_args.c \
	services/sysinfo.c \
	services/eventlog.c \
	services/monitor.c \
	services/fault.c \
	services/memstat.c \
	services/perf.c \
	services/simsensor.c \
	services/watchdog.c \
	app/console.c \
	app/led_ctrl.c \
	app/cmd_board.c \
	app/cmd_system.c \
	app/cmd_serial.c \
	app/cmd_debug.c \
	app/cmd_gpio.c \
	app/cmd_timer.c \
	app/cmd_log.c \
	app/cmd_fault.c \
	app/cmd_mem.c \
	app/cmd_perf.c \
	app/cmd_monitor.c \
	app/cmd_lcd.c \
	app/cmd_watchdog.c \
	app/gfx.c \
	app/lcd_dash.c \
	app/telemetry.c \
	app/selftest.c \
	app/main.c

INCS := \
	-Iapp \
	-Ibsp \
	-Icli \
	-Icomm \
	-Idrivers \
	-Iservices \
	-Icmsis/core/Include \
	-Icmsis/device/Include

DEFS := -DSTM32F446xx

# FreeRTOS variant: make RTOS=1 (separate output folder and file name).
# Same drivers, services and commands; rtos/main_rtos.c replaces app/main.c.
ifeq ($(RTOS),1)
BUILD  := build-rtos
TARGET := stm32-diag-rtos
KERNEL := rtos/FreeRTOS-Kernel
SRCS := $(filter-out app/main.c,$(SRCS)) \
	rtos/main_rtos.c \
	rtos/cmd_rtos.c \
	$(KERNEL)/tasks.c \
	$(KERNEL)/queue.c \
	$(KERNEL)/list.c \
	$(KERNEL)/portable/GCC/ARM_CM4F/port.c \
	$(KERNEL)/portable/MemMang/heap_4.c
INCS += -Irtos -I$(KERNEL)/include -I$(KERNEL)/portable/GCC/ARM_CM4F
DEFS += -DUSE_RTOS=1
endif

CPU := -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard

OPT ?= -Og -g3

CFLAGS := $(CPU) $(OPT) $(DEFS) $(INCS) \
	-std=gnu11 \
	-Wall -Wextra -Wshadow -Wdouble-promotion -Wundef -Wstrict-prototypes \
	-ffunction-sections -fdata-sections \
	-fno-common \
	-MMD -MP

LDFLAGS := $(CPU) -T$(LDSCRIPT) \
	--specs=nano.specs --specs=nosys.specs \
	-Wl,--gc-sections \
	-Wl,-Map=$(BUILD)/$(TARGET).map,--cref \
	-Wl,--print-memory-usage \
	-Wl,--no-warn-rwx-segments \
	-lm

OBJS := $(addprefix $(BUILD)/,$(SRCS:.c=.o))
DEPS := $(OBJS:.o=.d)

.PHONY: all clean flash size

all: $(BUILD)/$(TARGET).elf $(BUILD)/$(TARGET).bin $(BUILD)/$(TARGET).hex size

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/$(TARGET).elf: $(OBJS) $(LDSCRIPT)
	$(CC) $(OBJS) $(LDFLAGS) -o $@

$(BUILD)/$(TARGET).bin: $(BUILD)/$(TARGET).elf
	$(OBJCOPY) -O binary $< $@

$(BUILD)/$(TARGET).hex: $(BUILD)/$(TARGET).elf
	$(OBJCOPY) -O ihex $< $@

size: $(BUILD)/$(TARGET).elf
	$(SIZE) $<

flash: $(BUILD)/$(TARGET).elf
	$(PROGRAMMER) -c port=SWD -w $< -v -rst

clean:
	rm -rf $(BUILD)

-include $(DEPS)
