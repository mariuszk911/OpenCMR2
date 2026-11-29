/*
 * Fork-owned Amiga gamepad driver abstraction and portable action/binding core.
 *
 * Domain B only (no -malign-int, no game headers). This header is also
 * NDK-free so the core logic and driver manager can be unit-tested on the host.
 */
#ifndef OPENCMR2_INPUT_AMIGA_PAD_H
#define OPENCMR2_INPUT_AMIGA_PAD_H

#include "input/amiga_pad_drivers.h"
#include "port/input.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AMIGA_PAD_MAX_DRIVERS 8
#define AMIGA_PAD_SOURCES_PER_ACTION 3

typedef struct AmigaPadRoute {
    int driver_index;
    int driver_slot;
} AmigaPadRoute;

typedef struct AmigaPadManager {
    const AmigaPadDriver *drivers[AMIGA_PAD_MAX_DRIVERS];
    uint8_t active[AMIGA_PAD_MAX_DRIVERS];
    int driver_count;
    int initialized;
    AmigaPadState pads[AMIGA_PAD_MAX_PADS];
    AmigaPadRoute routes[AMIGA_PAD_MAX_PADS];
    int connected_count;
} AmigaPadManager;

/* Initializes all registered drivers in priority order. Returns number of active drivers. */
int AmigaPadManager_Init(AmigaPadManager *mgr,
                         const AmigaPadDriver *const *drivers,
                         int count);
void AmigaPadManager_Shutdown(AmigaPadManager *mgr);
/* Polls active drivers in priority order, deduplicating lowlevel ports already
 * claimed by a higher-priority driver. Returns number of connected pads. */
int AmigaPadManager_Poll(AmigaPadManager *mgr);
void AmigaPadManager_SetRumble(AmigaPadManager *mgr, int pad_index, uint8_t low, uint8_t high);

/* ---- Portable gamepad binding & action engine ---------------------------- */

enum AmigaPadSourceKind {
    AMIGA_PAD_SRC_NONE = 0,
    AMIGA_PAD_SRC_BUTTON,   /* index: AmigaPadButton */
    AMIGA_PAD_SRC_AXIS_NEG, /* index: AMIGA_PAD_AXIS_LX..RY */
    AMIGA_PAD_SRC_AXIS_POS, /* index: AMIGA_PAD_AXIS_LX..RY */
    AMIGA_PAD_SRC_TRIGGER   /* index: AMIGA_PAD_AXIS_LT..RT */
};

typedef struct AmigaPadSource {
    uint8_t kind;
    uint8_t index;
} AmigaPadSource;

typedef struct AmigaPadBindings {
    AmigaPadSource actions[INPUT_ACTION_COUNT][AMIGA_PAD_SOURCES_PER_ACTION];
    int deadzone;       /* percent 0..99 (default 2) */
    int saturation;     /* percent 1..100 (default 95) */
    int steering_curve; /* percent 0..100 (default 0) */
    int rumble;         /* percent 0..100 (default 100) */
} AmigaPadBindings;

typedef struct AmigaPadTracked {
    uint32_t id;        /* 0 = unused slot */
    uint8_t connected;
    int8_t owner;       /* player 0 or 1, stable across unplugs */
    uint8_t primed[INPUT_PLAYERS];
    uint8_t active[INPUT_PLAYERS][INPUT_ACTION_COUNT];
} AmigaPadTracked;

typedef struct AmigaPadPlayerState {
    int values[INPUT_ACTION_COUNT];
    uint8_t analog_steering;
    uint8_t steering_decided;
    uint8_t analog_pedals;
    uint8_t pedals_decided;
    uint8_t smooth_steering;
    uint32_t last_pad_id;     /* stable id of pad last used, or 0 */
    uint32_t steering_pad_id; /* stable id of pad last steered with, or 0 */
} AmigaPadPlayerState;

