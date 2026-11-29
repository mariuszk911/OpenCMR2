// AmigaOS Domain B gamepad driver for lowlevel.library (V40+) with
// Poseidon/Neptune lowlevel_ext.h analog and rumble extensions.
//
// Serves as the fallback driver behind xbox360w: supports CD32 pads,
// Poseidon/Neptune hid.class analogue pads (JP_TYPE_ANALOGUE /
// JP_ANALOGUE_PORT_MAGIC) plus rumble tags (SJA_RumbleSetSlowMotor /
// SJA_RumbleSetFastMotor / SJA_RumbleOff), and passive DB9 joysticks (reported
// only after first non-zero input so an empty port does not create a phantom
// gamepad profile). Port 0 (mouse port) is skipped to avoid disturbing the
// Workbench right mouse button via ReadJoyPort(0) autosense.
#include "input/amiga_pad_drivers.h"
#include "port/sys.h"

#include <string.h>

// AmigaOS headers last (AGENTS.md 68k/libnix rules).
#include <exec/libraries.h>
#include <exec/types.h>
#include <libraries/lowlevel.h>
#include <utility/tagitem.h>
#include <proto/exec.h>
#include <proto/lowlevel.h>

// Verify our portable lowlevel bit constants in amiga_pad_core.cpp match the NDK.
static_assert(JP_TYPE_MASK == 0xF0000000u, "JP_TYPE_MASK mismatch");
static_assert(JP_TYPE_GAMECTLR == (1u << 28), "JP_TYPE_GAMECTLR mismatch");
static_assert(JP_TYPE_JOYSTK == (3u << 28), "JP_TYPE_JOYSTK mismatch");
static_assert(JPF_JOY_UP == (1u << 3), "JPF_JOY_UP mismatch");
static_assert(JPF_JOY_DOWN == (1u << 2), "JPF_JOY_DOWN mismatch");
static_assert(JPF_JOY_LEFT == (1u << 1), "JPF_JOY_LEFT mismatch");
static_assert(JPF_JOY_RIGHT == (1u << 0), "JPF_JOY_RIGHT mismatch");
static_assert(JPF_BUTTON_BLUE == (1u << 23), "JPF_BUTTON_BLUE mismatch");
static_assert(JPF_BUTTON_RED == (1u << 22), "JPF_BUTTON_RED mismatch");
static_assert(JPF_BUTTON_YELLOW == (1u << 21), "JPF_BUTTON_YELLOW mismatch");
static_assert(JPF_BUTTON_GREEN == (1u << 20), "JPF_BUTTON_GREEN mismatch");
static_assert(JPF_BUTTON_FORWARD == (1u << 19), "JPF_BUTTON_FORWARD mismatch");
static_assert(JPF_BUTTON_REVERSE == (1u << 18), "JPF_BUTTON_REVERSE mismatch");
static_assert(JPF_BUTTON_PLAY == (1u << 17), "JPF_BUTTON_PLAY mismatch");

// Constants from Poseidon/Neptune <libraries/lowlevel_ext.h> (Chris Hodges, 2004).
// Not shipped in NDK 3.2; pinned directly here.
static const ULONG kJpAnaloguePortMagic   = (1UL << 16);
static const ULONG kSjaRumbleSetSlowMotor = (SJA_Dummy + 100);
static const ULONG kSjaRumbleSetFastMotor = (SJA_Dummy + 101);
static const ULONG kSjaRumbleOff          = (SJA_Dummy + 102);

// Global library base used by <proto/lowlevel.h>.
struct Library *LowLevelBase = NULL;

