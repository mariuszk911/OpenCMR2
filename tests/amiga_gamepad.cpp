// Host unit tests for the Amiga gamepad driver manager, analog/digital
// action engine, packet converters (unipad, xbox360w, lowlevel), stable ID
// player mapping across unplugs, capture swaps, rumble routing/fade, and
// controls.amiga [gamepad] serialization.
#include "input/amiga_pad.h"
#include "input/amiga_pad_drivers.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {

int s_failures = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
            s_failures++;                                                        \
        }                                                                        \
    } while (0)

// ---- Mock drivers for manager testing ---------------------------------------

AmigaPadState s_mockXbPads[AMIGA_PAD_MAX_PADS];
int s_mockXbCount = 0;
int s_mockXbInitCalls = 0;
int s_mockXbShutdownCalls = 0;
uint8_t s_mockXbRumbleLow = 0;
uint8_t s_mockXbRumbleHigh = 0;
int s_mockXbRumbleSlot = -1;

int MockXbInit(void) { s_mockXbInitCalls++; return 1; }
void MockXbShutdown(void) { s_mockXbShutdownCalls++; }
int MockXbPoll(AmigaPadState *out, int max_pads)
{
    int n = s_mockXbCount < max_pads ? s_mockXbCount : max_pads;
    for (int i = 0; i < n; i++)
        out[i] = s_mockXbPads[i];
    return n;
}
void MockXbRumble(int slot, uint8_t low, uint8_t high)
{
    s_mockXbRumbleSlot = slot;
    s_mockXbRumbleLow = low;
    s_mockXbRumbleHigh = high;
}

AmigaPadState s_mockLlPads[AMIGA_PAD_MAX_PADS];
int s_mockLlCount = 0;
int s_mockLlInitCalls = 0;
int s_mockLlShutdownCalls = 0;
uint8_t s_mockLlRumbleLow = 0;
uint8_t s_mockLlRumbleHigh = 0;
int s_mockLlRumbleSlot = -1;

int MockLlInit(void) { s_mockLlInitCalls++; return 1; }
void MockLlShutdown(void) { s_mockLlShutdownCalls++; }
int MockLlPoll(AmigaPadState *out, int max_pads)
{
    int n = s_mockLlCount < max_pads ? s_mockLlCount : max_pads;
    for (int i = 0; i < n; i++)
        out[i] = s_mockLlPads[i];
    return n;
}
void MockLlRumble(int slot, uint8_t low, uint8_t high)
{
    s_mockLlRumbleSlot = slot;
    s_mockLlRumbleLow = low;
    s_mockLlRumbleHigh = high;
}

AmigaPadState s_mockUpPads[AMIGA_PAD_MAX_PADS];
int s_mockUpCount = 0;
int s_mockUpInitCalls = 0;
int s_mockUpShutdownCalls = 0;
uint8_t s_mockUpRumbleLow = 0;
uint8_t s_mockUpRumbleHigh = 0;
int s_mockUpRumbleSlot = -1;

int MockUpInit(void) { s_mockUpInitCalls++; return 1; }
void MockUpShutdown(void) { s_mockUpShutdownCalls++; }
int MockUpPoll(AmigaPadState *out, int max_pads)
{
    int n = s_mockUpCount < max_pads ? s_mockUpCount : max_pads;
    for (int i = 0; i < n; i++)
        out[i] = s_mockUpPads[i];
    return n;
}
void MockUpRumble(int slot, uint8_t low, uint8_t high)
{
    s_mockUpRumbleSlot = slot;
    s_mockUpRumbleLow = low;
    s_mockUpRumbleHigh = high;
}

const AmigaPadDriver kMockUniPad = { "unipad", MockUpInit, MockUpShutdown, MockUpPoll, MockUpRumble };
const AmigaPadDriver kMockXbox = { "xbox360w", MockXbInit, MockXbShutdown, MockXbPoll, MockXbRumble };
const AmigaPadDriver kMockLowLevel = { "lowlevel", MockLlInit, MockLlShutdown, MockLlPoll, MockLlRumble };

