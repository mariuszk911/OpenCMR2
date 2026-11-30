// Portable Amiga gamepad driver manager, action/binding engine, and packet
// decoders. NDK-free so it compiles and unit-tests on both Linux and AmigaOS.
#include "input/amiga_pad.h"
#include "input/amiga_pad_drivers.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {

const int kDrivingActionCount = 9; // INPUT_STEER_LEFT .. INPUT_LOOK_BACK

const char *const kActionNames[INPUT_ACTION_COUNT] = {
    "steer_left", "steer_right", "throttle", "brake", "handbrake",
    "shift_up", "shift_down", "camera", "look_back", "pause",
    "menu_left", "menu_right", "menu_up", "menu_down", "menu_confirm", "menu_back",
};

const char *const kButtonToken[AMIGA_PAD_BTN_COUNT] = {
    "a", "b", "x", "y", "leftshoulder", "rightshoulder",
    "back", "start", "leftstick", "rightstick",
    "dpup", "dpdown", "dpleft", "dpright", "guide",
};

const char *const kButtonLabel[AMIGA_PAD_BTN_COUNT] = {
    "A", "B", "X", "Y", "LB", "RB",
    "Back", "Start", "L3", "R3",
    "D-Pad Up", "D-Pad Down", "D-Pad Left", "D-Pad Right", "Guide",
};

const char *const kAxisToken[AMIGA_PAD_AXIS_COUNT] = {
    "leftx", "lefty", "rightx", "righty", "lefttrigger", "righttrigger",
};

const char *const kAxisLabel[AMIGA_PAD_AXIS_COUNT] = {
    "Left Stick X", "Left Stick Y", "Right Stick X", "Right Stick Y",
    "Left Trigger", "Right Trigger",
};

const int kDefaultDeadzone = 2;
const int kDefaultSaturation = 95;
const int kDefaultCurve = 0;
const int kDefaultRumble = 100;
const uint32_t kRumbleTimeoutMs = 250;
const uint32_t kTestRumbleMs = 220;
const uint32_t kCaptureTimeoutMs = 10000;

