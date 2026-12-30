# Firmware-Überarbeitung für den Dauerbetrieb

Ziel ist ein vorhersehbarer RAM-Bedarf. Nach der Initialisierung soll der Anwendungscode ohne Heap-Allokationen und Freigaben auskommen, auch beim Senderwechsel und Wiederverbinden.

- MP3-Ringpuffer, Decoder-Arbeitsspeicher, PCM- und DMA-Puffer, Displayzustand sowie Konfigurationsdaten fest dimensionieren und wiederverwenden.
- Dynamisch wachsende Strings und Container vermeiden. Stackbedarf, Pufferauslastung und Allokationen im Dauertest erfassen.
- Speicherbedarf des WLAN-SDK separat prüfen. Die Kontrolle über den proprietären Treiber ist begrenzt.

## Aktuelle Speicheraufteilung

Der USB-Upload ersetzt nur den Programmbereich. Der normale Build spielt den gespeicherten Sender über HTTP ab. Standardmäßig wählt D3 den vorherigen und D7 den nächsten Sender. D5 regelt leiser, D6 lauter. Die Belegung lässt sich im Webinterface ändern. Beide Lautstärketasten zusammen schalten den Ton aus und wieder ein. Die Senderauswahl wird nach drei Sekunden gespeichert. Der mDNS-Responder von lwIP beantwortet IPv4-Anfragen für `radio.local`. Der Webserver und die WLAN-Einrichtung sind aktiv. Das OLED zeigt beim Einrichten das temporäre Passwort an, danach die IP-Adresse und die Wiedergabedaten. Die Uhr wird nach dem Verbindungsaufbau per SNTP auf UTC gestellt. D5 und D6 zusammen öffnen beim Einschalten die WLAN-Einrichtung. D6 allein startet den normalen Radiobetrieb.

| Speicher | Standardbuild mit OLED |
|---|---:|
| MP3-Ring im DRAM | 16.384 B |
| TCP-Empfangs-FIFO | 4.380 B |
| I²S-Daten im DRAM | 6.144 B |
| WLAN-RX-Beschreibungen | 16 × 20 B |
| WLAN-TX-Wrapper | 10 × 24 B |
| Decoder im freien IRAM | 20.224 B |
| OLED-Zeichen und Änderungsmarkierungen | 84 B + 8 B |

Der [SSD1315-Treiber](src/ssd1315.cpp) nutzt den Bildspeicher des Displays. Die [Textschrift](src/oled_font.h) belegt für 102 Zeichen mit je 6 × 14 Pixeln und zwei Leerzeilen 1.224 Byte Flash. Die [große Uhr](src/clock_font.h) benötigt für zwölf Zeichen mit je 18 × 32 Pixeln weitere 864 Byte Flash und nutzt denselben Übertragungspuffer. Der ESP reserviert pro Zeile 21 Byte für 18 Textzeichen oder sieben Gruppen der großen Uhr. Pro Durchlauf überträgt er höchstens drei halbe Zeichen (21 Pixelbytes auf dem Stack). Software-I²C auf D1 und D2 kommt ohne Wire und U8g2 aus. Gegenüber dem bisherigen Standardbuild mit OLED nur während der Einrichtung sinkt der statische DRAM-Bedarf um 504 Byte.

Der Build für NodeMCU mit 160 MHz belegt 73.868 von 81.920 Byte DRAM (90,2 %). Von 21.168 Byte freiem IRAM bleiben nach dem Decoder noch 944 Byte. Im Linker-Map ist das lokale Archiv `lwip/liblwip_src.a` enthalten. Die beiden größten festen DRAM-Puffer sind der MP3-Ring und die DMA-Daten. Der USB-Testaufbau benötigt weitere 28 Byte DRAM für die abweichende Verbindung und die Testadresse.

Bei 128 kbit/s werden 16.000 Byte pro Sekunde benötigt. Der MP3-Ring fasst 1.024 ms, der TCP-FIFO zusätzlich bis zu 273,75 ms. Die tatsächliche Reserve hängt vom Füllstand, der HTTP-Rahmung und den Framegrenzen ab. Für 48 kHz und 128 kbit/s benötigt libmad zum Start eines Frames mindestens 384 + 8 Byte. Bei einem blockierten Prozessor helfen nur die bereits dekodierten Samples im DMA.

