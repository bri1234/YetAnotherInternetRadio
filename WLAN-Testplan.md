# WLAN und Audiowiedergabe bei 128 kbit/s

## Test mit MP3-Decoder und I²S

Der [Testserver](Firmware/test/stream_server.py) sendet den synthetischen
[MP3-Testframe](Firmware/src/test_mp3.h) mit 384 Byte alle 24 ms. Bei
aktivierten Pausen holt der Server anschließend alle zurückgehaltenen
Frames nach. Der ESP führt die normale HTTP-Verarbeitung, MP3-Dekodierung
und I²S-Ausgabe aus. Die Testversion setzt die Lautstärke digital auf null.
Die gespeicherte Senderliste bleibt unverändert.

1. Im Ordner `Firmware` arbeiten. In `src/playback_mode.h` direkt nach
   `#pragma once` für den Test die Notebook-Adresse einsetzen, zum Beispiel
   `#define RADIO_TEST_URL "http://192.168.1.10:18426/test.mp3"`.
   `RADIO_AUDIO_ONLY` muss für Arduino auf 1 stehen.
2. Für den normalen Verbindungsaufbau den Server auf dem Notebook mit
   `python test/stream_server.py 192.168.1.10 --interval 6 --pause 1`
   starten. Anschließend `pio run -e nodemcuv2 -t upload` ausführen.
3. Falls das Notebook keine eingehenden Verbindungen annimmt, zusätzlich
   `#define RADIO_TEST_REVERSE` direkt unter die Test-URL setzen. In diesem
   Fall die Firmware zuerst hochladen und danach innerhalb von 60 Sekunden
   `python test/stream_server.py --connect 192.168.1.20 --interval 6 --pause 1`
   starten. Hier bezeichnet die zweite Beispieladresse den ESP. Der ESP
   akzeptiert nur die in der Test-URL angegebene Gegenstelle. Die
   Richtung des TCP-Verbindungsaufbaus ändert sich, der ESP sendet
   weiterhin die HTTP-Anfrage.
4. Bei 115200 Baud die Zähler über USB erfassen. Mit `--interval 0` sendet
   der Server ohne künstliche Pausen. Nach dem Test beide Testdefinitionen
   entfernen und die normale Firmware erneut kompilieren und hochladen.

`wait_ms` erfasst die längste Wartezeit der Anwendung auf Daten bei
freiem Platz im MP3-Ring. Dieser Wert kann von der Sendepause abweichen,
weil der TCP-FIFO sie teilweise überbrückt. `refill` zählt Nachfüllvorgänge,
`dma` leere DMA-Interrupts. Die beiden Werte beschreiben unterschiedliche
Ereignisse. `bad` und `changed` prüfen Framegrenzen und Ringkonsistenz.
Da der synthetische Frame wiederholt wird, erkennt der Test keinen Verlust
oder Austausch ganzer identischer Frames.

## Beobachtungen aus den Vorversuchen

- Mit 16 KiB MP3-Ring kam es bei der zweiten erzwungenen Pause von
  einer Sekunde zum Nachfüllen. Der Test lief danach weiter.
- Mit 18 KiB und Taktkorrektur, vor der Anpassung des ACK-Verhaltens,
  lief ein lokaler Test nach etwa 200 Sekunden in einen TCP-Timeout.
- Bei sofortiger ACK-Anforderung trat in 260 Sekunden eine Empfangslücke
  von 4.885 ms auf. Ein Nachfüllvorgang genügte, die TCP-Verbindung blieb
  bestehen. Bei einem Start des gespeicherten Senders erzwangen 1.909 ms
  Wartezeit ebenfalls ein Nachfüllen. Die Ursache der langen Lücken ist
  nicht eindeutig geklärt. Beide Messungen stammen aus der Version vor
  der einmaligen Wiederholung der Fensterbestätigung.

## Vergleich auf dem ESP8266EX mit 4 MiB Flash

