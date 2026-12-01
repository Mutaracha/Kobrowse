#include "standby_guard.h"

#include <atomic>
#include <ctime>

namespace {
std::atomic<int> ownerCount(0);
std::atomic<long long> since(0); // когда счётчик стал ненулевым, 0 — не удерживается
long long (*testClock)() = nullptr;

long long realClock() {
    struct timespec now;
#if defined(CLOCK_MONOTONIC)
    if (::clock_gettime(CLOCK_MONOTONIC, &now) != 0) return 0;
#else
    if (::clock_gettime(CLOCK_REALTIME, &now) != 0) return 0;
#endif
    return static_cast<long long>(now.tv_sec) * 1000 + now.tv_nsec / 1000000;
}
}

StandbyGuard::StandbyGuard() {
    if (ownerCount.fetch_add(1) == 0) since.store(nowMs());
}

StandbyGuard::~StandbyGuard() {
    if (ownerCount.fetch_sub(1) == 1) since.store(0);
}

int StandbyGuard::holders() { return ownerCount.load(); }

long long StandbyGuard::heldMs() {
    if (ownerCount.load() <= 0) return -1;
    const long long start = since.load();
    if (start <= 0) return -1;
    return nowMs() - start;
}

long long StandbyGuard::nowMs() {
    if (testClock) return testClock();
    return realClock();
}

void StandbyGuard::setClockForTests(long long (*clock)()) { testClock = clock; }

bool StandbyGuard::allowSuspend(bool nativeAllowed) {
    if (!nativeAllowed) return false;
    if (ownerCount.load() <= 0) return true;
    const long long start = since.load();
    // Часы могли быть недоступны или токен уже снят: не удерживать вслепую.
    if (start <= 0) return true;
    return nowMs() - start > limitMs;
}
