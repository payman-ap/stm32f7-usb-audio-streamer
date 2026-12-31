# Normally started by build.ps1. TOOLS must be on PATH (arm-none-eabi-gcc).
CUBE ?= C:/Users/$(USERNAME)/STM32Cube/Repository/STM32Cube_FW_F7_V1.17.4
OUT  ?= build
DRV := $(CUBE)/Drivers
HAL := $(DRV)/STM32F7xx_HAL_Driver
BSP := $(DRV)/BSP/STM32746G-Discovery
USB := $(CUBE)/Middlewares/ST/STM32_USB_Device_Library
DSP := $(DRV)/CMSIS/DSP

SRC := $(wildcard Src/*.c) Src/startup_stm32f746xx.s \
  $(addprefix $(HAL)/Src/stm32f7xx_,$(addsuffix .c,hal hal_cortex hal_dma hal_dma2d hal_flash \
    hal_flash_ex hal_gpio hal_i2c hal_i2c_ex hal_ltdc hal_ltdc_ex hal_pcd hal_pcd_ex hal_pwr \
    hal_pwr_ex hal_rcc hal_rcc_ex hal_sai hal_sai_ex hal_sdram hal_uart hal_uart_ex ll_fmc ll_usb)) \
  $(addprefix $(USB)/Core/Src/,usbd_core.c usbd_ctlreq.c usbd_ioreq.c) \
  $(addprefix $(BSP)/stm32746g_discovery,.c _audio.c _lcd.c _sdram.c _ts.c) \
  $(DRV)/BSP/Components/wm8994/wm8994.c $(DRV)/BSP/Components/ft5336/ft5336.c \
  $(addprefix $(DSP)/Source/,TransformFunctions/arm_rfft_fast_f32.c \
    TransformFunctions/arm_rfft_fast_init_f32.c TransformFunctions/arm_cfft_f32.c \
    TransformFunctions/arm_cfft_radix8_f32.c TransformFunctions/arm_bitreversal2.S \
    CommonTables/arm_common_tables.c CommonTables/arm_const_structs.c)

OBJ := $(addprefix $(OUT)/,$(addsuffix .o,$(notdir $(SRC))))
VPATH := $(sort $(dir $(SRC)))

CPU := -mcpu=cortex-m7 -mthumb -mfpu=fpv5-sp-d16 -mfloat-abi=hard
FLAGS := $(CPU) -DSTM32F746xx -DUSE_HAL_DRIVER -DUSE_STM32746G_DISCO -DUSE_IOEXPANDER -DUSE_USB_FS \
  -DARM_MATH_CM7 $(DEFS) -IInc -I$(OUT) $(addprefix -I,$(BSP) $(DRV)/CMSIS/Device/ST/STM32F7xx/Include \
  $(DRV)/CMSIS/Include $(DSP)/Include $(HAL)/Inc $(USB)/Core/Inc) \
  -O2 -fno-math-errno -g3 -Wall -ffunction-sections -fdata-sections -MMD -MP
LD := STM32F746NGHx_FLASH.ld

$(OUT)/usb_sound_card.hex: $(OUT)/usb_sound_card.elf
	arm-none-eabi-objcopy -O ihex $< $@
	arm-none-eabi-size $<

$(OUT)/usb_sound_card.elf: $(OBJ) $(LD)
	arm-none-eabi-gcc $(CPU) -T$(LD) -specs=nosys.specs -specs=nano.specs -Wl,--gc-sections \
	  -Wl,--no-warn-rwx-segments -Wl,-Map=$(OUT)/usb_sound_card.map $(OBJ) -lm -o $@

# The sound processing with full optimisation; for the rest, -O2 is fast enough and smaller.
$(OUT)/echo_cancel.c.o $(OUT)/echo_guard.c.o $(OUT)/mic_enhance.c.o $(OUT)/voice_fx.c.o $(OUT)/soundboard.c.o $(OUT)/arm_%.c.o: FLAGS += -O3 -funroll-loops

# Also when the file with your own recordings appears after the first build
$(OUT)/sounds.c.o: $(wildcard Inc/sounds_local.h)

# The DSP library does not include the chip header, so tell it about the FPU.
$(OUT)/arm_%.o: FLAGS += -D__FPU_PRESENT=1

$(OUT)/%.c.o: %.c Makefile
	arm-none-eabi-gcc $(FLAGS) -c $< -o $@
$(OUT)/%.s.o: %.s
	arm-none-eabi-gcc $(CPU) -c $< -o $@
$(OUT)/%.S.o: %.S
	arm-none-eabi-gcc $(FLAGS) -c $< -o $@

-include $(OBJ:.o=.d)
