// Input on AmigaOS:
// - Keyboard: the input.device / IDCMP handler in amiga_sys.cpp is the source
//   of truth for the two keyboard players and raw text entry.
// - Gamepads: pluggable backend drivers (unipad.class, xbox360w.class,
//   lowlevel.library + lowlevel_ext.h) managed through AmigaPadManager and
//   mapped onto OpenCMR2's analog/digital action interface by AmigaPadEngine.
//
// Bindings live in "controls.amiga" in the user directory: two lines of
// hexadecimal DIK key pairs for the keyboard players (backward-compatible with
// earlier builds), followed by an optional [gamepad] section.
#include "port/input.h"
#include "port/sys.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "input/amiga_pad.h"
#include "input/amiga_pad_drivers.h"
#include "platform/amiga/amiga_keys.h"
#include "platform/amiga/amiga_sys.h"

struct InputDevice {
    int kind;
};

namespace {
InputDevice s_keyboard = { 1 };
InputDevice s_mouse = { 2 };
InputDevice s_gamepad = { 3 };

const int KEYS_PER_ACTION = 2;
const int PROFILE_GAMEPAD = INPUT_PLAYERS;

struct Bindings {
    unsigned char key[INPUT_ACTION_COUNT][KEYS_PER_ACTION];
};

// DIK codes of the two keyboard players: the defaults of the SDL build,
// except player 2's gears, which are Page Up/Page Down there; an Amiga
// keyboard has neither, so they are Keypad + (up) and Keypad - (down).
const Bindings s_defaults[INPUT_PLAYERS] = {
    { {
        { 0xCB, 0 }, { 0xCD, 0 }, { 0xC8, 0 }, { 0xD0, 0 }, { 0x39, 0 },
        { 0x1B, 0 }, { 0x1A, 0 }, { 0x2E, 0 }, { 0x13, 0 }, { 0x01, 0 },
        { 0xCB, 0 }, { 0xCD, 0 }, { 0xC8, 0 }, { 0xD0, 0 }, { 0x1C, 0x9C }, { 0x01, 0 },
    } },
    { {
        { 0x4B, 0 }, { 0x4D, 0 }, { 0x48, 0 }, { 0x50, 0 }, { 0x51, 0 },
        { 0x4E, 0 }, { 0x4A, 0 }, { 0x49, 0 }, { 0x47, 0 }, { 0x01, 0 },
        { 0xCB, 0 }, { 0xCD, 0 }, { 0xC8, 0 }, { 0xD0, 0 }, { 0x1C, 0x9C }, { 0x01, 0 },
    } },
};

Bindings s_bindings[INPUT_PLAYERS];
Bindings s_saved[INPUT_PLAYERS];
bool s_loaded = false;
bool s_fileExists = false;
bool s_changed = false;
int s_localPlayers = 2;
bool s_textEntryOpen = false;

// Gamepad subsystem state.
AmigaPadManager s_padManager;
AmigaPadEngine s_padEngine;
bool s_padsInit = false;
bool s_padExitRegistered = false;

// Delete or Backspace clears a binding on the controls pages; when a gamepad
// is connected, its west face button (X) also clears.
const unsigned char DIK_CLEAR_DELETE = 0xD3;
const unsigned char DIK_CLEAR_BACKSPACE = 0x0E;
bool s_clearHeld = false;
bool s_clearPressed = false;
int s_lastUsedProfile = -1;

// Capture of the next key or gamepad input for an action.
bool s_capturing = false;
int s_captureProfile = 0;
int s_captureAction = 0;
unsigned char s_captureBase[256];
uint32_t s_captureStartMs = 0;

void ShutdownPads(void)
{
    if (!s_padsInit)
        return;
    AmigaPadManager_Shutdown(&s_padManager);
    s_padsInit = false;
}

void InitPads(void)
{
    if (s_padsInit)
        return;
    s_padsInit = true;
    AmigaPadEngine_Init(&s_padEngine);

#ifdef __AMIGA__
    static const AmigaPadDriver *const kDrivers[] = {
        &g_amigaPadDriver_unipad,
        &g_amigaPadDriver_xbox360w,
        &g_amigaPadDriver_lowlevel,
    };
    int active = AmigaPadManager_Init(&s_padManager, kDrivers, 3);
    Sys_Log("input: gamepad manager initialized (%d active drivers)", active);
#else
    AmigaPadManager_Init(&s_padManager, NULL, 0);
#endif

    if (!s_padExitRegistered) {
        if (atexit(ShutdownPads) == 0)
            s_padExitRegistered = true;
    }
}

bool UserPath(char *path, size_t size)
{
    const char *dir = AmigaSys_GetUserDir();
    if (dir == NULL || dir[0] == '\0')
        return false;
    size_t length = strlen(dir);
    const char *separator = (dir[length - 1] == ':' || dir[length - 1] == '/') ? "" : "/";
    return snprintf(path, size, "%s%scontrols.amiga", dir, separator) < (int)size;
}

void Load(void)
{
    if (s_loaded)
        return;
    s_loaded = true;
    InitPads();
    memcpy(s_bindings, s_defaults, sizeof(s_bindings));
    char path[512];
    if (UserPath(path, sizeof(path))) {
        if (FILE *file = fopen(path, "r")) {
            Bindings loaded[INPUT_PLAYERS];
            memcpy(loaded, s_bindings, sizeof(loaded));
            bool ok = true;
            for (int player = 0; player < INPUT_PLAYERS && ok; player++) {
                for (int action = 0; action < INPUT_ACTION_COUNT && ok; action++) {
                    for (int k = 0; k < KEYS_PER_ACTION && ok; k++) {
                        unsigned value = 0;
                        if (fscanf(file, "%x", &value) != 1 || value > 0xFF)
                            ok = false;
                        else
                            loaded[player].key[action][k] = (unsigned char)value;
                    }
                }
            }
            if (ok) {
                memcpy(s_bindings, loaded, sizeof(loaded));
                s_fileExists = true;
                // Optional [gamepad] section appended after the two keyboard lines.
                char line[256];
                bool in_gamepad = false;
                while (fgets(line, sizeof(line), file) != NULL) {
                    if (strncmp(line, "[gamepad]", 9) == 0) {
                        in_gamepad = true;
                        continue;
                    }
                    if (in_gamepad) {
                        if (line[0] == '[')
                            break;
                        AmigaPadEngine_ParseLine(&s_padEngine.bindings, line);
                    }
                }
            }
            fclose(file);
        }
    }
    memcpy(s_saved, s_bindings, sizeof(s_saved));
    AmigaPadEngine_MarkSaved(&s_padEngine);
}

bool ActionDown(const Bindings &bindings, int action)
{
    for (int k = 0; k < KEYS_PER_ACTION; k++) {
        if (bindings.key[action][k] != 0 && AmigaSys_IsKeyDown(bindings.key[action][k]))
            return true;
    }
    return false;
}

int KeyboardActionValue(int player, int action)
{
    if (ActionDown(s_bindings[player], action))
        return INPUT_FULL;
    if (player == 0 && s_localPlayers == 1 && ActionDown(s_bindings[1], action))
        return INPUT_FULL;
    return 0;
}

bool HasGamepadProfile(void)
{
    return s_padEngine.connected_count > 0;
}

} // namespace

