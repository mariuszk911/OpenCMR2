/* xbox360w_sdk.c - high-level C helper SDK for xbox360w (Poseidon & Neptune)
 *
 * Zero-libc, zero-FPU, C89-compatible implementation.
 * Uses only standard AmigaOS Exec semaphore primitives.
 */
#ifndef XB360W_HOST_TEST
#include <proto/exec.h>
#endif

#include "xbox360w_sdk.h"

/* ---------- Internal helpers (no libc) ---------- */

static void xb_zero(void *dst, ULONG len)
{
    UBYTE *p = (UBYTE *)dst;
    while (len--) {
        *p++ = 0;
    }
}

static void xb_copy(void *dst, const void *src, ULONG len)
{
    UBYTE *d = (UBYTE *)dst;
    const UBYTE *s = (const UBYTE *)src;
    while (len--) {
        *d++ = *s++;
    }
}

/* Exact 32-bit unsigned integer square root (floor(sqrt(n))), no FPU. */
static ULONG xb_isqrt32(ULONG n)
{
    ULONG res = 0;
    ULONG bit = 1UL << 30;

    while (bit > n) {
        bit >>= 2;
    }
    while (bit != 0) {
        if (n >= res + bit) {
            n -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return res;
}

/* ---------- Lifecycle & polling ---------- */

BOOL xb360w_available(void)
{
    struct SignalSemaphore *sem;

    Forbid();
    sem = FindSemaphore((STRPTR)XB360W_SEMNAME);
    Permit();
    return sem != NULL ? TRUE : FALSE;
}

void xb360w_init(struct XB360WContext *ctx)
{
    if (!ctx) return;
    xb_zero(ctx, (ULONG)sizeof(*ctx));
    ctx->available = xb360w_available();
}

void xb360w_shutdown(struct XB360WContext *ctx)
{
    if (!ctx) return;
    xb360w_stop_all_rumble(ctx);
    xb_zero(ctx, (ULONG)sizeof(*ctx));
}

BOOL xb360w_read_all(struct XB360WPad out_pads[XB360W_NUMPADS],
                     char *out_name, ULONG name_size)
{
    struct XB360WState *st;
    BOOL ok = FALSE;

    if (out_pads) {
        xb_zero(out_pads, (ULONG)(sizeof(struct XB360WPad) * XB360W_NUMPADS));
    }
    if (out_name && name_size > 0) {
        out_name[0] = '\0';
    }

    Forbid();
    st = (struct XB360WState *)FindSemaphore((STRPTR)XB360W_SEMNAME);
    if (st) {
        ObtainSemaphoreShared(&st->sem);
    }
    Permit();

    if (st) {
        if (st->version >= XB360W_VERSION) {
            UWORD n = st->numpads < XB360W_NUMPADS ? st->numpads : XB360W_NUMPADS;
            if (out_pads && n > 0) {
                xb_copy(out_pads, st->pad, (ULONG)n * (ULONG)sizeof(struct XB360WPad));
            }
            if (out_name && name_size > 0) {
                ULONG maxcopy = sizeof(st->name);
                ULONG i;
                if (name_size - 1 < maxcopy) {
                    maxcopy = name_size - 1;
                }
                for (i = 0; i < maxcopy && st->name[i] != '\0'; i++) {
                    out_name[i] = st->name[i];
                }
                out_name[i] = '\0';
            }
            ok = TRUE;
        }
        ReleaseSemaphore(&st->sem);
    }

    return ok;
}

BOOL xb360w_poll(struct XB360WContext *ctx)
{
    int i;
    BOOL ok;

    if (!ctx) return FALSE;

    xb_copy(ctx->prev_pads, ctx->pads, (ULONG)sizeof(ctx->pads));
    ok = xb360w_read_all(ctx->pads, ctx->name, (ULONG)sizeof(ctx->name));

    if (!ok) {
        ctx->available = FALSE;
        for (i = 0; i < XB360W_NUMPADS; i++) {
            ctx->rumble_l[i] = 0;
            ctx->rumble_r[i] = 0;
        }
        return FALSE;
    }

    ctx->available = TRUE;
    for (i = 0; i < XB360W_NUMPADS; i++) {
        if (ctx->pads[i].connected) {
            ctx->rumble_l[i] = ctx->pads[i].rumble_l;
            ctx->rumble_r[i] = ctx->pads[i].rumble_r;
        } else {
            ctx->rumble_l[i] = 0;
            ctx->rumble_r[i] = 0;
        }
    }
    return TRUE;
}

BOOL xb360w_poll_ex(struct XB360WContext *ctx, ULONG now_ms, ULONG probe_interval_ms)
{
    BOOL ok;

    if (!ctx) return FALSE;

    if (!ctx->available && probe_interval_ms > 0) {
        if (ctx->probed && (ULONG)(now_ms - ctx->last_probe_ms) < probe_interval_ms) {
            /* Advance prev_pads so release edges do not stick across skipped frames */
            xb_copy(ctx->prev_pads, ctx->pads, (ULONG)sizeof(ctx->pads));
            return FALSE;
        }
        ctx->probed = TRUE;
        ctx->last_probe_ms = now_ms;
    }

    ok = xb360w_poll(ctx);
    if (!ok) {
        ctx->probed = TRUE;
        ctx->last_probe_ms = now_ms;
    }
    return ok;
}

/* ---------- Pad & button queries ---------- */

BOOL xb360w_is_connected(const struct XB360WContext *ctx, int slot)
{
    if (!ctx || slot < 0 || slot >= XB360W_NUMPADS) return FALSE;
    return ctx->pads[slot].connected ? TRUE : FALSE;
}

int xb360w_connected_count(const struct XB360WContext *ctx)
{
    int i, count = 0;

    if (!ctx) return 0;
    for (i = 0; i < XB360W_NUMPADS; i++) {
        if (ctx->pads[i].connected) count++;
    }
    return count;
}

int xb360w_first_connected(const struct XB360WContext *ctx)
{
    int i;

    if (!ctx) return -1;
    for (i = 0; i < XB360W_NUMPADS; i++) {
        if (ctx->pads[i].connected) return i;
    }
    return -1;
}

const struct XB360WPad *xb360w_get_pad(const struct XB360WContext *ctx, int slot)
{
    if (!ctx || slot < 0 || slot >= XB360W_NUMPADS) return NULL;
    if (!ctx->pads[slot].connected) return NULL;
    return &ctx->pads[slot];
}

UWORD xb360w_buttons(const struct XB360WContext *ctx, int slot)
{
    if (!ctx || slot < 0 || slot >= XB360W_NUMPADS) return 0;
    return ctx->pads[slot].connected ? ctx->pads[slot].buttons : 0;
}

UWORD xb360w_buttons_pressed(const struct XB360WContext *ctx, int slot)
{
    UWORD cur, prev;

    if (!ctx || slot < 0 || slot >= XB360W_NUMPADS) return 0;
    cur = ctx->pads[slot].connected ? ctx->pads[slot].buttons : 0;
    prev = ctx->prev_pads[slot].connected ? ctx->prev_pads[slot].buttons : 0;
    return (UWORD)(cur & (UWORD)(~prev));
}

UWORD xb360w_buttons_released(const struct XB360WContext *ctx, int slot)
{
    UWORD cur, prev;

    if (!ctx || slot < 0 || slot >= XB360W_NUMPADS) return 0;
    cur = ctx->pads[slot].connected ? ctx->pads[slot].buttons : 0;
    prev = ctx->prev_pads[slot].connected ? ctx->prev_pads[slot].buttons : 0;
    return (UWORD)(prev & (UWORD)(~cur));
}

/* ---------- lowlevel.library integration ---------- */

BOOL xb360w_owns_lowlevel_port(const struct XB360WContext *ctx, UBYTE port)
{
    int i;

    if (!ctx || port > 3) return FALSE;
    for (i = 0; i < XB360W_NUMPADS; i++) {
        if (ctx->pads[i].connected && ctx->pads[i].port == port) {
            return TRUE;
        }
    }
    return FALSE;
}

/* ---------- Analog math helpers ---------- */

WORD xb360w_invert_axis(WORD value)
{
    if (value == XB360W_AXIS_MIN) return XB360W_AXIS_MAX;
    return (WORD)(-value);
}

WORD xb360w_scale_trigger_s16(UBYTE trigger)
{
    return (WORD)(((ULONG)trigger * 32767UL + 127UL) / 255UL);
}

WORD xb360w_apply_deadzone(WORD value, WORD deadzone)
{
    LONG v = (LONG)value;
    LONG dz = (LONG)deadzone;
    LONG av, out;

    if (dz <= 0) return value;
    if (dz >= 32767L) return 0;

    av = v < 0 ? -v : v;
    if (av <= dz) return 0;

    if (v > 0) {
        out = (av - dz) * 32767L / (32767L - dz);
        if (out > 32767L) out = 32767L;
        return (WORD)out;
    } else {
        out = (av - dz) * 32768L / (32768L - dz);
        if (out > 32768L) out = 32768L;
        return (WORD)(-out);
    }
}

void xb360w_apply_radial_deadzone(WORD x, WORD y, WORD deadzone,
                                  WORD *out_x, WORD *out_y)
{
    LONG lx = (LONG)x;
    LONG ly = (LONG)y;
    LONG dz = (LONG)deadzone;
    ULONG mag2, mag, clamped, target;
    LONG sx, sy;

    if (dz <= 0) {
        if (out_x) *out_x = x;
        if (out_y) *out_y = y;
        return;
    }
    if (dz >= 32767L) {
        if (out_x) *out_x = 0;
        if (out_y) *out_y = 0;
        return;
    }

    mag2 = (ULONG)(lx * lx) + (ULONG)(ly * ly);
    mag = xb_isqrt32(mag2);
    if (mag <= (ULONG)dz) {
        if (out_x) *out_x = 0;
        if (out_y) *out_y = 0;
        return;
    }

    clamped = mag > 32767UL ? 32767UL : mag;
    target = (clamped - (ULONG)dz) * 32767UL / (32767UL - (ULONG)dz);

    sx = (lx * (LONG)target) / (LONG)mag;
    sy = (ly * (LONG)target) / (LONG)mag;

    if (sx > 32767L) sx = 32767L;
    else if (sx < -32768L) sx = -32768L;
    if (sy > 32767L) sy = 32767L;
    else if (sy < -32768L) sy = -32768L;

    if (out_x) *out_x = (WORD)sx;
    if (out_y) *out_y = (WORD)sy;
}

/* ---------- Rumble control ---------- */

BOOL xb360w_set_rumble_raw(int slot, UBYTE low_motor, UBYTE high_motor)
{
    struct XB360WState *st;
    BOOL ok = FALSE;

    if (slot < 0 || slot >= XB360W_NUMPADS) return FALSE;

    Forbid();
    st = (struct XB360WState *)FindSemaphore((STRPTR)XB360W_SEMNAME);
    if (st) {
        ObtainSemaphore(&st->sem);
    }
    Permit();

    if (st) {
        if (st->version >= XB360W_VERSION && (ULONG)slot < (ULONG)st->numpads) {
            if ((low_motor != 0 || high_motor != 0) && !st->pad[slot].connected) {
                /* Do not pre-arm rumble on an empty/disconnected slot */
                ok = FALSE;
            } else {
                st->pad[slot].rumble_l = low_motor;
                st->pad[slot].rumble_r = high_motor;
                ok = TRUE;
            }
        }
        ReleaseSemaphore(&st->sem);
    }

    return ok;
}

BOOL xb360w_set_rumble(struct XB360WContext *ctx, int slot,
                       UBYTE low_motor, UBYTE high_motor)
{
    BOOL ok;

    if (!ctx || slot < 0 || slot >= XB360W_NUMPADS) return FALSE;
    if (ctx->rumble_l[slot] == low_motor && ctx->rumble_r[slot] == high_motor) {
        return ctx->available;
    }

    ok = xb360w_set_rumble_raw(slot, low_motor, high_motor);
    if (ok) {
        ctx->available = TRUE;
        ctx->rumble_l[slot] = low_motor;
        ctx->rumble_r[slot] = high_motor;
    }
    return ok;
}

void xb360w_stop_rumble(struct XB360WContext *ctx, int slot)
{
    if (!ctx || slot < 0 || slot >= XB360W_NUMPADS) return;
    if (ctx->rumble_l[slot] != 0 || ctx->rumble_r[slot] != 0) {
        xb360w_set_rumble(ctx, slot, 0, 0);
    }
}

void xb360w_stop_all_rumble(struct XB360WContext *ctx)
{
    int i;

    if (!ctx) return;
    for (i = 0; i < XB360W_NUMPADS; i++) {
        xb360w_stop_rumble(ctx, i);
    }
}
