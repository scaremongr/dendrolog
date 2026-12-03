#pragma once

// Процессорное время ЭТОГО потока, нс — общая мера тестов на время (S-31).
//
// Настенное время растёт с нагрузкой машины и без нашей работы: на раннере
// CI сорок тестов идут параллельно, и проверка «событие ≤ 50 мс» или
// «A не дороже B ×1,2» по настенному времени срывается шумом (S-31 —
// field_source, затем schema_edit и keyed_schema). Процессорное время потока
// — работа самого потока: от нагрузки почти не зависит, а лишний проход или
// медленный код в нём видно так же.
//
// Linux / Unix — CLOCK_THREAD_CPUTIME_ID. Windows — QueryThreadCycleTime
// (циклы, засчитанные потоку; точно, в отличие от GetThreadTimes с шагом в
// тик таймера ~15,6 мс, которого не хватает замерам в единицы миллисекунд),
// переведённые в нс частотой TSC: её один раз калибрует пара настенных часов
// (QueryPerformanceCounter и __rdtsc — оба от нагрузки не зависят). Не x86 —
// GetThreadTimes.
#include <QtGlobal>

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#if defined(_M_X64) || defined(_M_IX86)
#include <intrin.h>
#define DENDRO_THREAD_CYCLES 1
#endif
#else
#include <ctime>
#endif

namespace testtime {

#if defined(DENDRO_THREAD_CYCLES)
/// Циклов TSC в наносекунде, калибруется один раз (~20 мс настенного времени).
inline double tscPerNs()
{
    static const double rate = [] {
        LARGE_INTEGER freq, q0, q1;
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&q0);
        const unsigned long long c0 = __rdtsc();
        do {
            QueryPerformanceCounter(&q1);
        } while (double(q1.QuadPart - q0.QuadPart) * 1e3 / double(freq.QuadPart) < 20.0);
        const unsigned long long c1 = __rdtsc();
        const double ns = double(q1.QuadPart - q0.QuadPart) * 1e9 / double(freq.QuadPart);
        return ns > 0 ? double(c1 - c0) / ns : 1.0;
    }();
    return rate;
}
#endif

inline qint64 threadCpuNs()
{
#if defined(DENDRO_THREAD_CYCLES)
    const double rate = tscPerNs();   // калибровка — до чтения циклов, не внутри замера
    ULONG64 cycles = 0;
    if (!QueryThreadCycleTime(GetCurrentThread(), &cycles))
        return 0;
    return qint64(double(cycles) / rate);
#elif defined(Q_OS_WIN)
    FILETIME created, exited, kernel, user;
    if (!GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user))
        return 0;
    const auto ticks = [](const FILETIME& t) {
        return (qint64(t.dwHighDateTime) << 32) | qint64(t.dwLowDateTime);
    };
    return (ticks(kernel) + ticks(user)) * 100;
#else
    timespec t{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return qint64(t.tv_sec) * 1000000000 + t.tv_nsec;
#endif
}

} // namespace testtime
