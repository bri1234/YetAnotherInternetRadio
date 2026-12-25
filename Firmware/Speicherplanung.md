# Firmware-Überarbeitung für den Dauerbetrieb

Ziel ist ein vorhersehbarer RAM-Bedarf. Nach der Initialisierung soll der Anwendungscode ohne Heap-Allokationen und Freigaben auskommen, auch beim Senderwechsel und Wiederverbinden.

- MP3-Ringpuffer, Decoder-Arbeitsspeicher, PCM-, DMA- und Displaypuffer sowie Konfigurationsdaten fest dimensionieren und wiederverwenden.
- Dynamisch wachsende Strings und Container vermeiden. Stackbedarf, Pufferauslastung und Allokationen im Dauertest erfassen.
- Speicherbedarf des WLAN-SDK separat prüfen. Die Kontrolle über den proprietären Treiber ist begrenzt.

## Erster Schritt – lwIP2

Der Build verwendet [lwIP 2.1.3 mit ESP8266-Patches](vendor/lwip2/README.md). [lwip/build.py](lwip/build.py) ersetzt das vorkompilierte Archiv durch `lwip/liblwip_src.a`. Die Linker-Map unter `.pio/build/nodemcuv2/firmware.map` zeigt das verwendete Archiv.

[Die Konfiguration](lwip/lwipopts.h) verwendet feste Pools für Netzwerkstrukturen. Die [Blockgrößen](lwip/lwippools.h) für `mem_malloc()` sind erste Schätzwerte mit 6 × 160, 4 × 512 und 4 × 1600 Byte zuzüglich Verwaltung. Bei Bedarf darf lwIP auf größere freie Blöcke ausweichen. Sind alle passenden Blöcke belegt, scheitert die Anforderung.

Der WLAN-Adapter fordert über `esp2glue_alloc_for_recv()` weiterhin `PBUF_RAM` an. Diese Daten stammen jetzt aus den Größenklassen. Der separate `PBUF_POOL` ist deaktiviert, ebenso NAPT und das daran gekoppelte PPP. Das TCP-Fenster bleibt bei 5840 Byte. ESP8266-SDK, Treiberanbindung und Radio-Anwendung können weiterhin Heap-Speicher anfordern.

Offen bleiben ein Hardwaretest mit WLAN, DHCP, Senderwechsel und Wiederverbindung sowie Messungen der Poolauslastung und des freien RAM nach dem Start von Decoder und I²S. Ein Zusammenhang zwischen Heap-Nutzung und Empfangspausen ist bisher offen.

## Reihenfolge der Überarbeitung

1. Speicherüberwachung einbauen. Im Quellcode umgesetzt, Build und Messungen stehen aus.
2. lwIP2-Pools anhand eines Langzeittests dimensionieren.
3. MP3-Ringpuffer statisch anlegen.
4. I²S-Treiber auf statische Speicherverwaltung umstellen. Im Quellcode umgesetzt, Build und Messungen stehen aus.
5. WiFiClient beim HTTP-Streaming durch die TCP Raw API ersetzen. Im Quellcode umgesetzt, Build und Messungen stehen aus.
6. Display, Webserver, Dateisystem und HTTPS für den Betrieb ohne dynamische Speicheranforderungen überarbeiten.

## Speicherdiagnose über USB

Beide Firmwarevarianten geben bei 115200 Baud Zeilen mit dem Präfix `mem` aus. Bei ausreichendem Platz im Sendepuffer wechseln sich alle 500 ms der Speicherbericht und eine Zeile zu einem Puffer oder Pool ab. Die Extremwerte bleiben über Senderwechsel und Wiederverbindungen hinweg bis zum Neustart erhalten.

