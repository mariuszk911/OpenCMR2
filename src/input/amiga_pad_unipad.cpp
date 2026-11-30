// AmigaOS Domain B gamepad driver for unipad.class (Poseidon) /
// unipad.usbclass (Neptune), backed by third_party/unipad/unipad/unipad.h.
//
// Reads Xbox One/Series, Xbox 360, DualShock 3/4, and DualSense pads (full
// 16-bit sticks, 10-bit triggers, all buttons, lowlevel port mapping, and
// rumble via us_SetMotors) from the public Exec SignalSemaphore "unipad.state"
// with zero USB stack SDK dependency.
#include "input/amiga_pad_drivers.h"
#include "port/sys.h"

#include <stddef.h>
#include <string.h>

// AmigaOS / SDK headers last (AGENTS.md 68k/libnix rules).
#include <exec/semaphores.h>
#include <exec/types.h>
#include <proto/exec.h>
#include "unipad/unipad.h"

// Pin the cross-binary ABI layout against unipad/unipad.h (AGENTS.md rule 7).
static_assert(sizeof(struct UniPadInfo) == 28, "UniPadInfo ABI size mismatch");
static_assert(offsetof(struct UniPads, us_Pad) == 54, "UniPads.us_Pad ABI offset mismatch");
static_assert(offsetof(struct UniPads, us_Rumble) == 170, "UniPads.us_Rumble ABI offset mismatch");
static_assert(offsetof(struct UniPads, us_SetMotors) == 176, "UniPads.us_SetMotors ABI offset mismatch");
static_assert(offsetof(struct UniPads, us_PadType) == 182, "UniPads.us_PadType ABI offset mismatch");
static_assert(sizeof(struct UniPads) == 186, "UniPads ABI size mismatch");

namespace {

int s_slotToHw[AMIGA_PAD_MAX_PADS] = { -1, -1, -1, -1 };
uint8_t s_lastLow[UNIPADSTATE_PADS] = {};
uint8_t s_lastHigh[UNIPADSTATE_PADS] = {};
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
    // (loading unipad.class after launch) works cleanly.
    Forbid();
    struct SignalSemaphore *sem = FindSemaphore((STRPTR)UNIPADSTATE_NAME);
    Permit();
    if (sem != NULL) {
        s_seenSemaphore = true;
        Sys_Log("input: unipad driver ready (semaphore found)");
    }
    return 1;
}

void SetRumbleHw(int hw, uint8_t low, uint8_t high)
{
    if (hw < 0 || hw >= UNIPADSTATE_PADS)
        return;
    if (s_lastLow[hw] == low && s_lastHigh[hw] == high)
        return;

    // Never cache the semaphore pointer across calls; hold it shared across
    // us_SetMotors() so unipad.class cannot be expunged during the call.
    struct UniPads *st = NULL;
    Forbid();
    st = (struct UniPads *)FindSemaphore((STRPTR)UNIPADSTATE_NAME);
    if (st != NULL) {
        ObtainSemaphoreShared(&st->us_Sem);
        Permit();
        bool ext_layout_ok = (st->us_PadSize == sizeof(struct UniPadInfo) &&
                              st->us_NumPads == UNIPADSTATE_PADS);
        if (ext_layout_ok && st->us_Version >= 3 && st->us_SetMotors != NULL &&
            hw < UNIPADSTATE_PADS) {
            LONG ok = st->us_SetMotors((ULONG)hw, (ULONG)low, (ULONG)high, 0, 0);
            if (ok != 0 || (low == 0 && high == 0)) {
                s_lastLow[hw] = low;
                s_lastHigh[hw] = high;
            }
        }
        ReleaseSemaphore(&st->us_Sem);
    } else {
        Permit();
    }
}

void Shutdown(void)
{
    for (int hw = 0; hw < UNIPADSTATE_PADS; hw++) {
        if (s_lastLow[hw] != 0 || s_lastHigh[hw] != 0)
            SetRumbleHw(hw, 0, 0);
    }
    for (int i = 0; i < AMIGA_PAD_MAX_PADS; i++)
        s_slotToHw[i] = -1;
    s_seenSemaphore = false;
}