extern "C" void Input_Update(void)
{
    Load();
    uint32_t now_ms = Sys_GetTicks();

    int pad_count = AmigaPadManager_Poll(&s_padManager);
    AmigaPadEngine_Update(&s_padEngine, s_padManager.pads, pad_count, s_localPlayers, now_ms);

    // Track keyboard usage so analog steering/pedals switch back to digital
    // cleanly when the player touches the keyboard. Only driving actions (0..8)
    // update s_lastUsedProfile so shared menu arrows/Return/Esc do not pick
    // Keyboard 2 when opening the Controls page.
    int keyProfileThisFrame = -1;
    for (int player = 0; player < INPUT_PLAYERS; player++) {
        for (int action = 0; action < 9; action++) {
            if (ActionDown(s_bindings[player], action)) {
                if (action <= INPUT_BRAKE) {
                    int target = (s_localPlayers == 1) ? 0 : player;
                    AmigaPadEngine_NotifyKeyboardChannel(&s_padEngine, target, action);
                }
                if (keyProfileThisFrame < 0)
                    keyProfileThisFrame = player;
            }
        }
    }
    if (keyProfileThisFrame >= 0)
        s_lastUsedProfile = keyProfileThisFrame;
    if (s_padEngine.gave_input)
        s_lastUsedProfile = PROFILE_GAMEPAD;

    AmigaPadEngine_ApplyRumble(&s_padEngine, &s_padManager, now_ms);

    bool keyClear = AmigaSys_IsKeyDown(DIK_CLEAR_DELETE) || AmigaSys_IsKeyDown(DIK_CLEAR_BACKSPACE);
    bool keyClearPressed = keyClear && !s_clearHeld;
    s_clearHeld = keyClear;
    s_clearPressed = keyClearPressed || (AmigaPadEngine_IsClearPressed(&s_padEngine) != 0);
}

