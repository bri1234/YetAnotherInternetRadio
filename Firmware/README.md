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

| Component | Implementation |
|---|---|
| Development environment | VS Code with PlatformIO and [PlatformIO Core](https://docs.platformio.org/en/latest/core/userguide/cmd_run.html) for builds |
| Firmware updates | USB only for now |
| Target | ESP8266 NodeMCU v3 at 160 MHz with 4 MiB of flash, including 2 MiB for LittleFS |
| Framework | [Arduino Core for ESP8266](https://github.com/esp8266/Arduino) 3.1.2 with PlatformIO espressif8266 4.2.1 |
| Wi-Fi | `ESP8266WiFi` with DHCP, [WiFiManager](https://github.com/tzapu/WiFiManager) 2.0.17 for setup and `ESP8266mDNS` for `radio.local` |
| Audio stream | MP3 via [ESP8266Audio](https://github.com/earlephilhower/ESP8266Audio) 2.4.3 over HTTP using the lwIP2 TCP Raw API |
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
The build compiles [lwIP 2.1.3](vendor/lwip2/README.md) locally with the
[radio memory settings](lwip/lwipopts.h) and [fixed pools](lwip/lwippools.h).
You do not need the Arduino IDE. The build produces
`.pio/build/nodemcuv2/firmware.bin` with the web interface embedded.
No separate filesystem upload is required.

Connect the NodeMCU over USB and run `pio run -e nodemcuv2 -t upload` from
the `Firmware` directory. Run `pio device monitor` to read diagnostics at
115200 baud. The firmware uses only TX for serial output, leaving RX for I²S.

## Test the audio output

Start with the amplifier volume low. Open `http://radio.local/` and choose
**Test left** or **Test right** under **Audio test**. The radio plays 500 Hz,
1 kHz and 2 kHz on the selected channel at −20 dBFS. Each tone lasts 600 ms.
The other channel stays silent. The test plays even when the station is muted.
After 2.6 seconds, or when you press **Play/Pause** to end the test early,
the radio reconnects to the selected station with its previous mute setting.

For a continuous tone without Wi-Fi, hold **Next (D6)** alone during power-up
or reset and release it when the OLED shows **I2S Test**. The radio sends a
continuous 1 kHz sine wave at −20 dBFS to both channels at 48 kHz. Press
**Play/Pause** to mute or unmute it. Reset with all buttons released to
return to radio playback.

Both tests feed the radio's I²S output directly. If the tone sounds distorted, check the
[DAC wiring and solder bridges](../README.md#wiring) and the amplifier input.

**Test MP3** plays a local 1 kHz stereo tone for eight seconds through the
same libmad decoder and I²S path as a station. It reads a repeating 48 kHz,
128 kbit/s MP3 frame from flash with no network stream. Playback resumes
with the previous mute setting. Check `http://radio.local/diagnose` for the
last test’s frame count, errors, empty DMA interrupts and DMA size (`test_*`).

## Compare stream reception and playback

Open **Stream tests** in the radio's web interface. Keep the station and
radio position unchanged between trials. Each button reconnects to the
selected station and measures 30 seconds from the successful response.
Play/Pause cancels a trial. Playback returns to normal after the test with
the previous mute setting. A stream failure ends the trial and the radio
uses its usual retry delay.

| Button | Measurement |
|---|---|
| Receive only | Silent. Drain the MP3 ring and check MPEG-1 Layer III frame boundaries without decoding or starting I²S. |
| 8 KiB | Playback with an 8 KiB I²S buffer |
| 4 KiB | Playback with a 4 KiB I²S buffer |
| 8 KiB + Wi-Fi | Playback with an 8 KiB I²S buffer and one extra SDK yield after each audio pump |

Both I²S sizes are fixed for the trials. The MP3 input buffer stays at
8 KiB for HTTP. Compare the rate after the first five
seconds (`steady_Bps`) to reduce the effect of an initial burst. A 128 kbit/s
station needs about 16,000 B/s. Heap, largest block and RSSI minima are
sampled every 250 ms. Loop and audio percentages estimate wall time spent
in the main loop and its audio pump. Both exclude the extra explicit yields
but include blocking and interrupt time. Empty DMA blocks include startup.

The latest result per button remains in RAM until reset. GET `/stream-tests`
returns one line per tested mode in button order. States 1 through 5 mean
connecting, running, complete, cancelled and failed. POST `/stream-test/1`
through `/stream-test/4` with the `X-Radio: 1` header starts a test.
Only one test can run at a time.

## Initialize and recover station storage

During normal startup the radio tries to mount LittleFS up to three times,
waiting 500 ms between attempts. A blank board initializes automatically.
**If all three attempts fail, the radio formats LittleFS without prompting,
even if it contains data.** This erases the station list, its local backup,
the language and station selection. A transient fault can also trigger
this behavior. The OLED shows initialization during formatting. If formatting
or the subsequent mount fails, the radio reports a storage error.

The radio checks the length and checksum of each uploaded list by reading
back the temporary file in small steps. It keeps the previous valid list
as `/stations.bak`. If the primary file is missing or malformed, the radio
uses the backup directly. Choose Save in the browser to restore it. If both
copies are unreadable but LittleFS mounts, add stations and save a new list.
A deliberately empty list is valid. The upload checksum only covers the
write and readback. Startup checks the file structure and individual rows.

## Back up and import stations

Choose **Export** (**Exportieren**) to download the current editor contents,
including unsaved changes, as `stations.tsv`. Keep this copy on your computer
or phone. Choose **Import** (**Importieren**) to replace the editor contents
from a file. The editor asks before discarding unsaved changes. Review the
list and select **Save** (**Speichern**) to write it to the radio.

Use UTF-8 with one station per line, name and HTTP(S) URL separated by a
single tab, no heading. The importer accepts LF or CRLF and an optional
UTF-8 BOM. It checks all 1 to 50 entries before replacing the list.

## Set up Wi-Fi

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

**TODO — HTTPS playback.** Saved HTTPS URLs remain valid station entries.
Selecting one or following an HTTP redirect to HTTPS stops playback with
`https_todo`. Select an HTTP station to resume. The radio never converts an
HTTPS URL to HTTP.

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
The upper right shows Wi-Fi strength once per second. W0 means disconnected,
invalid RSSI or at most −95 dBm. W1 covers −94 through −86 dBm, then
each 5 dB raises the level until W9 at −50 dBm or stronger.
This diagnostic build omits the ICY metadata request. Artist and title
appear only if the station still sends metadata with a declared interval.
See the [schematic](../Schematics/InternetRadio.pdf) for the full pinout.

## Project structure

| File | Purpose |
|---|---|
| [main.cpp](src/main.cpp) | Startup sequence, scheduler and diagnostics |
| [network.cpp](src/network.cpp) | Smartphone setup portal, DHCP, mDNS and clock synchronization |
| [audio.cpp](src/audio.cpp), [stream.h](src/stream.h), [stream_tcp.h](src/stream_tcp.h) | Raw TCP, HTTP, ICY metadata, MP3 ring buffer, decoder and I²S |
| [buttons.cpp](src/buttons.cpp), [display.cpp](src/display.cpp) | Buttons and OLED with four lines of 21 characters each |
| [stations.cpp](src/stations.cpp) | Station list, current selection and language in LittleFS |
| [webserver.cpp](src/webserver.cpp), [index.html](web/index.html) | HTTP requests and browser interface |
| [embed.py](embed.py) | Compress the web interface, exclude the duplicate decoder and check available IRAM |

## Cooperative scheduler

`main.cpp` calls `audioLoop()` before each of the following tasks in order.
The time budgets are targets to verify during playback. The cooperative
scheduler cannot interrupt a running task. DNS lookups and flash access can temporarily delay the controls.

| Task | Target per call | Work |
|---|---:|---|
| `buttonsLoop()` | 0.1 ms | Sample and debounce the buttons every 10 ms |
| `displayLoop()` | 2 ms | Send 16 data bytes per call when the display changes |
| `webserverLoop()` | 2 ms | Read up to 192 bytes or send up to 384 bytes |
| `wifiLoop()` | 0.1 ms | Service mDNS and check the connection once per second |
| `stationsLoop()` | 2 ms | Save the selection three seconds after the last station change |

The lwIP higher bandwidth profile uses a TCP MSS of 1460 bytes. Plain
audio reads go directly into contiguous free ring space, up to 1460 bytes
per pass. Headers, HTTP chunks and ICY metadata use the 384-byte parser. The decoder reads only from this buffer and waits for at least
1,536 bytes before decoding a new frame. If the buffer runs low, the radio
refills it before resuming playback. After a stream failure the retry delays are 5, 10, 20, 40 and then
60 seconds. A decoded frame or manual station selection resets the delay.
A 300 ms pause after selection lets you skip across stations.

The HTTP response header has a 10 s deadline and a 16 KiB limit. The first
frame must decode within 15 s after the headers. Further frames have a 10 s
deadline even during refills. Socket inactivity has a separate 9 s limit.
DNS and TCP setup run in separate passes. The TCP handshake runs
asynchronously with a 2.5 s deadline. The receive callback queues lwIP
buffers without copying. Reads release the consumed bytes and return
receive window credit through `tcp_recved()`. The web editor continues
to use the Arduino server and client classes. The web editor limits request
headers to 4 KiB and 3 s, with 15 s for the entire exchange.

## Memory and diagnostics

The firmware reuses the MP3 ring buffer when switching HTTP stations. For a 128 kbit/s MP3 stream with 44.1 kHz, 16-bit stereo output,
the theoretical playback times for full buffers are as follows.

| Buffer | Size | Playback time |
|---|---:|---:|
| MP3 over HTTP | 8 KiB | 512 ms |
| Decoded PCM | 8 KiB | 46.4 ms |

The project compiles [the I²S driver](src/radio_i2s.cpp) directly from source.
It is based on the ESP8266 Arduino Core 3.1.2 driver. This TX-only driver reserves 16 DMA blocks of 128 stereo pairs each
plus the channel state and descriptors in static DRAM. It clears and reuses
them at each start. The small-DMA diagnostic uses 64 pairs per descriptor
while retaining the full allocation. `dma_bytes` reports active capacity.
Compare changes in `dma_empty` during steady playback because
startup and stream refills also count. The cumulative counters include
local MP3 tests. The one-second timing windows show average frame decode
time in microseconds (`avg_decode_us`) and percentages of elapsed time in
libmad frame decoding, the audio pump and the main loop (`decode_pct`,
`pump_pct`, `loop_pct`). These nested measurements include interrupt time
and blocking calls. They estimate load and should not be added together.

The web endpoint `/diagnose` reports maximum durations for the Wi-Fi task,
socket polling and reads, OLED and web service in microseconds. It also
shows observed Wi-Fi drops and the last retry reason, retained after recovery.
For MPEG-1 Layer III, `pre_checked` counts predicted next frame boundaries
before decoding. `pre_bad` counts missing or incompatible headers there and
`pre_last` is the latest suspect byte offset. `ring_changes` counts changes
to four bytes read twice at the same ring position across decoder calls.
These checks reset on a new stream and cannot detect every missing frame.

The MP3 buffer covers network delays while the decoder keeps running.
When the CPU is busy elsewhere, only the decoded PCM can sustain playback.

Three arrays of 32-bit values used by libmad occupy spare
[IRAM](https://arduino-esp8266.readthedocs.io/en/latest/mmu.html).
PlatformIO compiles the [local libmad sources](src/libmad) from ESP8266Audio
2.4.3. The public header uses [frame.h](src/libmad/frame.h) for the same
pointer layout as the C decoder. The radio attaches all three arrays before
initialization. `embed.py` skips the dependency's duplicate libmad C files
and checks after linking
that at least 18,432 bytes of IRAM remain available for the decoder.

The MP3 decoder, HTTP transport state and 8 KiB MP3 ring storage are static.
The local MP3 diagnostic uses the first 3 KiB of the same ring storage.
PlatformIO's static RAM figure includes the ring and DMA storage.
The network and portal libraries also allocate RAM at runtime. The firmware sends a diagnostic
line over TX every five seconds.

| Field | Meaning |
|---|---|
| `heap` | Current free heap in bytes |
| `gap` | Longest interval between audio calls during playback in µs |
| `ring` | Lowest observed MP3 buffer level in bytes |
| `empty` | Number of playback interruptions for rebuffering |
| `taskN` | Maximum runtime in µs and number of budget overruns since startup |
| `block`, `frag` | Largest free block in bytes and heap fragmentation in percent |
| `minHeap`, `minBlock`, `minStack` | Lowest sampled free heap, largest block and free continuation stack in bytes |
| `up`, `wifiDrops`, `retries` | Uptime in seconds, observed IP losses and scheduled stream retries |
| `errors`, `last` | Decoder failures plus sync skips, and last stream failure reason |
| `dns`, `connect` | Most recent DNS and connection durations in ms |

Boot logs include the reset reason. Memory sampling runs every five
seconds alongside the timing reports. The output cycles through audio (0), buttons (1), OLED (2), web server (3),
Wi-Fi (4) and storage (5), followed by memory and connection statistics. Audio has no separate time budget.

## Build and simulation results

An earlier build before the Raw API and static DMA changes used 49,380 of 81,920 bytes of static RAM
and 653,615 of 1,044,464 bytes of program space. The decoder uses 18,432
of the 19,600 bytes of spare IRAM.

Run `./test/run.sh` from `Firmware` on Linux with g++ and the address and
undefined behavior sanitizers. The tests compile the actual button, station, web
and audio modules. In-memory files, sockets, a simulated clock, synthetic
decoder output and simulated I²S exercise recovery logic. The tests cover
failed mounts, backup fallback, interrupted replacement, corrupt readback,
maximum list size, slow requests, redirects, TCP timeouts, timer rollover
and invalid streams. They cannot validate flash hardware, real Wi-Fi, decoder
performance or DMA timing.

Run `python3 test/browser.py` with Python Playwright and its Chromium browser
installed to check TSV export, invalid imports, confirmation and saving.

Earlier PC simulations reported the following results for the original firmware.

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

- [ ] **Recovery** — Use a spare board or backed-up flash for power-loss tests.
  Interrupt list updates, boot with a damaged primary list and verify the
  backup and web editor. Check that successful mounts preserve storage.
  On blank flash verify automatic setup. After three mount failures expect
  a single format attempt per boot. Restore the list from an exported TSV.
- [ ] **Endurance** — Run HTTP for 72 hours.
  Switch stations repeatedly while logging resets,
  minimum heap, largest free block, stack reserve and audio dropouts.
- [ ] **Stream faults** — Try DNS failure, stalled headers and invalid audio.
  Check retry timing, button responsiveness and recovery after service resumes.

- [ ] **Wi-Fi** — Test first boot, forced portal setup and a restart with
  saved credentials. Restart the router and verify that the radio reconnects.
  Check that `radio.local` resolves to the DHCP address shown on the OLED.
- [ ] **Controls** — Edit the station list, cycle through both ends, mute
  and unmute playback, and switch languages in the browser. Check the OLED
  and web interface. Restart the radio and verify that the language, station
  list and last selection persist.
- [ ] **Playback** — Play an MP3 station for ten minutes while using the web
  interface and updating the display. Watch for audio dropouts, restarts,
  buffer underruns and a steady decline in free heap.
