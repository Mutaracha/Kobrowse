#ifndef KOBROWSE_STANDBY_GUARD_H
#define KOBROWSE_STANDBY_GUARD_H

// Счётчик владельцев, а не общий флаг: две одновременные операции не снимают
// защиту друг друга (в Kobalt holdAwake — один флаг для проигрывателя сценариев).
// Пока счётчик не нулевой, Nickel получает отказ от canSuspend, то есть
// откладывает автоматический standby. Ручной сон, USB и выключение этим не
// задерживаются: их ведёт Nickel/Kobalt.
class StandbyGuard {
public:
    StandbyGuard();
    ~StandbyGuard();
    StandbyGuard(const StandbyGuard &) = delete;
    StandbyGuard &operator=(const StandbyGuard &) = delete;

    static int holders();
    // Страховка от утечки токена: дольше предела устройство не удерживается.
    static const long long limitMs = 30 * 60 * 1000;
    // Сколько миллисекунд длится текущее удержание; -1 — никто не удерживает.
    static long long heldMs();
    // Решение для хука Nickel: обычное разрешение && нет активных операций.
    static bool allowSuspend(bool nativeAllowed);

    // Инъекция часов для тестов; nullptr — монотонные часы процесса.
    static void setClockForTests(long long (*clock)());
    static long long nowMs();
};

#endif
