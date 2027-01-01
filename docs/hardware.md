# Hardware: Freematics ONE+ Model B

Pins and interfaces as ESPHome uses them. Sources: the [ONE+ r14 schematic](https://freematics.com/dl/schematics_oneplus_r14_20190612.pdf) (June 2019) and `libraries/FreematicsPlus/FreematicsPlus.h` / `FreematicsPlus.cpp` in [stanleyhuangyc/Freematics](https://github.com/stanleyhuangyc/Freematics). Where they differ, the library wins: the stock firmware built from it runs on these dongles. The r14 board shows an MPU9250 IMU and the product page lists an ICM-20948, but the owner's Model B has an ICM-42627, so it's a later revision; anything marked "unconfirmed" needs checking on a real unit.

## Pin map

| Function | ESP32 pins | Notes |
| --- | --- | --- |
| Cellular module (xBee socket) | RX GPIO35, TX GPIO2, PWRKEY GPIO27 | 115200 baud, no RTS/CTS. The library pulses PWRKEY high for 200 ms (`xbTogglePower`). GPIO2 is a strapping pin |
| Co-processor link (STM32F103) | RX GPIO13, TX GPIO14, reset GPIO15 (active low) | 115200 baud (`LINK_UART_BAUDRATE`), ELM327-style AT commands |
| Internal GNSS | none | Wired to the STM32's PB10/PB11; read through the co-processor (below) |
| External GNSS (optional M10) | RX GPIO32 or 34, TX GPIO33 or 26, power GPIO15 or 12 | Which pair depends on the co-processor version (`gpsBeginExt`). GPIO12 is the flash-voltage strapping pin: leave it alone unless an external receiver is fitted |
| Clock | none | No real-time clock chip and no 32 kHz crystal, though Freematics' product page lists one for the Model B: with the sleep clock set to the crystal (`CONFIG_RTC_CLK_SRC_EXT_CRYS`, 2026-12-17), ESP-IDF found none on both cars' dongles and fell back to the internal 150 kHz oscillator, so the setting was taken out again. Deep sleep keeps time on that oscillator, which drifts (about 0.7% measured), so the clock is trusted only once SNTP or a GNSS fix sets it after a start |
| OBD-II | none | CAN (TJA1050) and K-line are on the STM32 |
| Battery voltage | GPIO36 (ADC) | 100k/10k divider: × 11 (`battery_voltage_scale`), then calibrate. Not checked against a meter yet, but probably about 0.5 V low (2026-12-11): both cars read 11.3 to 12.2 V parked and about 13.7 V running, where a healthy battery rests at 12.4 to 12.7 V and an alternator charges at 14 V or more. The stock telelogger had no compensation either: it scaled the raw, uncalibrated ADC count to 45 V full scale (42 V in its Bluetooth `BATT` command), without ESPHome's calibrated millivolts, so its figures don't settle it. What depends on the absolute value: `standby_voltage` (13.2 V, the car on while awake; running reads 13.6 to 13.8 V, so it holds) and the firmware update's 11.8 V low-battery limit (`uplink-ha-firmware.yaml`), which a battery read low blocks while parked; the rest compares readings (`standby_voltage_rise`) or only tells USB from a car (`usb_voltage`, 9 V). `ATRV` on the co-processor is the alternative, and a second opinion without a meter. With `obd-read.yaml` (2026-12-11, the owner: the car should know its voltage better), each reading also asks the car's own figure (`0142`, the control module voltage) and the co-processor's, logs all three, and corrects the dongle's reading by the difference, learned slowly and kept in flash (`freematics_link`'s `battery_offset()`, applied in the board package). What the three read (2026-12-11 and 12): the Volvo running, the car 13.60 V, the co-processor 13.44 and 13.50 V, the ADC 12.75 V (0.85 V low); the Subaru switched off, the co-processor 12.37 V, the ADC 11.80 V, the car 0 V (0142 reads 0 once a car is off: not a figure). So the co-processor tracks the car within about 0.15 V and the ADC reads 0.6 to 0.85 V low, differently on each dongle: every dongle reads `ATRV` every 5 min while awake (`battery_interval`, no bus request) and corrects the ADC by it until the car's own figure has been learned, which then stands. The sleep checks still read the ADC (the co-processor is in low power), with the correction |
| microSD (SPI) | CS GPIO5, SCK GPIO18, MISO GPIO19, MOSI GPIO23 | |
| IMU (I2C) | SDA GPIO21, SCL GPIO22 | ICM-42627 at 0x68 on the owner's Model B (WHO_AM_I register 0x75 reads 0x20, as Freematics' `ICM_42627` driver expects; 2026-11-20). MPU9250 on the r14 schematic, ICM-20948 on the product page: earlier revisions. No interrupt line is known to reach the ESP32; `packages/standby.yaml` reads the latched wake-on-motion flag instead. Awake, the `icm426xx` component streams the accelerometer at 100 Hz, ±16 g, through the chip's FIFO (packets of header, X/Y/Z and temperature, 8 bytes each) over a 400 kHz bus: movement and the chip's temperature come from it. The gyroscope (±2000 degrees a second, 100 Hz; about 0.6 mA, 45 ms to start) streams beside it while something asks (crash detection during trips, or gyroscope sensors), in 16-byte packets (header, accelerometer, gyroscope, temperature, time stamp) |
| Buzzer, LED | GPIO25, GPIO4 | The stock firmware drives the buzzer at 2 kHz (LEDC) and beeps 50 ms when it reaches its server over Wi-Fi or once cellular is in service (`telelogger.ino`); the board package does the same, plus 200 ms at start-up |
| USB serial | CP2102 on UART0 | Flashing and logs |
| Flash | 16 MB | PSRAM: 8 MB on the Model B (Freematics' product page, 2026-12-17), none on the Model A. The board package turns it on (`psram:`) and puts Wi-Fi's, lwIP's and TLS's buffers there, falling back to internal memory; the memory checks count internal memory only |

## The microSD card: speed and wear

The card is written by two tasks of their own at idle priority (`file_logger` for the log, `file_queue` for the records kept until acknowledged), and the main loop never waits for it: lines and records are handed over in memory, a slow card only falls behind, and one that falls minutes behind or reports an error is treated as failed (records stay in memory until the next restart; the log tries again every minute).

Wear: every SD card spreads writes over its flash itself (its controller maps the file system's blocks to different physical ones each time), so writing the same file over and over doesn't wear one spot; what wears a card is how many small writes it takes, since a cheap controller can rewrite a much larger block for each. This project keeps them few:

- The record file is made at full size once and written around a ring, records batched into one sync every 30 s (`sync_interval`) while records come and go; its header is written to two places in turn, so a torn write keeps the previous one.
- The log is appended in chunks and synced at most every 10 s (`flush_interval`), only when there's something new, in two files of 1 MB at most; nothing is written while the device sleeps.

That's at most a few hundred syncs per hour awake, each touching a few 512-byte sectors (data, and the file system's table and directory entry for the log): a few MB a day for a good card, decades of its rated life. A cheap card that rewrites a whole erase block (up to 4 MB) for each small write would see gigabytes a day, a few years at most, so use a high-endurance card (sold for dash cams and security cameras) or an industrial one. Longer `flush_interval` and `sync_interval` cut the writes further, at the cost of losing more of the newest log lines or records when the power is cut.

## Co-processor commands

From `FreematicsPlus.cpp` and `FreematicsOBD.cpp`. Each ends in `\r`.

| Command | Reply | Used for |
| --- | --- | --- |
| `ATI` | Contains `OBD` and a version like `x.y`; the library reads it as the device type (`getDeviceType`) | Identify the co-processor; picks external GNSS pins |
| `ATR` | | Soft reset (versions 14 and later use the GPIO15 line instead) |
| `ATRV` | Battery voltage | Battery voltage |
| `ATGPSON` / `ATGPSOFF` | | Internal GNSS power |
| `ATLP` | | Co-processor low-power mode, as the stock firmware's standby sends it (`COBD::enterLowPowerMode()`); any command wakes it (`leaveLowPowerMode()` sends `ATI` until it answers), as a reset does: the stock firmware resets it at each wake, this project from 2026-12-18 only when `ATI` goes unanswered |
| `ATGPS` | `$GNIFO,date,time,lat×1e6,lng×1e6,alt×100,speed×100,heading×100,sats,hdop` | Position; speed is in knots (`GPS_DATA.speed` is documented as knots; the telelogger multiplies by 1.852 for km/h); HDOP is × 100 too (the library copies it raw; 12 satellites give 62 to 147, i.e. 0.6 to 1.5), found 2026-12-19 from the values wrapping as a byte |
| `ATGRR` | Raw NMEA | Debugging GNSS |
| `ATGDS <hex bytes>` | | Send configuration bytes to the GNSS |
| `ATZ`, `ATE0`, `ATH0`, `ATH1`, `ATSP <n>` | | ELM327-style OBD setup and protocol (`ATH1`: answers with each module's CAN ID, for the log once a start when the car has stored codes) |
| mode 01/09 PID requests (`0100`, `010D`, `0902`, ...) | Hex responses | OBD data and VIN: active requests on the bus, sent only with `packages/obd-read.yaml` (see below) |
| `ATM1` / `ATM0` | `$MON,...` lines | Listening to what the car broadcasts, only with a car's file (`packages/cars/`) |

## Vehicle bus: nothing by default

By default the project sends nothing to the vehicle: no OBD requests, no writes, no clearing codes. The commands the packages use (`ATI`, `ATRV`, `ATGPSON`, `ATGPS`, and `ATGPSOFF` and `ATLP` before sleeping) are answered by the co-processor itself (its version, its own voltage reading, its GNSS, its power) and don't touch the bus, and `freematics_link` has no way to pass other text through: its command set is a fixed list.

`packages/obd-read.yaml`, opt-in, adds two things ([vehicle-data.md](vehicle-data.md)): **asking** for standard values with read-only services 01, 03, 07, 09 and 0A, on a bus set or found with one `0100` on each 500 kbit/s format, during trips only and never on USB power; and, with a car's file, **listening** to what the car broadcasts. The stock firmware's requests are the likely reason cars complained about it.

What the co-processor (V1.4) does, found on the cars:

- It has no silent mode (`ATCSM1` answers `?`), so while listening its CAN controller acknowledges frames like any node.
- Listening needs `ATZ` first, as Freematics' library sends it, and gives nothing from the car's modules to a request made meanwhile, though it keeps giving position and voltage.
- After a request it goes on sending `0100` by itself, every 1.5 seconds, until it's reset; so each reading ends with a reset.
- A second after its reset pin is released it may answer the first command with stray bytes (`00 FE`): the link asks `ATI` until it answers before anything else.

## Cellular modules

Freematics sells SIM7600E-H, SIM7600A-H and SIM7070G modules for the xBee socket. ESPHome's `modem` supports `SIM7600` and `SIM7070` (network type sensing only on SIM7600/SIM7670). The owner's dongles have the **SIM7070G** (LTE Cat-M1/NB-IoT with 2G fallback), on Hologram (APN `hologram`). ESPHome has no network type sensor for it.

What the SIM7070G (firmware 1951B08) does, found on the bench and in the cars; restarts, a new SIM and its settings are in [networking.md](networking.md):

- From cold it answers within about 6 seconds of a 200 ms press of its power key; a 50 ms press starts it too.
- Bytes that reach it while it boots leave it silent until its power is cut, or the key is held 2.5 s. ESPHome's modem component sends some as it looks for the module, so the board presses, waits 8 s, and only then lets the component talk.
- It keeps its power, and its PPP session, when only the ESP32 restarts.
- It stores its serial speed (`AT+IPR`) by itself: `AT&W` answers `ERROR`. It has no `AT+RPM...` commands either.
- On a computer's USB port, Wi-Fi failed with "Auth Expired" as the module started, most likely too little power: test on a 2 A charger or the car.
- Freematics' own firmware waits 3 minutes before switching a module that found no network on again, so that the carrier doesn't lock out the SIM (its change of December 2025).
