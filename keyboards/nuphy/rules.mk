# common rules for nuphy keyboards
SRC += common/wireless/rf_driver.c  \
	   common/wireless/rf_queue.c  \
	   common/wireless/rf.c  \
	   common/power/mcu_pwr.c  \
	   common/config/config.c  \
	   common/config/via.c  \
	   common/lighting/battery.c  \
	   common/lighting/highlight.c  \
	   common/lighting/low_battery_dim.c  \
	   common/core/debounce.c  \
	   common/wireless/link_mode.c  \
	   common/system/housekeeping_timer.c  \
	   common/power/sleep.c  \
	   common/power/sleep_policy.c  \
	   common/core/keyboard.c  \
	   common/core/keys.c


LTO_ENABLE = yes

ifeq ($(KEYMAP),orgb)
    # OpenRGB rewrites usb_descriptor.h while reading its rules.mk. Keep the
    # header and its quoted include in usb_descriptor.c in the same build dir.
    nuphy_openrgb_protocol := $(INTERMEDIATE_OUTPUT)/openrgb-usb
    nuphy_core_protocol := $(TMK_PATH)/$(PROTOCOL_DIR)
    ifneq ($(shell mkdir -p '$(nuphy_openrgb_protocol)' && \
        for file in usb_descriptor.c usb_descriptor.h; do \
            src='$(nuphy_core_protocol)'/$$file; dst='$(nuphy_openrgb_protocol)'/$$file; \
            test -f "$$src" || exit 1; \
            if [ ! -f "$$dst" ] || [ "$$src" -nt "$$dst" ]; then cp "$$src" "$$dst" || exit 1; fi; \
        done && printf ok),ok)
        $(error Could not prepare build-local USB descriptors for OpenRGB)
    endif
    override PROTOCOL_PATH := $(nuphy_openrgb_protocol)
    VPATH += $(nuphy_openrgb_protocol)
endif
