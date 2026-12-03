VIA_ENABLE = yes
RGB_MATRIX_CUSTOM_USER = yes

# SignalRGB's module enables these after keymap rules are read.
override CONSOLE_ENABLE = no
override DEFERRED_EXEC_ENABLE = no

override EXTRAFLAGS += -I$(KEYMAP_PATH)/../default