void TestAxisMath(void)
{
    // Deadzone + saturation scaling
    CHECK(AmigaPad_ScaleAxis(0, 10, 90) == 0);
    CHECK(AmigaPad_ScaleAxis(INPUT_FULL * 10 / 100, 10, 90) == 0);
    CHECK(AmigaPad_ScaleAxis(INPUT_FULL * 50 / 100, 10, 90) == INPUT_FULL / 2);
    CHECK(AmigaPad_ScaleAxis(INPUT_FULL * 90 / 100, 10, 90) == INPUT_FULL);
    CHECK(AmigaPad_ScaleAxis(INPUT_FULL, 10, 90) == INPUT_FULL);

    // Steering curve: 0% is linear, 100% is cubic (1/8 at half deflection)
    CHECK(AmigaPad_ApplyCurve(INPUT_FULL / 2, 0) == INPUT_FULL / 2);
    CHECK(AmigaPad_ApplyCurve(INPUT_FULL / 2, 100) == INPUT_FULL / 8);
    CHECK(AmigaPad_ApplyCurve(INPUT_FULL, 100) == INPUT_FULL);
    CHECK(AmigaPad_ApplyCurve(0, 100) == 0);

    // Square stick: pure cardinal axis unchanged, 45-degree diagonal hits full lock
    CHECK(AmigaPad_SquareStickAxis(0, 0) == 0);
    CHECK(AmigaPad_SquareStickAxis(32767, 0) == 32767);
    CHECK(AmigaPad_SquareStickAxis(-32767, 0) == -32767);
    int16_t diag = AmigaPad_SquareStickAxis(23170, 23170); // ~0.7071 of 32767
    CHECK(diag >= 32760);
}

