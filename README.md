# Lookout

EECE 425 (Embedded and IoT Systems) course project, AUB, Fall 2026. By Ahmad and Saad.

Lookout is a fire-lookout game in Unity played with a custom wireless controller built on an
Adafruit HUZZAH32 (ESP32), programmed with ESP-IDF. The controller reads three analog controls,
a pause button and an RC522 RFID reader, drives a servo needle, five LEDs and two buzzers, and
talks to the game over UDP on a phone hotspot. It also serves a web page for calibration,
card registration and live diagnostics.

The design doc ([`docs/DESIGN_DOC.md`](docs/DESIGN_DOC.md) has the link) is the full
specification: pin table, packet formats, component interfaces and test plan.

## Repository layout

```
firmware/              ESP-IDF project (controller firmware)
  main/                app_main (start-up order) and the Wi-Fi settings menu (Kconfig)
  components/
    config/            NVS: calibration and card registry
    inputs/            3 pots (ADC1) and the pause button
    rfid/              RC522 reader over SPI
    outputs/           servo, LEDs, buzzers (LEDC)
    web/               HTTP server: calibration, card registry, /status
    net/               Wi-Fi, UDP socket, discovery, heartbeat, statistics
    link/              builds controller packets, applies game packets
  hwtest/              separate ESP-IDF app that exercises every part (wiring check)
unity/                 Unity project (the game)
tools/fake_controller.py   pretends to be the ESP32 over UDP, for testing the game without hardware
docs/                  design doc link, wiring sheet
```

## 1. Hardware

### Parts

| Part | Qty |
| --- | --- |
| Adafruit HUZZAH32 (ESP32 Feather) + USB cable | 1 |
| 830-point breadboards | 2 |
| 10 kΩ rotary potentiometers (PAN, RADIO) | 2 |
| Slide potentiometer (ZOOM) | 1 |
| Push button (PAUSE) | 1 |
| RC522 RFID reader + MIFARE cards/tags | 1 + 3 |
| SG90 servo (wind needle) | 1 |
| LEDs + 220 Ω resistors | 5 + 5 |
| Passive buzzers | 2 |
| PN2222 NPN transistors + 1 kΩ base resistors | 2 + 2 |
| 220 µF electrolytic capacitor | 1 |

### Pin connections

| Device | ESP32 pin | Notes |
| --- | --- | --- |
| PAN pot (wiper) | GPIO 34 (A2) | Outer legs to 3.3 V and GND |
| RADIO pot (wiper) | GPIO 39 (A3) | Outer legs to 3.3 V and GND |
| ZOOM slider (wiper) | GPIO 36 (A4) | Outer legs to 3.3 V and GND |
| PAUSE button | GPIO 4 | Other leg to GND (internal pull-up is used) |
| RC522 SCK | GPIO 5 | |
| RC522 MOSI | GPIO 18 | |
| RC522 MISO | GPIO 19 | |
| RC522 SDA (chip select) | GPIO 14 | "SDA" on the RC522 is the SPI chip select, not I²C |
| RC522 RST | GPIO 32 | |
| RC522 3.3V / GND | 3V / GND | **3.3 V only** |
| Servo signal | GPIO 27 | Servo power from the USB (5 V) pin |
| Strength LEDs 1–5 | GPIO 25, 26, 33, 16, 17 | Each through 220 Ω to GND; LED 1 is the leftmost |
| RADIO buzzer | GPIO 13 (via transistor) | See buzzer circuit below |
| FX buzzer | GPIO 21 (via transistor) | See buzzer circuit below |

A full wiring sheet is in [`docs/wiring.html`](docs/wiring.html).

### Wiring rules

- **3.3 V only** for the pots, the slider and the RC522. 5 V on an ADC pin or on the RC522 can damage them.
- **5 V (USB pin) goes to the servo only**, with the 220 µF capacitor across 5 V and GND
  (stripe to GND) to absorb the servo's current spikes.
- **Buzzer circuit** (the buzzers draw more current than a GPIO should supply):
  GPIO → 1 kΩ → PN2222 base; emitter to GND; buzzer between 3.3 V and the collector.
- **Join the GND rails** of both breadboards.
- **Do not use GPIO 12 or 15**: they are boot strapping pins.
- Only ADC1 pins are used for the analog inputs, because ADC2 cannot be read while Wi-Fi is on.

## 2. Network

- A **phone hotspot, 2.4 GHz, WPA2** (the ESP32 cannot see 5 GHz networks; on an iPhone turn on
  *Maximize Compatibility*). The laptop running the game joins the same hotspot.