extern "C" void Input_SetLocalPlayers(int count)
{
    s_localPlayers = count < 1 ? 1 : count > INPUT_PLAYERS ? INPUT_PLAYERS : count;
}

extern "C" void Input_SetTextEntryOpen(BOOL open)
{
    s_textEntryOpen = open != 0;
}

extern "C" int Input_GetAction(int player, int action)
{
    Load();
    if (s_textEntryOpen || player < 0 || player >= INPUT_PLAYERS || action < 0 || action >= INPUT_ACTION_COUNT)
        return 0;
    int keyVal = KeyboardActionValue(player, action);
    int padVal = AmigaPadEngine_GetAction(&s_padEngine, player, action);
    return keyVal > padVal ? keyVal : padVal;
}

extern "C" BOOL Input_IsAnalogSteering(int player)
{
    Load();
    return AmigaPadEngine_IsAnalogSteering(&s_padEngine, player) ? TRUE : FALSE;
}

extern "C" BOOL Input_IsAnalogPedals(int player)
{
    Load();
    return AmigaPadEngine_IsAnalogPedals(&s_padEngine, player) ? TRUE : FALSE;
}

extern "C" BOOL Input_IsSmoothSteering(int player)
{
    Load();
    return AmigaPadEngine_IsSmoothSteering(&s_padEngine, player) ? TRUE : FALSE;
}

extern "C" BOOL Input_DevicesChanged(void)
{
    Load();
    return AmigaPadEngine_ConsumeDevicesChanged(&s_padEngine) ? TRUE : FALSE;
}

extern "C" InputDevice *Input_GetFeedbackDevice(int player)
{
    Load();
    if (player < 0 || player >= INPUT_PLAYERS || s_padEngine.connected_count <= 0)
        return NULL;
    for (int i = 0; i < s_padEngine.connected_count; i++) {
        int owner = (i == 1) ? 1 : 0;
        if ((owner == player || (player == 0 && s_localPlayers < 2)) &&
            (s_padEngine.pads[i].caps & AMIGA_PAD_CAP_RUMBLE))
            return &s_gamepad;
    }
    return NULL;
}

extern "C" void Input_SetRumble(int player, int low, int high)
{
    Load();
    AmigaPadEngine_SetRumble(&s_padEngine, player, low, high, Sys_GetTicks());
}

extern "C" void Input_ImportKeyboardKeys(int player, const BYTE keys[9])
{
    Load();
    if (s_fileExists || player < 0 || player >= INPUT_PLAYERS)
        return;
    for (int action = 0; action < 9; action++) {
        if (keys[action] != 0) {
            s_bindings[player].key[action][0] = keys[action];
            s_bindings[player].key[action][1] = 0;
        }
    }
    s_changed = true;
}