void TestPacketConverters(void)
{
    // xbox360w conversion: Y inverted to SDL convention, triggers scaled to 0..32767
    AmigaPadXbox360WRaw xb = {};
    xb.connected = 1;
    xb.port = 1;
    xb.buttons = 0x1000u | 0x0200u | 0x0001u | 0x0400u; // A, RB, DPAD_UP, GUIDE
    xb.lt = 128;
    xb.rt = 255;
    xb.lx = -16384;
    xb.ly = 32767;  // up in xbox360w
    xb.rx = 1000;
    xb.ry = -32768; // down in xbox360w (tests safe negation without int16 overflow)

    AmigaPadState pad;
    AmigaPad_ConvertXbox360W(&xb, "Xbox 360 Controller", &pad);
    CHECK(pad.connected == 1);
    CHECK(pad.lowlevel_port == 1);
    CHECK((pad.caps & AMIGA_PAD_CAP_ANALOG_STICK) != 0);
    CHECK((pad.caps & AMIGA_PAD_CAP_ANALOG_TRIGGERS) != 0);
    CHECK((pad.caps & AMIGA_PAD_CAP_RUMBLE) != 0);
    CHECK((pad.buttons & AMIGA_PAD_BIT(AMIGA_PAD_BTN_A)) != 0);
    CHECK((pad.buttons & AMIGA_PAD_BIT(AMIGA_PAD_BTN_RB)) != 0);
    CHECK((pad.buttons & AMIGA_PAD_BIT(AMIGA_PAD_BTN_DPAD_UP)) != 0);
    CHECK((pad.buttons & AMIGA_PAD_BIT(AMIGA_PAD_BTN_GUIDE)) != 0);
    CHECK(pad.axes[AMIGA_PAD_AXIS_LX] == -16384);
    CHECK(pad.axes[AMIGA_PAD_AXIS_LY] == -32767); // up is negative
    CHECK(pad.axes[AMIGA_PAD_AXIS_RY] == 32767);  // -(-32768) clamped to 32767
    CHECK(pad.axes[AMIGA_PAD_AXIS_RT] == 32767);
    CHECK(pad.axes[AMIGA_PAD_AXIS_LT] > 16000 && pad.axes[AMIGA_PAD_AXIS_LT] < 16800);
    CHECK(strcmp(pad.name, "Xbox 360 Controller") == 0);

    // xbox360w edge cases: NULL/disconnected, unmapped port 0xff, empty name fallback
    AmigaPad_ConvertXbox360W(NULL, "ignored", &pad);
    CHECK(pad.connected == 0 && pad.lowlevel_port == -1);
    xb.connected = 0;
    AmigaPad_ConvertXbox360W(&xb, "ignored", &pad);
    CHECK(pad.connected == 0 && pad.lowlevel_port == -1);
    xb.connected = 1;
    xb.port = 0xff;
    AmigaPad_ConvertXbox360W(&xb, NULL, &pad);
    CHECK(pad.connected == 1 && pad.lowlevel_port == -1);
    CHECK(strcmp(pad.name, "Xbox 360 Wireless") == 0);
    AmigaPad_ConvertXbox360W(&xb, "", &pad);
    CHECK(strcmp(pad.name, "Xbox 360 Wireless") == 0);

    // unipad conversion: 10-bit triggers, Y inverted, DualSense pad_type, rumble off
    AmigaPadUniPadRaw up = {};
    up.connected = 1;
    up.port = 0xff; // unmapped on lowlevel
    up.buttons = 0x2000u | 0x0100u | 0x0010u | 0x0800u; // B, LB, MENU(Start), SHARE(ignored)
    up.lt = 128;
    up.rt = 255;
    up.lt10 = 512;  // 10-bit half trigger
    up.rt10 = 1023; // 10-bit full trigger
    up.lx = 12345;
    up.ly = 32767;
    up.rx = -500;
    up.ry = -32768;
    up.pad_type = 5; // UNIPADTYPE_DS5
    up.has_rumble = 0;

    AmigaPad_ConvertUniPad(&up, &pad);
    CHECK(pad.connected == 1);
    CHECK(pad.lowlevel_port == -1);
    CHECK((pad.caps & AMIGA_PAD_CAP_ANALOG_STICK) != 0);
    CHECK((pad.caps & AMIGA_PAD_CAP_ANALOG_TRIGGERS) != 0);
    CHECK((pad.caps & AMIGA_PAD_CAP_RUMBLE) == 0);
    // Exact button bitmask proves UNIPADB_SHARE (0x0800) sets no unexpected bit.
    CHECK(pad.buttons == (AMIGA_PAD_BIT(AMIGA_PAD_BTN_B) |
                          AMIGA_PAD_BIT(AMIGA_PAD_BTN_LB) |
                          AMIGA_PAD_BIT(AMIGA_PAD_BTN_START)));
    CHECK(pad.axes[AMIGA_PAD_AXIS_LX] == 12345);
    CHECK(pad.axes[AMIGA_PAD_AXIS_LY] == -32767);
    CHECK(pad.axes[AMIGA_PAD_AXIS_RY] == 32767);
    CHECK(pad.axes[AMIGA_PAD_AXIS_RT] == 32767);
    CHECK(pad.axes[AMIGA_PAD_AXIS_LT] > 16300 && pad.axes[AMIGA_PAD_AXIS_LT] < 16500);
    CHECK(strcmp(pad.name, "DualSense") == 0);

    // unipad fallback to 8-bit triggers when 10-bit is 0 + rumble enabled + pad_type names
    up.lt10 = 0;
    up.rt10 = 2000; // > 1023 clamped to 32767
    up.lt = 255;
    up.rt = 0;
    up.port = 1;
    up.pad_type = 1; // UNIPADTYPE_XBOXONE
    up.has_rumble = 1;
    AmigaPad_ConvertUniPad(&up, &pad);
    CHECK(pad.lowlevel_port == 1);
    CHECK((pad.caps & AMIGA_PAD_CAP_RUMBLE) != 0);
    CHECK(pad.axes[AMIGA_PAD_AXIS_LT] == 32767);
    CHECK(pad.axes[AMIGA_PAD_AXIS_RT] == 32767);
    CHECK(strcmp(pad.name, "Xbox One Controller") == 0);

    up.pad_type = 2; AmigaPad_ConvertUniPad(&up, &pad); CHECK(strcmp(pad.name, "Xbox 360 Controller") == 0);
    up.pad_type = 3; AmigaPad_ConvertUniPad(&up, &pad); CHECK(strcmp(pad.name, "DualShock 3") == 0);
    up.pad_type = 4; AmigaPad_ConvertUniPad(&up, &pad); CHECK(strcmp(pad.name, "DualShock 4") == 0);
    up.pad_type = 0; AmigaPad_ConvertUniPad(&up, &pad); CHECK(strcmp(pad.name, "UniPad Controller") == 0);
    up.pad_type = 99; AmigaPad_ConvertUniPad(&up, &pad); CHECK(strcmp(pad.name, "UniPad Controller") == 0);

    // unipad NULL / disconnected / out-of-range port
    AmigaPad_ConvertUniPad(NULL, &pad);
    CHECK(pad.connected == 0 && pad.lowlevel_port == -1);
    up.connected = 0;
    AmigaPad_ConvertUniPad(&up, &pad);
    CHECK(pad.connected == 0 && pad.lowlevel_port == -1);
    up.connected = 1;
    up.port = 4;
    AmigaPad_ConvertUniPad(&up, &pad);
    CHECK(pad.connected == 1 && pad.lowlevel_port == -1);

    // lowlevel digital CD32 pad: digital-only, no CAP_RUMBLE
    uint32_t cd32 = (1u << 28) | (1u << 1) | (1u << 22) | (1u << 19); // GAMECTLR | LEFT | RED | FORWARD
    CHECK(AmigaPad_ConvertLowLevel(1, cd32, 0, &pad) == 1);
    CHECK(pad.connected == 1);
    CHECK(pad.id == 0x4C4C0001u);
    CHECK(pad.lowlevel_port == 1);
    CHECK((pad.caps & AMIGA_PAD_CAP_DIGITAL_ONLY) != 0);
    CHECK((pad.caps & AMIGA_PAD_CAP_RUMBLE) == 0);
    CHECK((pad.buttons & AMIGA_PAD_BIT(AMIGA_PAD_BTN_DPAD_LEFT)) != 0);
    CHECK((pad.buttons & AMIGA_PAD_BIT(AMIGA_PAD_BTN_A)) != 0);
    CHECK((pad.buttons & AMIGA_PAD_BIT(AMIGA_PAD_BTN_RB)) != 0);
    CHECK(pad.axes[AMIGA_PAD_AXIS_RT] == 32767);

    // lowlevel mouse port ignored
    uint32_t mouse = (2u << 28); // JP_TYPE_MOUSE
    CHECK(AmigaPad_ConvertLowLevel(0, mouse, 0, &pad) == 0);

    // lowlevel_ext JP_TYPE_ANALOGUE (8-bit X/Y centered at 128): has analog stick + rumble
    uint32_t ana = (14u << 28) | (255u) | (0u << 8); // X=255 (right), Y=0 (up)
    CHECK(AmigaPad_ConvertLowLevel(2, (1u << 28), ana, &pad) == 1);
    CHECK(pad.id == 0x4C4C0002u);
    CHECK((pad.caps & AMIGA_PAD_CAP_ANALOG_STICK) != 0);
    CHECK((pad.caps & AMIGA_PAD_CAP_RUMBLE) != 0);
    CHECK(pad.axes[AMIGA_PAD_AXIS_LX] == 32767);
    CHECK(pad.axes[AMIGA_PAD_AXIS_LY] == -32768);
}

