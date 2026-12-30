# Internet radio firmware

The firmware follows the KISS principle. The radio plays a live stream from
a single station list that you manage in a browser. Four buttons control
station selection and volume.

The firmware builds successfully and has passed the PC simulations.
See [hardware tests](#hardware-tests) for the full verification checklist.

## Language and tools

We use **C++ with the Arduino Core for ESP8266** to access the Wi-Fi, audio
decoding and I²S libraries directly. We keep the code mostly procedural,
avoid complex class hierarchies and write short comments in English.

| Component | Implementation |
|---|---|
| Development environment | VS Code with PlatformIO and [PlatformIO Core](https://docs.platformio.org/en/latest/core/userguide/cmd_run.html) for builds |
| Firmware updates | USB only for now |
| Target | ESP8266 NodeMCU v3 at 160 MHz with 4 MiB of 80 MHz DIO flash, including 56 KiB for station data |
| Framework | [Arduino Core for ESP8266](https://github.com/esp8266/Arduino) 3.1.2 with PlatformIO espressif8266 4.2.1 |
| Wi-Fi | `ESP8266WiFi` with DHCP, a built-in setup portal and lwIP mDNS for `radio.local` |
| Audio stream | MP3 via [ESP8266Audio](https://github.com/earlephilhower/ESP8266Audio) 2.4.3 over HTTP using the lwIP2 TCP Raw API |
| Audio output | `AudioOutputI2S` for the external PCM5102A DAC |
| OLED | SSD1315 over software I²C on D1 (SCL) and D2 (SDA), address 0x3C or 0x3D |
| Station list | Up to 50 station names and stream URLs in two CRC-protected flash slots |
| Web interface | One lwIP raw TCP server for station management and Wi-Fi setup, with both pages stored as gzip in flash |

## Playback

The firmware uses saved Wi-Fi credentials,
plays the stored station and loads the saved button assignments.
The selected station is saved after three seconds. The lwIP mDNS responder
resolves `radio.local` over IPv4 and advertises the HTTP service. The firmware
includes the web interface, first-time Wi-Fi setup and automatic time
synchronization. Once Wi-Fi has an IP address, the SNTP client requests UTC
from `pool.ntp.org` or `time.cloudflare.com` without blocking playback.
The `unix_s` field in `/diagnose` reports Unix time in seconds and stays
at zero until the first synchronization.

The OLED works during setup and playback. The temporary
`RADIO_TEST_URL` playback test ignores button presses and leaves preferences alone.
See [Speicherplanung.md](Speicherplanung.md) for measurements and test details.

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

## Verify flash timing on a particular module

The default is DIO at 80 MHz. Use `board_build.f_flash = 40000000L` in
[platformio.ini](platformio.ini) for the 40 MHz reference or fallback.
Rebuild to update both image headers and the embedded CRC. A USB reset
does not exercise the power supply ramp of a cold start.

For the optional read stress test add `-DRADIO_FLASH_TEST` to `build_flags`
in the project configuration. Upload the image, start a raw serial capture at
115200 baud and reset the board. Save a separate log for each boot.
The [test](test/flash_check.h) checks the mapped firmware at boot and
continues in 256-byte chunks during playback. It reports the flash clock
register, clock multiplexer and cumulative CRC failures. The station area
is outside this CRC. Keep the corresponding BIN for each capture.

```sh
python test/check_flash.py .pio/build/nodemcuv2/firmware.bin boot1.log boot2.log
python test/check_flash.py .pio/build/nodemcuv2/firmware.bin endurance.log --min-seconds 86400
```

The second command requires at least 24 hours of uptime in the playback
reports. Capture a few extra seconds for the final report. The checker
also reports stream interruptions, which can have unrelated network causes.
Remove the test flag and rebuild for everyday listening. The normal image
does not run background CRC sweeps.

## Equalizer

Open **Equalizer** at [radio.local](http://radio.local/) to enable the three
sliders. Changes take effect during playback and are saved after three
seconds of inactivity. Switching off preserves the levels. **Reset** sets
all three to 0 dB. The default is off.

Each channel uses the same fixed-point gains before libmad synthesis.
Bass covers subband 0, midrange 1–5 and treble 6–31. The boundaries are
approximately 689 Hz and 4.13 kHz at 44.1 kHz, or 750 Hz and 4.5 kHz at
48 kHz. Bass therefore also affects voices. Older settings beyond ±6 dB are clipped to the nearest limit on load. Each slider spans ±6 dB in
1 dB steps. The largest positive setting is subtracted from all three
levels to reserve headroom. For example, +6/0/0 becomes 0/−6/−6 dB.
The filter skips unity gains and bypasses processing when disabled or flat
at 0 dB. The local MP3 test uses the equalizer. Direct channel tones bypass it.

## Test the audio output

Start with the amplifier volume low. Open `http://radio.local/` and choose
**Test left** or **Test right** under **Audio test**. The radio plays 500 Hz,
1 kHz and 2 kHz on the selected channel at −20 dBFS before volume scaling. Each tone lasts 600 ms.
The other channel stays silent. The test plays even when the station is muted.
After 2.6 seconds, or when you press either volume button to end the test early,
the radio reconnects to the selected station with its previous mute setting.

Both channel tests feed the radio's I²S output directly. If the tone sounds distorted, check the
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
Either volume button cancels a trial. Playback returns to normal after the test with
the previous mute setting. A stream failure ends the trial and the radio
uses its usual retry delay.

| Button | Measurement |
|---|---|
| Receive only | Silent. Drain the MP3 ring and check MPEG-1 Layer III frame boundaries without decoding or starting I²S. |
| 6 KiB | Playback with a 6 KiB I²S buffer |
| 4 KiB | Playback with a 4 KiB I²S buffer |
| 6 KiB + Wi-Fi | Playback with a 6 KiB I²S buffer and one extra SDK yield after each audio pump |

Both I²S sizes are fixed for the trials. The MP3 input buffer stays at
16 KiB for HTTP. Compare the rate after the first five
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

The 4 MiB NodeMCU build reserves the range 0x210000–0x21DFFF inside the
former filesystem partition. Do not upload a filesystem image. There is
no filesystem mount or format operation. A blank chip starts with no stations.

Two 24 KiB slots at 0x210000 and 0x216000 hold the TSV data. The editor
writes the inactive slot, verifies its contents in chunks and writes the
16-byte header last. This header contains the YAR1 signature, generation,
length and CRC32 over the first three fields and the TSV. Startup checks
the newest list first and falls back to the other slot on failure. An
empty list is valid. Two 4 KiB sectors at 0x21C000 and 0x21D000 hold
16-byte preference records with a generation, URL hash, settings and CRC32.
Bit 0 of settings stores the language. Bits 1–8 store two bits per button
in D3, D5, D6, D7 order. Zero in these eight bits selects the firmware defaults.
Bit 9 enables the equalizer. Bits 10–24 hold three signed five-bit levels
in bass, midrange and treble order. Bit 25 enables ICY titles for all stations.
Unset bits in older records leave the respective features off.
The previous sector stays intact while the next one is erased.

Before upgrading from LittleFS, export the list and import it in the web interface
after flashing. Alternatively, use [migrate_stations.py](migrate_stations.py)
on the computer with the previous 4m2m layout and a blank destination range.
Keep the partition dump private. It can include stream URLs with credentials.
The following example uses esptool.py 3 and COM3.

```sh
python -m pip install littlefs-python
esptool.py --chip esp8266 --port COM3 read_flash 0x200000 0x1fa000 old.bin
python migrate_stations.py old.bin stations.bin
esptool.py --chip esp8266 --port COM3 write_flash 0x0 .pio/build/nodemcuv2/firmware.bin 0x210000 stations.bin
```

Only write the station image once during migration. Subsequent uploads
use the program alone. Older firmware can overwrite raw station data.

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

Hold D5 + D6 during power-up, or start with no saved network.
Connect to `Radio-Setup` using the random password shown on the OLED or
printed on serial TX at 115200 baud. Open [192.168.4.1](http://192.168.4.1/)
if the portal does not open automatically. Choose one of up to seven
nearby networks or type the SSID, then enter the Wi-Fi password.

The radio saves the new settings only after obtaining an IP address.
With an existing configuration, the portal closes after five minutes
without success and the radio retries the original network. The setup
routes are available only on the temporary access point.

On your home network, open [radio.local](http://radio.local/) or use the
IP address printed over serial. The OLED shows the address for 4.5 seconds after connecting. No login is required. If the router goes offline,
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

| Button | Default pin | Action |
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

Station selection wraps around in both directions. Each button connects
its input to GND when pressed. The firmware uses `INPUT_PULLUP`, samples
the inputs every 10 ms and accepts a change after 30 ms of stable input.
Release D3 at power-on and reset. GPIO0 low selects the serial bootloader.
Release all startup buttons before using the playback controls.

A tap changes volume by 1 dB on release. Holding either volume button
starts repeating after 450 ms, then every 120 ms. Levels 1–60 span −59 to
0 dB. Level 0 silences all audio. The OLED shows the digital gain during
live playback. A single volume adjustment clears live mute. Station changes
retain volume and each reboot starts at −30 dB.

The [SSD1315 driver](src/ssd1315.cpp) probes both addresses at startup.
The serial log reports the detected address or 0x00 if no panel responds.
The display holds the pixel data. The ESP reserves 84 bytes for text and clock groups and
eight bytes of change flags. Each 7 × 16 cell uses a native 6 × 14
[flash glyph](src/oled_font.h) with one column of spacing and a blank
scanline above and below. Printable ASCII, German umlauts and ß
are supported. Other characters appear as question marks.

The first line shows up to 18 characters of the station name. Line two shows
the volume or mute state on the left and Wi-Fi strength on the right.
With track information disabled, a large clock spans the bottom two lines
during playback. The [clock font](src/clock_font.h) contains twelve native
18 × 32 bitmaps in 864 bytes of flash. The driver reads one 18-byte page at
a time into the existing transfer buffer. Enabling track information moves the clock to the center of line two.
The clock shows `--:--` until the first SNTP reply and
then uses 24-hour Berlin time with automatic daylight saving adjustments.
Connection, error and test messages appear on line three. The initial address
screen and Wi-Fi setup have their own layouts.

Wi-Fi strength updates once per second. W0 means disconnected,
invalid RSSI or at most −95 dBm. W1 covers −94 through −86 dBm, then
each 5 dB raises the level until W9 at −50 dBm or stronger.

In **Display**, enable **Show artist and track title** to request ICY metadata
on all stations. The setting defaults to off. Changing it saves the preference
and reconnects the current stream, briefly interrupting playback. During an
audio test the change takes effect when the station reconnects. The display
splits `StreamTitle` at the first ` - ` and shows up to 18 characters per line.
Unsplit titles use the third line. Without a title, both lower lines stay blank.
Metadata arrives ahead of buffered audio and can appear slightly early.
See the [schematic](../Schematics/InternetRadio.pdf) for the full pinout.

## Project structure

| File | Purpose |
|---|---|
| [main.cpp](src/main.cpp) | Startup sequence, scheduler and diagnostics |
| [network.cpp](src/network.cpp), [setup_portal.cpp](src/setup_portal.cpp) | Smartphone setup portal, DHCP, mDNS and clock synchronization |
| [audio.cpp](src/audio.cpp), [stream.h](src/stream.h), [stream_tcp.h](src/stream_tcp.h) | Raw TCP, HTTP, ICY metadata, MP3 ring buffer, decoder and I²S |
| [buttons.cpp](src/buttons.cpp), [display.cpp](src/display.cpp) | Buttons and OLED with four lines of 18 characters each |
| [stations.cpp](src/stations.cpp) | Flash slots for stations and a journal for station selection, language and buttons |
| [webserver.cpp](src/webserver.cpp), [index.html](web/index.html) | HTTP requests and browser interface |
| [embed.py](embed.py) | Compress the web interface, exclude the duplicate decoder and check available IRAM |

## Cooperative scheduler

Each iteration samples the buttons, checks Wi-Fi, runs the audio pump,
services HTTP, checks pending station saves and updates the display.
The time budgets are targets to verify during playback. The cooperative
scheduler cannot interrupt a running task. Flash access can temporarily delay the controls.

| Task | Target per call | Work |
|---|---:|---|
| `buttonsLoop()` | 0.1 ms | Sample and debounce the buttons every 10 ms |
| `displayLoop()` | 2 ms | Send up to 21 pixel bytes per call when text changes |
| `webserverLoop()` | 2 ms | Read up to 192 bytes or send up to 384 bytes |
| `wifiLoop()` | 0.1 ms | Service mDNS and check the connection once per second |
| `stationsLoop()` | 2 ms | Save the selection three seconds after the last station change |

The lwIP higher bandwidth profile uses a TCP MSS of 1460 bytes. Plain
audio reads go directly into contiguous free ring space, up to 1460 bytes
per pass. Direct reads stop at each ICY length byte. The 384-byte parser
handles HTTP headers, chunked transfers and ICY metadata, including unsolicited
metadata when the display option is off. The decoder normally looks ahead
1,536 bytes. Under pressure it accepts a complete MPEG-1 Layer III frame
with eight bytes of lookahead for libmad. If the buffer runs low, the radio
refills it before resuming playback. After a stream failure the retry delays are 5, 10, 20, 40 and then
60 seconds. A decoded frame or manual station selection resets the delay.
A 300 ms pause after selection lets you skip across stations.

The HTTP response header has a 10 s deadline and a 16 KiB limit. The first
frame must decode within 15 s after the headers. Further frames have a 10 s
deadline even during refills. Socket inactivity has a separate 9 s limit.
DNS resolution and the TCP handshake run asynchronously with separate
2.5 s deadlines. The radio calls lwIP directly and ignores late replies
from previous DNS requests. The receive callback copies payload into a
4,380-byte FIFO and immediately releases the packet. Only reads from this
FIFO return window credit through `tcp_recved()`. Playback starts with a full
MP3 ring and up to 500 ms of additional waiting for two MSS in the FIFO.
The web editor also uses raw lwIP and limits request
headers to 4 KiB and 3 s, with 15 s for the entire exchange.

## Memory and diagnostics

The firmware reuses the MP3 ring buffer when switching HTTP stations. For a 128 kbit/s MP3 stream with 44.1 kHz, 16-bit stereo output,
the theoretical playback times for full buffers are as follows.

| Buffer | Size | Playback time |
|---|---:|---:|
| MP3 over HTTP | 16 KiB | 1,024 ms |
| TCP FIFO, before HTTP parsing | 4,380 bytes | up to 273.8 ms |
| Decoded PCM | 6 KiB | 34.8 ms |

[SampleClock](src/sample_clock.h) uses linear interpolation to match the
MP3 sample clock to the actual I²S divider rate. Without this correction
a 48 kHz stream would lose about 26 buffered bytes per second at the
48,076.9 Hz hardware clock. For each 32-sample synthesis block the audio
task scales and interpolates directly into the available DMA span. The low
16 bits carry the left channel. A full queue preserves the source index and
fractional phase until the next pass. Direct channel tests still use
`AudioOutputI2S::ConsumeSample()`.

The project compiles [the I²S driver](src/radio_i2s.cpp) directly from source.
It is based on the ESP8266 Arduino Core 3.1.2 driver. This TX-only driver reserves 16 DMA blocks of 96 stereo pairs each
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

PlatformIO builds the [local libmad sources](src/libmad) based on ESP8266Audio
2.4.3. The radio binds the subbands, overlap data, right spectrum and both
synthesis filters to spare [IRAM](https://arduino-esp8266.readthedocs.io/en/latest/mmu.html)
before initialization. The left spectrum temporarily occupies the last
right granule. Always process the left channel first to finish reading that
spectrum before writing the right subbands. The compressed data workspace
retains a 511-byte reservoir plus the 1,536-byte input window and eight guard
bytes. This build synthesizes at full sample rate and skips frame duration
calculation. `embed.py` excludes the dependency's duplicate decoder and
checks the required IRAM after linking (20,224 bytes).

The MP3 decoder, HTTP transport state and MP3 ring storage are static.
The local MP3 diagnostic uses the first 3 KiB of the same ring storage.
PlatformIO's static RAM figure includes the ring and DMA storage.
The Wi-Fi SDK can still allocate RAM at runtime. The firmware
reports audio, network and memory statistics over TX and keeps the timing
fields in `/diagnose`.

## Scheduler test build

Set `RADIO_SCHEDULER_TEST` to `1` in [playback_mode.h](src/playback_mode.h)
or add `-DRADIO_SCHEDULER_TEST=1` to `build_flags` in [platformio.ini](platformio.ini).
Build and upload as usual. The switch can be combined with the flash or TCP tests. It defaults to `0`.

The [scheduler test](test/scheduler_check.h) measures the interval between
audio calls and counts task budget overruns. Every five seconds it sends
one extra serial line at 115200 baud. For example, `task3=2480/2` means
the longest web server call took 2,480 µs and two calls exceeded 2 ms.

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

The output cycles through audio (0), buttons (1), OLED (2), web server (3),
Wi-Fi (4) and storage (5), followed by memory and connection statistics.
Inactive tasks are skipped. Audio has no separate time budget. Disable
the switch and rebuild for normal playback.

## Build and simulation results

The SSD1315 build uses 73,868 of 81,920 bytes of static RAM and 440,183 of
1,044,464 bytes of program space. The decoder uses 20,224 of the 21,168
bytes of spare IRAM.

Run `./test/run.sh` from `Firmware` on Linux with gcc, g++ and the address and
undefined behavior sanitizers. The tests compile the actual button, station, web, display
and audio modules. A simulated panel records character updates. Simulated NOR flash, sockets, a simulated clock, synthetic
decoder output and simulated I²S exercise recovery logic. The tests cover
flash I/O failures, journal rotation, backup fallback, interrupted replacement, corrupt readback,
maximum list size, slow requests, redirects, TCP timeouts, timer rollover
and invalid streams. The block output test checks packed stereo words across
partial DMA writes and divider errors in both directions. A separate C test
runs the real libmad decoder on four local MP3 frames, compares a PCM checksum
with the previous decoder, and checks invalid reservoir and frame lengths.
PC tests cannot validate flash hardware, real Wi-Fi or DMA timing.

On the 160 MHz NodeMCU, the eight-second local 48 kHz MP3 test gave the
following one-second timing samples before and after the changes. The active
EQ used −1, −2 and −3 dB to exercise every band. Each run completed 334 frames
with zero decoder errors and zero empty DMA interrupts.

| Setting | Audio pump before | Audio pump after | Main loop before | Main loop after |
|---|---:|---:|---:|---:|
| EQ off | 63% | 53–54% | 81% | 83% |
| EQ on | 70% | 55% | 85% | 83% |

These short measurements include the entire audio path. Frame decoding alone
took 15–16% before and 15% after the changes.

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
  backup and web editor. Check the retained preferences across a journal
  sector change. Restore the list from an exported TSV on a blank board.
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
