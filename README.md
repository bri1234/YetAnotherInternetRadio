# Wi-Fi Internet Radio

This retrofit adds internet radio to an existing radio through its AUX input.
A NodeMCU receives and decodes a Wi-Fi audio stream, then sends digital audio
to a stereo DAC. The radio's original volume knob controls its internal
amplifier, which drives the speakers.

## Hardware

- **ESP8266 NodeMCU** — Wi-Fi, stream decoding and user controls
- **MP1584 buck converter** — converts the radio's internal 9 V DC supply to 5 V
- **0.96-inch SSD1315 OLED** — four-pin display for station and playback information.
  The NodeMCU communicates with the OLED over software I²C on D1 (SCL) and D2 (SDA).
- **PCM5102A I²S DAC module** — stereo line-level audio for the AUX input
- **Three existing buttons** — Prev, Next and Play/Pause

## Controls

The web interface manages a single list of up to 50 MP3 stations.

| Button | NodeMCU | Action |
|---|---|---|
| Prev | D5 (GPIO14) | Select the previous station |
| Next | D6 (GPIO12) | Select the next station |
| Play/Pause | D7 (GPIO13) | Mute or unmute live audio |

## Wiring

See the [A4 schematic (PDF)](Schematics/InternetRadio.pdf),
[KiCad project](Schematics/InternetRadio.kicad_pro) and
[schematic source](Schematics/InternetRadio.kicad_sch).

- **Power** — Connect 5 V to both VIN pins and share ground with AUX.
  Power the OLED from NodeMCU 3V3.
- **OLED** — Fit R1 and R2 (4.7 kΩ each) only if the display lacks I²C pull-ups.
- **DAC** — On the back, set H1L (FLT), H2L (DEMP) and H4L (FMT) to LOW
  and H3L (XSMT) to HIGH. Close the SCK–GND solder bridge on the front.
  Leave all five header pins unwired.
- **Audio** — RX (GPIO3) carries [I²S data](https://github.com/earlephilhower/ESP8266Audio#i2s-dacs) to DIN.
- **Buttons** — Wire the three normally open switches to GND and use
  `INPUT_PULLUP` on D5, D6 and D7. Leave Stop, Repeat and Program unwired.

### Optional PAM8403 amplifier

To drive passive speakers without using the radio's AUX input, connect the
PCM5102A line outputs to the inputs of a 5 V PAM8403 stereo amplifier module.
Connect each 4 Ω or 8 Ω speaker directly across its channel's output terminals
(`L+` and `L−` or `R+` and `R−`). Keep the two negative outputs separate
from each other and from ground.

## Firmware

Build the ESP8266 firmware with PlatformIO from the project root.

```sh
cd Firmware
pio run -e nodemcuv2
```

The default playback profile uses saved credentials and stations. Prev, Next,
Play/Pause, Wi-Fi setup and the web interface at [radio.local](http://radio.local/) are active.
The clock synchronizes automatically via NTP after Wi-Fi connects.
The OLED shows the setup key during provisioning and playback information
during regular use. The [SSD1315 driver](Firmware/src/ssd1315.cpp) writes
changed text directly to display RAM.

Station data now occupies 56 KiB of raw flash. When upgrading from LittleFS,
export the list before flashing and import it in the web UI, or use the
[offline migration tool](Firmware/README.md#initialize-and-recover-station-storage)
to transfer the list, backup and preferences. Normal program uploads preserve
the new data area.

On first boot, connect to `Radio-Setup` using the temporary password on the OLED or serial TX (115200 baud).
Hold Prev and Next together
at power-on to reopen setup. Once connected, open [radio.local](http://radio.local/)
or the IP address printed over serial to add direct MP3 stream URLs and select German
or English.

See the [firmware guide](Firmware/README.md) for USB upload instructions,
diagnostics and the [pending hardware tests](Firmware/README.md#hardware-tests).
