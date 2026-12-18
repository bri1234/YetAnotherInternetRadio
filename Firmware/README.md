# Internet radio firmware

The firmware follows the KISS principle. The radio plays a live stream from
a single station list that you manage in a browser. Three buttons and the
radio's original analog volume knob handle everyday use.

The firmware builds successfully and has passed the PC simulations.
The [hardware tests](#hardware-tests) are still pending.

## Language and tools

We use **C++ with the Arduino Core for ESP8266** to access the Wi-Fi, audio
decoding and I²S libraries directly. We keep the code mostly procedural,
avoid complex class hierarchies and write short comments in English.

| Alternative | Trade-offs for this project |
|---|---|
| C | Efficient and close to the hardware, but integrating C++ libraries takes extra work. |
| MicroPython | Easy to write, but the interpreter leaves less memory and CPU time for audio playback. |
| Lua | Simple scripting language with a limited choice of audio libraries for the ESP8266. |
| Rust | Efficient and memory-safe, but integrating the selected libraries would take more work. |

| Component | Implementation |
|---|---|
| Development environment | VS Code with PlatformIO and [PlatformIO Core](https://docs.platformio.org/en/latest/core/userguide/cmd_run.html) for builds |
| Firmware updates | USB only for now |
| Target | ESP8266 NodeMCU v3 at 160 MHz with 4 MiB of flash, including 2 MiB for LittleFS |
| Framework | [Arduino Core for ESP8266](https://github.com/esp8266/Arduino) 3.1.2 with PlatformIO espressif8266 4.2.1 |
| Wi-Fi | `ESP8266WiFi` with WPS and DHCP, [WiFiManager](https://github.com/tzapu/WiFiManager) 2.0.17 for setup and `ESP8266mDNS` for `radio.local` |
| Audio stream | MP3 via [ESP8266Audio](https://github.com/earlephilhower/ESP8266Audio) 2.4.3 over HTTP, with limited HTTPS support |
| Audio output | `AudioOutputI2S` for the external PCM5102A DAC |
| OLED | SSD1315 over I²C using U8g2 2.36.18 and `Wire` at 200 kHz, address 0x3C or 0x3D |
| Station list | Up to 50 station names and stream URLs stored in [LittleFS](https://arduino-esp8266.readthedocs.io/en/latest/filesystem.html) |
| Web interface | `WiFiServer` for station management and `ESP8266WebServer` for the Wi-Fi setup portal |

## Build and upload over USB

Run these commands from the project root using PlatformIO Core 6.2.0.

```sh
cd Firmware
pio run -e nodemcuv2
```

On the development PC, the executable is at `~/.platformio/penv/bin/pio`.
PlatformIO downloads the packages listed in [platformio.ini](platformio.ini).
You do not need the Arduino IDE. The build produces
`.pio/build/nodemcuv2/firmware.bin` with the web interface embedded.
No separate filesystem upload is required.

Connect the NodeMCU over USB and run `pio run -e nodemcuv2 -t upload` from
the `Firmware` directory. Run `pio device monitor` to read diagnostics at
115200 baud. The firmware uses only TX for serial output, leaving RX for I²S.

## Set up Wi-Fi

- **WPS** — Hold Play/Pause while powering on the radio. When the OLED
  prompts you, press the Connect/WPS button on your FRITZ!Box. If WPS fails
  or times out, the radio retries the saved network. If there are no saved
  credentials, it opens the smartphone setup portal.
- **Smartphone** — Hold Prev and Next while powering on the radio. This mode
  also starts automatically on first boot if you press no buttons. Connect
  your phone to `Radio-Setup` using the random password shown on the OLED.
  If the portal does not open automatically, browse to `http://192.168.4.1`.
  Select your home network and enter its Wi-Fi password.

Once connected, the OLED briefly shows `radio.local` and the current IP
address. On your home network, open [radio.local](http://radio.local/) or
the displayed IP address. No login is required. If the router goes offline,
the radio keeps the saved credentials and retries the connection without
opening the setup portal.

## Manage stations and language

Choose **Deutsch** or **English** in the web interface to change the language
of both the web interface and the OLED. German is the default. The change
takes effect immediately and persists across restarts.

The station list starts empty. Use the web interface to add, edit, reorder
or delete up to 50 stations. Select **Save** (**Speichern** in German) to
apply your changes. The radio saves your station selection three seconds
after the last change. On startup, it plays the last selected station or
the first station if the previous one is no longer in the list.

Each station name can use up to 64 bytes and its stream URL up to 384 bytes.
Use a direct link to a live MP3 stream. The firmware does not support
playlists, HLS or AAC. A 128 kbit/s HTTP stream is a good starting point
for the first playback test.

HTTPS requires an NTP-synchronized clock, enough free heap and a certificate
chain trusted by ISRG Root X1. The server must work with a 2 KiB
[BearSSL receive buffer](https://arduino-esp8266.readthedocs.io/en/latest/esp8266wifi/bearssl-client-secure-class.html).
The radio closes the connection if certificate verification fails.

## Buttons and display

| Button | Pin | Action |
|---|---|---|
| Prev | D5 (GPIO14) | Select the previous station |
| Next | D6 (GPIO12) | Select the next station |
| Play/Pause | D7 (GPIO13) | Mute or unmute audio while the live stream continues |

Station selection wraps around in both directions. Each button connects
its input to GND when pressed. The firmware uses `INPUT_PULLUP`, samples
the inputs every 10 ms and accepts a change after 30 ms of stable input.
Each press triggers one action. Release the startup buttons before using
the playback controls.

The OLED shows the station number, station name and playback status.
It also shows the artist and track title when the stream provides them.
See the [schematic](../Schematics/InternetRadio.pdf) for the full pinout.

## Project structure

| File | Purpose |
|---|---|
| [main.cpp](src/main.cpp) | Startup sequence, scheduler and diagnostics |
| [network.cpp](src/network.cpp) | WPS, smartphone setup portal, DHCP, mDNS and clock synchronization |
| [audio.cpp](src/audio.cpp), [stream.h](src/stream.h), [root.h](src/root.h) | HTTP, TLS, ICY metadata, MP3 ring buffer, decoder and I²S |
| [buttons.cpp](src/buttons.cpp), [display.cpp](src/display.cpp) | Buttons and OLED with four lines of 21 characters each |
| [stations.cpp](src/stations.cpp) | Station list, current selection and language in LittleFS |
| [webserver.cpp](src/webserver.cpp), [index.html](web/index.html) | HTTP requests and browser interface |
| [embed.py](embed.py) | Compress the web interface, split decoder data between DRAM and IRAM, and check available IRAM |

## Cooperative scheduler

`main.cpp` calls `audioLoop()` before each of the following tasks in order.
The time budgets are targets to verify during playback. The cooperative
scheduler cannot interrupt a running task. DNS lookups, TCP and TLS
connection setup, and flash access can temporarily delay the controls.

| Task | Target per call | Work |
|---|---:|---|
| `buttonsLoop()` | 0.1 ms | Sample and debounce the buttons every 10 ms |
| `displayLoop()` | 2 ms | Send 16 data bytes per call when the display changes |
| `webserverLoop()` | 2 ms | Read up to 192 bytes or send up to 384 bytes |
| `wifiLoop()` | 0.1 ms | Service mDNS and check the connection once per second |
| `stationsLoop()` | 2 ms | Save the selection three seconds after the last station change |

Each network read takes up to 384 available bytes. The firmware strips HTTP
chunk framing and ICY metadata before placing the audio in the MP3 ring
buffer. The decoder reads only from this buffer and waits for at least
1,536 bytes before decoding a new frame. If the buffer runs low, the radio
refills it before resuming playback. If the stream disconnects, the radio
retries after five seconds.

## Memory and diagnostics

The firmware reuses the MP3 ring buffer when switching stations on the same
protocol. For a 128 kbit/s MP3 stream with 44.1 kHz, 16-bit stereo output,
the theoretical playback times for full buffers are as follows.

| Buffer | Size | Playback time |
|---|---:|---:|
| MP3 over HTTP | 8 KiB | 512 ms |
| MP3 over HTTPS | 3 KiB | 192 ms |
| Decoded PCM | 2 KiB | 11.6 ms |

The MP3 buffer covers network delays while the decoder keeps running.
When the CPU is busy elsewhere, only the decoded PCM can sustain playback.

Three arrays of 32-bit values used by libmad occupy spare
[IRAM](https://arduino-esp8266.readthedocs.io/en/latest/mmu.html).
During the build, `embed.py` generates a private version of `frame.h` and
leaves the installed package unchanged. After linking, the build checks
that at least 18,432 bytes of IRAM remain available for the decoder.
Enabling [WPS in Arduino Core 3.1.2](https://github.com/esp8266/Arduino/blob/3.1.2/libraries/ESP8266WiFi/src/ESP8266WiFiSTA-WPS.cpp#L38-L43)
also costs about 4 KiB of RAM.

PlatformIO's static RAM figure excludes memory allocated at runtime for
the decoder, audio buffers, Wi-Fi and TLS. The firmware sends a diagnostic
line over TX every five seconds.

| Field | Meaning |
|---|---|
| `heap` | Current free heap in bytes |
| `gap` | Longest interval between audio calls during playback in µs |
| `ring` | Lowest observed MP3 buffer level in bytes |
| `empty` | Number of playback interruptions for rebuffering |
| `taskN` | Maximum runtime in µs and number of budget overruns since startup |

The output cycles through audio (0), buttons (1), OLED (2), web server (3),
Wi-Fi (4) and storage (5). Audio has no separate time budget.

## Build and simulation results

The PlatformIO build with WPS used 41,004 of 81,920 bytes of static RAM
and 669,243 of 1,044,464 bytes of program space. The decoder uses 18,432
of the 19,632 bytes of spare IRAM.

The PC tests simulated Wi-Fi, storage, GPIO and I²S.

- The browser tests covered station editing, reordering, deletion, language
  changes and reloading the saved list. The server accepted 50 stations
  and rejected a 51st entry and invalid data.
- The controls tests covered debouncing, startup button combinations,
  muting, station wraparound and restoring the language and station.
- The libmad decoder processed a generated 128 kbit/s, 44.1 kHz stereo MP3
  stream with HTTP chunking and ICY metadata. During a 100 ms network pause,
  the buffer held at least 6,938 bytes. After an 820 ms pause, playback
  resumed after one refill. The radio retried a lost connection after
  five seconds.

## Hardware tests

- [ ] **Wi-Fi** — Test both setup methods, a WPS timeout and a restart with
  saved credentials. Restart the router and verify that the radio reconnects.
  Check that `radio.local` resolves to the DHCP address shown on the OLED.
- [ ] **Controls** — Edit the station list, cycle through both ends, mute
  and unmute playback, and switch languages in the browser. Check the OLED
  and web interface. Restart the radio and verify that the language, station
  list and last selection persist.
- [ ] **Playback** — Play an MP3 station for ten minutes while using the web
  interface and updating the display. Watch for audio dropouts, restarts,
  buffer underruns and a steady decline in free heap.