- `heap` und `min` zeigen den aktuellen freien Heap und den vom UMM-Allocator erfassten Tiefststand in Byte. `oom` zählt dessen fehlgeschlagene Anforderungen.
- `block` und `blockMin` zeigen den größten freien zusammenhängenden Block und dessen kleinstes beobachtetes Maß in Byte. Die Abfrage erfolgt etwa einmal pro Sekunde und kann kurze Einbrüche übersehen.
- `stackMin` ist der kleinste beobachtete freie Platz auf dem Arduino-Continuation-Stack in Byte. Separate SDK- und Interrupt-Stacks sind davon nicht erfasst.
- `pool` nennt den lwIP-Pool. `used`, `max` und `capacity` zählen Blöcke. `misses` zählt erfolglose Zugriffe auf diesen Pool, auch wenn ein größerer Block einspringt. `lwFail` zählt endgültig gescheiterte Aufrufe von `mem_malloc()` einschließlich zu großer Anforderungen. Direkte Anforderungen an Strukturpools sind separat unter `misses` sichtbar. Die Zähler dürfen nicht addiert werden. Ein TCP-Callback kann auch bei vollen Anwendungspuffern ERR_MEM melden.
- `ring` nennt die Kapazität in Byte. Minimum und Maximum werden vor und nach jedem Decoder-Durchlauf getrennt für 8192 und 3072 Byte erfasst. Initiales Füllen und absichtliches Leeren zählen nicht mit.
- `dmaSlots` beschreibt die Belegung der TX-Warteschlange ab dem ersten Schreibzugriff. Von 16 DMA-Blöcken sind 15 in der Warteschlange nutzbar. Ein teilweise beschriebener Block belegt bereits einen Platz. Der Wert beschreibt keine exakte Anzahl noch abspielbarer Samples. Der bestehende Unterlaufzähler bleibt separat erhalten.

Die Messung verwendet die Statistikfunktionen von lwIP und UMM und benötigt selbst Speicher. Die zuvor ermittelte RAM-Belegung gilt für den Stand vor der Instrumentierung.

## Statischer I²S-Speicher

Der vollständige angepasste I²S-Treiber auf Basis des ESP8266 Arduino Core 3.1.2 liegt in [src/radio_i2s.cpp](src/radio_i2s.cpp) und wird direkt kompiliert. I²S-Eingang wird nicht unterstützt. Der TX-Zustand einschließlich Deskriptoren und 16 Datenblöcke mit je 128 Stereopaaren stehen dauerhaft im DRAM. Beim Neustart der Ausgabe werden Zustand und Audiodaten zurückgesetzt. Die Diagnosezähler bleiben erhalten.

Die Datenblöcke belegen zusammen 8192 Byte. HTTP verwendet die volle Kapazität. Nur der explizite Vergleichsmodus mit kleinen DMA-Blöcken verwendet 64 Stereopaare je Deskriptor. Der Wert `dma_bytes` gibt die aktive Kapazität an. Die RAM-Reserve für HTTPS muss noch auf der Hardware ermittelt werden.

## HTTP-Stream über die TCP Raw API

[StreamTcp](src/stream_tcp.h) verwaltet eine ausgehende Verbindung. Der Empfangs-Callback übernimmt die lwIP-Puffer ohne zusätzliche Kopie. Die Audioschleife übernimmt die Daten in den MP3-Ring oder verarbeitet sie im vorhandenen HTTP- und ICY-Parser. Erst danach wird der entsprechende Platz im TCP-Empfangsfenster freigegeben. Bei vollem Ring bleiben die Daten in den lwIP-Pools. Deren Auslastung ist im Dauertest besonders wichtig.

Das Verbindungsobjekt und der Speicher für die HTTP-Anfrage sind statisch. DNS verwendet weiterhin `WiFi.hostByName()`. Der Webserver und das Konfigurationsportal bleiben für Punkt 6 unverändert.

**TODO HTTPS** – TLS mit begrenztem Speicherbedarf sowie Zertifikats- und Hostnamenprüfung integrieren. Bis dahin bleiben HTTPS-Einträge gespeichert. Die Wiedergabe stoppt bei HTTPS einschließlich Weiterleitungen mit `https_todo` und wartet auf eine neue Senderauswahl.
