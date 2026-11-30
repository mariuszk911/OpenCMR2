// Target-only Domain B smoke test for the Amiga gamepad drivers
// (unipad, xbox360w via xbox360w_sdk, and lowlevel).
//
// Initializes AmigaPadManager, polls once, prints any detected pads (including
// driver routing, lowlevel port, caps, buttons and axes), exercises rumble
// stop, and shuts down cleanly.
#include "input/amiga_pad.h"
#include "input/amiga_pad_drivers.h"

#include <stdio.h>

int main(void)
{
    static const AmigaPadDriver *const kDrivers[] = {
        &g_amigaPadDriver_unipad,
        &g_amigaPadDriver_xbox360w,
        &g_amigaPadDriver_lowlevel,
    };

    AmigaPadManager mgr;
    int active = AmigaPadManager_Init(&mgr, kDrivers, 3);
    printf("gamepad_probe: active_drivers=%d\n", active);

    int count = AmigaPadManager_Poll(&mgr);
    printf("gamepad_probe: connected_pads=%d\n", count);

    for (int i = 0; i < count; i++) {
        const AmigaPadState *p = &mgr.pads[i];
        int drv_idx = mgr.routes[i].driver_index;
        const char *drv_name = (drv_idx >= 0 && drv_idx < mgr.driver_count && mgr.drivers[drv_idx] != NULL)
                                   ? mgr.drivers[drv_idx]->name
                                   : "?";
        printf("  pad[%d]: driver=%s slot=%d id=0x%08lx name=\"%s\" ll_port=%d caps=0x%lx "
               "btns=0x%08lx L=(%d,%d) R=(%d,%d) T=(%d,%d)\n",
               i,
               drv_name,
               mgr.routes[i].driver_slot,
               (unsigned long)p->id,
               p->name,
               (int)p->lowlevel_port,
               (unsigned long)p->caps,
               (unsigned long)p->buttons,
               (int)p->axes[AMIGA_PAD_AXIS_LX],
               (int)p->axes[AMIGA_PAD_AXIS_LY],
               (int)p->axes[AMIGA_PAD_AXIS_RX],
               (int)p->axes[AMIGA_PAD_AXIS_RY],
               (int)p->axes[AMIGA_PAD_AXIS_LT],
               (int)p->axes[AMIGA_PAD_AXIS_RT]);
        AmigaPadManager_SetRumble(&mgr, i, 0, 0);
    }

    AmigaPadManager_Shutdown(&mgr);
    printf("gamepad_probe: ok\n");
    return 0;
}