void TestDriverManagerDedup(void)
{
    const AmigaPadDriver *drivers[3] = { &kMockUniPad, &kMockXbox, &kMockLowLevel };
    AmigaPadManager mgr;

    // unipad claims lowlevel port 1 and xbox360w claims lowlevel port 2;
    // lowlevel ports 1 and 2 must be deduplicated while port 3 is kept.
    s_mockUpInitCalls = 0;
    s_mockXbInitCalls = 0;
    s_mockLlInitCalls = 0;
    s_mockUpShutdownCalls = 0;
    s_mockXbShutdownCalls = 0;
    s_mockLlShutdownCalls = 0;
    CHECK(AmigaPadManager_Init(&mgr, drivers, 3) == 3);
    CHECK(s_mockUpInitCalls == 1 && s_mockXbInitCalls == 1 && s_mockLlInitCalls == 1);

    memset(s_mockUpPads, 0, sizeof(s_mockUpPads));
    memset(s_mockXbPads, 0, sizeof(s_mockXbPads));
    memset(s_mockLlPads, 0, sizeof(s_mockLlPads));

    s_mockUpCount = 1;
    s_mockUpPads[0].id = 0x55500000u;
    s_mockUpPads[0].connected = 1;
    s_mockUpPads[0].lowlevel_port = 1;
    s_mockUpPads[0].caps = AMIGA_PAD_CAP_ANALOG_STICK | AMIGA_PAD_CAP_ANALOG_TRIGGERS | AMIGA_PAD_CAP_RUMBLE;
    snprintf(s_mockUpPads[0].name, sizeof(s_mockUpPads[0].name), "DualShock 4");

    s_mockXbCount = 1;
    s_mockXbPads[0].id = 0x36000000u;
    s_mockXbPads[0].connected = 1;
    s_mockXbPads[0].lowlevel_port = 2;
    s_mockXbPads[0].caps = AMIGA_PAD_CAP_ANALOG_STICK | AMIGA_PAD_CAP_ANALOG_TRIGGERS | AMIGA_PAD_CAP_RUMBLE;
    snprintf(s_mockXbPads[0].name, sizeof(s_mockXbPads[0].name), "Xbox 360 Wireless");

    s_mockLlCount = 3;
    s_mockLlPads[0].id = 0x4C4C0001u;
    s_mockLlPads[0].connected = 1;
    s_mockLlPads[0].lowlevel_port = 1; // duplicate of unipad pad 0
    snprintf(s_mockLlPads[0].name, sizeof(s_mockLlPads[0].name), "CD32 Pad P1");
    s_mockLlPads[1].id = 0x4C4C0002u;
    s_mockLlPads[1].connected = 1;
    s_mockLlPads[1].lowlevel_port = 2; // duplicate of xbox360w pad 0
    snprintf(s_mockLlPads[1].name, sizeof(s_mockLlPads[1].name), "CD32 Pad P2");
    s_mockLlPads[2].id = 0x4C4C0003u;
    s_mockLlPads[2].connected = 1;
    s_mockLlPads[2].lowlevel_port = 3; // distinct pad on port 3
    snprintf(s_mockLlPads[2].name, sizeof(s_mockLlPads[2].name), "CD32 Pad P3");

    int count = AmigaPadManager_Poll(&mgr);
    CHECK(count == 3);
    CHECK(strcmp(mgr.pads[0].name, "DualShock 4") == 0);
    CHECK(strcmp(mgr.pads[1].name, "Xbox 360 Wireless") == 0);
    CHECK(strcmp(mgr.pads[2].name, "CD32 Pad P3") == 0);

    // Rumble routes pad 0 -> unipad slot 0, pad 1 -> xbox360w slot 0, pad 2 -> lowlevel slot 2
    AmigaPadManager_SetRumble(&mgr, 0, 90, 180);
    CHECK(s_mockUpRumbleSlot == 0 && s_mockUpRumbleLow == 90 && s_mockUpRumbleHigh == 180);
    AmigaPadManager_SetRumble(&mgr, 1, 120, 200);
    CHECK(s_mockXbRumbleSlot == 0 && s_mockXbRumbleLow == 120 && s_mockXbRumbleHigh == 200);
    AmigaPadManager_SetRumble(&mgr, 2, 50, 80);
    CHECK(s_mockLlRumbleSlot == 2 && s_mockLlRumbleLow == 50 && s_mockLlRumbleHigh == 80);

    // Unmapped USB pads (lowlevel_port == -1) must not block lowlevel ports 1..3,
    // and total pads saturate cleanly at AMIGA_PAD_MAX_PADS (4).
    s_mockUpCount = 1;
    s_mockUpPads[0].lowlevel_port = -1;
    s_mockXbCount = 1;
    s_mockXbPads[0].lowlevel_port = -1;
    s_mockLlCount = 3; // ports 1, 2, 3 -> 5 total candidates, capped at 4
    count = AmigaPadManager_Poll(&mgr);
    CHECK(count == AMIGA_PAD_MAX_PADS);
    CHECK(strcmp(mgr.pads[0].name, "DualShock 4") == 0);
    CHECK(strcmp(mgr.pads[1].name, "Xbox 360 Wireless") == 0);
    CHECK(strcmp(mgr.pads[2].name, "CD32 Pad P1") == 0);
    CHECK(strcmp(mgr.pads[3].name, "CD32 Pad P2") == 0);

    AmigaPadManager_Shutdown(&mgr);
    CHECK(s_mockUpShutdownCalls == 1 && s_mockXbShutdownCalls == 1 && s_mockLlShutdownCalls == 1);
}

