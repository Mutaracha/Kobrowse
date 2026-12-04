// Проверка счётчика владельцев защиты от standby, цепочки хуков и поиска GOT-слота ELF.
// Сборка без Qt: проверяет чистую логику решения и реальные тестовые .so через dlopen/dl_iterate_phdr.
#include "../src/standby_guard.h"
#include "../src/suspend_watch.h"
#include "../src/hook_chain.h"
#include "../src/can_suspend_elf.h"
#include <cstdlib>
#include <iostream>
#include <sys/mman.h>
#include <unistd.h>

static void require(bool ok, const char *message) {
    if (!ok) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}

static long long fakeNow = 1000;
static long long fakeClock() { return fakeNow; }

typedef bool (*CanSuspendCall)(void *);
static CanSuspendCall g_testChain = nullptr;
static const char *g_lastCallerKind = nullptr;
static ModuleRange g_testNickelRange = { 0, 0 };
static ModuleRange g_testKobaltRange = { 0, 0 };

extern "C" bool test_self_can_suspend(void *manager) {
    g_lastCallerKind = callerModuleFromRanges(
        __builtin_return_address(0), g_testNickelRange, g_testKobaltRange);
    const bool previous = g_testChain ? g_testChain(manager) : true;
    return StandbyGuard::allowSuspend(previous);
}

static void unprotectSlotPage(void **slot) {
    const long pageSize = ::sysconf(_SC_PAGESIZE);
    require(pageSize > 0, "query page size for GOT test");
    void *page = reinterpret_cast<void *>(
        reinterpret_cast<uintptr_t>(slot) & ~static_cast<uintptr_t>(pageSize - 1));
    require(::mprotect(page, static_cast<size_t>(pageSize), PROT_READ | PROT_WRITE) == 0,
            "make test GOT page writable");
}