[Die lwIP-Konfiguration](lwip/lwipopts.h) wird mit dem lokalen lwIP 2.1.3 gebaut. Die [festen Pools](lwip/lwippools.h) für `mem_malloc()` enthalten 8 × 144, 3 × 480 und 3 × 1.568 Byte zuzüglich Verwaltung. Freie größere Blöcke können einspringen. Der ESP-Adapter bezieht `PBUF_RAM` daraus. `PBUF_POOL`, NAPT und PPP bleiben aus. Das Empfangsfenster von drei MSS passt vollständig in den FIFO. Außer der Reihenfolge eintreffende TCP-Daten sind auf ein Paket begrenzt, die IPv4-Reassemblierung auf zwei Fragmente.

Für mDNS stehen ein zusätzlicher UDP-Kontrollblock und ein weiterer 144-Byte-Block zur Verfügung. Für SNTP wurde der UDP-Pool von fünf auf sechs Kontrollblöcke erweitert, um die bisherige Reserve zu erhalten. Im Kurztest mit laufender Zeitsynchronisation waren höchstens vier der sechs Blöcke belegt. Der sechste Block kostet 40 Byte. Beim Vergleich vor der Auslagerung der Scheduler-Diagnose kosteten die Zeitkonfiguration und der zusätzliche UDP-Block einschließlich Speicherausrichtung zusammen 200 Byte. SNTP nutzt außerdem einen Timer aus dem vorhandenen Pool. Die Antwortpakete und der Zustand des Responders stammen aus den festen lwIP-Pools.

Der HTTP-Parser für den Audiostream teilt sich 1.536 Byte mit der Decoder-Eingabe. libmad nutzt die noch unbeschriebenen 18 × 32 Subbandwerte des aktuellen Kanals und Granules zum Umsortieren kurzer Blöcke. Das linke Spektrum belegt bis zum Ende der Verarbeitung des linken Kanals den Platz des zweiten rechten Granules. Dadurch passen beide Synthesefilter ins IRAM. Der Datenpuffer von libmad umfasst 511 Byte Bitreservoir, 1.536 Byte für die Eingabe und 8 Byte für den Lesevorlauf. Die Firmware schreibt die PCM-Daten nach Lautstärkeregelung und Abtastratenkorrektur blockweise direkt in den DMA-Puffer. Der Linkercheck in [embed.py](embed.py) prüft den Platz für den Arbeitsbereich. Placement-new startet die Objektlebensdauer in bereits reserviertem Speicher.

Der Audiopfad nutzt feste Puffer, auch für die seriellen Diagnosezeilen. Die Ausgabe verwendet lineare Interpolation mit ganzzahligem Phasenakkumulator, um die Abweichung des I²S-Taktteilers auszugleichen. Bei 48 kHz ergeben 160 MHz / (32 × 104) etwa 48.076,9 Hz. Ohne Korrektur verliert der Puffer dadurch rechnerisch rund 26 Byte pro Sekunde. Das WLAN-SDK kann weiterhin Heap anfordern, etwa bei der Netzwerksuche. Für diese Dienste bleibt eine Reserve.

Der Webserver bedient über die lwIP-Raw-API jeweils eine Verbindung. Beide HTML-Seiten liegen als GZIP im Flash. Der Browser entpackt sie. Ein gemeinsamer Puffer von 451 statt 1.408 Byte dient für die Anfragezeile, Senderzeilen, HTTP-Antworten und abschnittsweise erzeugte Diagnoseberichte. Der Server wartet nach jedem Block auf die TCP-Bestätigung. WLAN-Einrichtung und Sender-Upload nutzen denselben Speicher, da sie sich zeitlich ausschließen.

## Scheduler-Diagnose im Testbuild

`RADIO_SCHEDULER_TEST=1` aktiviert die [erweiterte Laufzeitdiagnose](test/scheduler_check.h). Die zusätzlichen Zähler, die längste Pause zwischen Audio-Aufrufen und die seriellen `taskN`-Berichte entfallen im Normalbetrieb. Die Zeitwerte in `/diagnose`, der Speichermonitor und die Wiedergabestatistik bleiben aktiv.

## Speicherdiagnose über USB

Beide Firmwarevarianten geben bei 115200 Baud Zeilen mit dem Präfix `mem` aus. Bei ausreichendem Platz im Sendepuffer wechseln sich alle 500 ms der Speicherbericht und eine Zeile zu einem Puffer oder Pool ab. Die Extremwerte bleiben über Senderwechsel und Wiederverbindungen hinweg bis zum Neustart erhalten.