void TestAnalogSteeringPedalsAndSwitching(void)
{
    AmigaPadEngine eng;
    AmigaPadEngine_Init(&eng);

    AmigaPadState pad = {};
    pad.id = 0x36000000u;
    pad.connected = 1;
    pad.lowlevel_port = 1;
    pad.caps = AMIGA_PAD_CAP_ANALOG_STICK | AMIGA_PAD_CAP_ANALOG_TRIGGERS | AMIGA_PAD_CAP_RUMBLE;
    snprintf(pad.name, sizeof(pad.name), "Xbox 360 Wireless");

    // First update: neutral pad connects -> devices_changed flagged, not analog yet before movement,
    // but smooth_steering is already 1 (device-kind property, needed by Replay_InitCarStreamState).
    AmigaPadEngine_Update(&eng, &pad, 1, 1, 100);
    CHECK(AmigaPadEngine_ConsumeDevicesChanged(&eng) == 1);
    CHECK(AmigaPadEngine_ConsumeDevicesChanged(&eng) == 0);
    CHECK(AmigaPadEngine_IsAnalogSteering(&eng, 0) == 0);
    CHECK(AmigaPadEngine_IsAnalogPedals(&eng, 0) == 0);
    CHECK(AmigaPadEngine_IsSmoothSteering(&eng, 0) == 1);

    // Half-left stick + half throttle + quarter brake (also test steep 100% curve still registers analog!)
    AmigaPadEngine_SetSetting(&eng, INPUT_SETTING_CURVE, 100, 110);
    pad.axes[AMIGA_PAD_AXIS_LX] = -16384;
    pad.axes[AMIGA_PAD_AXIS_RT] = 16384;
    pad.axes[AMIGA_PAD_AXIS_LT] = 8192;
    AmigaPadEngine_Update(&eng, &pad, 1, 1, 116);
    CHECK(AmigaPadEngine_IsAnalogSteering(&eng, 0) == 1);
    CHECK(AmigaPadEngine_IsSmoothSteering(&eng, 0) == 1);
    CHECK(AmigaPadEngine_IsAnalogPedals(&eng, 0) == 1);

    // Back to linear curve (0%) and verify action magnitudes
    AmigaPadEngine_SetSetting(&eng, INPUT_SETTING_CURVE, 0, 120);
    AmigaPadEngine_Update(&eng, &pad, 1, 1, 124);
    int steerL = AmigaPadEngine_GetAction(&eng, 0, INPUT_STEER_LEFT);
    int steerR = AmigaPadEngine_GetAction(&eng, 0, INPUT_STEER_RIGHT);
    int throttle = AmigaPadEngine_GetAction(&eng, 0, INPUT_THROTTLE);
    int brake = AmigaPadEngine_GetAction(&eng, 0, INPUT_BRAKE);
    CHECK(steerL > INPUT_FULL * 45 / 100 && steerL < INPUT_FULL * 55 / 100);
    CHECK(steerR == 0);
    CHECK(throttle > INPUT_FULL * 45 / 100 && throttle < INPUT_FULL * 55 / 100);
    CHECK(brake > INPUT_FULL * 20 / 100 && brake < INPUT_FULL * 30 / 100);
    // In 1-player mode, player 2 receives no pad input
    CHECK(AmigaPadEngine_GetAction(&eng, 1, INPUT_THROTTLE) == 0);

    // Switching to D-pad steering flips steering to digital while triggers stay analog;
    // smooth_steering stays 1 because it reflects the connected gamepad device kind.
    pad.axes[AMIGA_PAD_AXIS_LX] = 0;
    pad.buttons = AMIGA_PAD_BIT(AMIGA_PAD_BTN_DPAD_RIGHT);
    AmigaPadEngine_Update(&eng, &pad, 1, 1, 132);
    CHECK(AmigaPadEngine_GetAction(&eng, 0, INPUT_STEER_RIGHT) == INPUT_FULL);
    CHECK(AmigaPadEngine_IsAnalogSteering(&eng, 0) == 0);
    CHECK(AmigaPadEngine_IsSmoothSteering(&eng, 0) == 1);
    CHECK(AmigaPadEngine_IsAnalogPedals(&eng, 0) == 1);

    // Keyboard notification switches pedals to digital too
    AmigaPadEngine_NotifyKeyboardChannel(&eng, 0, INPUT_THROTTLE);
    CHECK(AmigaPadEngine_IsAnalogPedals(&eng, 0) == 0);
}

