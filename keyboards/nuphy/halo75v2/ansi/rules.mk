SRC += side.c

UART_DRIVER_REQUIRED = yes

OPT ?= 2
CUSTOM_MATRIX = lite
SRC += matrix.c

SLEEP_LED_ENABLE = no
# RGB driver
COMMON_VPATH += $(DRIVER_PATH)/led/issi
SRC += rgb_matrix_driver.c # Sliced IS31FL3733 flush
I2C_DRIVER_REQUIRED = yes
