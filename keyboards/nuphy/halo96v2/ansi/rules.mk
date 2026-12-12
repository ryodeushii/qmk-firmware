SRC += side.c

SRC += common/drivers/is31fl3763.c # frames sent from a driver thread

UART_DRIVER_REQUIRED = yes

OPT ?= 2
CUSTOM_MATRIX = lite
SRC += matrix.c

SLEEP_LED_ENABLE = no
I2C_DRIVER_REQUIRED = yes
