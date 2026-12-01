// Проверка счётчика владельцев защиты от standby и наблюдения за сном.
// Сборка без Qt: это чистая логика решения, а не проверка хука Nickel.
#include "../src/standby_guard.h"
#include "../src/suspend_watch.h"
#include "../src/hook_chain.h"
#include <cstdlib>
#include <iostream>

static void require(bool ok, const char *message) {
    if (!ok) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}

static long long fakeNow = 1000;
static long long fakeClock() { return fakeNow; }

int main() {
    StandbyGuard::setClockForTests(fakeClock);
    require(StandbyGuard::holders() == 0, "no owners at start");
    require(StandbyGuard::allowSuspend(true), "standby allowed while idle");
    require(!StandbyGuard::allowSuspend(false), "native refusal is never overridden");

    {
        StandbyGuard guard;
        require(StandbyGuard::holders() == 1 && !StandbyGuard::allowSuspend(true),
                "an active file operation keeps the device awake");
        {
            // Вторая операция не должна снимать защиту первой при завершении.
            StandbyGuard second;
            require(StandbyGuard::holders() == 2, "owners are counted, not a shared flag");
        }
        require(StandbyGuard::holders() == 1 && !StandbyGuard::allowSuspend(true),
                "finishing one operation keeps the other protected");
    }
    require(StandbyGuard::holders() == 0 && StandbyGuard::allowSuspend(true),
            "protection ends with the last owner");

    // Утечка токена не должна удерживать устройство бесконечно.
    {
        StandbyGuard guard;
        fakeNow += StandbyGuard::limitMs / 2;
        require(!StandbyGuard::allowSuspend(true), "long but legitimate work still holds");
        fakeNow += StandbyGuard::limitMs;
        require(StandbyGuard::allowSuspend(true), "a leaked token expires after the limit");
    }
    require(StandbyGuard::allowSuspend(true), "expired hold does not block later standby");
    require(StandbyGuard::allowSuspend(true), "state after expiry remains usable");

    // Наблюдение за сном: расхождение boottime и monotonic — это время сна.
    require(!suspendOccurred(-1, -1), "unknown clocks never report sleep");
    require(!suspendOccurred(5000, 5200) , "small divergence is not a sleep");
    require(suspendOccurred(5000, 40000), "a long gap is reported as sleep");
    require(!suspendOccurred(5000, 1500), "clock going backwards is not a sleep");

    // Удержание измеряется для журнала: по нему видно, сколько защита держится.
    {
        StandbyGuard guard;
        require(StandbyGuard::heldMs() == 0, "a fresh hold reports zero");
        fakeNow += 1500;
        require(StandbyGuard::heldMs() == 1500, "a hold reports its own age");
    }
    require(StandbyGuard::heldMs() == -1, "no owners means no hold time");

    // Цепочка хуков: чужой перехватчик остаётся в цепочке, свой — никогда.
    static int raw = 0, ours = 0, original = 0;
    require(hookChainAfterPatch(&raw, &ours, &original) == &raw,
            "the previous owner of the slot stays in the chain");
    require(hookChainAfterPatch(&ours, &ours, &original) == &original,
            "re-installing without a chain falls back to the original function");
    // Главное: повторная установка не должна терять уже собранную цепочку,
    // иначе хук Kobalt перестаёт вызываться и его защита исчезает.
    require(hookChainAfterPatch(&ours, &ours, &original, &raw) == &raw,
            "re-installing keeps the foreign hook in the chain");
    require(hookChainAfterPatch(nullptr, &ours, &original, &raw) == &raw,
            "an unread slot keeps the chain that was already found");
    require(hookChainAfterPatch(&ours, &ours, &original, &ours) == &original,
            "a chain that points at our own hook is never used");
    require(hookChainAfterPatch(nullptr, &ours, &original) == &original,
            "an unread slot falls back to the original function");
    require(hookChainAfterPatch(&raw, &ours, nullptr) == &raw,
            "a missing original does not disturb chaining");
    require(hookChainAfterPatch(&raw, &ours, nullptr, &ours) == &raw,
            "a foreign slot wins over a stale chain of our own");

    std::cout << "Standby guard tests passed\n";
}
