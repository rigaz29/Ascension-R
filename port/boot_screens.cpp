/*
 * Ascension-R -- no screens before the opening movie
 *
 * The title shows the screens INTRO/BOOT_<id>.TXT lists (the copyright notice, the Sony and Santa Monica logos, the
 * online terms), some 20 s, before its opening movie. func_00418E98 reads the list and takes it apart word by word;
 * at 0x00419010 r3 is the first one. Without one the list is empty, the title's own case of nothing to show, and it
 * goes on to the loading screen. The movie still plays.
 *
 * GOWA_BOOT_SCREENS=1 shows them.
 */
#include "ppu_recomp.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

extern "C" void gowa_boot_screens(ppu_context* ctx, uint32_t)
{
    const char* v = getenv("GOWA_BOOT_SCREENS");
    if (!v || !*v || !strcmp(v, "0")) ctx->gpr[3] = 0;
}
