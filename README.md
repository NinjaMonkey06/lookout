# Lookout

EECE 425 (Embedded and IoT Systems) project, AUB, Fall 2026 — Ahmad and Saad.

A Unity fire-lookout game played with a custom ESP32 controller (Adafruit HUZZAH32, ESP-IDF 5.x).
The design doc (`docs/DESIGN_DOC.md` links to it) is the single source of truth.

> Placeholder README. The final version (wiring and pin table, build and flash steps,
> ESP-IDF version, how to run the game) is Saad's task, section 10 of the design doc.

## Layout

```
firmware/          ESP-IDF project (the real controller firmware)
  main/            app_main: init order only
  components/
    inputs/ rfid/ outputs/ config/ web/   (Saad)  currently STUBS
    net/ link/                            (Ahmad)
  hwtest/          throwaway ESP-IDF app that exercises every part (wiring check)
unity/             Unity project
docs/              design doc link, pin photos, report
```

## Firmware quick start

```
cd firmware
idf.py set-target esp32
idf.py menuconfig        # Lookout configuration -> Wi-Fi SSID and password
idf.py build flash monitor
```

`sdkconfig` is git-ignored because it contains the Wi-Fi password. Each of us runs menuconfig once.