- `heap` und `min` zeigen den aktuellen freien Heap und den vom UMM-Allocator erfassten Tiefststand in Byte. `oom` zählt dessen fehlgeschlagene Anforderungen.
- `block` und `blockMin` zeigen den größten freien zusammenhängenden Block und dessen kleinstes beobachtetes Maß in Byte. Die Abfrage erfolgt etwa einmal pro Sekunde und kann kurze Einbrüche übersehen.
- `stackMin` ist der kleinste beobachtete freie Platz auf dem Arduino-Continuation-Stack in Byte. Separate SDK- und Interrupt-Stacks sind davon nicht erfasst.
- `pool` nennt den lwIP-Pool. `used`, `max` und `capacity` zählen Blöcke. `misses` zählt erfolglose Zugriffe auf diesen Pool, auch wenn ein größerer Block einspringt. `lwFail` zählt endgültig gescheiterte Aufrufe von `mem_malloc()` einschließlich zu großer Anforderungen. Direkte Anforderungen an Strukturpools sind separat unter `misses` sichtbar. Die Zähler dürfen nicht addiert werden. Ein TCP-Callback kann auch bei vollen Anwendungspuffern ERR_MEM melden.
- `ring` nennt die Kapazität in Byte. Minimum und Maximum werden vor und nach jedem Decoder-Durchlauf getrennt für HTTP und den lokalen 3-KiB-Test erfasst. Initiales Füllen und absichtliches Leeren zählen nicht mit.
- `dmaSlots` beschreibt die Belegung der TX-Warteschlange ab dem ersten Schreibzugriff. Von 16 DMA-Blöcken sind 15 in der Warteschlange nutzbar. Ein teilweise beschriebener Block belegt bereits einen Platz. Der Wert beschreibt keine exakte Anzahl noch abspielbarer Samples. Der bestehende Unterlaufzähler bleibt separat erhalten.

Die Messung verwendet die Statistikfunktionen von lwIP und UMM. Die aktuelle RAM-Angabe enthält die Instrumentierung und den 192-Byte-Puffer für die seriellen Diagnosezeilen.

## Historischer Vorlauf vor der Optimierung

95 Sekunden USB-Protokoll auf dem ESP8266 mit der Audio-Minimalfirmware. Eine separate Testkopie leitete die gespeicherte Senderauswahl im RAM auf einen lokalen HTTP-Testserver um. Dieser lieferte den synthetischen Testton als MP3 mit 128 kbit/s. Die Poolkonfiguration blieb unverändert.

| Blockgröße | Spitzenbelegung | Fehlversuche im Pool |
|---|---:|---:|
| 160 Byte | 6 von 6 | 3 |
| 512 Byte | 3 von 4 | 0 |
| 1600 Byte | 2 von 4 | 0 |

Der ESP empfing rund 16 kB/s. `lwFail` und `oom` blieben bei 0. Das Heap-Minimum lag bei 4424 Byte, die niedrigste beobachtete Ringbelegung während der Dekodierung bei 2304 von 8192 Byte. Die serielle Diagnose meldete keine Dekodierfehler, Nachfüllzyklen oder DMA-Unterläufe.

## Historischer Langzeittest mit den ursprünglichen Pools

Auf dem ESP8266 lief die Audio-Minimalfirmware mit demselben lokalen 128-kbit/s-MP3-Teststream. Zwischen der ersten und letzten seriellen Messung mit Nutzdaten lagen 30 Minuten und 13 Sekunden. Die Verbindung blieb offen. Der ESP empfing insgesamt 28.902.656 Byte und im Messintervall durchschnittlich 15.904 Byte/s. Es gab keine Dekodierfehler, Neustarts, TCP-Neuverbindungen oder WLAN-Abbrüche.

| Blockgröße | Spitzenbelegung | Fehlversuche im Pool |
|---|---:|---:|
| 160 Byte | 6 von 6 | 79 |
| 512 Byte | 4 von 4 | 28 |
| 1600 Byte | 4 von 4 | 444 |

Der letzte Bericht verzeichnete 446 endgültig gescheiterte lwIP-Speicheranforderungen und 0 Heap-Allokationsfehler. Poolzähler und Heap-Bericht wurden zeitversetzt ausgegeben. Der freie Heap sank auf 4424 Byte, die Ringbelegung während der Dekodierung auf 1152 Byte. Die Audioschleife meldete bis zu 1097 ms Wartezeit, 39 Nachfüllzyklen und 5176 DMA-Interrupts bei leerer Warteschlange.

## Aktueller Empfangspfad

Die Senderauflösung verwendet direkt `dns_gethostbyname()` von lwIP. Zieladresse und Anfragenummer liegen im statischen Speicher. IP-Adressen und Cachetreffer verarbeitet die Firmware sofort. Bei einer offenen Anfrage bleibt die Hauptschleife aktiv. Nach 2,5 Sekunden greift die bisherige Fehlerbehandlung. Eine verspätete Antwort kann keine spätere Anfrage überschreiben.

