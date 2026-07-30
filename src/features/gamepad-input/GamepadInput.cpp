/**
 * Gamepad support: emulates mouse + a few keyboard hotkeys from joystick input.
 *
 * FTL's own engine already has a fully reverse-engineered joystick input
 * pipeline (InputEventType::INPUT_EVENT_JOYSTICK, generated once per frame by
 * CApp::GenInputEvents and dispatched through CEvent::OnEvent) that nothing
 * in the game ever consumes, since the UI is entirely mouse-driven. This file
 * hooks that dispatch, tracks stick/dpad/button state, and drives the game's
 * *real* mouse-input entry points (CApp::OnMouseMove/OnL/RButtonDown/Up) each
 * frame as if a real mouse were moving. Those entry points are what already
 * update the cursor sprite, tooltips, aiming reticles, drag-to-move-crew, etc,
 * so everything downstream of "the mouse moved/clicked" keeps working
 * unmodified -- including in content mods like Multiverse, which never touch
 * this layer.
 *
 * CALIBRATION NOTE: FTL predates SDL2's GameController API, so its joystick
 * pipeline reports raw device button/axis indices, not a standardized
 * A/B/X/Y layout. The indices below assume a standard Xbox/XInput pad. If
 * your pad doesn't match, every joystick event is logged to FTL_HS.log
 * (device/detail/index/x/y) -- press each button once, check the log, and
 * adjust the constants in GamepadButtons below.
 */

#include "Global.h"
#include <chrono>
#include <cmath>
#include <cstring>

namespace GamepadButtons
{
    // Raw joystick button indices -- see CALIBRATION NOTE above.
    const int A = 0;      // primary action -> left click
    const int B = 1;      // secondary/cancel -> right click
    const int START = 7;  // -> Space (pause/unpause)
    const int BACK = 6;   // -> Escape (menu/cancel)
}

static const int kMaxButtons = 32;
static const float kStickDeadzone = 0.2f;
static const float kDpadDeadzone = 0.5f;
static const float kCursorSpeedPxPerSec = 900.f;

static bool g_gamepadConnected = false;
static float g_stickX = 0.f;
static float g_stickY = 0.f;
static float g_dpadX = 0.f;
static float g_dpadY = 0.f;
static bool g_buttonHeld[kMaxButtons] = { false };
static bool g_holdingLMB = false;
static bool g_holdingRMB = false;
static float g_cursorX = 0.f;
static float g_cursorY = 0.f;
static bool g_cursorInitialized = false;

static void GamepadInput_ResetState()
{
    g_stickX = g_stickY = g_dpadX = g_dpadY = 0.f;
    memset(g_buttonHeld, 0, sizeof(g_buttonHeld));
    g_holdingLMB = false;
    g_holdingRMB = false;
}

static void GamepadInput_HandleButton(CApp *cApp, int index, bool down)
{
    if (index < 0 || index >= kMaxButtons) return;
    g_buttonHeld[index] = down;

    int ix = (int)std::lround(g_cursorX);
    int iy = (int)std::lround(g_cursorY);

    if (index == GamepadButtons::A)
    {
        g_holdingLMB = down;
        if (down) cApp->OnLButtonDown(ix, iy);
        else cApp->OnLButtonUp(ix, iy);
    }
    else if (index == GamepadButtons::B)
    {
        g_holdingRMB = down;
        if (down) cApp->OnRButtonDown(ix, iy);
        else cApp->OnRButtonUp(ix, iy);
    }
    else if (index == GamepadButtons::START)
    {
        if (down) cApp->OnKeyDown(SDLKey::SDLK_SPACE);
        else cApp->OnKeyUp(SDLKey::SDLK_SPACE);
    }
    else if (index == GamepadButtons::BACK)
    {
        if (down) cApp->OnKeyDown(SDLKey::SDLK_ESCAPE);
        else cApp->OnKeyUp(SDLKey::SDLK_ESCAPE);
    }
}

