/*
 * Ascension-R -- how finely the game's cloth is worked out (graphics.cloth, the game's own by default)
 *
 * The title moves its cloth with a Verlet simulation on the SPUs: nearly all of its General6 workload, which the main
 * thread waits for at the end of a frame. It cuts a frame into steps: four when it sets its pace, two to five after
 * that, whatever the frame rate is. Light has two a frame at most, lightest one. The time the steps cover stays the
 * same. Two steps leave the links of a cloth 0-4% longer on average, one 2-15%: that one hangs a little looser.
 *
 * One place of the title (scripts/ppu_hooks.json):
 *   0x002AACD8  a cloth's job is made: f1 the number of steps, about to be written for it.
 */
#include "ppu_recomp.h"
#include "ps3emu/ps3_settings.h"
#include "game_menu.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static volatile int s_most;     /* steps a frame at most; 0 the title's own */

extern "C" void gowa_cloth_steps(ppu_context* ctx, uint32_t)
{
    const int most = s_most;
    if (most && ctx->fpr[1] > most) ctx->fpr[1] = most;
}

extern "C" void gowa_cloth_changed(void)
{
    const char* s = ps3_settings_str("graphics", "cloth", "GOWA_CLOTH", "full");
    s_most = ps3_settings_ieq(s, "light") ? 2 : ps3_settings_ieq(s, "lightest") ? 1 : 0;
}

extern "C" void gowa_cloth_start(void)
{
    gowa_cloth_changed();
    if (s_most) fprintf(stderr, "[gowa] cloth: %d step%s a frame at most\n", s_most, s_most > 1 ? "s" : "");
}
