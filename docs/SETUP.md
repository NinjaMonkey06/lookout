# Setup (Friday night)

## 1. GitHub repo (Ahmad, once)

1. On GitHub: **New repository** → name `lookout`, **Private**, and do **not** tick README / .gitignore / licence (the scaffold has them).
2. Settings → Collaborators → add Saad.
3. Clone it: `git clone https://github.com/<you>/lookout.git`

## 2. Unity project (Ahmad, once) — do this BEFORE unzipping the scaffold

Unity Hub refuses to create a project in a folder that already has files, so:

1. Agree with Saad on **one exact Unity editor version** (e.g. both on the same Unity 6 LTS patch). A version mismatch causes reimports and meta-file churn.
2. Unity Hub → New project → **Universal 3D (URP)** template → Project name `unity` → Location: the cloned `lookout/` folder.
   This gives `lookout/unity/Assets`, `lookout/unity/ProjectSettings`, …
3. Close Unity. Unzip the scaffold over `lookout/` (it merges in `unity/Assets/Scripts/Shared/LookoutTypes.cs`).
4. Reopen the project. Check: Edit → Project Settings → Editor → **Asset Serialization: Force Text** and **Version Control: Visible Meta Files** (both default in recent versions).
5. Rename `Assets/Scenes/SampleScene` to `Game` and add an empty `Menu` scene (section 14).

## 3. First commit

```
cd lookout
git add .
git status          # make sure no unity/Library, firmware/build or firmware/sdkconfig is listed
git commit -m "Scaffold: firmware components + stubs, hwtest, Unity project, shared enums"
git push
```

Then tell Saad to clone, open `unity/` with the same editor version, and run step 4 below.

## 4. Firmware build (each of us)

```
cd firmware
idf.py set-target esp32
idf.py menuconfig          # Lookout configuration -> hotspot SSID and password
idf.py build flash monitor
```

Expected log: each component prints `using STUB ...`, then `start-up done`.
`sdkconfig` (holds the password) is git-ignored; never commit it.

## 5. Wiring checklist (design doc, section 3)

Power first, with the USB unplugged:
- [ ] Back board: HUZZAH32 3V rail and GND rail.
- [ ] Front board: 3.3 V and GND from the back board. **One jumper joining the two GND rails.**
- [ ] USB (5 V) pin → servo red wire only. 220 µF capacitor across servo 5 V and GND, **stripe to GND**.

Inputs (all on 3.3 V, never 5 V):
- [ ] PAN pot: ends to 3.3 V and GND, wiper → GPIO 34 (A2)
- [ ] RADIO pot: wiper → GPIO 39 (A3)
- [ ] ZOOM slider: wiper → GPIO 36 (A4)
- [ ] PAUSE button: GPIO 4 ↔ button ↔ GND (internal pull-up, no resistor needed)

RC522 (3.3 V only):
- [ ] SCK → 5, MOSI → 18, MISO → 19, SDA (CS) → 14, RST → 32, 3.3V, GND. Leave IRQ unconnected.

Outputs:
- [ ] Servo signal (orange) → GPIO 27, brown → GND
- [ ] LEDs 1–5 (left → right) → GPIO 25, 26, 33, 16, 17, each through 220 Ω to the LED anode, cathode (short leg) to GND
- [ ] Each buzzer, twice (RADIO on GPIO 13, FX on GPIO 21):
      GPIO → 1 kΩ → PN2222 **base** (middle pin); **emitter** → GND; buzzer between **3.3 V** and **collector**.
      PN2222 pinout, flat face toward you, legs down: E – B – C (check your part's datasheet).
- [ ] Nothing on GPIO 12 or 15.

Then flash the test app:

```
cd firmware/hwtest
idf.py set-target esp32
idf.py build flash monitor
```

What you should see and hear:
| Part | Pass |
|---|---|
| Pots | PAN/ZOOM/RADIO each go roughly 0 → 4095 end to end |
| Button | `PAUSE PRESSED` while held |
| LEDs | One LED chasing left → right |
| Servo | Slow back-and-forth sweep (needle not yet attached) |
| Buzzers | Beep alternating RADIO / FX every 1.5 s (the red onboard LED flickers with RADIO, that's normal) |
| RC522 | `RC522 version 0x91` or `0x92` (clones: `0x88`/`0x12`). `0x00`/`0xFF` = check wiring |

Finally: tape down the servo and RFID reader, make the paper wind scale ("← wind · calm · wind →") and straw needle, label PAN / ZOOM / RADIO, and **photograph the wiring** into `docs/photos/`.