[StreamTcp](src/stream_tcp.h) kopiert jedes eingehende Paket in den festen TCP-FIFO und gibt den lwIP-Puffer sofort frei. Bei bis zu einem MSS im FIFO fordert der Empfänger sofort eine Bestätigung an. Für größere Datenmengen bündelt lwIP die ACKs. Falls nach dem Leeren des FIFO 250 ms lang keine Daten mehr ankommen, wiederholt die Firmware die aktuelle Bestätigung einmalig. Dabei gibt sie keinen zusätzlichen Platz frei. Erst beim Lesen aus dem FIFO wird das Fenster mit `tcp_recved()` wieder geöffnet. Die Audioschleife befüllt den MP3-Ring und wartet beim Start bis zu 500 ms auf weitere 2.920 Byte im FIFO. Der Empfang läuft auch bei vollem MP3-Ring bis zur Fenstergrenze weiter.

Der [TX-Treiber](src/radio_i2s.cpp) reserviert 16 Blöcke zu je 96 Stereopaaren. Im kleinen Vergleichsmodus sind 64 Paare je Block aktiv. `dma_bytes` beschreibt die aktive Kapazität. Die normale DMA-Kapazität reicht bei 48 kHz für maximal 32 ms. Das Diagnosefeld `dma` zählt leere DMA-Interrupts. Mehrere tausend Interrupts können zu einer einzigen Unterbrechung gehören.

Für den Testaufbau und Messergebnisse siehe [WLAN-Testplan](../WLAN-Testplan.md).

## Feste WLAN-Puffer und Stationsspeicher

Der [WLAN-Adapter](vendor/lwip2/glue-esp/lwip-esp.c) verwendet 16 Empfangsbeschreibungen und acht Sendebeschreibungen. Der frühere Verkettungszeiger der Sendebeschreibungen entfällt. Belegungsmasken und Zähler werden bei gesperrten Interrupts geändert. Bei erschöpften RX-Beschreibungen kann der Adapter auf die festen lwIP-Pools zurückgreifen. Ist auch dort nichts frei, kann die Übergabe scheitern. Die SDK-Routine für den Empfang setzt eine gültige Beschreibung voraus. Deshalb ist die Reserve wichtig. Bei einem vollen TX-Pool erhält lwIP einen Speicherfehler. Die Diagnose meldet Spitzenbelegung und Engpässe mit `wifiRX`, `wifiTX`, `rxMiss` und `txMiss`. Der proprietäre WLAN-Treiber kann weiterhin intern Heap verwenden.

[stations.cpp](src/stations.cpp) verwaltet zwei 24-KiB-Slots und zwei 4-KiB-Sektoren direkt im Flash. Die inaktive Senderliste wird erst nach Rücklesen und CRC32-Prüfung freigegeben. Der Einstellungsbereich fasst je Sektor 256 Einträge. Beim Wechsel bleibt der alte Sektor erhalten. Für die einmalige Übernahme der bisherigen Daten siehe [Anleitung](README.md#initialize-and-recover-station-storage).

Die MP3-Synthesetabelle `D` wird mit dem Code aus `synth.c` im Flash platziert. Nach dem Entfernen von LittleFS lag die Tabelle zunächst weit entfernt und die Ausgaberate sank auf rund 18 MP3-Frames/s. Die benachbarte Platzierung ergab wieder rund 41,7 Frames/s bei 48 kHz. Der Linkercheck prüft die Lage der Tabelle und den Beginn des gemappten Flash-Bereichs.

## Offene Optimierungen

- Die 80-MHz-DIO-Einstellung im Dauerbetrieb und bei Kaltstarts an der endgültigen Stromversorgung prüfen. Der [Lesetest](README.md#verify-flash-timing-on-a-particular-module) ist optional.
- Heap-Aufrufe beim Start, beim Verbindungsaufbau und während der Wiedergabe getrennt zählen. Reserve für das WLAN-SDK messen.
- Abschließend einen Langzeittest mit 128 kbit/s durchführen und Heap, Poolfehler, Nachfüllzyklen und DMA-Unterläufe vergleichen.

**TODO HTTPS** – TLS mit begrenztem Speicherbedarf sowie Zertifikats- und Hostnamenprüfung integrieren. Bis dahin bleiben HTTPS-Einträge gespeichert. Die Wiedergabe stoppt bei HTTPS einschließlich Weiterleitungen mit `https_todo` und wartet auf eine neue Senderauswahl.
