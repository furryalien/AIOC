# Runs the firmware's own source files on this PC against a simulated chip and USB host.
# No radio, cable or USB access. Needs: x86-64 Linux, gcc, make.
#   make            build and run        make V=1   also show how each known bug fails
#   make FILTER=ptt run matching tests   make FW=dir  test another copy of the firmware
FW     ?= ../../stm32/aioc-fw
BUILD  ?= build
DRV    := $(FW)/Drivers
CC     := gcc
INC    := -I. -Isim -I$(FW)/Inc -I$(FW)/Src -I$(DRV)/STM32F3xx_HAL_Driver/Inc \
          -I$(DRV)/CMSIS/Device/ST/STM32F3xx/Include -I$(DRV)/CMSIS/Include
# char is unsigned on ARM. Not position independent, so addresses fit the firmware's 32-bit casts
CFLAGS := -std=gnu11 -g -O1 -funsigned-char -no-pie -fno-pie -fno-strict-aliasing \
          -fsanitize=address,undefined -fno-sanitize=alignment -fno-sanitize-recover=all \
          -DSTM32F302xC -DCFG_TUSB_MCU=1 -include sim/sim_chip.h $(INC)

FW_SRC   := $(addprefix $(FW)/Src/,fox_hunt.c io.c led.c morse.c settings.c usb.c usb_audio.c \
            usb_descriptors.c usb_dfu.c usb_hid.c usb_serial.c)
TEST_SRC := runner.c $(wildcard test_*.c) $(wildcard sim/*.c)
OBJ      := $(patsubst $(FW)/Src/%.c,$(BUILD)/fw_%.o,$(FW_SRC)) $(patsubst %.c,$(BUILD)/%.o,$(TEST_SRC))
HEADERS  := $(wildcard *.h sim/*.h $(FW)/Src/*.h $(FW)/Inc/*.h)

test: $(BUILD)/tests
	@$(if $(V),V=1) $(BUILD)/tests $(FILTER)

$(BUILD)/tests: $(OBJ)
	$(CC) $(CFLAGS) $^ -Wl,--defsym=_eeprom=0x0801F000 -lm -o $@
$(BUILD)/fw_%.o: $(FW)/Src/%.c $(HEADERS) Makefile
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -w -c $< -o $@
$(BUILD)/sim/sim_main.o: $(FW)/Src/main.c
$(BUILD)/%.o: %.c $(HEADERS) Makefile
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -Wall -Wno-int-to-pointer-cast -Wno-pointer-to-int-cast -Wno-unused-variable -Wno-cpp -c $< -o $@
clean:
	rm -rf $(BUILD)
.PHONY: test clean