int Poll(AmigaPadState *out_pads, int max_pads)
{
    for (int i = 0; i < AMIGA_PAD_MAX_PADS; i++)
        s_slotToHw[i] = -1;

    if (out_pads == NULL || max_pads <= 0)
        return 0;

    // When unipad.class is not currently resident, throttle semaphore probes
    // to 500 ms so there is no per-frame Forbid() overhead on systems without it.
    if (!s_seenSemaphore) {
        uint32_t now = Sys_GetTicks();
        if (s_probedOnce && (uint32_t)(now - s_lastProbeMs) < kProbeIntervalMs)
            return 0;
        s_probedOnce = true;
        s_lastProbeMs = now;
    }

    struct UniPadInfo snapshot[UNIPADSTATE_PADS];
    uint8_t pad_types[UNIPADSTATE_PADS];
    int numpads = 0;
    uint16_t version = 0;
    uint8_t has_rumble = 0;
    bool ok = false;

    memset(snapshot, 0, sizeof(snapshot));
    memset(pad_types, UNIPADTYPE_XBOXONE, sizeof(pad_types));

    struct UniPads *st = NULL;
    Forbid();
    st = (struct UniPads *)FindSemaphore((STRPTR)UNIPADSTATE_NAME);
    if (st != NULL) {
        ObtainSemaphoreShared(&st->us_Sem);
        Permit();
        if (st->us_Version >= 1 && st->us_PadSize >= sizeof(struct UniPadInfo)) {
            version = st->us_Version;
            numpads = st->us_NumPads < UNIPADSTATE_PADS ? (int)st->us_NumPads : UNIPADSTATE_PADS;
            const uint8_t *base = (const uint8_t *)st->us_Pad;
            for (int i = 0; i < numpads; i++)
                memcpy(&snapshot[i], base + (size_t)i * (size_t)st->us_PadSize, sizeof(struct UniPadInfo));
            // Fields after us_Pad[] (v2+: us_Rumble, us_SetMotors, us_PadType) are at
            // compile-time offsets only when us_PadSize and us_NumPads match our ABI.
            bool ext_layout_ok = (st->us_PadSize == sizeof(struct UniPadInfo) &&
                                  st->us_NumPads == UNIPADSTATE_PADS);
            if (ext_layout_ok && version >= 3 && st->us_SetMotors != NULL && st->us_Rumble != 0)
                has_rumble = 1;
            if (ext_layout_ok && version >= 4) {
                for (int i = 0; i < numpads; i++)
                    pad_types[i] = st->us_PadType[i];
            }
            ok = true;
        }
        ReleaseSemaphore(&st->us_Sem);
    } else {
        Permit();
    }

    if (!ok) {
        if (s_seenSemaphore) {
            s_seenSemaphore = false;
            memset(s_lastLow, 0, sizeof(s_lastLow));
            memset(s_lastHigh, 0, sizeof(s_lastHigh));
        }
        s_lastProbeMs = Sys_GetTicks();
        s_probedOnce = true;
        return 0;
    }

    if (!s_seenSemaphore) {
        s_seenSemaphore = true;
        Sys_Log("input: unipad semaphore detected (v%u)", (unsigned)version);
    }

    // Clear cached rumble for every disconnected slot regardless of max_pads.
    for (int hw = 0; hw < numpads; hw++) {
        if (!snapshot[hw].up_Connected) {
            s_lastLow[hw] = 0;
            s_lastHigh[hw] = 0;
        }
    }

    int count = 0;
    for (int hw = 0; hw < numpads && count < max_pads; hw++) {
        if (!snapshot[hw].up_Connected)
            continue;

        AmigaPadUniPadRaw raw;
        raw.connected = snapshot[hw].up_Connected;
        raw.port = snapshot[hw].up_Port;
        raw.buttons = snapshot[hw].up_Buttons;
        raw.lt = snapshot[hw].up_LT;
        raw.rt = snapshot[hw].up_RT;
        raw.lt10 = snapshot[hw].up_LT10;
        raw.rt10 = snapshot[hw].up_RT10;
        raw.lx = snapshot[hw].up_LX;
        raw.ly = snapshot[hw].up_LY;
        raw.rx = snapshot[hw].up_RX;
        raw.ry = snapshot[hw].up_RY;
        raw.pad_type = pad_types[hw];
        raw.has_rumble = has_rumble;

        AmigaPad_ConvertUniPad(&raw, &out_pads[count]);
        out_pads[count].id = 0x55500000u | (uint32_t)hw;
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

extern "C" const AmigaPadDriver g_amigaPadDriver_unipad = {
    "unipad",
    Init,
    Shutdown,
    Poll,
    SetRumble,
};
