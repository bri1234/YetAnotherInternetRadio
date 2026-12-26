// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Included only by the scheduler test build in main.cpp.
namespace {
/// Worst-case runtime and deadline overruns for a scheduler task.
struct Timing {
    uint32_t maximum = 0, exceeded = 0;

    /// Record a runtime in microseconds. A zero budget disables overrun counting.
    void record(uint32_t duration, uint32_t budget) {
        maximum = std::max(maximum, duration);
        if (budget && duration > budget) {
            ++exceeded;
        }
    }
};
Timing timing[6];
uint32_t lastAudio, gap;

// Task IDs stay stable across profiles, even when a task is disabled.
void recordTask(Task task, uint32_t start, uint32_t duration) {
    if (task == Task::Audio) {
        if (playback != Playback::Playing) {
            lastAudio = 0;
            return;
        }
        if (lastAudio) gap = std::max(gap, start - lastAudio);
        lastAudio = start;
    } else if (playback != Playback::Playing && playback != Playback::Buffering) {
        return;
    }
    constexpr uint32_t budgets[] = {0, 100, 2000, 2000, 100, 2000};
    const auto index = unsigned(task);
    timing[index].record(duration, budgets[index]);
}

/// Report playback diagnostics and one task's timing when serial space is available.
void reportScheduler() {
    static uint32_t last, uptime, remainder;
    static uint8_t index;
    if (millis() - last < 5000 || Serial.availableForWrite() < 96) {
        return;
    }
    static uint32_t minHeap = UINT32_MAX, minBlock = UINT32_MAX, minStack = UINT32_MAX;
    uint32_t heap, block;
    uint8_t fragmentation;
    ESP.getHeapStats(&heap, &block, &fragmentation);
    minHeap = std::min(minHeap, heap);
    minBlock = std::min(minBlock, block);
    minStack = std::min(minStack, ESP.getFreeContStack());
    const uint32_t now = millis();
    remainder += now - last;
    uptime += remainder / 1000;
    remainder %= 1000;
    last = now;
    if (index == 6) {
        radioReport(PSTR("block=%u frag=%u minHeap=%u minBlock=%u minStack=%u\n"), block,
                        fragmentation, minHeap, minBlock, minStack);
    } else if (index == 7) {
        radioReport(PSTR("up=%u wifiDrops=%u retries=%u errors=%u dns=%u connect=%u last="),
                        uptime, wifiDrops, audioStats.retries, audioStats.decodeErrors,
                        audioStats.dnsMs, audioStats.connectMs);
        Serial.println(audioStats.lastError ? audioStats.lastError : F("none"));
    } else {
        radioReport(PSTR("heap=%u gap=%u ring=%u empty=%u task%u=%u/%u\n"), heap, gap, lowWater,
                        underruns, index, timing[index].maximum, timing[index].exceeded);
    }
    do {
        index = (index + 1) % 8;
#if RADIO_AUDIO_ONLY
        if (index == unsigned(Task::Display)) continue;
#ifdef RADIO_TEST_URL
        if (index == unsigned(Task::Buttons) || index == unsigned(Task::Stations)) continue;
#endif
#endif
        break;
    } while (true);
}
} // namespace
