# M5Stack CoreS3 Lite: HAL reference (#4)

> **Not yet checked against the schematic or a physical unit.** The values here come from
> M5Stack's own board-support code (the code that drives these boards in M5Unified, M5GFX and
> M5CoreS3), not from the datasheet page: docs.m5stack.com is not reachable from this
> environment. Before a release, cross-check them against the official schematic and real
> units, and record the result in the verification table below.

## Sources

| Source | Revision | What was taken |
|---|---|---|
| [m5stack/M5Unified](https://github.com/m5stack/M5Unified) (MIT) | `fd40d58b8405ad1e7ed7afab548dab5e7cec5bbb` (2026-10-02) | I2C pins and addresses, AXP2101 power-on registers, AW9523 port bits (BUS_EN, USB OTG, speaker, boost), I2S pins, AW88298 / ES7210 sequences, BMI270 / BMM150 setup, RTC registers |
| [m5stack/M5GFX](https://github.com/m5stack/M5GFX) (MIT) | 0.2.32, `c5a3fefad0b38a52cc750e2c4761e339a69a7208` | AW9523 initial registers, LCD on SPI2 (GPIO35 shared between MISO and D/C), LCD reset on AW9523 P1_1, backlight on AXP2101 DLDO1, ILI9342C/E detection, FT6336 touch, telling CoreS3 from CoreS3SE (camera present or not) |
| [m5stack/M5CoreS3](https://github.com/m5stack/M5CoreS3) (MIT) | `625d80bd8172be492114b8e8b6233b6c2e8974a8` | GC0308 camera data pins |

GiiiCon's drivers are its own code on top of ESP-IDF `i2c_master`. Only register values and
pin numbers are taken from the sources above; no source code was copied.

## Variants

`giii_board_probe` identifies the base board from the AW9523B (ID register `0x10 = 0x23`) and
the AXP2101, then reads the GC0308 ID (`0x00 = 0x9B`):

- camera answers → `cores3`;
- camera does not answer → `cores3-no-camera` (sold as CoreS3 SE). Here the camera is reported
  `UNSUPPORTED` (not fitted on this variant), not `UNAVAILABLE` (fitted but broken).

When the base board itself cannot be identified, every missing device is `UNAVAILABLE` rather
than "not fitted".

LCD: units built from 2026-08 onward carry an ILI9342E instead of the ILI9342C (#4). The two
need different init sequences. The display driver (#12) will identify the panel the way M5GFX
does: it reads back registers DDh/CBh through D9h and confirms an ILI9342C by its Read ID4
(`93h 42h`). `giii_board_t.lcd` records the result. Both panel types must be tested.

## Internal I2C (I2C0, SDA GPIO12 / SCL GPIO11, 400 kHz)

| Device | Address | Probe | Driver |
|---|---|---|---|
| AXP2101 PMIC | 0x34 | ACK | `giii_axp2101_*` |
| AW9523B IO expander | 0x58 | ID `0x10 = 0x23` | `giii_aw9523_*` |
| FT6336 touch | 0x38 | vendor ID (0xA8) is not 0 | `giii_ft6336_*` |
| BM8563 RTC | 0x51 | ACK | `giii_bm8563_*` |
| BMI270 IMU | 0x69 | CHIP_ID `0x00 = 0x24` | #16 |
| BMM150 magnetometer | — | behind the BMI270's aux bus: `INDIRECT` | #16 |
| LTR-553ALS light / proximity | 0x23 | ACK | #16 |
| GC0308 camera (SCCB) | 0x21 | ID `0x00 = 0x9B` | #15 |
| AW88298 amplifier | 0x36 | ACK | #14 |
| ES7210 microphone ADC | 0x40 | ACK | #14 |

Port A (external I2C, SCL GPIO1 / SDA GPIO2) is a separate bus owned by the Bus Broker (#26).

**Failures:** every transfer has a timeout (20 ms by default). A timeout triggers bus recovery:
clocking out the stuck slave and resetting the controller. A device that fails three times in
a row is marked `FAILED`, and further calls to it return `UNAVAILABLE` immediately without any
bus traffic, so one hung chip cannot stall the OS. `giii_i2c_dev_reset` re-arms a device after
its power domain has been cycled.

## Power on (order matters)

1. **AW9523B**: CONFIG_P0 `0x18`, CONFIG_P1 `0x0C`, GCR `0x10` (P0 push-pull), LEDMODE `0xFF/0xFF`.
   Set P0_0 and P0_2 high, P1_0 high, P1_1 high (LCD out of reset), P1_7 high (SY7088 boost on).
   **P0_1 BUS_EN** (5 V out to the ports) **stays off**; it is switched on only on request (#26).
2. **AXP2101**: DCDC1–5 UVP power-off disabled (`0x23 &= ~0x1F`). LDO enable `0x90 = 0xBF`, i.e.
   ALDO1 1.8 V (AW88298), ALDO2 3.3 V (ES7210), ALDO3 3.3 V (camera), ALDO4 3.3 V (microSD),
   BLDO1/2, DLDO1 (backlight). CPUSLDO is left off and is never written. Power key `0x27 = 0`,
   charge LED `0x69 = 0x11`, ADC on `0x30 = 0x0F`.
3. Probe the remaining devices.

## Power domains and owners

| Domain / signal | Controlled by | Owner (HAL) | Users |
|---|---|---|---|
| ALDO1 1.8 V | AXP2101 | pmic | AW88298 (speaker amplifier) |
| ALDO2 3.3 V | AXP2101 | pmic | ES7210 (microphones) |
| ALDO3 3.3 V | AXP2101 | pmic | GC0308 camera |
| ALDO4 3.3 V | AXP2101 | pmic | microSD |
| DLDO1 2.5–3.3 V | AXP2101 | pmic | LCD backlight (`giii_axp2101_backlight`) |
| BUS_EN (P0_1) | AW9523B | ioexp | 5 V to Port A/B/C and the M-Bus (#26) |
| USB_OTG_EN (P0_5) | AW9523B | ioexp | USB host 5 V (#21) |
| SPK_EN (P0_2) | AW9523B | ioexp | AW88298 (#14) |
| LCD_RST (P1_1) | AW9523B | ioexp | display (#12) |
| BOOST_EN (P1_7) | AW9523B | ioexp | SY7088 5 V boost |
| Touch INT | AW9523B P1_2 → INTN → GPIO21 | ioexp | touch (#13); reading 0x00/0x01 clears the latch |

Apps never write PMIC or IO-expander registers. They ask services (backlight, external power,
USB host) and the HAL applies the change.

## Pin map

Generated from `giii_board_pins()` (`components/giii_hal/src/board_cores3.c`).

| Signal | GPIO | Owner | Shared |
|---|---|---|---|
| I2C int SDA / SCL | 12 / 11 | hal.i2c0 | camera SCCB |
| I2C int IRQ (AW9523 INTN) | 21 | hal.ioexp | touch INT via P1_2 |
| SPI SCK / MOSI | 36 / 37 | hal.spi2 | LCD + microSD |
| SPI MISO = LCD D/C | 35 | hal.spi2 | **switched per transaction** |
| LCD CS / SD CS | 3 / 4 | display / storage.sd | |
| I2S MCLK / BCK / WS | 0 / 34 / 33 | audio | speaker + mics; GPIO0 is a strapping pin |
| I2S DOUT / DIN | 13 / 14 | audio | |
| Camera PCLK / VSYNC / HREF | 45 / 46 / 38 | camera | |
| Camera D0–D7 | 39, 40, 41, 42, 15, 16, 48, 47 | camera | |
| USB D− / D+ | 19 / 20 | usb | Serial/JTAG or OTG (one PHY) |
| Port A SCL / SDA | 1 / 2 | bus-broker | |
| Port B | 8 / 9 | bus-broker | Pocket pad RIGHT / START; GPIO9 = measure marker (hardware-test only) |
| Port C | 18 / 17 | bus-broker | Pocket pad LEFT / B |
| Pocket pad OPTION / UP / A / DOWN (M-Bus) | 5 / 6 / 7 / 10 | input | `CONFIG_GIII_POCKET_PAD` |

## Known conflicts

`giii_board_conflicts()`:

- SPI2 is shared by the LCD and the microSD, and GPIO35 is both SD MISO and LCD D/C. LCD flushes
  and SD transfers are serialised under the bus lease, and GPIO35's signal routing is switched
  for each transaction (#12).
- I2S1 is shared by the speaker and the microphones, so full duplex needs one common clock (#14).
- USB has a single PHY: Serial/JTAG and OTG cannot run at the same time (#21).
- The Pocket pad (eight buttons on the M-Bus, `CONFIG_GIII_POCKET_PAD`, on by default) uses
  the Port B and Port C pins for RIGHT/START and LEFT/B, so the Bus Broker does not lend those
  ports to apps while it is on (`giii_bus_ports_cores3_pad`).
- BMM150 is reachable only through the BMI270 aux bus. Magnets in the case disturb the heading,
  and the service reports that quality rather than hiding it (#16).

## Verification table (to be filled on hardware)

| Item | CoreS3 Lite (ILI9342C) | CoreS3 Lite (ILI9342E) | CoreS3 SE |
|---|---|---|---|
| Every I2C device detected | not run | not run | not run |
| Power-on sequence: rails measured | not run | not run | — |
| LCD variant detection | not run | not run | not run |
| Touch INT path (GPIO21) | not run | not run | not run |
| Stuck-bus recovery on real hardware | not run | not run | not run |
