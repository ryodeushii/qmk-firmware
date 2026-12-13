SRC += common/drivers/ws2812-side-driver.c
SRC += common/drivers/ws2812-matrix-pwm.c
COMMON_VPATH += $(DRIVER_PATH)/led
OPT_DEFS += -DSTM32_DMA_REQUIRED=TRUE
SRC += side.c side_logo.c

SRC += gem80-common.c

UART_DRIVER_REQUIRED = yes

OPT ?= 2
CUSTOM_MATRIX = lite
SRC += matrix.c

SLEEP_LED_ENABLE = no
