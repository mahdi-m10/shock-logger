# Shock Logger

A small "black box" for fragile parcels. An MPU-6050 accelerometer is sampled 200 times a second on a FireBeetle ESP32. When something hits the parcel, the board classifies the event as a drop, a knock or a tip, flashes an LED pattern, and sends the 2 seconds around the event (1 s before, 1 s after) to a laptop over USB serial. The laptop app prints the event and plots the window.

The firmware is written in C on FreeRTOS and ESP-IDF, and built with PlatformIO.

## How it detects events

All thresholds are in `src/detection.c`.

- Impact: total acceleration above 2500 mg.
- Drop: an impact that follows free fall, meaning at least 25 ms below 500 mg in the 300 ms before it.
- Knock: an impact with no free fall before it.
- Tip: the board is tilted more than 45 degrees and held still for 500 ms.
- Fault: no samples from the sensor for 100 ms.

Light taps stay below 2500 mg and are ignored on purpose, so carrying the parcel does not raise alarms. The thresholds can be changed while running with the `set` command.

## LED patterns

The pattern repeats for 5 seconds after an event.

| Event | LED |
|---|---|
| Knock | 2 short flashes |
| Drop | 3 short flashes |
| Tip | 1 long flash |

The button re-arms the logger after an event.

## Hardware

| Part | Pin |
|---|---|
| MPU-6050 SDA | GPIO 21 |
| MPU-6050 SCL | GPIO 22 |
| MPU-6050 VIN and GND | 3V3 and GND |
| LED, through a 220 ohm resistor | GPIO 25 (D2) |
| Re-arm button, other leg to GND | GPIO 27 (D4), internal pull-up |

![Wiring diagram](docs/wiring.png)

A buzzer on GPIO 26 is supported but switched off (`USE_BUZZER 0` in `src/output.c`). Pins are defined in `include/pins.h`.

On start-up the board calibrates itself, so lay it flat and keep it still for about 2 seconds after power-up.

## Tasks

| Task | Core | Priority | Trigger | Stack (bytes) |
|---|---|---|---|---|
| sampling | 1 | 5 | 200 Hz hardware timer interrupt, which notifies the task | 3072 |
| detection | 1 | 4 | samples and commands (queue set), 100 ms timeout | 4096 |
| output | 1 | 3 | event queue, plus the button interrupt | 2048 |
| host | 0 | 2 | transmit queue and UART input | 4096 |
| stats | 0 | 1 | every 5 s | 3072 |

Tasks talk through queues (`sampleQ`, `eventQ`, `hostTxQ`, `cmdQ`). The detection task owns the ring buffer, so samples stay in order and nothing else touches it.

## Build and flash

Install VS Code with the PlatformIO extension, then from the project folder:

    pio run                 # build
    pio run -t upload       # flash the board

The platform is pinned to `espressif32@9.0.0` (ESP-IDF 6.1.1) so both of us build with the same version. The first build downloads the toolchain and takes a few minutes.

## Laptop app

Set up once (Python 3):

    python -m venv .venv
    .venv/bin/pip install -r host/requirements.txt

Run it with the board's serial port. Windows uses `.venv\Scripts` instead of `.venv/bin`.

    .venv/bin/python host/shock_host.py /dev/cu.usbserial-0001
    .venv\Scripts\python host\shock_host.py COM3

The app reconnects by itself if the cable is unplugged. Commands, typed in the terminal:

    arm                   re-arm after an event, like the button
    reset                 re-arm from any state
    status                print the board's state now
    set <param> <value>   freefall_mg, impact_mg or tilt_deg
    overload on|off       start or stop the overload test
    stats                 latest CPU, stack and timing figures
    help, quit

The message format is described in `docs/protocol.md`.

## Tests

    pio test -e native                          # C unit tests on the laptop (needs a C compiler)
    .venv/bin/python -m unittest discover host  # laptop app tests

## Measured results

- Memory: RAM 22,656 bytes (12.5 % of the 180,736 bytes of data RAM), flash 178,881 bytes (17.1 % of the app partition).
- Normal run: CPU load 2.2 % across both cores. The sampling period stays at 5000 us.
- Overload test (busy tasks at priority 1 on both cores, CPU load 95.6 %): the sampling period stays within 4998 to 5002 us, the timer-to-task wake delay is at most 17 us, and there are no overruns, dropped samples or I2C errors.
- Time from the detection task's decision to the LED being set: under 60 us (53 and 57 us max in two runs), measured in software with `esp_timer` (reported in the stats message).

The timing was also checked with a logic analyser (IKALOGIC SQ200, 10 MS/s). The sampling tick on GPIO18 toggles every 5.000 ms. From the event marker pin (GPIO19, set when `trigger()` is entered) to the LED turning on took about 0.28 ms in a normal run and 0.25 ms with the overload test on (one capture each). This is longer than the software figure above because the marker is set before the snapshot and window copy.

## Known limits

- The overload test shows that sampling is protected from lower-priority load. It does not test a higher-priority task hogging the CPU.
- A tip fires again if the logger is re-armed while the board is still on its side.

## Folders

- `src/` and `include/`: firmware
- `host/`: laptop app and its tests
- `docs/`: protocol description
- `test/`: C unit tests
- `tools/`, `wokwi.toml`, `diagram.json`: optional Wokwi simulator setup