void TestTwoPlayerStableUnplug(void)
{
    AmigaPadEngine eng;
    AmigaPadEngine_Init(&eng);

    AmigaPadState pads[2] = {};
    pads[0].id = 0x36000000u;
    pads[0].connected = 1;
    pads[0].caps = AMIGA_PAD_CAP_ANALOG_STICK | AMIGA_PAD_CAP_ANALOG_TRIGGERS | AMIGA_PAD_CAP_RUMBLE;
    pads[1].id = 0x36000001u;
    pads[1].connected = 1;
    pads[1].caps = AMIGA_PAD_CAP_ANALOG_STICK | AMIGA_PAD_CAP_ANALOG_TRIGGERS | AMIGA_PAD_CAP_RUMBLE;

    // Frame 1: both pads connect neutral
    AmigaPadEngine_Update(&eng, pads, 2, 2, 100);
    CHECK(AmigaPadEngine_ConsumeDevicesChanged(&eng) == 1);

    // Frame 2: player 2 holds full throttle on pad 1
    pads[1].axes[AMIGA_PAD_AXIS_RT] = 32767;
    AmigaPadEngine_Update(&eng, pads, 2, 2, 116);
    CHECK(AmigaPadEngine_GetAction(&eng, 0, INPUT_THROTTLE) == 0);
    CHECK(AmigaPadEngine_GetAction(&eng, 1, INPUT_THROTTLE) == INPUT_FULL);

    // Frame 3: pad 0 is unplugged; pad 1 shifts to index 0 in polled array,
    // but must stay owned by player 2 and never leak throttle to player 1!
    AmigaPadEngine_Update(&eng, &pads[1], 1, 2, 132);
    CHECK(AmigaPadEngine_ConsumeDevicesChanged(&eng) == 1);
    CHECK(AmigaPadEngine_GetAction(&eng, 0, INPUT_THROTTLE) == 0);
    CHECK(AmigaPadEngine_GetAction(&eng, 1, INPUT_THROTTLE) == INPUT_FULL);
}