Im lokalen Test baute das Notebook die TCP-Verbindung zum ESP auf.
Der Server pausierte alle sechs Sekunden für eine Sekunde. Beide
USB-Messungen liefen jeweils 160 Sekunden ab Neustart und erfassten
mindestens 25 vollständige Sendepausen. Die Werte stammen aus den
seriellen Zählern. Die analoge Audioausgabe wurde nicht gemessen.

| Messung | 2 MSS, 18 KiB MP3 | 3 MSS, 17 KiB MP3 |
|---|---:|---:|
| Nachfüllvorgänge | 1 | 0 |
| Leere DMA-Interrupts | 379 | 0 |
| Dekodierfehler | 0 | 0 |
| Endgültig fehlgeschlagene lwIP-Anforderungen | 0 | 0 |
| TCP-Neuversuche und WLAN-Abbrüche | 0 | 0 |
| Längste Wartezeit der Anwendung | 965 ms | 934 ms |
| Minimum freier Heap | 3.472 B | 2.888 B |

Der letzte Test mit 3 MSS verarbeitete 6.484 Frames. Zwischen den
Messpunkten bei 7.507 und 152.663 ms war der Ring jeweils voll. In diesem
Intervall kamen 2.322.432 Byte im MP3-Ring an, rund 16.000 Byte/s. Die
kleinste gemeldete Ringbelegung betrug 384 Byte. Im DMA blieben mindestens
acht Plätze belegt. Der kleine Pool mit sieben Blöcken war 62-mal voll.
Die größeren Pools konnten die Anforderungen übernehmen.

Neben der Fenstergröße änderten sich die Vorfüllschwelle, die
Bestätigung bei Paketgruppen und die Zahl der kleinen Poolblöcke.
Der Vergleich zeigt das Zusammenspiel dieser Änderungen. Er isoliert
keine einzelne Ursache und ist kein Nachweis für störungsfreien Dauerbetrieb.

## Gespeicherter Sender nach dem USB-Upload

Im normalen Audio-Profil ohne Testadresse und ohne Test-Listener lief die
abschließende Messung 165 Sekunden ab Neustart. Der ESP dekodierte 6.735
Frames mit 48 kHz. Die Datenrate zwischen 7.516 und 162.747 ms betrug
16.000 Byte/s. Die längste gemeldete Wartezeit lag bei 821 ms, der
kleinste Füllstand bei 3.264 Byte und der freie Heap bei mindestens
2.944 Byte. Es gab weder Nachfüllen noch leere DMA-Interrupts,
WLAN-Abbrüche, TCP-Neuversuche oder fehlgeschlagene Speicheranforderungen.

Beim Einstieg meldete libmad einmal `MAD_ERROR_BADDATAPTR` (0x0235).
Der Frame verweist auf Daten aus dem MP3-Bitreservoir, die beim Einstieg
noch fehlen können. Der Zähler blieb bis zum Ende der Messung bei eins.

## Test nach Umstellung auf feste WLAN-Puffer und direkten Flash-Zugriff

Auf dem NodeMCU lief der gespeicherte Sender mit 128 kbit/s und 48 kHz im Audio-Profil. Der letzte Bericht kam 140,211 s nach dem Start. Zwischen 7,512 und 137,711 s stieg der MP3-Zähler von 80.384 auf 2.163.584 Byte, entsprechend rund 16.000 Byte/s. Die längste gemessene Wartezeit betrug 342 ms. Der Ring enthielt nach dem Anlaufen mindestens 11.412 Byte, die DMA-Warteschlange mindestens acht Blöcke. Der Decoder meldete beim Einstieg zwei Fehler, zuletzt 0x0235. Der Zähler blieb danach bei zwei.