static void testElfGotLookup(const char *nickelSoPath, const char *kobaltSoPath) {
    void *nickel = ::dlopen(nickelSoPath, RTLD_NOW | RTLD_GLOBAL);
    require(nickel != nullptr, "dlopen fake libnickel.so.1");
    void *kobalt = ::dlopen(kobaltSoPath, RTLD_NOW | RTLD_GLOBAL);
    require(kobalt != nullptr, "dlopen fake libkobalt.so");

    static const char *const kSym = "_ZN12PowerManager10canSuspendEv";
    void *nativeFn = ::dlsym(nickel, kSym);
    auto pollFn = reinterpret_cast<CanSuspendCall>(::dlsym(nickel, "fake_nickel_poll_suspend"));
    auto kobaltFn = reinterpret_cast<CanSuspendCall>(::dlsym(kobalt, "kobalt_can_suspend"));
    auto kobaltCfg = reinterpret_cast<void (*)(CanSuspendCall, bool)>(
        ::dlsym(kobalt, "fake_kobalt_configure"));
    require(nativeFn && pollFn && kobaltFn && kobaltCfg, "resolve test shared object symbols");

    // Первичный вызов разрешает ленивый PLT-слот к nativeFn, как в работающем процессе Nickel.
    int dummyManager = 1;
    require(pollFn(&dummyManager) && !pollFn(nullptr), "fake libnickel calls canSuspend via PLT");

    const CanSuspendObjectQuery query = lookupCanSuspendSlot(nativeFn, kSym);
    require(query.found && query.slot != nullptr,
            "lookupCanSuspendSlot finds libnickel.so.1 GOT slot by function address");
    require(query.nickelRange.end > query.nickelRange.begin && query.kobaltFound
            && query.kobaltRange.end > query.kobaltRange.begin,
            "lookupCanSuspendSlot records both libnickel and libkobalt address ranges");
    g_testNickelRange = query.nickelRange;
    g_testKobaltRange = query.kobaltRange;

    require(std::strcmp(callerModuleFromRanges(nativeFn, g_testNickelRange, g_testKobaltRange), "nickel") == 0,
            "address inside libnickel.so.1 is classified as nickel");
    require(std::strcmp(callerModuleFromRanges(reinterpret_cast<void *>(kobaltFn),
                                               g_testNickelRange, g_testKobaltRange), "kobalt") == 0,
            "address inside libkobalt.so is classified as kobalt");
    require(std::strcmp(callerModuleFromRanges(reinterpret_cast<void *>(&test_self_can_suspend),
                                               g_testNickelRange, g_testKobaltRange), "other") == 0,
            "address outside nickel/kobalt is classified as other");

    require(*query.slot == nativeFn, "resolved GOT slot initially points to native canSuspend");
    require(describeSlotOwnerStd(*query.slot, nativeFn) == "native",
            "native slot owner is described as native");
    require(describeCanSuspendSlotsStd(kSym, reinterpret_cast<void *>(&test_self_can_suspend),
                                       nativeFn).find("libnickel.so.1=native") != std::string::npos,
            "slot map reports libnickel.so.1=native before patching");

    // Имитируем перехват слота со стороны Kobalt до установки нашего хука.
    unprotectSlotPage(query.slot);
    kobaltCfg(reinterpret_cast<CanSuspendCall>(nativeFn), false);
    *query.slot = reinterpret_cast<void *>(kobaltFn);
    const std::string foreignOwner = describeSlotOwnerStd(*query.slot, nativeFn);
    require(foreignOwner.find("libkobalt.so") != std::string::npos,
            "foreign slot owner identifies libkobalt.so");
    require(describeCanSuspendSlotsStd(kSym, reinterpret_cast<void *>(&test_self_can_suspend),
                                       nativeFn).find("libnickel.so.1=foreign") != std::string::npos,
            "slot map reports libnickel.so.1=foreign when Kobalt owns the slot");

    // Ставим наш хук поверх Kobalt с сохранением цепочки через hookChainAfterPatch.
    void *previousOwner = *query.slot;
    g_testChain = reinterpret_cast<CanSuspendCall>(hookChainAfterPatch(
        previousOwner, reinterpret_cast<void *>(&test_self_can_suspend), nativeFn, nullptr));
    require(g_testChain == kobaltFn, "hook chain preserves foreign Kobalt hook");
    *query.slot = reinterpret_cast<void *>(&test_self_can_suspend);

    require(describeCanSuspendSlotsStd(kSym, reinterpret_cast<void *>(&test_self_can_suspend),
                                       nativeFn).find("libnickel.so.1=self") != std::string::npos,
            "slot map reports libnickel.so.1=self after installing our hook");

    // Вызов из libnickel идёт в наш хук (caller=nickel), затем в Kobalt (запрещает сон).
    g_lastCallerKind = nullptr;
    require(!pollFn(&dummyManager) && g_lastCallerKind && std::strcmp(g_lastCallerKind, "nickel") == 0,
            "PLT call from libnickel hits our hook with caller=nickel and respects Kobalt refusal");

    // Когда Kobalt разрешает сон, решение определяется нашим StandbyGuard.
    kobaltCfg(reinterpret_cast<CanSuspendCall>(nativeFn), true);
    require(pollFn(&dummyManager), "when both Kobalt and StandbyGuard allow, suspend is allowed");
    {
        StandbyGuard guard;
        require(!pollFn(&dummyManager), "active StandbyGuard blocks suspend through real GOT hook");
    }
    require(pollFn(&dummyManager), "releasing StandbyGuard restores suspend permission");

    *query.slot = nativeFn;
    g_testChain = nullptr;
    ::dlclose(kobalt);
    ::dlclose(nickel);
}

int main(int argc, char **argv) {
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
    require(!suspendOccurred(5000, 5200), "small divergence is not a sleep");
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

    require(argc == 3, "expected fake libnickel.so.1 and libkobalt.so paths");
    testElfGotLookup(argv[1], argv[2]);

    std::cout << "Standby guard tests passed\n";
}
