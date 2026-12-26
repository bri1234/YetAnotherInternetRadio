#pragma once
#if defined(RADIO_TEST_REVERSE) && !defined(RADIO_TEST_URL)
#error "Reverse mode requires an explicit test URL"
#endif
// Set to 1 only in a scheduler test build, with or without the OLED.
#ifndef RADIO_SCHEDULER_TEST
#define RADIO_SCHEDULER_TEST 0
#endif

// Set to 0 to restore the normal user interface and background tasks.
#ifdef ARDUINO
#define RADIO_AUDIO_ONLY 1
#else
// Host regression tests exercise the normal UI and storage recovery.
#define RADIO_AUDIO_ONLY 0
#endif
