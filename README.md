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
- **Four buttons** — Prev, Next, Quieter and Louder

## Controls

The web interface manages a single list of up to 50 MP3 stations.

| Button | Default NodeMCU pin | Action |
|---|---|---|
| Prev | D3 (GPIO0) | Select the previous station |
| Next | D7 (GPIO13) | Select the next station |
| Quieter | D5 (GPIO14) | Decrease volume |
| Louder | D6 (GPIO12) | Increase volume |
| Both volume buttons | D5 + D6 | Toggle mute during live playback |

Open **Button assignments** in the web interface to change the controls.
Selecting a function swaps it with the previous assignment. Choose **Save**
to apply the changes immediately, or **Default assignments** and then **Save**
to restore the table above. Mute follows the two volume buttons.
Wi-Fi setup always uses D5 + D6 at power-on. Leave D3 released during reset.

Open **[Equalizer](Firmware/README.md#equalizer)** in the web interface to
adjust bass, midrange and treble by up to ±12 dB. Switching it off keeps
your slider settings for the next time you enable it.

## Wiring

See the [A4 schematic (PDF)](Schematics/InternetRadio.pdf),
[KiCad project](Schematics/InternetRadio.kicad_pro) and
[schematic source](Schematics/InternetRadio.kicad_sch).

- **Power** — Connect 5 V to both VIN pins and share ground with AUX.
  Power the OLED from NodeMCU 3V3.
- **OLED** — Fit both 4.7 kΩ pull-ups to 3.3 V, R1 on SCL and R2 on SDA.
  This OLED module has no built-in I²C pull-ups.
- **DAC** — On the back, set H1L (FLT), H2L (DEMP) and H4L (FMT) to LOW
  and H3L (XSMT) to HIGH. Close the SCK–GND solder bridge on the front.
  Leave all five header pins unwired.
- **Audio** — RX (GPIO3) carries [I²S data](https://github.com/earlephilhower/ESP8266Audio#i2s-dacs) to DIN.
- **Buttons** — Wire the four normally open switches to GND and use
  `INPUT_PULLUP` on D3, D5, D6 and D7. Release D3 at power-on and reset
  to avoid entering the ESP8266 serial bootloader.

### Optional PAM8403 amplifier

To drive passive speakers without using the radio's AUX input, connect the
PCM5102A line outputs to a 5 V PAM8403 module through a fixed attenuator.
For each channel, connect 12 kΩ from the DAC output to the module input
and 1 kΩ from that input to signal ground. Share signal ground with the DAC.
This reduces 2.1 V RMS to about 0.16 V RMS at full scale before input loading.
At the [PAM8403 maximum gain of 24 dB](https://www.mouser.com/datasheet/2/115/PAM8403-2998553.pdf#page=7),
that gives about 2.55 V RMS across the speaker. Start at the default −30 dB
and adjust in 1 dB steps. Hold either volume button to repeat.
Fit C1 (100 µF, rated at least 10 V) directly at the PAM8403 power pads
with short leads. Connect its positive lead to +5 V and its negative lead to GND.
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
volume control, Wi-Fi setup and the web interface at [radio.local](http://radio.local/) are active.
The clock synchronizes automatically via NTP after Wi-Fi connects.
During playback the station name fills the first line. The second line
shows volume and Wi-Fi strength. A large clock below shows Berlin local time.
When track information is enabled, the clock moves to the center of line two.
The OLED shows the setup key during provisioning and playback information
during regular use. The [SSD1315 driver](Firmware/src/ssd1315.cpp) writes
changed text directly to display RAM. Under **Display**, switch on **Show
artist and track title** to use the bottom two lines for stations that send
ICY metadata. Changing this global setting briefly reconnects the stream.

Station data now occupies 56 KiB of raw flash. When upgrading from LittleFS,
export the list before flashing and import it in the web UI, or use the
[offline migration tool](Firmware/README.md#initialize-and-recover-station-storage)
to transfer the list, backup and preferences. Normal program uploads preserve
the new data area.

On first boot, connect to `Radio-Setup` using the temporary password on the OLED or serial TX (115200 baud).
Hold D5 and D6 together
at power-on to reopen setup. Once connected, open [radio.local](http://radio.local/)
or the IP address printed over serial to add direct MP3 stream URLs and select German
or English.

See the [firmware guide](Firmware/README.md) for USB upload instructions,
diagnostics and the [pending hardware tests](Firmware/README.md#hardware-tests).
