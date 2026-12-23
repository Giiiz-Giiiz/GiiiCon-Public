# ADR-003: Display driver and bus ownership

- Status: Accepted (provisional — revisit after the first measurements on hardware)
- Date: 2026-10-06
- Related issues: #4, #12

## Context

The LCD and the microSD share SPI2, and GPIO35 is both the SD card's MISO and the LCD's D/C line.
I2C0 carries ten devices, including the PMIC. M5GFX drives the LCD well, ILI9342E detection
included, but it initialises and uses I2C and SPI itself. #4 forbids two owners of the same
bus or panel.

## Options

| Option | For | Against |
|---|---|---|
| M5GFX as the display stack | Proven on this board; detects ILI9342C/E | Its own I2C and SPI ownership, a C++ object model, a larger binary, and power and backlight writes outside the HAL |
| esp_lcd's ILI9341-family panel driver | Maintained by Espressif | Its D/C handling cannot re-route GPIO35 per transaction, and it has no ILI9342E detection |
| **Our own panel driver on `spi_master` (adopted)** | Single owner per bus; GPIO35 is switched inside the HAL's SPI lease; LVGL or our own compositor can sit on top | The ILI9342C/E init sequences and detection have to be written and tested by us |

## Decision

- The HAL owns I2C0, SPI2 and every power-related register. Drivers are GiiiCon code on top of
  ESP-IDF's `i2c_master` and `spi_master`.
- The display (#12) is GiiiCon's own ILI9342 driver. Its panel detection and init sequences
  follow M5GFX 0.2.32 (MIT; values only).
- M5GFX / M5Unified stay as references for pins and registers. They are not linked into the
  firmware. The pinned revisions are listed in `docs/hw/cores3-lite.md`.
- LVGL may be adopted later as a widget layer on top of our compositor (#12 / #22). It will not
  own the panel.

## Consequences

The ILI9342E (units from 2026-08 onward) and the ILI9342C must both be tested on real units.
Until that has been done, the display is listed as "unverified" in the board verification table.