extern "C" void Input_SaveBindings(void)
{
    char path[512];
    if (!s_loaded || (!s_changed && !s_padEngine.changed) || !UserPath(path, sizeof(path)))
        return;
    FILE *file = fopen(path, "w");
    if (file == NULL) {
        Sys_Log("controls: cannot write %s", path);
        return;
    }
    bool ok = true;
    for (int player = 0; player < INPUT_PLAYERS && ok; player++) {
        for (int action = 0; action < INPUT_ACTION_COUNT && ok; action++) {
            if (fprintf(file, "%02x %02x%c", s_bindings[player].key[action][0], s_bindings[player].key[action][1],
                        action + 1 == INPUT_ACTION_COUNT ? '\n' : ' ') < 0)
                ok = false;
        }
    }
    char padBuf[2048];
    int len = AmigaPadEngine_Serialize(&s_padEngine.bindings, padBuf, sizeof(padBuf));
    if (len <= 0 || fwrite(padBuf, 1, (size_t)len, file) != (size_t)len)
        ok = false;
    if (fclose(file) != 0)
        ok = false;
    if (!ok) {
        Sys_Log("controls: write failed for %s", path);
        return;
    }
    memcpy(s_saved, s_bindings, sizeof(s_saved));
    AmigaPadEngine_MarkSaved(&s_padEngine);
    s_changed = false;
    s_fileExists = true;
}

// ---- controls pages: keyboard players + gamepad profile ---------------------

extern "C" int Input_GetProfileCount(void)
{
    Load();
    return INPUT_PLAYERS + (HasGamepadProfile() ? 1 : 0);
}

extern "C" int Input_GetProfileKind(int profile)
{
    if (profile == 1)
        return INPUT_PROFILE_KEYBOARD2;
    if (profile == PROFILE_GAMEPAD && HasGamepadProfile())
        return INPUT_PROFILE_GAMEPAD;
    return INPUT_PROFILE_KEYBOARD;
}

extern "C" int Input_GetLastUsedProfile(void)
{
    Load();
    if (s_lastUsedProfile == PROFILE_GAMEPAD && !HasGamepadProfile())
        return -1;
    return s_lastUsedProfile;
}

extern "C" const char *Input_GetProfileName(int profile)
{
    Load();
    if (profile == PROFILE_GAMEPAD && HasGamepadProfile())
        return AmigaPadEngine_GetProfileName(&s_padEngine);
    return "";
}

extern "C" void Input_GetBindingText(int profile, int action, char *text, int size)
{
    Load();
    if (text == NULL || size <= 0)
        return;
    text[0] = '\0';
    if (action < 0 || action >= INPUT_ACTION_COUNT)
        return;
    if (profile == PROFILE_GAMEPAD && HasGamepadProfile()) {
        AmigaPadEngine_GetBindingText(&s_padEngine, action, text, size);
        return;
    }
    if (profile < 0 || profile >= INPUT_PLAYERS)
        return;
    for (int k = 0; k < KEYS_PER_ACTION; k++) {
        unsigned char key = s_bindings[profile].key[action][k];
        if (key == 0)
            continue;
        const char *name = AmigaKey_DIKName(key);
        size_t used = strlen(text);
        snprintf(text + used, (size_t)size - used, "%s%s", used ? " / " : "", name ? name : "?");
    }
}

extern "C" int Input_GetSetting(int profile, int setting)
{
    Load();
    if (profile == PROFILE_GAMEPAD && HasGamepadProfile())
        return AmigaPadEngine_GetSetting(&s_padEngine, setting);
    return 0;
}

extern "C" void Input_SetSetting(int profile, int setting, int value)
{
    Load();
    if (profile == PROFILE_GAMEPAD && HasGamepadProfile())
        AmigaPadEngine_SetSetting(&s_padEngine, setting, value, Sys_GetTicks());
}