int ClampInt(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

int StrCaseEq(const char *a, const char *b)
{
    if (a == NULL || b == NULL)
        return 0;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
            return 0;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

bool ParseIntStrict(const char *text, int *out)
{
    if (text == NULL || *text == '\0')
        return false;
    char *end = NULL;
    long v = strtol(text, &end, 10);
    if (end == text || *end != '\0')
        return false;
    *out = (int)v;
    return true;
}

int16_t NegateStickAxis(int16_t v)
{
    if (v == -32768)
        return 32767;
    return (int16_t)(-v);
}

int16_t ScaleTriggerU8(uint8_t v)
{
    // 0 -> 0, 255 -> 32767 exactly.
    return (int16_t)(((unsigned int)v * 32767u + 127u) / 255u);
}

int16_t ScaleTriggerU10(uint16_t v)
{
    if (v > 1023u)
        v = 1023u;
    // 0 -> 0, 1023 -> 32767 exactly.
    return (int16_t)(((unsigned int)v * 32767u + 511u) / 1023u);
}

uint32_t DecodeXInputButtons(uint16_t b)
{
    uint32_t btns = 0;
    if (b & 0x0001u) btns |= AMIGA_PAD_BIT(AMIGA_PAD_BTN_DPAD_UP);
    if (b & 0x0002u) btns |= AMIGA_PAD_BIT(AMIGA_PAD_BTN_DPAD_DOWN);
    if (b & 0x0004u) btns |= AMIGA_PAD_BIT(AMIGA_PAD_BTN_DPAD_LEFT);
    if (b & 0x0008u) btns |= AMIGA_PAD_BIT(AMIGA_PAD_BTN_DPAD_RIGHT);
    if (b & 0x0010u) btns |= AMIGA_PAD_BIT(AMIGA_PAD_BTN_START);
    if (b & 0x0020u) btns |= AMIGA_PAD_BIT(AMIGA_PAD_BTN_BACK);
    if (b & 0x0040u) btns |= AMIGA_PAD_BIT(AMIGA_PAD_BTN_LS);
    if (b & 0x0080u) btns |= AMIGA_PAD_BIT(AMIGA_PAD_BTN_RS);
    if (b & 0x0100u) btns |= AMIGA_PAD_BIT(AMIGA_PAD_BTN_LB);
    if (b & 0x0200u) btns |= AMIGA_PAD_BIT(AMIGA_PAD_BTN_RB);
    if (b & 0x0400u) btns |= AMIGA_PAD_BIT(AMIGA_PAD_BTN_GUIDE);
    if (b & 0x1000u) btns |= AMIGA_PAD_BIT(AMIGA_PAD_BTN_A);
    if (b & 0x2000u) btns |= AMIGA_PAD_BIT(AMIGA_PAD_BTN_B);
    if (b & 0x4000u) btns |= AMIGA_PAD_BIT(AMIGA_PAD_BTN_X);
    if (b & 0x8000u) btns |= AMIGA_PAD_BIT(AMIGA_PAD_BTN_Y);
    return btns;
}

const char *UniPadTypeName(uint8_t pad_type)
{
    switch (pad_type) {
    case 1: return "Xbox One Controller";
    case 2: return "Xbox 360 Controller";
    case 3: return "DualShock 3";
    case 4: return "DualShock 4";
    case 5: return "DualSense";
    default: return "UniPad Controller";
    }
}

int16_t ScaleAnalogU8(uint8_t v)
{
    if (v == 128)
        return 0;
    if (v > 128)
        return (int16_t)(((int)(v - 128) * 32767) / 127);
    return (int16_t)(((int)v - 128) * 256);
}

void CopyName(char dst[AMIGA_PAD_NAME_SIZE], const char *src, const char *fallback)
{
    const char *use = (src != NULL && src[0] != '\0') ? src : fallback;
    snprintf(dst, AMIGA_PAD_NAME_SIZE, "%s", use ? use : "Gamepad");
}

bool IsSourceAnalog(AmigaPadSource src)
{
    return src.kind == AMIGA_PAD_SRC_AXIS_NEG ||
           src.kind == AMIGA_PAD_SRC_AXIS_POS ||
           src.kind == AMIGA_PAD_SRC_TRIGGER;
}

bool SourceEquals(AmigaPadSource a, AmigaPadSource b)
{
    return a.kind == b.kind && a.index == b.index;
}

AmigaPadSource MakeBtn(int btn)
{
    AmigaPadSource s = { (uint8_t)AMIGA_PAD_SRC_BUTTON, (uint8_t)btn };
    return s;
}

AmigaPadSource MakeAxisNeg(int axis)
{
    AmigaPadSource s = { (uint8_t)AMIGA_PAD_SRC_AXIS_NEG, (uint8_t)axis };
    return s;
}

AmigaPadSource MakeAxisPos(int axis)
{
    AmigaPadSource s = { (uint8_t)AMIGA_PAD_SRC_AXIS_POS, (uint8_t)axis };
    return s;
}

AmigaPadSource MakeTrig(int axis)
{
    AmigaPadSource s = { (uint8_t)AMIGA_PAD_SRC_TRIGGER, (uint8_t)axis };
    return s;
}

void SetActionSources(AmigaPadBindings *b, int action, AmigaPadSource s0, AmigaPadSource s1, AmigaPadSource s2)
{
    b->actions[action][0] = s0;
    b->actions[action][1] = s1;
    b->actions[action][2] = s2;
}

int EvaluateSource(const AmigaPadState *pad, const AmigaPadBindings *b, AmigaPadSource src)
{
    if (pad == NULL || !pad->connected || src.kind == AMIGA_PAD_SRC_NONE)
        return 0;

    switch (src.kind) {
    case AMIGA_PAD_SRC_BUTTON:
        if (src.index >= AMIGA_PAD_BTN_COUNT)
            return 0;
        return (pad->buttons & AMIGA_PAD_BIT(src.index)) ? INPUT_FULL : 0;

    case AMIGA_PAD_SRC_AXIS_NEG:
    case AMIGA_PAD_SRC_AXIS_POS: {
        if (src.index > AMIGA_PAD_AXIS_RY)
            return 0;
        int other_idx = (src.index ^ 1); // LX<->LY, RX<->RY
        int16_t squared = AmigaPad_SquareStickAxis(pad->axes[src.index], pad->axes[other_idx]);
        int raw = 0;
        if (src.kind == AMIGA_PAD_SRC_AXIS_NEG) {
            if (squared < 0)
                raw = (int)((long long)(-(int)squared) * INPUT_FULL / 32768);
        } else {
            if (squared > 0)
                raw = (int)((long long)squared * INPUT_FULL / 32767);
        }
        return AmigaPad_ScaleAxis(raw, b->deadzone, b->saturation);
    }

    case AMIGA_PAD_SRC_TRIGGER: {
        if (src.index != AMIGA_PAD_AXIS_LT && src.index != AMIGA_PAD_AXIS_RT)
            return 0;
        int16_t v = pad->axes[src.index];
        if (v <= 0)
            return 0;
        int raw = (int)((long long)v * INPUT_FULL / 32767);
        return AmigaPad_ScaleAxis(raw, b->deadzone, b->saturation);
    }
    }
    return 0;
}

int EvaluateAction(const AmigaPadState *pad,
                   const AmigaPadBindings *b,
                   int action,
                   bool *out_analog,
                   bool *out_digital)
{
    int best = 0;
    for (int i = 0; i < AMIGA_PAD_SOURCES_PER_ACTION; i++) {
        AmigaPadSource src = b->actions[action][i];
        if (src.kind == AMIGA_PAD_SRC_NONE)
            continue;
        int rawVal = EvaluateSource(pad, b, src);
        bool analog_src = IsSourceAnalog(src);
        // On digital-only pads (e.g. CD32 mapped to LT/RT), triggers are digital.
        if (src.kind == AMIGA_PAD_SRC_TRIGGER && (pad->caps & AMIGA_PAD_CAP_DIGITAL_ONLY))
            analog_src = false;
        int val = rawVal;
        if (action <= INPUT_STEER_RIGHT && analog_src && b->steering_curve > 0)
            val = AmigaPad_ApplyCurve(val, b->steering_curve);
        if (val > best)
            best = val;
        // Check analog threshold on pre-curve value so steep curves still register analog.
        if (analog_src) {
            if (out_analog != NULL && rawVal > INPUT_FULL / 4)
                *out_analog = true;
        } else {
            if (out_digital != NULL && rawVal != 0)
                *out_digital = true;
        }
    }
    return best;
}

void FormatSourceToken(AmigaPadSource src, char *buf, size_t size)
{
    switch (src.kind) {
    case AMIGA_PAD_SRC_BUTTON:
        if (src.index < AMIGA_PAD_BTN_COUNT)
            snprintf(buf, size, "%s", kButtonToken[src.index]);
        else
            buf[0] = '\0';
        break;
    case AMIGA_PAD_SRC_AXIS_NEG:
        if (src.index <= AMIGA_PAD_AXIS_RY)
            snprintf(buf, size, "%s-", kAxisToken[src.index]);
        else
            buf[0] = '\0';
        break;
    case AMIGA_PAD_SRC_AXIS_POS:
        if (src.index <= AMIGA_PAD_AXIS_RY)
            snprintf(buf, size, "%s+", kAxisToken[src.index]);
        else
            buf[0] = '\0';
        break;
    case AMIGA_PAD_SRC_TRIGGER:
        if (src.index == AMIGA_PAD_AXIS_LT || src.index == AMIGA_PAD_AXIS_RT)
            snprintf(buf, size, "%s", kAxisToken[src.index]);
        else
            buf[0] = '\0';
        break;
    default:
        buf[0] = '\0';
        break;
    }
}

void FormatSourceLabel(AmigaPadSource src, char *buf, size_t size)
{
    switch (src.kind) {
    case AMIGA_PAD_SRC_BUTTON:
        if (src.index < AMIGA_PAD_BTN_COUNT)
            snprintf(buf, size, "%s", kButtonLabel[src.index]);
        else
            buf[0] = '\0';
        break;
    case AMIGA_PAD_SRC_AXIS_NEG:
        if (src.index <= AMIGA_PAD_AXIS_RY)
            snprintf(buf, size, "%s -", kAxisLabel[src.index]);
        else
            buf[0] = '\0';
        break;
    case AMIGA_PAD_SRC_AXIS_POS:
        if (src.index <= AMIGA_PAD_AXIS_RY)
            snprintf(buf, size, "%s +", kAxisLabel[src.index]);
        else
            buf[0] = '\0';
        break;
    case AMIGA_PAD_SRC_TRIGGER:
        if (src.index == AMIGA_PAD_AXIS_LT || src.index == AMIGA_PAD_AXIS_RT)
            snprintf(buf, size, "%s", kAxisLabel[src.index]);
        else
            buf[0] = '\0';
        break;
    default:
        buf[0] = '\0';
        break;
    }
}

int ParseSourceToken(const char *tok, AmigaPadSource *out)
{
    if (tok == NULL || tok[0] == '\0')
        return 0;

    for (int i = 0; i < AMIGA_PAD_BTN_COUNT; i++) {
        if (StrCaseEq(tok, kButtonToken[i])) {
            out->kind = AMIGA_PAD_SRC_BUTTON;
            out->index = (uint8_t)i;
            return 1;
        }
    }
    if (StrCaseEq(tok, "lefttrigger")) {
        out->kind = AMIGA_PAD_SRC_TRIGGER;
        out->index = AMIGA_PAD_AXIS_LT;
        return 1;
    }
    if (StrCaseEq(tok, "righttrigger")) {
        out->kind = AMIGA_PAD_SRC_TRIGGER;
        out->index = AMIGA_PAD_AXIS_RT;
        return 1;
    }

    size_t len = strlen(tok);
    if (len >= 2 && (tok[len - 1] == '-' || tok[len - 1] == '+')) {
        char base[32];
        if (len - 1 >= sizeof(base))
            return 0;
        memcpy(base, tok, len - 1);
        base[len - 1] = '\0';
        for (int i = 0; i <= AMIGA_PAD_AXIS_RY; i++) {
            if (StrCaseEq(base, kAxisToken[i])) {
                out->kind = (tok[len - 1] == '-') ? AMIGA_PAD_SRC_AXIS_NEG : AMIGA_PAD_SRC_AXIS_POS;
                out->index = (uint8_t)i;
                return 1;
            }
        }
    }
    return 0;
}

const char *TrimLeft(const char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        p++;
    return p;
}

void TrimRight(char *s)
{
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n'))
        s[--len] = '\0';
}

AmigaPadTracked *FindTracked(AmigaPadEngine *eng, uint32_t id)
{
    if (id == 0)
        return NULL;
    for (int i = 0; i < AMIGA_PAD_MAX_PADS; i++) {
        if (eng->tracked[i].connected && eng->tracked[i].id == id)
            return &eng->tracked[i];
    }
    return NULL;
}

int8_t ChooseOwnerForNewPad(const AmigaPadEngine *eng)
{
    bool has_p0 = false, has_p1 = false;
    for (int i = 0; i < AMIGA_PAD_MAX_PADS; i++) {
        if (!eng->tracked[i].connected)
            continue;
        if (eng->tracked[i].owner == 0)
            has_p0 = true;
        else if (eng->tracked[i].owner == 1)
            has_p1 = true;
    }
    if (!has_p0)
        return 0;
    if (!has_p1)
        return 1;
    return 0;
}

AmigaPadTracked *EnsureTracked(AmigaPadEngine *eng, uint32_t id)
{
    AmigaPadTracked *existing = FindTracked(eng, id);
    if (existing != NULL)
        return existing;
    for (int i = 0; i < AMIGA_PAD_MAX_PADS; i++) {
        if (!eng->tracked[i].connected) {
            int8_t owner = ChooseOwnerForNewPad(eng);
            memset(&eng->tracked[i], 0, sizeof(eng->tracked[i]));
            eng->tracked[i].id = id;
            eng->tracked[i].connected = 1;
            eng->tracked[i].owner = owner;
            eng->devices_changed = 1;
            return &eng->tracked[i];
        }
    }
    return NULL;
}

} // namespace

// ---- Pure math helpers ------------------------------------------------------

extern "C" int AmigaPad_ScaleAxis(int value, int deadzone_pct, int saturation_pct)
{
    int dz = ClampInt(deadzone_pct, 0, 99) * INPUT_FULL / 100;
    int sat = ClampInt(saturation_pct, 1, 100) * INPUT_FULL / 100;
    if (value <= dz)
        return 0;
    if (value >= sat || sat <= dz)
        return INPUT_FULL;
    return (int)((long long)(value - dz) * INPUT_FULL / (sat - dz));
}

extern "C" int AmigaPad_ApplyCurve(int value, int curve_pct)
{
    int pct = ClampInt(curve_pct, 0, 100);
    if (pct == 0 || value <= 0)
        return value;
    if (value >= INPUT_FULL)
        return INPUT_FULL;
    long long v = value;
    long long cubic = v * v / INPUT_FULL * v / INPUT_FULL;
    return (int)((v * (100 - pct) + cubic * pct) / 100);
}

extern "C" int16_t AmigaPad_SquareStickAxis(int16_t axis, int16_t other)
{
    // Match input_sdl.cpp: map round thumbstick gate onto square gate so
    // diagonals still reach full lock. Uses double sqrt/fabs (safe on 68k FPU).
    double x = (double)axis / 32767.0;
    double y = (double)other / 32767.0;
    double ax = fabs(x);
    double ay = fabs(y);
    double longest = ax > ay ? ax : ay;
    if (longest <= 0.0)
        return 0;
    double val = x * sqrt(x * x + y * y) / longest;
    if (val > 1.0)
        val = 1.0;
    else if (val < -1.0)
        val = -1.0;
    long rounded = (long)(val >= 0.0 ? (val * 32767.0 + 0.5) : (val * 32767.0 - 0.5));
    if (rounded > 32767)
        rounded = 32767;
    if (rounded < -32768)
        rounded = -32768;
    return (int16_t)rounded;
}

// ---- Driver manager ---------------------------------------------------------

extern "C" int AmigaPadManager_Init(AmigaPadManager *mgr,
                                    const AmigaPadDriver *const *drivers,
                                    int count)
{
    if (mgr == NULL)
        return 0;
    memset(mgr, 0, sizeof(*mgr));
    mgr->initialized = 1;

    int n = count < AMIGA_PAD_MAX_DRIVERS ? count : AMIGA_PAD_MAX_DRIVERS;
    int active_count = 0;

    for (int i = 0; i < n; i++) {
        const AmigaPadDriver *drv = drivers[i];
        if (drv == NULL || drv->name == NULL || drv->poll == NULL)
            continue;
        mgr->drivers[mgr->driver_count] = drv;
        int idx = mgr->driver_count++;
        if (drv->init == NULL || drv->init()) {
            mgr->active[idx] = 1;
            active_count++;
        }
    }
    return active_count;
}

extern "C" void AmigaPadManager_Shutdown(AmigaPadManager *mgr)
{
    if (mgr == NULL || !mgr->initialized)
        return;
    for (int i = 0; i < mgr->driver_count; i++) {
        if (mgr->active[i] && mgr->drivers[i] != NULL && mgr->drivers[i]->shutdown != NULL)
            mgr->drivers[i]->shutdown();
        mgr->active[i] = 0;
    }
    memset(mgr->pads, 0, sizeof(mgr->pads));
    mgr->connected_count = 0;
    mgr->initialized = 0;
}

extern "C" int AmigaPadManager_Poll(AmigaPadManager *mgr)
{
    if (mgr == NULL || !mgr->initialized)
        return 0;

    memset(mgr->pads, 0, sizeof(mgr->pads));
    for (int i = 0; i < AMIGA_PAD_MAX_PADS; i++) {
        mgr->routes[i].driver_index = -1;
        mgr->routes[i].driver_slot = -1;
    }

    uint8_t claimed_ll_ports = 0; // bitmask of lowlevel ports 0..3 already owned
    int out_count = 0;

    for (int d = 0; d < mgr->driver_count && out_count < AMIGA_PAD_MAX_PADS; d++) {
        if (!mgr->active[d] || mgr->drivers[d] == NULL || mgr->drivers[d]->poll == NULL)
            continue;

        AmigaPadState local[AMIGA_PAD_MAX_PADS];
        memset(local, 0, sizeof(local));
        for (int s = 0; s < AMIGA_PAD_MAX_PADS; s++)
            local[s].lowlevel_port = -1;

        int n = mgr->drivers[d]->poll(local, AMIGA_PAD_MAX_PADS);
        if (n <= 0)
            continue;
        if (n > AMIGA_PAD_MAX_PADS)
            n = AMIGA_PAD_MAX_PADS;

        bool is_lowlevel = StrCaseEq(mgr->drivers[d]->name, "lowlevel") != 0;

        for (int s = 0; s < n && out_count < AMIGA_PAD_MAX_PADS; s++) {
            if (!local[s].connected)
                continue;
            int ll_port = local[s].lowlevel_port;
            if (is_lowlevel && ll_port >= 0 && ll_port < 4 && (claimed_ll_ports & (1u << ll_port)))
                continue; // Already reported with full analog fidelity by a higher-priority driver.
            if (ll_port >= 0 && ll_port < 4)
                claimed_ll_ports |= (uint8_t)(1u << ll_port);

            if (local[s].id == 0)
                local[s].id = ((uint32_t)(d + 1) << 16) | (uint32_t)(s + 1);

            mgr->pads[out_count] = local[s];
            mgr->routes[out_count].driver_index = d;
            mgr->routes[out_count].driver_slot = s;
            out_count++;
        }
    }

    mgr->connected_count = out_count;
    return out_count;
}

extern "C" void AmigaPadManager_SetRumble(AmigaPadManager *mgr, int pad_index, uint8_t low, uint8_t high)
{
    if (mgr == NULL || !mgr->initialized || pad_index < 0 || pad_index >= mgr->connected_count)
        return;
    int d = mgr->routes[pad_index].driver_index;
    int slot = mgr->routes[pad_index].driver_slot;
    if (d < 0 || d >= mgr->driver_count || !mgr->active[d])
        return;
    if (mgr->drivers[d] != NULL && mgr->drivers[d]->set_rumble != NULL)
        mgr->drivers[d]->set_rumble(slot, low, high);
}

// ---- Portable packet decoders -----------------------------------------------

extern "C" void AmigaPad_ConvertXbox360W(const AmigaPadXbox360WRaw *raw, const char *name, AmigaPadState *out)
{
    if (out == NULL)
        return;
    memset(out, 0, sizeof(*out));
    out->lowlevel_port = -1;
    if (raw == NULL || !raw->connected)
        return;

    out->connected = 1;
    out->lowlevel_port = (raw->port < 4) ? (int8_t)raw->port : -1;
    out->caps = AMIGA_PAD_CAP_ANALOG_STICK | AMIGA_PAD_CAP_ANALOG_TRIGGERS | AMIGA_PAD_CAP_RUMBLE;
    out->buttons = DecodeXInputButtons(raw->buttons);

    // xbox360w.h has Y up = positive; canonical AmigaPadState uses Y up = negative (SDL).
    out->axes[AMIGA_PAD_AXIS_LX] = raw->lx;
    out->axes[AMIGA_PAD_AXIS_LY] = NegateStickAxis(raw->ly);
    out->axes[AMIGA_PAD_AXIS_RX] = raw->rx;
    out->axes[AMIGA_PAD_AXIS_RY] = NegateStickAxis(raw->ry);
    out->axes[AMIGA_PAD_AXIS_LT] = ScaleTriggerU8(raw->lt);
    out->axes[AMIGA_PAD_AXIS_RT] = ScaleTriggerU8(raw->rt);
    CopyName(out->name, name, "Xbox 360 Wireless");
}

extern "C" void AmigaPad_ConvertUniPad(const AmigaPadUniPadRaw *raw, AmigaPadState *out)
{
    if (out == NULL)
        return;
    memset(out, 0, sizeof(*out));
    out->lowlevel_port = -1;
    if (raw == NULL || !raw->connected)
        return;

    out->connected = 1;
    out->lowlevel_port = (raw->port < 4) ? (int8_t)raw->port : -1;
    out->caps = AMIGA_PAD_CAP_ANALOG_STICK | AMIGA_PAD_CAP_ANALOG_TRIGGERS;
    if (raw->has_rumble)
        out->caps |= AMIGA_PAD_CAP_RUMBLE;
    out->buttons = DecodeXInputButtons(raw->buttons);

    // unipad.h has Y up = positive; canonical AmigaPadState uses Y up = negative (SDL).
    out->axes[AMIGA_PAD_AXIS_LX] = raw->lx;
    out->axes[AMIGA_PAD_AXIS_LY] = NegateStickAxis(raw->ly);
    out->axes[AMIGA_PAD_AXIS_RX] = raw->rx;
    out->axes[AMIGA_PAD_AXIS_RY] = NegateStickAxis(raw->ry);
    out->axes[AMIGA_PAD_AXIS_LT] = (raw->lt10 > 0 || raw->lt == 0)
                                       ? ScaleTriggerU10(raw->lt10)
                                       : ScaleTriggerU8(raw->lt);
    out->axes[AMIGA_PAD_AXIS_RT] = (raw->rt10 > 0 || raw->rt == 0)
                                       ? ScaleTriggerU10(raw->rt10)
                                       : ScaleTriggerU8(raw->rt);
    CopyName(out->name, UniPadTypeName(raw->pad_type), "UniPad Controller");
}

extern "C" int AmigaPad_ConvertLowLevel(int port, uint32_t digital_state, uint32_t analog_state, AmigaPadState *out)
{
    // Standard AmigaOS <libraries/lowlevel.h> + <libraries/lowlevel_ext.h> bit masks.
    const uint32_t kTypeMask = 0xF0000000u;
    const uint32_t kTypeGameCtlr = (1u << 28);
    const uint32_t kTypeJoystk = (3u << 28);
    const uint32_t kTypeAnalogue = (14u << 28);

    const uint32_t kJoyUp = (1u << 3);
    const uint32_t kJoyDown = (1u << 2);
    const uint32_t kJoyLeft = (1u << 1);
    const uint32_t kJoyRight = (1u << 0);

    const uint32_t kBtnBlue = (1u << 23);
    const uint32_t kBtnRed = (1u << 22);
    const uint32_t kBtnYellow = (1u << 21);
    const uint32_t kBtnGreen = (1u << 20);
    const uint32_t kBtnForward = (1u << 19);
    const uint32_t kBtnReverse = (1u << 18);
    const uint32_t kBtnPlay = (1u << 17);

    memset(out, 0, sizeof(*out));
    out->lowlevel_port = -1;

    uint32_t dig_type = digital_state & kTypeMask;
    uint32_t ana_type = analog_state & kTypeMask;
    bool has_analog = (ana_type == kTypeAnalogue);
    bool is_gamectlr = (dig_type == kTypeGameCtlr);
    bool is_joystk = (dig_type == kTypeJoystk);

    if (!has_analog && !is_gamectlr && !is_joystk)
        return 0;

    out->id = 0x4C4C0000u | (uint32_t)(port & 0xFF);
    out->connected = 1;
    out->lowlevel_port = (port >= 0 && port < 4) ? (int8_t)port : -1;

    uint32_t btns = 0;
    if (digital_state & kJoyUp)    btns |= AMIGA_PAD_BIT(AMIGA_PAD_BTN_DPAD_UP);
    if (digital_state & kJoyDown)  btns |= AMIGA_PAD_BIT(AMIGA_PAD_BTN_DPAD_DOWN);
    if (digital_state & kJoyLeft)  btns |= AMIGA_PAD_BIT(AMIGA_PAD_BTN_DPAD_LEFT);
    if (digital_state & kJoyRight) btns |= AMIGA_PAD_BIT(AMIGA_PAD_BTN_DPAD_RIGHT);

    if (digital_state & kBtnRed)    btns |= AMIGA_PAD_BIT(AMIGA_PAD_BTN_A);
    if (digital_state & kBtnBlue)   btns |= AMIGA_PAD_BIT(AMIGA_PAD_BTN_B);
    if (digital_state & kBtnGreen)  btns |= AMIGA_PAD_BIT(AMIGA_PAD_BTN_X);
    if (digital_state & kBtnYellow) btns |= AMIGA_PAD_BIT(AMIGA_PAD_BTN_Y);
    if (digital_state & kBtnPlay)   btns |= AMIGA_PAD_BIT(AMIGA_PAD_BTN_START);

    // Map CD32 shoulder buttons to triggers (digital full-scale) so gas/brake
    // work out of the box with the standard gamepad profile, and also expose
    // RB/LB for manual shifting when rebound.
    if (digital_state & kBtnForward) {
        btns |= AMIGA_PAD_BIT(AMIGA_PAD_BTN_RB);
        out->axes[AMIGA_PAD_AXIS_RT] = 32767;
    }
    if (digital_state & kBtnReverse) {
        btns |= AMIGA_PAD_BIT(AMIGA_PAD_BTN_LB);
        out->axes[AMIGA_PAD_AXIS_LT] = 32767;
    }
    out->buttons = btns;

    if (has_analog) {
        uint8_t raw_x = (uint8_t)(analog_state & 0xFFu);
        uint8_t raw_y = (uint8_t)((analog_state >> 8) & 0xFFu);
        out->axes[AMIGA_PAD_AXIS_LX] = ScaleAnalogU8(raw_x);
        out->axes[AMIGA_PAD_AXIS_LY] = ScaleAnalogU8(raw_y);
        // Only Poseidon/Neptune hid.class analogue pads support lowlevel_ext rumble.
        out->caps = AMIGA_PAD_CAP_ANALOG_STICK | AMIGA_PAD_CAP_RUMBLE;
        snprintf(out->name, AMIGA_PAD_NAME_SIZE, "LowLevel Analog P%d", port);
    } else {
        out->caps = AMIGA_PAD_CAP_DIGITAL_ONLY;
        snprintf(out->name, AMIGA_PAD_NAME_SIZE, "%s P%d",
                 is_gamectlr ? "CD32 Pad" : "Joystick", port);
    }
    return 1;
}

// ---- Portable gamepad engine ------------------------------------------------

extern "C" void AmigaPadEngine_RestoreDefaults(AmigaPadEngine *eng)
{
    if (eng == NULL)
        return;
    AmigaPadBindings *b = &eng->bindings;
    memset(b, 0, sizeof(*b));

    AmigaPadSource none = { AMIGA_PAD_SRC_NONE, 0 };
    // Match OpenCMR2's SDL gamepad defaults, with D-pad steering fallback so
    // digital-only pads steer out of the box while stick remains analog.
    SetActionSources(b, INPUT_STEER_LEFT,   MakeAxisNeg(AMIGA_PAD_AXIS_LX), MakeBtn(AMIGA_PAD_BTN_DPAD_LEFT), none);
    SetActionSources(b, INPUT_STEER_RIGHT,  MakeAxisPos(AMIGA_PAD_AXIS_LX), MakeBtn(AMIGA_PAD_BTN_DPAD_RIGHT), none);
    SetActionSources(b, INPUT_THROTTLE,     MakeTrig(AMIGA_PAD_AXIS_RT), none, none);
    SetActionSources(b, INPUT_BRAKE,        MakeTrig(AMIGA_PAD_AXIS_LT), none, none);
    SetActionSources(b, INPUT_HANDBRAKE,    MakeBtn(AMIGA_PAD_BTN_A), none, none);
    SetActionSources(b, INPUT_SHIFT_UP,     MakeBtn(AMIGA_PAD_BTN_RB), none, none);
    SetActionSources(b, INPUT_SHIFT_DOWN,   MakeBtn(AMIGA_PAD_BTN_LB), none, none);
    SetActionSources(b, INPUT_CAMERA,       MakeBtn(AMIGA_PAD_BTN_Y), none, none);
    SetActionSources(b, INPUT_LOOK_BACK,    MakeBtn(AMIGA_PAD_BTN_B), none, none);
    SetActionSources(b, INPUT_PAUSE,        MakeBtn(AMIGA_PAD_BTN_START), MakeBtn(AMIGA_PAD_BTN_BACK), none);
    SetActionSources(b, INPUT_MENU_LEFT,    MakeBtn(AMIGA_PAD_BTN_DPAD_LEFT), MakeAxisNeg(AMIGA_PAD_AXIS_LX), none);
    SetActionSources(b, INPUT_MENU_RIGHT,   MakeBtn(AMIGA_PAD_BTN_DPAD_RIGHT), MakeAxisPos(AMIGA_PAD_AXIS_LX), none);
    SetActionSources(b, INPUT_MENU_UP,      MakeBtn(AMIGA_PAD_BTN_DPAD_UP), MakeAxisNeg(AMIGA_PAD_AXIS_LY), none);
    SetActionSources(b, INPUT_MENU_DOWN,    MakeBtn(AMIGA_PAD_BTN_DPAD_DOWN), MakeAxisPos(AMIGA_PAD_AXIS_LY), none);
    SetActionSources(b, INPUT_MENU_CONFIRM, MakeBtn(AMIGA_PAD_BTN_A), none, none);
    SetActionSources(b, INPUT_MENU_BACK,    MakeBtn(AMIGA_PAD_BTN_B), none, none);

    b->deadzone = kDefaultDeadzone;
    b->saturation = kDefaultSaturation;
    b->steering_curve = kDefaultCurve;
    b->rumble = kDefaultRumble;
    eng->changed = 1;
}

extern "C" void AmigaPadEngine_Init(AmigaPadEngine *eng)
{
    if (eng == NULL)
        return;
    memset(eng, 0, sizeof(*eng));
    AmigaPadEngine_RestoreDefaults(eng);
    eng->saved = eng->bindings;
    eng->changed = 0;
}

extern "C" void AmigaPadEngine_MarkSaved(AmigaPadEngine *eng)
{
    if (eng == NULL)
        return;
    eng->saved = eng->bindings;
    eng->changed = 0;
}

extern "C" void AmigaPadEngine_ReloadSaved(AmigaPadEngine *eng)
{
    if (eng == NULL)
        return;
    eng->bindings = eng->saved;
    eng->changed = 0;
}

extern "C" void AmigaPadEngine_Update(AmigaPadEngine *eng,
                                      const AmigaPadState *pads,
                                      int pad_count,
                                      int local_players,
                                      uint32_t now_ms)
{
    if (eng == NULL)
        return;
    (void)now_ms;

    if (pad_count < 0)
        pad_count = 0;
    if (pad_count > AMIGA_PAD_MAX_PADS)
        pad_count = AMIGA_PAD_MAX_PADS;

    memset(eng->pads, 0, sizeof(eng->pads));
    if (pads != NULL && pad_count > 0) {
        memcpy(eng->pads, pads, (size_t)pad_count * sizeof(AmigaPadState));
        for (int i = 0; i < pad_count; i++) {
            if (eng->pads[i].connected && eng->pads[i].id == 0)
                eng->pads[i].id = (uint32_t)(i + 1);
        }
    }
    eng->connected_count = pad_count;

    // Reconcile tracked pads by stable ID so unplugging pad 0 never shifts
    // pad 1's priming, active state, or player ownership onto player 1.
    for (int t = 0; t < AMIGA_PAD_MAX_PADS; t++) {
        if (!eng->tracked[t].connected)
            continue;
        bool still_present = false;
        for (int i = 0; i < pad_count; i++) {
            if (eng->pads[i].connected && eng->pads[i].id == eng->tracked[t].id) {
                still_present = true;
                break;
            }
        }
        if (!still_present) {
            uint32_t gone_id = eng->tracked[t].id;
            for (int p = 0; p < INPUT_PLAYERS; p++) {
                if (eng->players[p].last_pad_id == gone_id)
                    eng->players[p].last_pad_id = 0;
                if (eng->players[p].steering_pad_id == gone_id)
                    eng->players[p].steering_pad_id = 0;
            }
            memset(&eng->tracked[t], 0, sizeof(eng->tracked[t]));
            eng->devices_changed = 1;
        }
    }

    AmigaPadTracked *pad_tracked[AMIGA_PAD_MAX_PADS] = {};
    for (int i = 0; i < pad_count; i++) {
        if (eng->pads[i].connected)
            pad_tracked[i] = EnsureTracked(eng, eng->pads[i].id);
    }

    // West face button (X) clears a binding on the Controls pages.
    bool west_down = false;
    for (int i = 0; i < pad_count; i++) {
        if (eng->pads[i].connected && (eng->pads[i].buttons & AMIGA_PAD_BIT(AMIGA_PAD_BTN_X)))
            west_down = true;
    }
    eng->clear_pressed = (west_down && !eng->clear_held) ? 1 : 0;
    eng->clear_held = west_down ? 1 : 0;
    eng->gave_input = 0;

    int lp = local_players < 1 ? 1 : local_players > INPUT_PLAYERS ? INPUT_PLAYERS : local_players;

    for (int player = 0; player < INPUT_PLAYERS; player++) {
        AmigaPadPlayerState *ps = &eng->players[player];
        memset(ps->values, 0, sizeof(ps->values));

        // With 1 local player, player 0 takes all pads and player 1 gets none.
        if (lp < 2 && player > 0)
            continue;

        bool steer_analog = false, steer_digital = false;
        bool pedal_analog = false, pedal_digital = false;
        bool has_analog_stick = false;

        for (int i = 0; i < pad_count; i++) {
            const AmigaPadState *pad = &eng->pads[i];
            AmigaPadTracked *tr = pad_tracked[i];
            if (!pad->connected || tr == NULL)
                continue;
            if (lp >= 2 && tr->owner != player)
                continue;
            if (pad->caps & AMIGA_PAD_CAP_ANALOG_STICK)
                has_analog_stick = true;

            bool primed = tr->primed[player] != 0;
            for (int action = 0; action < INPUT_ACTION_COUNT; action++) {
                bool a = false, d = false;
                int val = EvaluateAction(pad, &eng->bindings, action, &a, &d);
                if (val > ps->values[action])
                    ps->values[action] = val;

                bool pressed = val > INPUT_FULL / 4 && !tr->active[player][action];
                if (val > INPUT_FULL / 4)
                    tr->active[player][action] = 1;
                else if (val < INPUT_FULL / 8)
                    tr->active[player][action] = 0;

                if (pressed && primed) {
                    ps->last_pad_id = pad->id;
                    if (action <= INPUT_STEER_RIGHT)
                        ps->steering_pad_id = pad->id;
                    eng->gave_input = 1;
                }

                if (action <= INPUT_STEER_RIGHT) {
                    if (a) steer_analog = true;
                    if (d) steer_digital = true;
                } else if (action == INPUT_THROTTLE || action == INPUT_BRAKE) {
                    if (a) pedal_analog = true;
                    if (d) pedal_digital = true;
                }
            }
            tr->primed[player] = 1;
        }

        if (steer_analog || steer_digital) {
            ps->analog_steering = steer_analog ? 1 : 0;
            ps->steering_decided = 1;
        }
        if (pedal_analog || pedal_digital) {
            ps->analog_pedals = pedal_analog ? 1 : 0;
            ps->pedals_decided = 1;
        }

        // Gamepad thumbsticks always use eased steering (matching input_sdl.cpp):
        // this is a device-kind property, NOT per-frame digital/analog state,
        // because Replay_InitCarStreamState snapshots Input_IsSmoothSteering once
        // at race start before the player moves the stick.
        ps->smooth_steering = has_analog_stick ? 1 : 0;
    }
}

extern "C" void AmigaPadEngine_NotifyKeyboardChannel(AmigaPadEngine *eng, int player, int action)
{
    if (eng == NULL || player < 0 || player >= INPUT_PLAYERS)
        return;
    if (action <= INPUT_STEER_RIGHT) {
        eng->players[player].analog_steering = 0;
        eng->players[player].steering_decided = 1;
    } else if (action == INPUT_THROTTLE || action == INPUT_BRAKE) {
        eng->players[player].analog_pedals = 0;
        eng->players[player].pedals_decided = 1;
    }
}

extern "C" int AmigaPadEngine_GetAction(const AmigaPadEngine *eng, int player, int action)
{
    if (eng == NULL || player < 0 || player >= INPUT_PLAYERS || action < 0 || action >= INPUT_ACTION_COUNT)
        return 0;
    return eng->players[player].values[action];
}

extern "C" int AmigaPadEngine_GetProfileAction(const AmigaPadEngine *eng, int action)
{
    if (eng == NULL || action < 0 || action >= INPUT_ACTION_COUNT)
        return 0;
    int best = 0;
    for (int i = 0; i < eng->connected_count; i++) {
        int v = EvaluateAction(&eng->pads[i], &eng->bindings, action, NULL, NULL);
        if (v > best)
            best = v;
    }
    return best;
}

extern "C" int AmigaPadEngine_IsAnalogSteering(const AmigaPadEngine *eng, int player)
{
    if (eng == NULL || player < 0 || player >= INPUT_PLAYERS)
        return 0;
    return eng->players[player].analog_steering != 0;
}

extern "C" int AmigaPadEngine_IsAnalogPedals(const AmigaPadEngine *eng, int player)
{
    if (eng == NULL || player < 0 || player >= INPUT_PLAYERS)
        return 0;
    return eng->players[player].analog_pedals != 0;
}

extern "C" int AmigaPadEngine_IsSmoothSteering(const AmigaPadEngine *eng, int player)
{
    if (eng == NULL || player < 0 || player >= INPUT_PLAYERS)
        return 0;
    return eng->players[player].smooth_steering != 0;
}

extern "C" int AmigaPadEngine_ConsumeDevicesChanged(AmigaPadEngine *eng)
{
    if (eng == NULL)
        return 0;
    int changed = eng->devices_changed != 0;
    eng->devices_changed = 0;
    return changed;
}

extern "C" int AmigaPadEngine_IsClearPressed(const AmigaPadEngine *eng)
{
    return (eng != NULL && eng->clear_pressed != 0) ? 1 : 0;
}

extern "C" const char *AmigaPadEngine_GetProfileName(const AmigaPadEngine *eng)
{
    if (eng == NULL || eng->connected_count <= 0)
        return "";
    return eng->pads[0].name;
}

extern "C" void AmigaPadEngine_GetBindingText(const AmigaPadEngine *eng, int action, char *text, int size)
{
    if (text == NULL || size <= 0)
        return;
    text[0] = '\0';
    if (eng == NULL || action < 0 || action >= INPUT_ACTION_COUNT)
        return;
    for (int i = 0; i < AMIGA_PAD_SOURCES_PER_ACTION; i++) {
        AmigaPadSource src = eng->bindings.actions[action][i];
        if (src.kind == AMIGA_PAD_SRC_NONE)
            continue;
        char label[32];
        FormatSourceLabel(src, label, sizeof(label));
        if (label[0] == '\0')
            continue;
        size_t used = strlen(text);
        snprintf(text + used, (size_t)size - used, "%s%s", used ? " / " : "", label);
    }
}

extern "C" void AmigaPadEngine_ClearBinding(AmigaPadEngine *eng, int action)
{
    if (eng == NULL || action < 0 || action >= INPUT_ACTION_COUNT)
        return;
    bool had_any = false;
    for (int i = 0; i < AMIGA_PAD_SOURCES_PER_ACTION; i++) {
        if (eng->bindings.actions[action][i].kind != AMIGA_PAD_SRC_NONE)
            had_any = true;
        eng->bindings.actions[action][i].kind = AMIGA_PAD_SRC_NONE;
        eng->bindings.actions[action][i].index = 0;
    }
    if (had_any)
        eng->changed = 1;
}

extern "C" int AmigaPadEngine_GetSetting(const AmigaPadEngine *eng, int setting)
{
    if (eng == NULL)
        return 0;
    switch (setting) {
    case INPUT_SETTING_DEADZONE: return eng->bindings.deadzone;
    case INPUT_SETTING_CURVE:    return eng->bindings.steering_curve;
    case INPUT_SETTING_RUMBLE:   return eng->bindings.rumble;
    case INPUT_SETTING_ENABLED:  return 1;
    default:                     return 0;
    }
}

extern "C" void AmigaPadEngine_SetSetting(AmigaPadEngine *eng, int setting, int value, uint32_t now_ms)
{
    if (eng == NULL)
        return;
    switch (setting) {
    case INPUT_SETTING_DEADZONE: {
        int clamped = ClampInt(value, 0, 99);
        if (eng->bindings.deadzone == clamped)
            return;
        eng->bindings.deadzone = clamped;
        eng->changed = 1;
        break;
    }
    case INPUT_SETTING_CURVE: {
        int clamped = ClampInt(value, 0, 100);
        if (eng->bindings.steering_curve == clamped)
            return;
        eng->bindings.steering_curve = clamped;
        eng->changed = 1;
        break;
    }
    case INPUT_SETTING_RUMBLE: {
        int clamped = ClampInt(value, 0, 100);
        if (eng->bindings.rumble == clamped)
            return;
        eng->bindings.rumble = clamped;
        eng->changed = 1;
        AmigaPadEngine_TriggerTestRumble(eng, now_ms);
        break;
    }
    default:
        break;
    }
}

// ---- Capture & rebinding ----------------------------------------------------

extern "C" void AmigaPadEngine_BeginCapture(AmigaPadEngine *eng, int action, uint32_t now_ms)
{
    if (eng == NULL || action < 0 || action >= INPUT_ACTION_COUNT)
        return;
    eng->capturing = 1;
    eng->capture_action = action;
    eng->capture_start_ms = now_ms;
    memcpy(eng->capture_base, eng->pads, sizeof(eng->capture_base));
}

extern "C" void AmigaPadEngine_CancelCapture(AmigaPadEngine *eng)
{
    if (eng != NULL)
        eng->capturing = 0;
}

static void SwapDrivingSource(AmigaPadBindings *b, int action, AmigaPadSource incoming, AmigaPadSource previous)
{
    if (action >= kDrivingActionCount)
        return;
    for (int other = 0; other < kDrivingActionCount; other++) {
        if (other == action)
            continue;
        for (int k = 0; k < AMIGA_PAD_SOURCES_PER_ACTION; k++) {
            if (SourceEquals(b->actions[other][k], incoming))
                b->actions[other][k] = previous;
        }
    }
}

static void BindCapturedSource(AmigaPadEngine *eng, int action, AmigaPadSource captured)
{
    AmigaPadSource previous = eng->bindings.actions[action][0];
    SwapDrivingSource(&eng->bindings, action, captured, previous);

    AmigaPadSource none = { AMIGA_PAD_SRC_NONE, 0 };
    SetActionSources(&eng->bindings, action, captured, none, none);

    // An axis half bound to one steering direction auto-binds the opposite half
    // to the other steering direction (matching input_sdl.cpp), swapping if
    // another driving action already used that opposite half.
    if ((action == INPUT_STEER_LEFT || action == INPUT_STEER_RIGHT) &&
        (captured.kind == AMIGA_PAD_SRC_AXIS_NEG || captured.kind == AMIGA_PAD_SRC_AXIS_POS)) {
        int opposite_action = (action == INPUT_STEER_LEFT) ? INPUT_STEER_RIGHT : INPUT_STEER_LEFT;
        AmigaPadSource opposite = captured;
        opposite.kind = (captured.kind == AMIGA_PAD_SRC_AXIS_NEG)
                            ? AMIGA_PAD_SRC_AXIS_POS
                            : AMIGA_PAD_SRC_AXIS_NEG;
        AmigaPadSource opp_prev = eng->bindings.actions[opposite_action][0];
        SwapDrivingSource(&eng->bindings, opposite_action, opposite, opp_prev);
        SetActionSources(&eng->bindings, opposite_action, opposite, none, none);
    }

    eng->changed = 1;
    eng->capturing = 0;
}

extern "C" int AmigaPadEngine_UpdateCapture(AmigaPadEngine *eng, uint32_t now_ms)
{
    if (eng == NULL || !eng->capturing)
        return -1;

    const int kAxisThreshold = 16384; // 50% deflection

    for (int i = 0; i < eng->connected_count; i++) {
        const AmigaPadState *now = &eng->pads[i];
        AmigaPadState *base = &eng->capture_base[i];
        if (!now->connected)
            continue;

        // Buttons: ignore buttons held when capture began until released.
        for (int btn = 0; btn < AMIGA_PAD_BTN_COUNT; btn++) {
            uint32_t bit = AMIGA_PAD_BIT(btn);
            if (!(now->buttons & bit)) {
                base->buttons &= ~bit;
                continue;
            }
            if (base->buttons & bit)
                continue;
            BindCapturedSource(eng, eng->capture_action, MakeBtn(btn));
            return 1;
        }

        // Sticks
        for (int axis = 0; axis <= AMIGA_PAD_AXIS_RY; axis++) {
            int cur = now->axes[axis];
            int prev = base->axes[axis];
            if (cur > -kAxisThreshold / 2 && cur < kAxisThreshold / 2)
                base->axes[axis] = 0;
            if (cur <= -kAxisThreshold && prev > -kAxisThreshold) {
                BindCapturedSource(eng, eng->capture_action, MakeAxisNeg(axis));
                return 1;
            }
            if (cur >= kAxisThreshold && prev < kAxisThreshold) {
                BindCapturedSource(eng, eng->capture_action, MakeAxisPos(axis));
                return 1;
            }
        }

        // Triggers
        for (int axis = AMIGA_PAD_AXIS_LT; axis <= AMIGA_PAD_AXIS_RT; axis++) {
            int cur = now->axes[axis];
            int prev = base->axes[axis];
            if (cur < kAxisThreshold / 2)
                base->axes[axis] = 0;
            if (cur >= kAxisThreshold && prev < kAxisThreshold) {
                BindCapturedSource(eng, eng->capture_action, MakeTrig(axis));
                return 1;
            }
        }
    }

    if ((uint32_t)(now_ms - eng->capture_start_ms) >= kCaptureTimeoutMs) {
        eng->capturing = 0;
        return -1;
    }
    return 0;
}

// ---- Rumble -----------------------------------------------------------------

extern "C" void AmigaPadEngine_SetRumble(AmigaPadEngine *eng, int player, int low, int high, uint32_t now_ms)
{
    if (eng == NULL || player < 0 || player >= INPUT_PLAYERS)
        return;
    eng->rumble_low[player] = ClampInt(low, 0, INPUT_FULL);
    eng->rumble_high[player] = ClampInt(high, 0, INPUT_FULL);
    eng->rumble_last_ms[player] = now_ms;
    eng->rumble_active[player] = (eng->rumble_low[player] > 0 || eng->rumble_high[player] > 0) ? 1 : 0;
}

extern "C" void AmigaPadEngine_TriggerTestRumble(AmigaPadEngine *eng, uint32_t now_ms)
{
    if (eng == NULL)
        return;
    eng->test_rumble_active = 1;
    eng->test_rumble_end_ms = now_ms + kTestRumbleMs;
}

static uint8_t ScaleRumbleMotor(int value, int setting_pct)
{
    if (value <= 0 || setting_pct <= 0)
        return 0;
    long long scaled = (long long)value * setting_pct / 100;
    long long u8 = (scaled * 255 + INPUT_FULL / 2) / INPUT_FULL;
    if (u8 > 255)
        u8 = 255;
    return (uint8_t)u8;
}

static int FindMergedPadById(const AmigaPadManager *mgr, uint32_t id)
{
    if (id == 0)
        return -1;
    for (int i = 0; i < mgr->connected_count; i++) {
        if (mgr->pads[i].connected && mgr->pads[i].id == id)
            return i;
    }
    return -1;
}

extern "C" void AmigaPadEngine_ApplyRumble(AmigaPadEngine *eng, AmigaPadManager *mgr, uint32_t now_ms)
{
    if (eng == NULL || mgr == NULL)
        return;

    uint8_t pad_low[AMIGA_PAD_MAX_PADS] = {};
    uint8_t pad_high[AMIGA_PAD_MAX_PADS] = {};

    if (eng->test_rumble_active) {
        if ((int32_t)(now_ms - eng->test_rumble_end_ms) >= 0) {
            eng->test_rumble_active = 0;
        } else {
            uint8_t lvl = ScaleRumbleMotor(INPUT_FULL * 3 / 4, eng->bindings.rumble);
            for (int i = 0; i < mgr->connected_count; i++) {
                if (mgr->pads[i].caps & AMIGA_PAD_CAP_RUMBLE) {
                    pad_low[i] = lvl;
                    pad_high[i] = lvl;
                }
            }
        }
    }

    for (int player = 0; player < INPUT_PLAYERS; player++) {
        if (!eng->rumble_active[player])
            continue;
        uint32_t elapsed = now_ms - eng->rumble_last_ms[player];
        if (elapsed >= kRumbleTimeoutMs) {
            eng->rumble_low[player] = 0;
            eng->rumble_high[player] = 0;
            eng->rumble_active[player] = 0;
            continue;
        }

        // Smooth linear fade out over kRumbleTimeoutMs (250 ms) without refresh.
        int fade_num = (int)(kRumbleTimeoutMs - elapsed);
        int faded_low = (int)((long long)eng->rumble_low[player] * fade_num / (int)kRumbleTimeoutMs);
        int faded_high = (int)((long long)eng->rumble_high[player] * fade_num / (int)kRumbleTimeoutMs);
        uint8_t lo = ScaleRumbleMotor(faded_low, eng->bindings.rumble);
        uint8_t hi = ScaleRumbleMotor(faded_high, eng->bindings.rumble);

        uint32_t target_id = eng->players[player].steering_pad_id;
        if (target_id == 0)
            target_id = eng->players[player].last_pad_id;

        int target = FindMergedPadById(mgr, target_id);
        if (target >= 0) {
            if (mgr->pads[target].caps & AMIGA_PAD_CAP_RUMBLE) {
                if (lo > pad_low[target]) pad_low[target] = lo;
                if (hi > pad_high[target]) pad_high[target] = hi;
            }
        } else {
            // Before a player has steered/used a pad, rumble all of that player's pads.
            for (int i = 0; i < mgr->connected_count; i++) {
                if (!(mgr->pads[i].caps & AMIGA_PAD_CAP_RUMBLE))
                    continue;
                AmigaPadTracked *tr = FindTracked(eng, mgr->pads[i].id);
                int owner = tr != NULL ? tr->owner : (i == 1 ? 1 : 0);
                if (owner == player) {
                    if (lo > pad_low[i]) pad_low[i] = lo;
                    if (hi > pad_high[i]) pad_high[i] = hi;
                }
            }
        }
    }

    for (int i = 0; i < mgr->connected_count; i++)
        AmigaPadManager_SetRumble(mgr, i, pad_low[i], pad_high[i]);
}

// ---- Serialization for controls.amiga ([gamepad] section) -------------------

extern "C" int AmigaPadEngine_Serialize(const AmigaPadBindings *b, char *buf, size_t size)
{
    if (b == NULL || buf == NULL || size == 0)
        return 0;

    size_t used = 0;
    int w = snprintf(buf + used, size - used, "[gamepad]\n");
    if (w < 0 || (size_t)w >= size - used)
        return 0;
    used += (size_t)w;

    for (int action = 0; action < INPUT_ACTION_COUNT; action++) {
        w = snprintf(buf + used, size - used, "%s =", kActionNames[action]);
        if (w < 0 || (size_t)w >= size - used)
            return 0;
        used += (size_t)w;

        bool first = true;
        for (int k = 0; k < AMIGA_PAD_SOURCES_PER_ACTION; k++) {
            if (b->actions[action][k].kind == AMIGA_PAD_SRC_NONE)
                continue;
            char tok[32];
            FormatSourceToken(b->actions[action][k], tok, sizeof(tok));
            if (tok[0] == '\0')
                continue;
            w = snprintf(buf + used, size - used, "%s%s", first ? " " : " | ", tok);
            if (w < 0 || (size_t)w >= size - used)
                return 0;
            used += (size_t)w;
            first = false;
        }
        w = snprintf(buf + used, size - used, "\n");
        if (w < 0 || (size_t)w >= size - used)
            return 0;
        used += (size_t)w;
    }

    w = snprintf(buf + used, size - used,
                 "deadzone = %d\nsaturation = %d\nsteering_curve = %d\nrumble = %d\n",
                 b->deadzone, b->saturation, b->steering_curve, b->rumble);
    if (w < 0 || (size_t)w >= size - used)
        return 0;
    used += (size_t)w;
    return (int)used;
}

extern "C" int AmigaPadEngine_ParseLine(AmigaPadBindings *b, const char *line)
{
    if (b == NULL || line == NULL)
        return 0;
    const char *p = TrimLeft(line);
    if (*p == '\0' || *p == '#' || *p == ';' || *p == '[')
        return 0;

    const char *eq = strchr(p, '=');
    if (eq == NULL)
        return 0;

    char key[64];
    size_t key_len = (size_t)(eq - p);
    if (key_len >= sizeof(key))
        return 0;
    memcpy(key, p, key_len);
    key[key_len] = '\0';
    TrimRight(key);

    char val[256];
    snprintf(val, sizeof(val), "%s", TrimLeft(eq + 1));
    TrimRight(val);

    int parsed = 0;
    if (StrCaseEq(key, "deadzone")) {
        if (!ParseIntStrict(val, &parsed))
            return 0;
        b->deadzone = ClampInt(parsed, 0, 99);
        return 1;
    }
    if (StrCaseEq(key, "saturation")) {
        if (!ParseIntStrict(val, &parsed))
            return 0;
        b->saturation = ClampInt(parsed, 1, 100);
        return 1;
    }
    if (StrCaseEq(key, "steering_curve")) {
        if (!ParseIntStrict(val, &parsed))
            return 0;
        b->steering_curve = ClampInt(parsed, 0, 100);
        return 1;
    }
    if (StrCaseEq(key, "rumble")) {
        if (!ParseIntStrict(val, &parsed))
            return 0;
        b->rumble = ClampInt(parsed, 0, 100);
        return 1;
    }

    for (int action = 0; action < INPUT_ACTION_COUNT; action++) {
        if (!StrCaseEq(key, kActionNames[action]))
            continue;
        for (int k = 0; k < AMIGA_PAD_SOURCES_PER_ACTION; k++) {
            b->actions[action][k].kind = AMIGA_PAD_SRC_NONE;
            b->actions[action][k].index = 0;
        }
        int slot = 0;
        char *cursor = val;
        while (*cursor != '\0' && slot < AMIGA_PAD_SOURCES_PER_ACTION) {
            char *bar = strchr(cursor, '|');
            if (bar != NULL)
                *bar = '\0';
            char *tok = (char *)TrimLeft(cursor);
            TrimRight(tok);
            AmigaPadSource src;
            if (tok[0] != '\0' && ParseSourceToken(tok, &src))
                b->actions[action][slot++] = src;
            if (bar == NULL)
                break;
            cursor = bar + 1;
        }
        return 1;
    }
    return 0;
}
