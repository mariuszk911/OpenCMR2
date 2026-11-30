/*
 * AmigaOS gamepad backend driver interface and canonical pad snapshot.
 *
 * Intentionally free of port/types.h and port/input.h so Domain B driver
 * translation units can include AmigaOS NDK <exec/types.h> without Win32/NDK
 * typedef collisions (BYTE, WORD, LONG, ULONG, BOOL).
 */
#ifndef OPENCMR2_INPUT_AMIGA_PAD_DRIVERS_H
#define OPENCMR2_INPUT_AMIGA_PAD_DRIVERS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AMIGA_PAD_MAX_PADS 4
#define AMIGA_PAD_NAME_SIZE 32

/* Canonical button indices (0..14) and bitmask. */
enum AmigaPadButton {
    AMIGA_PAD_BTN_A = 0,
    AMIGA_PAD_BTN_B,
    AMIGA_PAD_BTN_X,
    AMIGA_PAD_BTN_Y,
    AMIGA_PAD_BTN_LB,
    AMIGA_PAD_BTN_RB,
    AMIGA_PAD_BTN_BACK,
    AMIGA_PAD_BTN_START,
    AMIGA_PAD_BTN_LS,
    AMIGA_PAD_BTN_RS,
    AMIGA_PAD_BTN_DPAD_UP,
    AMIGA_PAD_BTN_DPAD_DOWN,
    AMIGA_PAD_BTN_DPAD_LEFT,
    AMIGA_PAD_BTN_DPAD_RIGHT,
    AMIGA_PAD_BTN_GUIDE,
    AMIGA_PAD_BTN_COUNT
};

#define AMIGA_PAD_BIT(btn) (1u << (btn))

/* Canonical axis indices.
 * Sticks: -32768..32767 (left/up negative, right/down positive — matches SDL).
 * Triggers: 0..32767 (0 released, 32767 fully pressed). */
enum AmigaPadAxis {
    AMIGA_PAD_AXIS_LX = 0,
    AMIGA_PAD_AXIS_LY,
    AMIGA_PAD_AXIS_RX,
    AMIGA_PAD_AXIS_RY,
    AMIGA_PAD_AXIS_LT,
    AMIGA_PAD_AXIS_RT,
    AMIGA_PAD_AXIS_COUNT
};

/* Capability flags reported by a driver for a connected pad. */
#define AMIGA_PAD_CAP_ANALOG_STICK    (1u << 0)
#define AMIGA_PAD_CAP_ANALOG_TRIGGERS (1u << 1)
#define AMIGA_PAD_CAP_RUMBLE          (1u << 2)
#define AMIGA_PAD_CAP_DIGITAL_ONLY    (1u << 3)

typedef struct AmigaPadState {
    uint32_t id;          /* stable non-zero identity assigned by driver/manager */
    uint8_t connected;
    int8_t lowlevel_port; /* 0..3 if mirrored onto lowlevel.library, else -1 */
    uint16_t reserved;
    uint32_t caps;
    uint32_t buttons;
    int16_t axes[AMIGA_PAD_AXIS_COUNT];
    char name[AMIGA_PAD_NAME_SIZE];
} AmigaPadState;

/* Pluggable backend driver vtable (static lifetime, zero per-frame allocs). */
typedef struct AmigaPadDriver {
    const char *name;
    int (*init)(void);
    void (*shutdown)(void);
    int (*poll)(AmigaPadState *out_pads, int max_pads);
    void (*set_rumble)(int slot, uint8_t low, uint8_t high); /* optional */
} AmigaPadDriver;

/* Decoded input subset of xbox360w.h's struct XB360WPad (excludes rumble_l/r
 * and packet counter, which are driver-internal). */
typedef struct AmigaPadXbox360WRaw {
    uint8_t connected;
    uint8_t port;       /* lowlevel port 0..3, 0xff = not mapped */
    uint16_t buttons;   /* XB360W_* bitmask */
    uint8_t lt, rt;     /* 0..255 */
    int16_t lx, ly;     /* -32768..32767, up is positive */
    int16_t rx, ry;     /* -32768..32767, up is positive */
} AmigaPadXbox360WRaw;

/* Decoded input subset of unipad/unipad.h's struct UniPadInfo + pad type. */
typedef struct AmigaPadUniPadRaw {
    uint8_t connected;
    uint8_t port;       /* lowlevel port 0..3, 0xff = not mapped */
    uint16_t buttons;   /* UNIPADB_* bitmask */
    uint8_t lt, rt;     /* triggers 0..255 */
    uint16_t lt10, rt10;/* triggers 0..1023 (full 10-bit resolution) */
    int16_t lx, ly;     /* -32768..32767, up is positive */
    int16_t rx, ry;     /* -32768..32767, up is positive */
    uint8_t pad_type;   /* UNIPADTYPE_* (0..5) */
    uint8_t has_rumble; /* non-zero if rumble callback available and enabled */
} AmigaPadUniPadRaw;

/* Portable conversion helpers (compiled on host and Amiga). */
void AmigaPad_ConvertXbox360W(const AmigaPadXbox360WRaw *raw, const char *name, AmigaPadState *out);
void AmigaPad_ConvertUniPad(const AmigaPadUniPadRaw *raw, AmigaPadState *out);

/* Converts lowlevel.library ReadJoyPort(port) and optional analogue readout
 * ReadJoyPort(JP_ANALOGUE_PORT_MAGIC | port) into an AmigaPadState.
 * Returns 1 if a usable joystick/gamepad is present, 0 if empty or mouse. */
int AmigaPad_ConvertLowLevel(int port, uint32_t digital_state, uint32_t analog_state, AmigaPadState *out);

#ifdef __AMIGA__
extern const AmigaPadDriver g_amigaPadDriver_unipad;
extern const AmigaPadDriver g_amigaPadDriver_xbox360w;
extern const AmigaPadDriver g_amigaPadDriver_lowlevel;
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENCMR2_INPUT_AMIGA_PAD_DRIVERS_H */
