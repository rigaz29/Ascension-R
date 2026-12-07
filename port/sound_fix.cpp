/*
 * Ascension-R -- the sound engine's shutdown, woken up (issue #67)
 *
 * The title's sound engine runs two threads: a driver that sends an event to the client's port every period
 * (sys_event_port_send at 0x0065FE34), and a client (func_00660948) that waits on its queue with no time limit, runs
 * the callbacks the event names, and looks at the engine's state only then: it goes on while the state's two low bits
 * are 3. The driver looks at the state right after each send and ends when they are not.
 *
 * func_0065FAD0 shuts the engine down (going back from Multi-Player to the main menu, among others): it clears the
 * running bit (func_0066338C) and joins the client. If the client took the driver's last event and looked at the
 * state before the clear, and the driver looked after it, the driver is gone and the client waits for an event that
 * no one sends: the join never ends and the game freezes on its loading screen. On a PS3 the driver looks at the
 * state before the client it woke has run; on Windows the woken thread often runs first, and the window opens.
 *
 * So, after the clear (0x0065FB2C, r31 the engine), one event more to the client's port ([engine + 0x58]), with no
 * callbacks to run (data1 0): the client looks at the state and ends. When it has ended already, the event stays in
 * a queue that is destroyed right after; a port already gone answers ESRCH, and nothing changes.
 */
#include "ppu_recomp.h"
#include <stdint.h>
#include <stdio.h>

extern "C" int64_t sys_event_port_send(ppu_context* ctx);

extern "C" void gowa_sound_stop(ppu_context* ctx, uint32_t)
{
    const uint32_t engine = (uint32_t)ctx->gpr[31];
    if (!engine) return;
    const uint32_t port = vm_read32(engine + 0x58);
    if (port == 0xFFFFFFFFu || port == 0) return;
    uint64_t keep[4];
    for (int i = 0; i < 4; i++) keep[i] = ctx->gpr[3 + i];
    ctx->gpr[3] = port;
    ctx->gpr[4] = 0;   /* data1: no callbacks */
    ctx->gpr[5] = 0;
    ctx->gpr[6] = 0;
    const int64_t rc = sys_event_port_send(ctx);
    const int64_t rc32 = (int32_t)ctx->gpr[3];
    for (int i = 0; i < 4; i++) ctx->gpr[3 + i] = keep[i];
    fprintf(stderr, "[sound] the sound engine stops: one more event to its client's port %u (0x%llX)\n", port,
            (unsigned long long)(rc ? rc : rc32));
}