extern "C" void Input_TestFeedback(int profile)
{
    Load();
    if (profile == PROFILE_GAMEPAD && HasGamepadProfile())
        AmigaPadEngine_TriggerTestRumble(&s_padEngine, Sys_GetTicks());
}

extern "C" void Input_RestoreDefaults(int profile)
{
    Load();
    if (profile == PROFILE_GAMEPAD && HasGamepadProfile()) {
        AmigaPadEngine_RestoreDefaults(&s_padEngine);
        return;
    }
    if (profile < 0 || profile >= INPUT_PLAYERS)
        return;
    s_bindings[profile] = s_defaults[profile];
    s_changed = true;
}

extern "C" void Input_BeginCapture(int profile, int action)
{
    Load();
    s_capturing = false;
    AmigaPadEngine_CancelCapture(&s_padEngine);
    if (action < 0 || action >= INPUT_ACTION_COUNT)
        return;

    if (profile == PROFILE_GAMEPAD && HasGamepadProfile()) {
        s_capturing = true;
        s_captureProfile = profile;
        s_captureAction = action;
        AmigaPadEngine_BeginCapture(&s_padEngine, action, Sys_GetTicks());
        return;
    }
    if (profile < 0 || profile >= INPUT_PLAYERS)
        return;
    s_capturing = true;
    s_captureProfile = profile;
    s_captureAction = action;
    s_captureStartMs = Sys_GetTicks();
    AmigaSys_GetKeyState(s_captureBase);
}

extern "C" int Input_UpdateCapture(void)
{
    if (!s_capturing)
        return -1;

    if (s_captureProfile == PROFILE_GAMEPAD) {
        // Escape cancels gamepad capture (matching SDL).
        if (AmigaSys_IsKeyDown(INPUT_KEY_ESCAPE)) {
            AmigaPadEngine_CancelCapture(&s_padEngine);
            s_capturing = false;
            return -1;
        }
        if (AmigaSys_IsKeyDown(DIK_CLEAR_DELETE) || AmigaSys_IsKeyDown(DIK_CLEAR_BACKSPACE)) {
            AmigaPadEngine_ClearBinding(&s_padEngine, s_captureAction);
            AmigaPadEngine_CancelCapture(&s_padEngine);
            s_capturing = false;
            return 1;
        }
        int res = AmigaPadEngine_UpdateCapture(&s_padEngine, Sys_GetTicks());
        if (res != 0)
            s_capturing = false;
        return res;
    }

    unsigned char now[256];
    AmigaSys_GetKeyState(now);
    for (int key = 1; key < 256; key++) {
        if (!now[key]) {
            s_captureBase[key] = 0;
            continue;
        }
        if (s_captureBase[key])
            continue; // held since the capture began
        Bindings &bindings = s_bindings[s_captureProfile];
        // A key bound to another driving action trades places with this one.
        unsigned char previous[KEYS_PER_ACTION];
        memcpy(previous, bindings.key[s_captureAction], sizeof(previous));
        for (int other = 0; other < 9; other++) {
            if (other == s_captureAction)
                continue;
            for (int k = 0; k < KEYS_PER_ACTION; k++) {
                if (bindings.key[other][k] == key)
                    bindings.key[other][k] = previous[0];
            }
        }
        bindings.key[s_captureAction][0] = (unsigned char)key;
        bindings.key[s_captureAction][1] = 0;
        s_changed = true;
        s_capturing = false;
        return 1;
    }
    if ((uint32_t)(Sys_GetTicks() - s_captureStartMs) >= 10000u) {
        s_capturing = false;
        return -1;
    }
    return 0;
}

extern "C" void Input_ReloadBindings(void)
{
    Load();
    memcpy(s_bindings, s_saved, sizeof(s_bindings));
    AmigaPadEngine_ReloadSaved(&s_padEngine);
    s_changed = false;
}