// Handles every joystick InputEvent FTL's own engine generates. Nothing else
// in the game reads these today (see file header), so this is additive: a
// player with no gamepad plugged in never sees an INPUT_EVENT_JOYSTICK event
// and none of this code runs.
HOOK_METHOD(CEvent, OnEvent, (const InputEvent* inputEvent) -> void)
{
    LOG_HOOK("HOOK_METHOD -> CEvent::OnEvent -> Begin (GamepadInput.cpp)\n")

    if (inputEvent->type == InputEventType::INPUT_EVENT_JOYSTICK)
    {
        const JoystickInputEvent *jEvent = (const JoystickInputEvent*)(&inputEvent->event);

        hs_log_file("[GamepadInput] joystick event detail=%d device=%d index=%d x=%f y=%f\n",
            (int)inputEvent->detail, jEvent->device, jEvent->index, jEvent->x, jEvent->y);

        switch (inputEvent->detail)
        {
            case InputEventDetail::INPUT_JOYSTICK_CONNECTED:
                g_gamepadConnected = true;
                GamepadInput_ResetState();
                break;

            case InputEventDetail::INPUT_JOYSTICK_DISCONNECTED:
                g_gamepadConnected = false;
                GamepadInput_ResetState();
                break;

            case InputEventDetail::INPUT_JOYSTICK_STICK_CHANGE:
                // Assumes index 0 is the left stick -- unverified, see CALIBRATION NOTE.
                if (jEvent->index == 0)
                {
                    g_stickX = jEvent->x;
                    g_stickY = jEvent->y;
                }
                break;

            case InputEventDetail::INPUT_JOYSTICK_DPAD_CHANGE:
                g_dpadX = jEvent->x;
                g_dpadY = jEvent->y;
                break;

            case InputEventDetail::INPUT_JOYSTICK_BUTTON_DOWN:
                GamepadInput_HandleButton(G_->GetCApp(), jEvent->index, true);
                break;

            case InputEventDetail::INPUT_JOYSTICK_BUTTON_UP:
                GamepadInput_HandleButton(G_->GetCApp(), jEvent->index, false);
                break;

            default:
                break;
        }
    }

    super(inputEvent);
}

HOOK_METHOD(CApp, OnLoop, () -> void)
{
    LOG_HOOK("HOOK_METHOD -> CApp::OnLoop -> Begin (GamepadInput.cpp)\n")
    super();

    static std::chrono::steady_clock::time_point lastTick = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
    float deltaSeconds = std::chrono::duration<float>(now - lastTick).count();
    lastTick = now;
    if (deltaSeconds > 0.25f) deltaSeconds = 0.25f; // clamp for hitches/breakpoints

    if (!g_gamepadConnected) return;

    if (!g_cursorInitialized)
    {
        g_cursorX = screen_x * 0.5f;
        g_cursorY = screen_y * 0.5f;
        g_cursorInitialized = true;
    }

    float dirX = g_stickX;
    float dirY = g_stickY;
    if (std::sqrt(dirX * dirX + dirY * dirY) < kStickDeadzone)
    {
        dirX = (std::fabs(g_dpadX) > kDpadDeadzone) ? g_dpadX : 0.f;
        dirY = (std::fabs(g_dpadY) > kDpadDeadzone) ? g_dpadY : 0.f;
    }

    if (dirX == 0.f && dirY == 0.f) return;

    float prevX = g_cursorX;
    float prevY = g_cursorY;

    g_cursorX += dirX * kCursorSpeedPxPerSec * deltaSeconds;
    g_cursorY += dirY * kCursorSpeedPxPerSec * deltaSeconds;

    if (g_cursorX < 0.f) g_cursorX = 0.f;
    if (g_cursorY < 0.f) g_cursorY = 0.f;
    if (g_cursorX > screen_x - 1) g_cursorX = (float)(screen_x - 1);
    if (g_cursorY > screen_y - 1) g_cursorY = (float)(screen_y - 1);

    int ix = (int)std::lround(g_cursorX);
    int iy = (int)std::lround(g_cursorY);
    int xdiff = (int)std::lround(g_cursorX - prevX);
    int ydiff = (int)std::lround(g_cursorY - prevY);

    if (xdiff != 0 || ydiff != 0)
    {
        OnMouseMove(ix, iy, xdiff, ydiff, g_holdingLMB, g_holdingRMB, false);
    }
}
