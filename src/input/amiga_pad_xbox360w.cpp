// AmigaOS Domain B gamepad driver for xbox360w.class (Poseidon) /
// xbox360w.usbclass (Neptune), backed by the official xbox360w helper SDK
// (third_party/xbox360w/include/xbox360w_sdk.h).
//
// Reads the full Xbox 360 / wired Xbox One pad state (analog sticks, analog
// triggers, all 15 buttons, lowlevel port mapping, and dual-motor rumble) via
// the public Exec SignalSemaphore "xbox360w.state" with zero USB stack SDK
// dependency.
#include "input/amiga_pad_drivers.h"
#include "port/sys.h"

#include <stddef.h>
#include <string.h>

// AmigaOS / SDK headers last (AGENTS.md 68k/libnix rules).
#include "xbox360w_sdk.h"

// Pin the cross-binary ABI layout against xbox360w.h (AGENTS.md rule 7).
static_assert(sizeof(struct XB360WPad) == 20, "XB360WPad ABI size mismatch");
static_assert(offsetof(struct XB360WState, pad) == 82, "XB360WState.pad ABI offset mismatch");
static_assert(sizeof(struct XB360WState) == 162, "XB360WState ABI size mismatch");

namespace {

struct XB360WContext s_ctx;
int s_slotToHw[AMIGA_PAD_MAX_PADS] = { -1, -1, -1, -1 };
bool s_wasAvailable = false;
const ULONG kProbeIntervalMs = 500;

int Init(void)
{
    for (int i = 0; i < AMIGA_PAD_MAX_PADS; i++)
        s_slotToHw[i] = -1;

    // Initialize context and perform a single non-blocking probe. Keep the
    // driver active even if xbox360w is not loaded yet so hot-plug works.
    xb360w_init(&s_ctx);
    s_wasAvailable = (s_ctx.available != FALSE);
    if (s_wasAvailable)
        Sys_Log("input: xbox360w driver ready (semaphore found)");
    return 1;
}

void Shutdown(void)
{
    // Stops any active rumble motors written through s_ctx and clears state.
    xb360w_shutdown(&s_ctx);
    for (int i = 0; i < AMIGA_PAD_MAX_PADS; i++)
        s_slotToHw[i] = -1;
    s_wasAvailable = false;
}

int Poll(AmigaPadState *out_pads, int max_pads)
{
    for (int i = 0; i < AMIGA_PAD_MAX_PADS; i++)
        s_slotToHw[i] = -1;

    if (out_pads == NULL || max_pads <= 0)
        return 0;

    // When xbox360w is not resident, throttle FindSemaphore() probes to 500 ms
    // so there is no per-frame Forbid() overhead on systems without it.
    if (!xb360w_poll_ex(&s_ctx, (ULONG)Sys_GetTicks(), kProbeIntervalMs)) {
        s_wasAvailable = false;
        return 0;
    }

    if (!s_wasAvailable) {
        s_wasAvailable = true;
        Sys_Log("input: xbox360w semaphore detected");
    }

    int count = 0;
    for (int hw = 0; hw < XB360W_NUMPADS && count < max_pads; hw++) {
        const struct XB360WPad *p = xb360w_get_pad(&s_ctx, hw);
        if (p == NULL)
            continue;

        AmigaPadXbox360WRaw raw;
        raw.connected = p->connected;
        raw.port = p->port;
        raw.buttons = p->buttons;
        raw.lt = p->lt;
        raw.rt = p->rt;
        raw.lx = p->lx;
        raw.ly = p->ly;
        raw.rx = p->rx;
        raw.ry = p->ry;

        AmigaPad_ConvertXbox360W(&raw, s_ctx.name, &out_pads[count]);
        out_pads[count].id = 0x36000000u | (uint32_t)hw;
        if (count < AMIGA_PAD_MAX_PADS)
            s_slotToHw[count] = hw;
        count++;
    }
    return count;
}

void SetRumble(int slot, uint8_t low, uint8_t high)
{
    if (slot < 0 || slot >= AMIGA_PAD_MAX_PADS)
        return;
    int hw = s_slotToHw[slot];
    if (hw >= 0)
        xb360w_set_rumble(&s_ctx, hw, (UBYTE)low, (UBYTE)high);
}

} // namespace

extern "C" const AmigaPadDriver g_amigaPadDriver_xbox360w = {
    "xbox360w",
    Init,
    Shutdown,
    Poll,
    SetRumble,
};