| Messwert | Ergebnis |
|---|---:|
| RX-Beschreibungen, Spitze | 4 von 16 |
| TX-Wrapper, Spitze | 5 von 8 |
| RX- und TX-Poolengpässe | 0 |
| Kleinster freier Heap | 3.728 Byte |
| Kleinster beobachteter freier Stack | 1.556 Byte |
| Heap- und lwIP-Allokationsfehler | 0 |
| WLAN-Abbrüche, neue Verbindungen, Nachfüllen, DMA-Unterläufe | jeweils 0 |

Die Messung basiert auf seriellen Zählern. Der erste Zwischenstand hatte bei vollem MP3-Puffer zahlreiche DMA-Unterläufe. Im getesteten Build liegt die Synthesetabelle bei 0x402079B4 nahe dem Synthesecode. Der Flash-Takt blieb bei 40 MHz DIO. Die Firmware mit Bedienoberfläche wurde separat kompiliert. Die HTTP- und Speicherroutinen wurden auf dem PC mit simuliertem Flash getestet.

## Flash-Vergleich auf dem angeschlossenen NodeMCU

**Versuchsaufbau.** DIO mit 40 bzw. 80 MHz bei unverändert 160 MHz CPU-Takt, 16 KiB Cache und 48 KiB IRAM. Der Vergleich nutzt den gespeicherten 128-kbit/s-Sender. Je Testpaar unterscheiden sich die Images ausschließlich an den beiden Frequenzbytes und den vier CRC-Bytes. Die Radioübertragungen sind zeitversetzt und enthalten deshalb unterschiedliche Audiodaten und Netzwerkpausen.

**Lesetest.** Die optionale [Testfirmware](Firmware/test/flash_check.h) prüft beim Start das gemappte Programm und wiederholt die CRC während der Wiedergabe in Schritten bis 256 Byte. Pro Durchlauf werden 397.328 Byte einschließlich Bootloader mit genullten CRC-Metadaten geprüft. Der [PC-Test](Firmware/test/check_flash.py) berechnet die erwartete CRC aus der zugehörigen Binärdatei und vergleicht sie mit den Berichten. Der Test umfasst weder den gesamten 4-MiB-Baustein noch Schreibvorgänge. Die Taktregister bestätigen die digitale Konfiguration. Es wurde kein Signal am Pin gemessen.

| Messwert mit Lesetest | 40 MHz | 80 MHz |
|---|---:|---:|
| SPI0CLK | `0x00001001` | `0x80000000` |
| GPMUX | `0x00000205` | `0x00000305` |
| CRC der Testfirmware | `0x0F521DCC` | `0x67514E93` |
| Erfolgreiche Starts per Reset | 1 | 5 |
| Vollständige Prüfungen beim Start und im Betrieb | 1 + 2 | 5 + 20 |
| CRC-Fehler | 0 | 0 |
| Median der gemeldeten mittleren Dekodierzeiten im jeweils längsten Lauf | 7,318 ms | 5,195 ms |

Bei 80 MHz dauerten die ersten vier Läufe jeweils bis zum ersten vollständigen Prüfdurchlauf im Betrieb. Der fünfte lief 150 Sekunden. Keine unerwarteten Neustarts, TCP-Neuversuche, WLAN-Abbrüche, Nachfüllzyklen oder DMA-Unterläufe. Im längsten Lauf sank der MP3-Ring kurz auf 636 Byte. Einmal war der 144-Byte-Pool erschöpft. Die größere Reserve reichte aus, `lwFail` und `oom` blieben null. Das ist bei künftigen WLAN-Tests zu beachten.

**Normalbetrieb ohne CRC-Hintergrundtest.** Der reguläre 80-MHz-Build wurde aufgespielt und per esptool verifiziert. SHA-256 der BIN-Datei ist `19df8a6eb9fe8275492d84f8e8f893e59a4a647d00fa02d3cacd7ed513b2c07f`. Vergleich mit dem zuvor aufgezeichneten 40-MHz-Lauf auf derselben Hardware. Die Zeitwerte sind Mediane von je 27 gemeldeten Einsekunden-Mittelwerten während der Wiedergabe. Die Zeit im Audiopfad enthält Dekodierung, Synthese und Ausgabe.

