// AmigaOS Domain B gamepad driver for xbox360w.class (Poseidon / Neptune).
//
// Reads the full Xbox 360 pad state (analog sticks, analog triggers, all 15
// buttons, and lowlevel port mapping) from the public SignalSemaphore
// "xbox360w.state" published by xbox360w.class (Developer/xbox360w.h).
// Does not require Poseidon SDK headers — only standard Exec semaphores.
#include "input/amiga_pad_drivers.h"
#include "port/sys.h"

#include <stddef.h>
#include <string.h>

// AmigaOS headers last (AGENTS.md 68k/libnix rules).
#include <exec/semaphores.h>
#include <exec/types.h>
#include <proto/exec.h>

namespace {

#define XB360W_SEMNAME "xbox360w.state"
#define XB360W_VERSION 1
#define XB360W_NUMPADS 4

struct XB360WPad {
    UBYTE connected;
    UBYTE port;               /* lowlevel port 0..3, 0xff = not mapped */
    UWORD buttons;            /* XB360W_* */
    UBYTE lt, rt;             /* triggers 0..255 */
    UBYTE rumble_l, rumble_r; /* motor strength 0..255 */
    WORD lx, ly;              /* left stick, -32768..32767, up is positive */
    WORD rx, ry;              /* right stick */
    ULONG packets;            /* input reports received */
};

struct XB360WState {
    struct SignalSemaphore sem;
    UWORD version;
    UWORD numpads;
    char name[32];
    struct XB360WPad pad[XB360W_NUMPADS];
};

// Pin the cross-binary ABI layout against Developer/xbox360w.h (AGENTS.md rule 7).
static_assert(sizeof(struct XB360WPad) == 20, "XB360WPad ABI size mismatch");
static_assert(offsetof(struct XB360WState, pad) == 82, "XB360WState.pad ABI offset mismatch");

int s_slotToHw[AMIGA_PAD_MAX_PADS] = { -1, -1, -1, -1 };
uint8_t s_lastLow[XB360W_NUMPADS] = {};
uint8_t s_lastHigh[XB360W_NUMPADS] = {};
bool s_seenSemaphore = false;
uint32_t s_lastProbeMs = 0;
bool s_probedOnce = false;
const uint32_t kProbeIntervalMs = 500;

int Init(void)
{
    for (int i = 0; i < AMIGA_PAD_MAX_PADS; i++)
        s_slotToHw[i] = -1;
    memset(s_lastLow, 0, sizeof(s_lastLow));
    memset(s_lastHigh, 0, sizeof(s_lastHigh));
    s_seenSemaphore = false;
    s_lastProbeMs = 0;
    s_probedOnce = false;

    // Probe once at startup for logging, but keep the driver active so hot-plug
    // (loading xbox360w.class or plugging the receiver after launch) works.
    Forbid();
    struct SignalSemaphore *sem = FindSemaphore((STRPTR)XB360W_SEMNAME);
    Permit();
    if (sem != NULL) {
        s_seenSemaphore = true;
        Sys_Log("input: xbox360w driver ready (semaphore found)");
    }
    return 1;
}

void SetRumbleHw(int hw, uint8_t low, uint8_t high)
{
    if (hw < 0 || hw >= XB360W_NUMPADS)
        return;
    if (s_lastLow[hw] == low && s_lastHigh[hw] == high)
        return;

    struct XB360WState *st = NULL;
    Forbid();
    st = (struct XB360WState *)FindSemaphore((STRPTR)XB360W_SEMNAME);
    if (st != NULL)
        ObtainSemaphore(&st->sem);
    Permit();

    if (st != NULL) {
        if (st->version >= XB360W_VERSION && hw < (int)st->numpads && hw < XB360W_NUMPADS) {
            st->pad[hw].rumble_l = low;
            st->pad[hw].rumble_r = high;
            s_lastLow[hw] = low;
            s_lastHigh[hw] = high;
        }
        ReleaseSemaphore(&st->sem);
    }
}

void Shutdown(void)
{
    for (int hw = 0; hw < XB360W_NUMPADS; hw++) {
        if (s_lastLow[hw] != 0 || s_lastHigh[hw] != 0)
            SetRumbleHw(hw, 0, 0);
    }
    for (int i = 0; i < AMIGA_PAD_MAX_PADS; i++)
        s_slotToHw[i] = -1;
}

int Poll(AmigaPadState *out_pads, int max_pads)
{
    if (out_pads == NULL || max_pads <= 0)
        return 0;

    // When xbox360w.class is not currently resident, throttle semaphore probes
    // to 500 ms so there is no per-frame Forbid() overhead on systems without it.
    if (!s_seenSemaphore) {
        uint32_t now = Sys_GetTicks();
        if (s_probedOnce && (uint32_t)(now - s_lastProbeMs) < kProbeIntervalMs)
            return 0;
        s_probedOnce = true;
        s_lastProbeMs = now;
    }

    struct XB360WPad snapshot[XB360W_NUMPADS];
    char name[32];
    int numpads = 0;
    bool ok = false;

    // Never cache the semaphore pointer across polls: xbox360w.class removes it
    // when expunged.
    struct XB360WState *st = NULL;
    Forbid();
    st = (struct XB360WState *)FindSemaphore((STRPTR)XB360W_SEMNAME);
    if (st != NULL)
        ObtainSemaphoreShared(&st->sem);
    Permit();

    if (st != NULL) {
        if (st->version >= XB360W_VERSION) {
            numpads = st->numpads < XB360W_NUMPADS ? (int)st->numpads : XB360W_NUMPADS;
            memcpy(snapshot, st->pad, (size_t)numpads * sizeof(struct XB360WPad));
            memcpy(name, st->name, sizeof(name));
            name[sizeof(name) - 1] = '\0';
            ok = true;
        }
        ReleaseSemaphore(&st->sem);
    }

    if (!ok) {
        if (st == NULL && s_seenSemaphore) {
            s_seenSemaphore = false;
            s_lastProbeMs = Sys_GetTicks();
            s_probedOnce = true;
            memset(s_lastLow, 0, sizeof(s_lastLow));
            memset(s_lastHigh, 0, sizeof(s_lastHigh));
        }
        return 0;
    }

    if (!s_seenSemaphore) {
        s_seenSemaphore = true;
        Sys_Log("input: xbox360w semaphore detected");
    }

    int count = 0;
    for (int hw = 0; hw < numpads && count < max_pads; hw++) {
        if (!snapshot[hw].connected) {
            // Clear cached rumble when a pad disconnects so reconnects resend cleanly.
            s_lastLow[hw] = 0;
            s_lastHigh[hw] = 0;
            continue;
        }
        AmigaPadXbox360WRaw raw;
        raw.connected = snapshot[hw].connected;
        raw.port = snapshot[hw].port;
        raw.buttons = snapshot[hw].buttons;
        raw.lt = snapshot[hw].lt;
        raw.rt = snapshot[hw].rt;
        raw.lx = snapshot[hw].lx;
        raw.ly = snapshot[hw].ly;
        raw.rx = snapshot[hw].rx;
        raw.ry = snapshot[hw].ry;

        AmigaPad_ConvertXbox360W(&raw, name, &out_pads[count]);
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
        SetRumbleHw(hw, low, high);
}

} // namespace

extern "C" const AmigaPadDriver g_amigaPadDriver_xbox360w = {
    "xbox360w",
    Init,
    Shutdown,
    Poll,
    SetRumble,
};