namespace {

// Scan joystick/USB ports 1, 2, 3 (skip port 0 = mouse port).
const int kPortOrder[3] = { 1, 2, 3 };

int s_slotToPort[AMIGA_PAD_MAX_PADS] = { -1, -1, -1, -1 };
uint8_t s_lastLow[4] = {};
uint8_t s_lastHigh[4] = {};
uint8_t s_joystkSeenInput[4] = {};

void SetRumblePort(int port, uint8_t low, uint8_t high)
{
    if (LowLevelBase == NULL || port < 0 || port >= 4)
        return;
    if (s_lastLow[port] == low && s_lastHigh[port] == high)
        return;

    if (low == 0 && high == 0) {
        // Poseidon's hid.class only stops motors when SJA_RumbleOff is non-zero;
        // also explicitly zero both motors for drivers that handle the motor tags.
        struct TagItem tags[4] = {
            { kSjaRumbleSetSlowMotor, 0 },
            { kSjaRumbleSetFastMotor, 0 },
            { kSjaRumbleOff, TRUE },
            { TAG_DONE, 0 }
        };
        SetJoyPortAttrsA((ULONG)port, tags);
    } else {
        struct TagItem tags[3] = {
            { kSjaRumbleSetSlowMotor, (ULONG)low },
            { kSjaRumbleSetFastMotor, (ULONG)high },
            { TAG_DONE, 0 }
        };
        SetJoyPortAttrsA((ULONG)port, tags);
    }
    s_lastLow[port] = low;
    s_lastHigh[port] = high;
}

int Init(void)
{
    for (int i = 0; i < AMIGA_PAD_MAX_PADS; i++)
        s_slotToPort[i] = -1;
    memset(s_lastLow, 0, sizeof(s_lastLow));
    memset(s_lastHigh, 0, sizeof(s_lastHigh));
    memset(s_joystkSeenInput, 0, sizeof(s_joystkSeenInput));

    LowLevelBase = OpenLibrary((STRPTR)"lowlevel.library", 40);
    if (LowLevelBase == NULL) {
        Sys_Log("input: lowlevel.library v40+ not available");
        return 0;
    }
    Sys_Log("input: lowlevel driver ready (v%u.%u)",
            (unsigned)LowLevelBase->lib_Version, (unsigned)LowLevelBase->lib_Revision);
    return 1;
}

void Shutdown(void)
{
    if (LowLevelBase != NULL) {
        for (int p = 0; p < 4; p++) {
            if (s_lastLow[p] != 0 || s_lastHigh[p] != 0)
                SetRumblePort(p, 0, 0);
        }
        CloseLibrary(LowLevelBase);
        LowLevelBase = NULL;
    }
    for (int i = 0; i < AMIGA_PAD_MAX_PADS; i++)
        s_slotToPort[i] = -1;
}

int Poll(AmigaPadState *out_pads, int max_pads)
{
    if (LowLevelBase == NULL || out_pads == NULL || max_pads <= 0)
        return 0;

    int count = 0;
    for (int i = 0; i < 3 && count < max_pads; i++) {
        int port = kPortOrder[i];
        ULONG digital = ReadJoyPort((ULONG)port);
        ULONG analog = ReadJoyPort((ULONG)(kJpAnaloguePortMagic | (ULONG)port));

        // A passive DB9 port returns JP_TYPE_JOYSTK even when nothing is plugged in.
        // Only treat JP_TYPE_JOYSTK as connected once it has produced real input.
        bool is_plain_joystk = ((digital & JP_TYPE_MASK) == JP_TYPE_JOYSTK) &&
                               ((analog & JP_TYPE_MASK) != (14UL << 28));
        if (is_plain_joystk) {
            if ((digital & (JP_DIRECTION_MASK | JP_BUTTON_MASK)) != 0)
                s_joystkSeenInput[port] = 1;
            if (!s_joystkSeenInput[port])
                continue;
        }

        if (AmigaPad_ConvertLowLevel(port, (uint32_t)digital, (uint32_t)analog, &out_pads[count])) {
            if (count < AMIGA_PAD_MAX_PADS)
                s_slotToPort[count] = port;
            count++;
        }
    }
    return count;
}

void SetRumble(int slot, uint8_t low, uint8_t high)
{
    if (slot < 0 || slot >= AMIGA_PAD_MAX_PADS)
        return;
    int port = s_slotToPort[slot];
    if (port >= 0)
        SetRumblePort(port, low, high);
}

} // namespace

extern "C" const AmigaPadDriver g_amigaPadDriver_lowlevel = {
    "lowlevel",
    Init,
    Shutdown,
    Poll,
    SetRumble,
};