void TestSetSettingNoOpAndMalformedParse(void)
{
    AmigaPadEngine eng;
    AmigaPadEngine_Init(&eng);
    CHECK(eng.changed == 0);
    CHECK(eng.test_rumble_active == 0);

    // Setting rumble/deadzone/curve to their current default must be a no-op
    AmigaPadEngine_SetSetting(&eng, INPUT_SETTING_RUMBLE, 100, 500);
    AmigaPadEngine_SetSetting(&eng, INPUT_SETTING_DEADZONE, 2, 500);
    AmigaPadEngine_SetSetting(&eng, INPUT_SETTING_CURVE, 0, 500);
    CHECK(eng.changed == 0);
    CHECK(eng.test_rumble_active == 0);

    // Changing rumble triggers test rumble and marks changed
    AmigaPadEngine_SetSetting(&eng, INPUT_SETTING_RUMBLE, 60, 500);
    CHECK(eng.changed == 1);
    CHECK(eng.test_rumble_active == 1);

    // Malformed lines in [gamepad] must not corrupt numeric settings
    CHECK(AmigaPadEngine_ParseLine(&eng.bindings, "saturation = garbage") == 0);
    CHECK(AmigaPadEngine_ParseLine(&eng.bindings, "deadzone = 12abc") == 0);
    CHECK(AmigaPadEngine_ParseLine(&eng.bindings, "rumble = ") == 0);
    CHECK(eng.bindings.saturation == 95);
    CHECK(eng.bindings.deadzone == 2);
    CHECK(eng.bindings.rumble == 60);
}

