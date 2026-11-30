/* xbox360w_sdk.h - high-level C/C++ helper SDK for xbox360w (Poseidon & Neptune)
 *
 * Wraps the "xbox360w.state" Exec SignalSemaphore protocol with:
 *   - safe atomic polling (never caches the semaphore pointer)
 *   - optional probe throttling when xbox360w is not resident
 *   - edge-triggered button detection (held / pressed / released)
 *   - integer-only deadzone, axis-inversion and trigger scaling (no FPU/libc)
 *   - lowlevel.library port deduplication helper
 *   - safe rumble control with caching and automatic shutdown cleanup
 *
 * Works identically on Poseidon (xbox360w.class) and Neptune (xbox360w.usbclass)
 * with zero USB stack SDK dependency. Compatible with C89, C99, C++, GCC 68k,
 * VBCC and SAS/C, with or without libc (-noixemul).
 */
#ifndef XBOX360W_SDK_H
#define XBOX360W_SDK_H

#include "xbox360w.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Polling context owned by the application.
 * Initialize with xb360w_init() and release with xb360w_shutdown().
 */
struct XB360WContext {
    struct XB360WPad pads[XB360W_NUMPADS];      /* latest snapshot */
    struct XB360WPad prev_pads[XB360W_NUMPADS]; /* previous poll snapshot */
    char  name[32];                             /* controller name from driver */
    UBYTE rumble_l[XB360W_NUMPADS];             /* last written left motor value */
    UBYTE rumble_r[XB360W_NUMPADS];             /* last written right motor value */
    BOOL  available;                            /* TRUE if semaphore was present on last poll */
    BOOL  probed;                               /* internal: throttled probe state */
    ULONG last_probe_ms;                        /* internal: timestamp of last probe */
};

/* ---------- Lifecycle & polling ---------- */

/* Initialize ctx and perform a single non-blocking availability probe. */
void xb360w_init(struct XB360WContext *ctx);

/* Stop any active rumble motors written through ctx and clear ctx. */
void xb360w_shutdown(struct XB360WContext *ctx);

/* Return TRUE if the "xbox360w.state" semaphore is currently resident. */
BOOL xb360w_available(void);

/* Stateless one-shot atomic snapshot of all pads and optional driver name.
 * Zeroes out_pads (if non-NULL) and NUL-terminates out_name (if non-NULL and
 * name_size > 0) even when the driver is not running.
 * Returns TRUE if the semaphore was found and version >= XB360W_VERSION.
 */
BOOL xb360w_read_all(struct XB360WPad out_pads[XB360W_NUMPADS],
                     char *out_name, ULONG name_size);

/* Poll the driver once per frame and update ctx (including previous state for
 * button edge detection). Clears cached rumble on disconnected pads or when
 * the driver is expunged. Returns TRUE if the driver is active.
 */
BOOL xb360w_poll(struct XB360WContext *ctx);

/* Like xb360w_poll(), but when the driver is not currently resident, only
 * probes FindSemaphore() every probe_interval_ms milliseconds (e.g. 500).
 * Eliminates per-frame Forbid() overhead on systems without xbox360w while
 * still supporting hot-plugging.
 * Pass a monotonic millisecond counter in now_ms (32-bit wrap-safe).
 */
BOOL xb360w_poll_ex(struct XB360WContext *ctx, ULONG now_ms, ULONG probe_interval_ms);

/* ---------- Pad & button queries ---------- */

/* Return TRUE if slot (0..XB360W_NUMPADS-1) currently has a connected pad. */
BOOL xb360w_is_connected(const struct XB360WContext *ctx, int slot);

/* Return the number of currently connected pads (0..XB360W_NUMPADS). */
int xb360w_connected_count(const struct XB360WContext *ctx);

/* Return the slot index (0..XB360W_NUMPADS-1) of the first connected pad,
 * or -1 if no pad is connected.
 */
int xb360w_first_connected(const struct XB360WContext *ctx);

/* Return a read-only pointer to slot's XB360WPad, or NULL if slot is out of
 * range or not connected.
 */
const struct XB360WPad *xb360w_get_pad(const struct XB360WContext *ctx, int slot);

/* Return the bitmask of buttons currently held on slot (0 if disconnected). */
UWORD xb360w_buttons(const struct XB360WContext *ctx, int slot);

/* Return the bitmask of buttons newly pressed since the previous poll. */
UWORD xb360w_buttons_pressed(const struct XB360WContext *ctx, int slot);

/* Return the bitmask of buttons newly released since the previous poll. */
UWORD xb360w_buttons_released(const struct XB360WContext *ctx, int slot);

/* ---------- lowlevel.library integration ---------- */

/* Return TRUE if any connected xbox360w pad is currently mapped to
 * lowlevel.library port (0..3). Use this to deduplicate when falling back
 * to ReadJoyPort() for non-Xbox controllers.
 */
BOOL xb360w_owns_lowlevel_port(const struct XB360WContext *ctx, UBYTE port);

/* ---------- Analog math helpers (pure integer, no FPU) ---------- */

/* Apply an axial deadzone (0..32766) to a signed stick axis (-32768..32767)
 * and smoothly rescale the remaining range back to full scale.
 */
WORD xb360w_apply_deadzone(WORD value, WORD deadzone);

/* Apply a circular (radial) deadzone (0..32766) to an (x, y) stick pair and
 * smoothly rescale the vector magnitude to 0..32767 without using floating
 * point. out_x and/or out_y may be NULL.
 */
void xb360w_apply_radial_deadzone(WORD x, WORD y, WORD deadzone,
                                  WORD *out_x, WORD *out_y);

/* Safely negate a stick axis (-32768 -> 32767, avoiding signed 16-bit
 * overflow). Useful for engines expecting Y-down (such as SDL).
 */
WORD xb360w_invert_axis(WORD value);

/* Linearly scale an 8-bit trigger (0..255) to signed 16-bit positive range
 * (0..32767).
 */
WORD xb360w_scale_trigger_s16(UBYTE trigger);

/* ---------- Rumble control ---------- */

/* Set left (low-frequency/heavy) and right (high-frequency/light) rumble
 * motors (0..255) for slot. Skips locking the semaphore if the values match
 * the last values written through ctx.
 *
 * Note: In xbox360w 0.9.x, rumble is driven on wired Xbox 360 and wired
 * Xbox One pads (polled every 50 ms); wireless receiver pads ignore the
 * fields safely.
 */
BOOL xb360w_set_rumble(struct XB360WContext *ctx, int slot,
                       UBYTE low_motor, UBYTE high_motor);

/* Stop rumble on a single slot. */
void xb360w_stop_rumble(struct XB360WContext *ctx, int slot);

/* Stop rumble on all slots. */
void xb360w_stop_all_rumble(struct XB360WContext *ctx);

/* Stateless rumble write (does not use XB360WContext caching). */
BOOL xb360w_set_rumble_raw(int slot, UBYTE low_motor, UBYTE high_motor);

#ifdef __cplusplus
}
#endif

#endif /* XBOX360W_SDK_H */