| Normalbetrieb | 40 MHz DIO | 80 MHz DIO |
|---|---:|---:|
| Letzter Bericht zur Audioausgabe | 140,211 s | 140,093 s |
| Dekodierzeit pro Frame | 6,736 ms | 5,190 ms |
| Zeitanteil im Audiopfad | 75 % | 61 % |
| Niedrigster Füllstand MP3-Ring | 11.412 Byte | 12.192 Byte |
| Kleinste DMA-Belegung | 8 Blöcke | 9 Blöcke |
| Freier Heap, Minimum | 3.728 Byte | 3.728 Byte |
| Decoderfehler beim Einstieg | 2 | 2 |
| Weitere Decoderfehler, Nachfüllen, DMA-Unterläufe, WLAN-Abbrüche, TCP-Neuversuche | jeweils 0 | jeweils 0 |

**Dauerbetrieb noch offen.** An der endgültigen Stromversorgung mehrere echte Kaltstarts und mindestens 24 Stunden bei normaler sowie erhöhter Gehäusetemperatur innerhalb der Bauteilspezifikationen prüfen. Die [Testanleitung](Firmware/README.md#verify-flash-timing-on-a-particular-module) beschreibt den Prüfmodus und die Logauswertung. Bei reproduzierbaren CRC- oder Startfehlern wieder auf 40 MHz gehen und mit identischen Bedingungen vergleichen. Netzwerkpausen mit unveränderten Prüfsummen gesondert untersuchen.

## Webserver und WLAN-Einrichtung

Der Standardbuild mit 80 MHz DIO, 16 KiB MP3-Ring und 4.380 Byte TCP-FIFO spielte den gespeicherten Sender mit 128 kbit/s und 48 kHz. Chromium lud die Senderliste dreimal. Zwölf weitere Durchläufe mit je sieben HTTP-Anfragen prüften die GZIP-Seite bytegenau, die unveränderte Senderliste, die Diagnose, die Testergebnisse, den Audioteststatus und die Sperre der beiden Einrichtungsrouten im Heimnetz.

Bis zum Bericht nach 145 Sekunden blieben Nachfüllungen, leere DMA-Interrupts, TCP-Neuversuche, WLAN-Abbrüche und endgültig fehlgeschlagene Speicheranforderungen bei null. Die zwei Decoderfehler beim Einstieg wiederholten sich nicht. Die längste gemessene Wartezeit betrug 520 ms, das Heap-Minimum 2.576 Byte. Bei zwei Messreihen für `radio.local` beantwortete das Radio zunächst eine von drei und anschließend fünf von fünf Multicast-Anfragen.

Im separaten Testbuild startete der Zugangspunkt, der Scan fand vier Netze und die Rückkehr zum gespeicherten WLAN gelang. Das Speichern neuer Zugangsdaten wurde nur simuliert. Beim lokalen 128-kbit/s-Test mit einer Sekunde Sendepause alle zwölf Sekunden trat innerhalb der ersten 94 Sekunden eine Nachfüllung auf. Eine höhere Startschwelle brachte in einem weiteren Lauf mit zusätzlichen Netzwerkpausen bis 5,6 Sekunden keine verlässliche Verbesserung und wurde zurückgenommen. Die Kurztests belegen keine garantierte Überbrückung einer Sekunde.

## Separater WLAN-Dauertest ohne Decoder (noch offen)

30 Minuten mit lokalem TCP-Server auf dem PC und fortlaufend prüfbaren Testdaten bei 128 kbit/s. ESP8266 mit lwIP2 Raw API und 8192 Byte Ringpuffer. Nach Vorfüllung zeitgesteuert 16 000 Byte/s entnehmen. MP3, I2S, Display und Webserver deaktivieren.

Datenintegrität, längste Empfangspause, minimalen Füllstand, Unterläufe, Überläufe sowie WLAN- und TCP-Abbrüche erfassen.
