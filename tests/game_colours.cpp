/*
 * The HUD, result, split, spray and game-info colours are initialised with x86
 * 0xAARRGGBB literals and read back as R,G,B,A bytes. GameColours_StoreX86Order
 * must leave the little-endian memory layout on every host (a no-op on
 * little-endian ones), run once, and leave the split-marker word alone: its
 * reader extracts bytes with shifts.
 */
#include "port/game_colour_order.h"
#include "port/types.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

extern unsigned int g_stageHudPanelColour;
extern unsigned int g_stageResultTextColour;
extern unsigned int g_splitBehindColour;
extern unsigned int g_splitBarMarkerColour;
extern int g_gameInfoBackgroundColour;
extern int g_raceCallShadowColour;
extern DWORD g_sprayColour[13];

static void Check(bool ok, const char *what)
{
    if (!ok) {
        std::fprintf(stderr, "game_colours: %s\n", what);
        std::exit(1);
    }
}

static bool Bytes(const void *word, unsigned r, unsigned g, unsigned b, unsigned a)
{
    unsigned char c[4];
    std::memcpy(c, word, 4);
    return c[0] == r && c[1] == g && c[2] == b && c[3] == a;
}

int main()
{
    // Every listed literal must still be what game/ initialises: a changed
    // upstream value would be skipped (and left in the wrong byte order on the
    // Amiga) without any other sign.
    Check(GameColours_StoreX86Order() == 0, "a listed global differs from its upstream literal");
    Check(GameColours_StoreX86Order() == 0, "a second call must not swap again");
    for (size_t i = 0; i < GameColours_Count(); i++) {
        const uint32_t v = GameColours_Upstream(i);
        Check(Bytes(GameColours_Word(i), v & 0xff, v >> 8 & 0xff, v >> 16 & 0xff, v >> 24),
              "entry bytes are not the x86 memory layout of its literal");
    }
    Check(GameColours_Count() == 23, "entry count");
    Check(Bytes(&g_stageHudPanelColour, 0xbc, 0xbe, 0xdc, 0x96), "HUD panel");
    Check(Bytes(&g_stageResultTextColour, 0xff, 0xff, 0xff, 0xb4), "result text");
    Check(Bytes(&g_splitBehindColour, 0x8a, 0x00, 0x00, 0xff), "bad split colour");
    Check(Bytes(&g_gameInfoBackgroundColour, 0xc7, 0xc7, 0xd4, 0xff), "game-info background");
    Check(Bytes(&g_raceCallShadowColour, 0x00, 0x00, 0x00, 0xff), "call shadow");
    Check(Bytes(&g_sprayColour[0], 0x5d, 0x4c, 0x3b, 0x00), "spray 0");
    Check(Bytes(&g_sprayColour[12], 0x54, 0x51, 0x4c, 0x00), "spray 12");
    Check(g_splitBarMarkerColour == 0x28ddbdbcu, "split marker keeps its numeric value");
    std::puts("game_colours: OK");
    return 0;
}
