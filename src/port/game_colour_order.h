/*
 * Colour globals of the decompiled game that are initialised with x86
 * 0xAARRGGBB literals but consumed as R,G,B,A bytes (Sprite_FillRect,
 * Font_DrawText, Particle_Spawn take BYTE pointers). On a big-endian target
 * the literal's bytes land in the wrong order (a light-grey HUD panel turned
 * green). GameColours_StoreX86Order rewrites them once, at startup, to the
 * little-endian memory layout the game expects, so game/ stays unchanged.
 * It does nothing on little-endian hosts.
 */
#ifndef OPENCMR2_PORT_GAME_COLOUR_ORDER_H
#define OPENCMR2_PORT_GAME_COLOUR_ORDER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Number of globals the fixup knows (for tests). */
size_t GameColours_Count(void);

/* The i-th listed global's address and the x86 literal it is initialised with
   in game/ (for tests). */
const void *GameColours_Word(size_t index);
uint32_t GameColours_Upstream(size_t index);

/* Converts every listed global once; later calls do nothing. A global whose
   value is not the upstream literal is left alone and logged. Returns how
   many were left alone (0 when the table matches game/); the first call's
   count is returned again by later calls. */
size_t GameColours_StoreX86Order(void);

#ifdef __cplusplus
}
#endif

#endif