typedef struct AmigaPadEngine {
    AmigaPadBindings bindings;
    AmigaPadBindings saved;
    AmigaPadState pads[AMIGA_PAD_MAX_PADS];
    int connected_count;
    uint8_t devices_changed;
    uint8_t changed;
    AmigaPadTracked tracked[AMIGA_PAD_MAX_PADS];
    AmigaPadPlayerState players[INPUT_PLAYERS];
    uint8_t clear_held;
    uint8_t clear_pressed;
    uint8_t gave_input;
    /* Capture state */
    uint8_t capturing;
    int capture_action;
    uint32_t capture_start_ms;
    AmigaPadState capture_base[AMIGA_PAD_MAX_PADS];
    /* Rumble state per player (0..INPUT_FULL) */
    int rumble_low[INPUT_PLAYERS];
    int rumble_high[INPUT_PLAYERS];
    uint32_t rumble_last_ms[INPUT_PLAYERS];
    uint8_t rumble_active[INPUT_PLAYERS];
    uint8_t test_rumble_active;
    uint32_t test_rumble_end_ms;
} AmigaPadEngine;

void AmigaPadEngine_Init(AmigaPadEngine *eng);
void AmigaPadEngine_RestoreDefaults(AmigaPadEngine *eng);
void AmigaPadEngine_MarkSaved(AmigaPadEngine *eng);
void AmigaPadEngine_ReloadSaved(AmigaPadEngine *eng);

/* Updates actions and channel modes from the latest polled pad snapshots.
 * local_players: 1 or 2. now_ms: monotonic millisecond clock. */
void AmigaPadEngine_Update(AmigaPadEngine *eng,
                           const AmigaPadState *pads,
                           int pad_count,
                           int local_players,
                           uint32_t now_ms);

/* Notifies the engine that keyboard input was used for a player's steering or
 * pedals on this frame so analog/digital mode switches back cleanly. */
void AmigaPadEngine_NotifyKeyboardChannel(AmigaPadEngine *eng, int player, int action);

int AmigaPadEngine_GetAction(const AmigaPadEngine *eng, int player, int action);
int AmigaPadEngine_GetProfileAction(const AmigaPadEngine *eng, int action);
int AmigaPadEngine_IsAnalogSteering(const AmigaPadEngine *eng, int player);
int AmigaPadEngine_IsAnalogPedals(const AmigaPadEngine *eng, int player);
int AmigaPadEngine_IsSmoothSteering(const AmigaPadEngine *eng, int player);
int AmigaPadEngine_ConsumeDevicesChanged(AmigaPadEngine *eng);
int AmigaPadEngine_IsClearPressed(const AmigaPadEngine *eng);
const char *AmigaPadEngine_GetProfileName(const AmigaPadEngine *eng);
void AmigaPadEngine_GetBindingText(const AmigaPadEngine *eng, int action, char *text, int size);
void AmigaPadEngine_ClearBinding(AmigaPadEngine *eng, int action);
int AmigaPadEngine_GetSetting(const AmigaPadEngine *eng, int setting);
void AmigaPadEngine_SetSetting(AmigaPadEngine *eng, int setting, int value, uint32_t now_ms);

void AmigaPadEngine_BeginCapture(AmigaPadEngine *eng, int action, uint32_t now_ms);
/* Returns 1 once bound, -1 on timeout/cancel, 0 while waiting. */
int AmigaPadEngine_UpdateCapture(AmigaPadEngine *eng, uint32_t now_ms);
void AmigaPadEngine_CancelCapture(AmigaPadEngine *eng);

/* Rumble: scales by rumble setting and fades out over 250ms without refresh. */
void AmigaPadEngine_SetRumble(AmigaPadEngine *eng, int player, int low, int high, uint32_t now_ms);
void AmigaPadEngine_TriggerTestRumble(AmigaPadEngine *eng, uint32_t now_ms);
void AmigaPadEngine_ApplyRumble(AmigaPadEngine *eng, AmigaPadManager *mgr, uint32_t now_ms);

/* Serialization of [gamepad] section text for controls.amiga. */
int AmigaPadEngine_Serialize(const AmigaPadBindings *b, char *buf, size_t size);
int AmigaPadEngine_ParseLine(AmigaPadBindings *b, const char *line);

/* Pure math helpers exposed for host unit tests. */
int AmigaPad_ScaleAxis(int value, int deadzone_pct, int saturation_pct);
int AmigaPad_ApplyCurve(int value, int curve_pct);
int16_t AmigaPad_SquareStickAxis(int16_t axis, int16_t other);

#ifdef __cplusplus
}
#endif

#endif /* OPENCMR2_INPUT_AMIGA_PAD_H */
