/*
 * Ascension-R -- the CPU check
 *
 * The game's code is built for AVX2 and FMA3, or for AVX alone (port/kit/avx_only.h): the Kit builds what this PC's CPU
 * has, a build with the game's code in the program is for one of them (CMakeLists.txt, PORT_AVX2). Some of that code runs
 * in static constructors, so this is the exe's entry point: it comes ahead of the C runtime. A CPU that will not do gets
 * a message instead of an illegal instruction. Built without either, like the rest of the port's own files.
 */
#include <windows.h>
#include <intrin.h>

int mainCRTStartup(void* peb);

static int cpu_look(void)
{
    int r[4];
    __cpuid(r, 0);
    const int leaves = r[0];
    if (leaves < 1) return 0;
    __cpuid(r, 1);
    const int need = (1 << 27) | (1 << 28);               /* OSXSAVE, AVX */
    if ((r[2] & need) != need) return 0;
    unsigned lo, hi;
    __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
    if ((lo & 6) != 6) return 0;                          /* Windows saves the YMM registers */
    if (!(r[2] & (1 << 12)) || leaves < 7) return 1;      /* FMA3 */
    __cpuidex(r, 7, 0);
    return r[1] & (1 << 5) ? 2 : 1;                       /* AVX2 */
}

/* 2: AVX2 and FMA3, 1: AVX without one of them, 0: neither. GOWA_CPU=avx or none: as if on such a CPU, for tests. */
int gowa_cpu_kind(void)
{
    static int kind = -1;
    if (kind < 0) {
        wchar_t v[8];
        int k = cpu_look();
        const DWORD n = GetEnvironmentVariableW(L"GOWA_CPU", v, 8);
        if (n == 3 && !lstrcmpiW(v, L"avx") && k > 1) k = 1;
        if (n == 4 && !lstrcmpiW(v, L"none")) k = 0;
        kind = k;
    }
    return kind;
}

int gowa_entry(void* peb)
{
#if defined(PORT_GAME_MODULE) || defined(PORT_AVX_ONLY)
    if (gowa_cpu_kind() < 1) {
        MessageBoxW(NULL, L"Ascension-R needs a CPU with AVX, and this PC's does not have it.",
                    L"Ascension-R", MB_OK | MB_ICONERROR);
        ExitProcess(1);
    }
#else
    if (gowa_cpu_kind() < 2) {
        MessageBoxW(NULL, L"This build of Ascension-R needs a CPU with AVX2 and FMA3, and this PC's does not have them.",
                    L"Ascension-R", MB_OK | MB_ICONERROR);
        ExitProcess(1);
    }
#endif
    return mainCRTStartup(peb);
}
