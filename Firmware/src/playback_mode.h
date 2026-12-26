#pragma once
#if defined(RADIO_TEST_REVERSE) && !defined(RADIO_TEST_URL)
#error "Reverse mode requires an explicit test URL"
#endif
// Set to 1 only in a scheduler test build, with or without the OLED.
#ifndef RADIO_SCHEDULER_TEST
#define RADIO_SCHEDULER_TEST 0
#endif
