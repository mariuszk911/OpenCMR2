#include "port/game_colour_order.h"

#include "port/endian.h"
#include "port/sys.h"
#include "port/types.h"

#include <string.h>

// The game's own definitions (game/RallyData.cpp, GameInfo.cpp, Race.cpp,
// CarEffects.cpp); the types match them. A renamed global fails to link here.
extern unsigned int g_stageHudPanelColour;
extern unsigned int g_networkStandingsPanelColour;
extern unsigned int g_splitAheadColour;
extern unsigned int g_splitBehindColour;
extern unsigned int g_stageResultTextColour;
extern unsigned int g_stageResultPanelColour;
extern unsigned int g_highlightedSplitColour;
extern int g_inRaceMenuTranslucentSubColour;
extern int g_gameInfoBackgroundColour;
extern int g_raceCallShadowColour;
extern DWORD g_sprayColour[13];

namespace {

struct Entry {
    void *word;
    uint32_t upstream; // the x86 literal the game initialises it with
    const char *name;
};

const Entry s_entries[] = {
    { &g_stageHudPanelColour, 0x96dcbebcu, "g_stageHudPanelColour" },
    { &g_networkStandingsPanelColour, 0x96ff9265u, "g_networkStandingsPanelColour" },
    { &g_splitAheadColour, 0xffa4fa2eu, "g_splitAheadColour" },
    { &g_splitBehindColour, 0xff00008au, "g_splitBehindColour" },
    { &g_stageResultTextColour, 0xb4ffffffu, "g_stageResultTextColour" },
    { &g_stageResultPanelColour, 0x96dcbebcu, "g_stageResultPanelColour" },
    { &g_highlightedSplitColour, 0xffb49696u, "g_highlightedSplitColour" },
    { &g_inRaceMenuTranslucentSubColour, 0x80dbaca7u, "g_inRaceMenuTranslucentSubColour" },
    { &g_gameInfoBackgroundColour, 0xffd4c7c7u, "g_gameInfoBackgroundColour" },
    { &g_raceCallShadowColour, 0xff000000u, "g_raceCallShadowColour" },
    { &g_sprayColour[0], 0x003b4c5du, "g_sprayColour[0]" },
    { &g_sprayColour[1], 0x005f6b78u, "g_sprayColour[1]" },
    { &g_sprayColour[2], 0x006f7576u, "g_sprayColour[2]" },
    { &g_sprayColour[3], 0x00065487u, "g_sprayColour[3]" },
    { &g_sprayColour[4], 0x0003446fu, "g_sprayColour[4]" },
    { &g_sprayColour[5], 0x00003a68u, "g_sprayColour[5]" },
    { &g_sprayColour[6], 0x00667dafu, "g_sprayColour[6]" },
    { &g_sprayColour[7], 0x00728abdu, "g_sprayColour[7]" },
    { &g_sprayColour[8], 0x00728abdu, "g_sprayColour[8]" },
    { &g_sprayColour[9], 0x006f7576u, "g_sprayColour[9]" },
    { &g_sprayColour[10], 0x006f7576u, "g_sprayColour[10]" },
    { &g_sprayColour[11], 0x0016262cu, "g_sprayColour[11]" },
    { &g_sprayColour[12], 0x004c5154u, "g_sprayColour[12]" },
};

} // namespace

extern "C" size_t GameColours_Count(void)
{
    return sizeof(s_entries) / sizeof(s_entries[0]);
}

extern "C" const void *GameColours_Word(size_t index)
{
    return index < GameColours_Count() ? s_entries[index].word : NULL;
}

extern "C" uint32_t GameColours_Upstream(size_t index)
{
    return index < GameColours_Count() ? s_entries[index].upstream : 0;
}

extern "C" size_t GameColours_StoreX86Order(void)
{
    static bool done;
    static size_t skipped;
    if (done)
        return skipped;
    done = true;
    for (size_t i = 0; i < GameColours_Count(); i++) {
        uint32_t value;
        memcpy(&value, s_entries[i].word, sizeof(value));
        // Only the untouched upstream literal is converted, so a value already
        // changed (in game/ or by an earlier call) is never swapped twice.
        if (value != s_entries[i].upstream) {
            Sys_Log("colours: %s is 0x%08x, expected 0x%08x; left as is", s_entries[i].name,
                    (unsigned)value, (unsigned)s_entries[i].upstream);
            skipped++;
            continue;
        }
        WriteLE32(s_entries[i].word, value);
    }
    return skipped;
}