- **Windows:** set the hotspot's network profile to **Private** (Settings → Network → Wi-Fi →
  the hotspot → Network profile type). On a Public profile the firewall blocks the controller's
  discovery broadcasts. Allow Unity (or the game build) through the firewall if asked.
- No IP addresses need to be configured: the controller broadcasts on UDP 4210 until the game
  answers, then talks to the laptop directly. The game listens on UDP 4210; the ESP32 on UDP 4211.

## 3. Firmware: build and flash

Tested with **ESP-IDF v5.x and v6.1**.

**Windows driver:** the HUZZAH32 uses a CP2104 USB-serial chip. Install the
**Silicon Labs CP210x Universal Windows Driver** first; with Windows' generic driver the board
shows up as a COM port but cannot be put into download mode ("No serial data received").

```
cd firmware
idf.py set-target esp32
idf.py menuconfig        # Lookout configuration -> Wi-Fi SSID and Wi-Fi password of your hotspot
idf.py build
idf.py -p COM8 flash monitor   # use your board's port (COMx on Windows, /dev/ttyUSB0 on Linux)
```

`sdkconfig` is git-ignored because it contains the Wi-Fi password, so every new checkout must
set the SSID and password in menuconfig before building.

**Flashing without ESP-IDF:** the three files in `firmware/build/` can be flashed with
Espressif's web flasher (esptool-js, Chrome or Edge) at 115200 baud:

| File | Offset |
| --- | --- |
| `bootloader/bootloader.bin` | `0x1000` |
| `partition_table/partition-table.bin` | `0x8000` |
| `lookout.bin` | `0x10000` |

The Wi-Fi credentials are compiled into `lookout.bin`, so it must be built for your hotspot.

**Wiring check:** `firmware/hwtest/` is a separate ESP-IDF app that tests every input and
output on its own. Build and flash it the same way from its folder.

## 4. Calibration and card registration (web page)

1. Power the controller and wait for it to join the hotspot. Its IP address is printed in the
   serial log at start-up (`idf.py monitor`) and appears in the phone's list of hotspot devices.
2. On the laptop, open `http://<ESP IP>/` (type `http://` explicitly).
3. **Pots:** turn each control to both ends and save its minimum and maximum.
4. **Servo:** adjust the centre, left and right pulse widths until the needle points at the
   *calm*, full-left and full-right marks, then save. Values beyond the servo's range are clamped.
5. **Cards:** tap a card, choose its crew type (Ground crew, Helicopter, Air tanker) and save.
6. `http://<ESP IP>/status` shows live inputs, the last card UID and type, `rfid_ok` and the
   network statistics (packets sent/received/lost, average and minimum round-trip time).

Everything is stored in NVS and survives power cycles. Invalid values (for example a minimum
above its maximum) are rejected and the old values are kept.

## 5. Running the game

1. Open the `unity/` folder in **Unity 6.3 LTS** and press Play, or run a built copy of the game.
2. Power the controller. Within a second or two the game's debug panel shows packets arriving
   and the link as connected; the shift starts automatically.

### Controls

| Control | Action |
| --- | --- |
| PAN pot | Look left and right across the valley |
| ZOOM slider | Zoom in |
| RADIO pot | Tune the radio; static goes quiet on a sector's channel |
| LED bar | Strength (1–5) of the fire in the sector you are looking at |
| Crew card on the reader | Dispatch: Ground crew (strength 1–2), Helicopter (3–4), Air tanker (5) |
| PAUSE button | Pause / resume; start a new shift from the end screen |
| Wind needle | Wind direction and strength (fires spread downwind) |

**Keyboard mode** (no controller needed): press **K** at any time to switch. A/D pan, W/S zoom,
Q/E radio, 1/2/3 crew cards, Esc pause.

### If the connection drops

The game pauses and shows "Reconnecting…", and the controller blinks its LEDs, centres the
needle and goes silent. When the link returns, the game shows "Reconnected"; press PAUSE to
continue.

## 6. Testing without hardware

`tools/fake_controller.py` sends controller packets to the game and prints what the game sends
back, so the networking can be tested without the ESP32:

```
python tools/fake_controller.py --target 127.0.0.1
```

## Troubleshooting

| Symptom | Fix |
| --- | --- |
| Board appears as a COM port but will not flash | Install the CP210x driver (section 3) |
| ESP32 never joins the hotspot | Check the SSID and password in menuconfig; hotspot must be 2.4 GHz, WPA2 |
| ESP32 on Wi-Fi but the game never connects | Set the hotspot network to Private on Windows; allow Unity through the firewall |
| Cards do nothing | Check `rfid_ok` on `/status`; register the card on the web page |
| Controls jump or drift | Re-calibrate the pots on the web page |