extern "C" int Input_GetProfileAction(int profile, int action)
{
    Load();
    if (action < 0 || action >= INPUT_ACTION_COUNT)
        return 0;
    if (profile == PROFILE_GAMEPAD && HasGamepadProfile())
        return AmigaPadEngine_GetProfileAction(&s_padEngine, action);
    if (profile < 0 || profile >= INPUT_PLAYERS)
        return 0;
    return ActionDown(s_bindings[profile], action) ? INPUT_FULL : 0;
}

extern "C" void Input_ClearBinding(int profile, int action)
{
    Load();
    if (action < 0 || action >= INPUT_ACTION_COUNT)
        return;
    if (profile == PROFILE_GAMEPAD && HasGamepadProfile()) {
        AmigaPadEngine_ClearBinding(&s_padEngine, action);
        return;
    }
    if (profile < 0 || profile >= INPUT_PLAYERS)
        return;
    if (s_bindings[profile].key[action][0] == 0 && s_bindings[profile].key[action][1] == 0)
        return;
    s_bindings[profile].key[action][0] = 0;
    s_bindings[profile].key[action][1] = 0;
    s_changed = true;
}

extern "C" BOOL Input_IsClearPressed(void)
{
    return s_clearPressed ? TRUE : FALSE;
}

extern "C" const char *Input_GetClearButtonName(void)
{
    Load();
    return HasGamepadProfile() ? "X" : NULL;
}

extern "C" void Input_SetShownProfile(int profile)
{
    (void)profile;
}

extern "C" BOOL Input_HasForceFeedback(int profile)
{
    (void)profile;
    return FALSE;
}

extern "C" unsigned int Input_GetFeedbackStrength(int player)
{
    (void)player;
    return 0x8000;
}

// ---- raw keyboard and mouse -------------------------------------------------

extern "C" InputDevice *Input_OpenKeyboard(void)
{
    AmigaSys_InputInit();
    Load();
    return &s_keyboard;
}

extern "C" InputDevice *Input_OpenMouse(void)
{
    return &s_mouse;
}

extern "C" void Input_CloseDevice(InputDevice *device)
{
    // Do not shut down the gamepad manager here: CInput::RebuildAvailableInputDevices
    // closes and reopens the keyboard on hot-plug rescans and control-page updates.
    // ShutdownPads runs at process exit via atexit().
    (void)device;
}

extern "C" void Input_SetMouseExclusive(InputDevice *device, int exclusive)
{
    (void)device;
    (void)exclusive;
}

extern "C" int Input_ReadKeyboard(InputDevice *device, BYTE keys[256])
{
    if (device == NULL || keys == NULL || device->kind != 1)
        return 0;
    AmigaSys_GetKeyState(keys);
    return 1;
}

extern "C" int Input_ReadMouse(InputDevice *device, InputMouseState *state)
{
    (void)device;
    if (state != NULL)
        memset(state, 0, sizeof(*state));
    return device != NULL;
}

extern "C" int Input_IsKeyDown(int key)
{
    return AmigaSys_IsKeyDown(key);
}

extern "C" void Input_GetKeyRepeat(DWORD *delay, DWORD *interval)
{
    if (delay != NULL)
        *delay = 500;
    if (interval != NULL)
        *interval = 33;
}

extern "C" const char *Input_GetKeyName(int key)
{
    return AmigaKey_DIKName(key);
}

extern "C" InputEffect *Input_CreateEffect(InputDevice *device, const InputEffectParams *params)
{
    (void)device;
    (void)params;
    return NULL;
}

extern "C" void Input_UpdateEffect(InputEffect *effect, const InputEffectParams *params)
{
    (void)effect;
    (void)params;
}

extern "C" void Input_StartEffect(InputEffect *effect)
{
    (void)effect;
}

extern "C" int Input_IsEffectPlaying(InputEffect *effect)
{
    (void)effect;
    return 0;
}

extern "C" void Input_DestroyEffect(InputEffect *effect)
{
    (void)effect;
}

extern "C" void Input_StopAllEffects(InputDevice *device)
{
    (void)device;
}

extern "C" void Input_SetAutocenter(InputDevice *device, int enable)
{
    (void)device;
    (void)enable;
}