void TestCaptureRumbleAndSerialization(void)
{
    AmigaPadEngine eng;
    AmigaPadEngine_Init(&eng);

    AmigaPadState pad = {};
    pad.id = 0x36000000u;
    pad.connected = 1;
    pad.caps = AMIGA_PAD_CAP_ANALOG_STICK | AMIGA_PAD_CAP_ANALOG_TRIGGERS | AMIGA_PAD_CAP_RUMBLE;
    AmigaPadEngine_Update(&eng, &pad, 1, 1, 1000);

    // Capture right stick X- for STEER_LEFT -> should auto-bind right stick X+ to STEER_RIGHT
    AmigaPadEngine_BeginCapture(&eng, INPUT_STEER_LEFT, 1000);
    pad.axes[AMIGA_PAD_AXIS_RX] = -25000;
    AmigaPadEngine_Update(&eng, &pad, 1, 1, 1020);
    CHECK(AmigaPadEngine_UpdateCapture(&eng, 1020) == 1);

    char textL[64], textR[64];
    AmigaPadEngine_GetBindingText(&eng, INPUT_STEER_LEFT, textL, sizeof(textL));
    AmigaPadEngine_GetBindingText(&eng, INPUT_STEER_RIGHT, textR, sizeof(textR));
    CHECK(strcmp(textL, "Right Stick X -") == 0);
    CHECK(strcmp(textR, "Right Stick X +") == 0);

    // Capture swap: binding B (originally LOOK_BACK) to HANDBRAKE trades A into LOOK_BACK
    pad.axes[AMIGA_PAD_AXIS_RX] = 0;
    AmigaPadEngine_Update(&eng, &pad, 1, 1, 1030);
    AmigaPadEngine_BeginCapture(&eng, INPUT_HANDBRAKE, 1030);
    pad.buttons = AMIGA_PAD_BIT(AMIGA_PAD_BTN_B);
    AmigaPadEngine_Update(&eng, &pad, 1, 1, 1040);
    CHECK(AmigaPadEngine_UpdateCapture(&eng, 1040) == 1);
    AmigaPadEngine_GetBindingText(&eng, INPUT_HANDBRAKE, textL, sizeof(textL));
    AmigaPadEngine_GetBindingText(&eng, INPUT_LOOK_BACK, textR, sizeof(textR));
    CHECK(strcmp(textL, "B") == 0);
    CHECK(strcmp(textR, "A") == 0);

    // Settings + serialization round-trip
    AmigaPadEngine_SetSetting(&eng, INPUT_SETTING_DEADZONE, 8, 1050);
    AmigaPadEngine_SetSetting(&eng, INPUT_SETTING_CURVE, 40, 1050);
    AmigaPadEngine_SetSetting(&eng, INPUT_SETTING_RUMBLE, 50, 1050);

    char serialized[2048];
    int len = AmigaPadEngine_Serialize(&eng.bindings, serialized, sizeof(serialized));
    CHECK(len > 0);

    AmigaPadEngine eng2;
    AmigaPadEngine_Init(&eng2);
    char *cursor = serialized;
    while (*cursor != '\0') {
        char *nl = strchr(cursor, '\n');
        if (nl != NULL)
            *nl = '\0';
        AmigaPadEngine_ParseLine(&eng2.bindings, cursor);
        if (nl == NULL)
            break;
        cursor = nl + 1;
    }
    CHECK(AmigaPadEngine_GetSetting(&eng2, INPUT_SETTING_DEADZONE) == 8);
    CHECK(AmigaPadEngine_GetSetting(&eng2, INPUT_SETTING_CURVE) == 40);
    CHECK(AmigaPadEngine_GetSetting(&eng2, INPUT_SETTING_RUMBLE) == 50);
    AmigaPadEngine_GetBindingText(&eng2, INPUT_STEER_LEFT, textL, sizeof(textL));
    CHECK(strcmp(textL, "Right Stick X -") == 0);

    // Rumble linear fade-out over 250ms
    const AmigaPadDriver *drivers[1] = { &kMockXbox };
    AmigaPadManager mgr;
    AmigaPadManager_Init(&mgr, drivers, 1);
    s_mockXbCount = 1;
    s_mockXbPads[0] = pad;
    AmigaPadManager_Poll(&mgr);

    // At t=2000 (0 ms elapsed): rumble setting 50%, INPUT_FULL -> ~128, INPUT_FULL/2 -> ~64
    AmigaPadEngine_SetRumble(&eng2, 0, INPUT_FULL, INPUT_FULL / 2, 2000);
    AmigaPadEngine_ApplyRumble(&eng2, &mgr, 2000);
    CHECK(s_mockXbRumbleLow >= 126 && s_mockXbRumbleLow <= 129);
    CHECK(s_mockXbRumbleHigh >= 63 && s_mockXbRumbleHigh <= 65);

    // At t=2125 (125 ms elapsed = half fade): ~64 and ~32
    AmigaPadEngine_ApplyRumble(&eng2, &mgr, 2125);
    CHECK(s_mockXbRumbleLow >= 62 && s_mockXbRumbleLow <= 66);
    CHECK(s_mockXbRumbleHigh >= 30 && s_mockXbRumbleHigh <= 34);

    // At t=2300 (> 250 ms elapsed): faded to 0
    AmigaPadEngine_ApplyRumble(&eng2, &mgr, 2300);
    CHECK(s_mockXbRumbleLow == 0 && s_mockXbRumbleHigh == 0);

    // Test rumble pulse stops after 220ms
    AmigaPadEngine_TriggerTestRumble(&eng2, 3000);
    AmigaPadEngine_ApplyRumble(&eng2, &mgr, 3050);
    CHECK(s_mockXbRumbleLow > 0 && s_mockXbRumbleHigh > 0);
    AmigaPadEngine_ApplyRumble(&eng2, &mgr, 3250);
    CHECK(s_mockXbRumbleLow == 0 && s_mockXbRumbleHigh == 0);

    AmigaPadManager_Shutdown(&mgr);
}

} // namespace

int main(void)
{
    TestAxisMath();
    TestPacketConverters();
    TestDriverManagerDedup();
    TestAnalogSteeringPedalsAndSwitching();
    TestTwoPlayerStableUnplug();
    TestSetSettingNoOpAndMalformedParse();
    TestCaptureRumbleAndSerialization();
    if (s_failures != 0) {
        fprintf(stderr, "amiga_gamepad_test: %d failure(s)\n", s_failures);
        return 1;
    }
    printf("amiga_gamepad_test: ok\n");
    return 0;
}
