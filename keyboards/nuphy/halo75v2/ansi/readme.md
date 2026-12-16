# NuPhy Halo75 V2 (ANSI)


* Keyboard Maintainer: [ryodeushii](https://github.com/ryodeushii)
* Hardware Supported: NuPhy Halo75 V2 (ANSI)
* Hardware Availability: Private

Make example for this keyboard (after setting up your build environment):

    make nuphy/halo75v2/ansi:via

Flashing example for this keyboard:

    make nuphy/halo75v2/ansi:via:flash

See the [build environment setup](https://docs.qmk.fm/#/getting_started_build_tools) and the [make instructions](https://docs.qmk.fm/#/getting_started_make_guide) for more information. Brand new to QMK? Start with our [Complete Newbs Guide](https://docs.qmk.fm/#/newbs).


## [Firmware install guide from Nuphy website](https://nuphy.com/pages/qmk-firmwares)
## [VIA guide from Nuphy website](https://nuphy.com/pages/via-usage-guide-for-nuphy-keyboards)

## Bootloader

Enter the bootloader in one way:

* **Bootmagic reset**: Hold down the key at (0,0) in the matrix (usually the top left key or Escape) and plug in the keyboard

* **Hardware reset**: Remove the capslock keycap, hold the little button beneath and plug in the keyboard.


## Battery indication (level to color mapping)

```
0-20 red
21-40 orange
41-60 yellow
61-80 yellow-green
81-100 green
```

## Shared Nuphy Common Path

This keyboard uses the shared implementation in `keyboards/nuphy/common` for:

- keyboard startup and housekeeping flow
- shared key processing and custom key handling
- config storage/defaults
- VIA helper logic
- debounce handling
- RF helpers and report queueing
- sleep/wake handling
- MCU power-management through the shared `common/power/mcu_pwr.c`, with board pin maps in the board-local `mcu_pwr.h`

Halo75v2 keeps board-local files for matrix scanning, Halo-specific RGB/LED driver layout, and keyboard metadata.

This keyboard tree is aligned with upstream QMK `0.34.8`.
