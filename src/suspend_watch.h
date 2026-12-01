#ifndef KOBROWSE_SUSPEND_WATCH_H
#define KOBROWSE_SUSPEND_WATCH_H

// Определение того, что устройство уходило в сон во время работы. CLOCK_BOOTTIME
// считает и время сна, CLOCK_MONOTONIC — только бодрствование, поэтому их
// расхождение и есть длительность сна. Это только наблюдение: остановить сон без
// поддержки Nickel нельзя, но результат операции нельзя выдавать за проверенный.

#include <ctime>

inline long long suspendMonotonicMs() {
#if defined(CLOCK_MONOTONIC)
    struct timespec now;
    if (::clock_gettime(CLOCK_MONOTONIC, &now) != 0) return -1;
    return static_cast<long long>(now.tv_sec) * 1000 + now.tv_nsec / 1000000;
#else
    return -1;
#endif
}

inline long long suspendBoottimeMs() {
#if defined(CLOCK_BOOTTIME)
    struct timespec now;
    if (::clock_gettime(CLOCK_BOOTTIME, &now) != 0) return -1;
    return static_cast<long long>(now.tv_sec) * 1000 + now.tv_nsec / 1000000;
#else
    return -1;
#endif
}

// Неизвестное время (-1) не считается сном: лучше промолчать, чем пугать зря.
inline bool suspendOccurred(long long monotonicDeltaMs, long long boottimeDeltaMs,
                            long long toleranceMs = 1000) {
    if (monotonicDeltaMs < 0 || boottimeDeltaMs < 0) return false;
    return boottimeDeltaMs - monotonicDeltaMs > toleranceMs;
}

#endif
