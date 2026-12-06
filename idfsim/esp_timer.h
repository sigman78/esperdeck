#pragma once
/*
 * esp_timer.h shim for the Windows simulator: esp_timer_get_time() is
 * microseconds of the performance counter. Every file shares its epoch.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdint.h>

static inline int64_t esp_timer_get_time(void)
{
    LARGE_INTEGER freq, now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    const int64_t ticks = now.QuadPart;
    return (ticks / freq.QuadPart) * 1000000 +
           (ticks % freq.QuadPart) * 1000000 / freq.QuadPart;
}
