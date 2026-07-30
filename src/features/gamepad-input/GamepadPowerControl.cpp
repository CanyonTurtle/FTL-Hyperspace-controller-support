/**
 * Prototype: gamepad-driven system power control ("power wheel").
 *
 * Instead of free-cursor mouse emulation (see GamepadInput.cpp), this snaps
 * the emulated cursor directly onto a system's power box using the same
 * absolute screen coordinates a real mouse click would need -- computed via
 * CommandGui::GetWorldCoordinates, which is the game's own local-ship ->
 * screen-space transform -- and then fires a real click there. That makes
 * power management a single discrete button press per action with no analog
 * cursor travel, while still running through FTL's real
 * SystemBox::MouseClick/MouseRightClick, so the sound cue, hack-lockout
 * checks, and the power-bar's own hover highlight all keep working for free.
 *
 * Controls (hold Right Bumper to enter "power mode"; does nothing released):
 *   RB + D-pad Up/Down  : cycle selected system
 *   RB + A              : +1 power
 *   RB + B              : -1 power
 *   RB + Y              : set to max power (equivalent to shift-click)
 *
 * CALIBRATION / OPEN QUESTIONS (untested against a real pad or a real build):
 *  - Raw button indices for LB/RB/X/Y (4/5/2/3) assume a standard Xbox/XInput
 *    layout, same assumption GamepadButtons in GamepadInput.cpp already
 *    makes. Check FTL_HS.log for the indices your pad actually reports.
 *  - Targets SystemBox::location plus a fixed (17,17) nudge, not the
 *    SystemBox::hitBox rectangle's actual center -- hitBox's coordinate
 *    space relative to location hasn't been confirmed yet.
 *  - Assumes CommandGui::sysControl.sysBoxes (not CombatControl::sysBoxes,
 *    a separate vector on a sibling struct that this doesn't touch) is the
 *    list actually driving the player's own power UI -- inferred from
 *    SystemControl owning CreateSystemBoxes/GetSystemBox/RenderPowerBar.
 *  - This only handles the player's own systems (GetWorldCoordinates'
 *    fromTarget=false). Enemy-ship room targeting would need the same
 *    pattern with fromTarget=true against the target ShipManager's rooms.
 *  - Bypasses CApp::OnLButtonDown/Up in favor of calling
 *    CommandGui::LButtonDown/Up directly so `shift` can be passed explicitly
 *    for the max-power action, rather than faking a real shift keypress and
 *    hoping CApp reads live keyboard modifier state for it.
 */

#include "Global.h"

namespace GamepadPowerButtons
{
    const int FACE_A = 0;
    const int FACE_B = 1;
    const int FACE_Y = 3;
    const int RB = 5;
}

static bool g_powerModeHeld = false;
static int g_selectedSystemIndex = -1;
static int g_lastDpadYSign = 0;

static void GamepadPower_ClickAt(Point worldPos, bool rightClick, bool shift)
{
    CommandGui *gui = G_->GetWorld()->commandGui;
    CApp *cApp = G_->GetCApp();

    cApp->OnMouseMove(worldPos.x, worldPos.y, 0, 0, !rightClick, rightClick, false);

    if (rightClick)
    {
        cApp->OnRButtonDown(worldPos.x, worldPos.y);
        cApp->OnRButtonUp(worldPos.x, worldPos.y);
    }
    else
    {
        gui->LButtonDown(worldPos.x, worldPos.y, shift);
        gui->LButtonUp(worldPos.x, worldPos.y, shift);
    }
}

static void GamepadPower_CycleSystem(int direction)
{
    SystemControl &sysControl = G_->GetWorld()->commandGui->sysControl;
    int count = (int)sysControl.sysBoxes.size();
    if (count == 0) return;

    if (g_selectedSystemIndex < 0)
    {
        g_selectedSystemIndex = 0;
    }
    else
    {
        g_selectedSystemIndex = (g_selectedSystemIndex + direction + count) % count;
    }

    SystemBox *box = sysControl.sysBoxes[g_selectedSystemIndex];
    hs_log_file("[GamepadPower] selected system index=%d name=%s\n", g_selectedSystemIndex,
        (box && box->pSystem) ? box->pSystem->GetName().c_str() : "?");
}

static void GamepadPower_DoAction(int buttonIndex)
{
    SystemControl &sysControl = G_->GetWorld()->commandGui->sysControl;
    if (g_selectedSystemIndex < 0 || g_selectedSystemIndex >= (int)sysControl.sysBoxes.size()) return;

    SystemBox *box = sysControl.sysBoxes[g_selectedSystemIndex];
    if (!box) return;

    // Local (ship-relative) -> absolute screen coordinates: the same
    // transform a real click on this box would go through.
    Point local = box->location + Point(17, 17);
    Point world = G_->GetWorld()->commandGui->GetWorldCoordinates(local, false);

    hs_log_file("[GamepadPower] action=%d local=(%d,%d) world=(%d,%d)\n",
        buttonIndex, local.x, local.y, world.x, world.y);

    if (buttonIndex == GamepadPowerButtons::FACE_A)
    {
        GamepadPower_ClickAt(world, false, false); // +1 power
    }
    else if (buttonIndex == GamepadPowerButtons::FACE_B)
    {
        GamepadPower_ClickAt(world, true, false); // -1 power
    }
    else if (buttonIndex == GamepadPowerButtons::FACE_Y)
    {
        GamepadPower_ClickAt(world, false, true); // max power
    }
}

// Separate CEvent::OnEvent hook from GamepadInput.cpp's, so this prototype
// stays self-contained during experimentation; the two hooks chain fine
// through Hyperspace's usual multi-file HOOK_METHOD support.
HOOK_METHOD(CEvent, OnEvent, (const InputEvent* inputEvent) -> void)
{
    LOG_HOOK("HOOK_METHOD -> CEvent::OnEvent -> Begin (GamepadPowerControl.cpp)\n")

    if (inputEvent->type == InputEventType::INPUT_EVENT_JOYSTICK)
    {
        const JoystickInputEvent *jEvent = (const JoystickInputEvent*)(&inputEvent->event);

        switch (inputEvent->detail)
        {
            case InputEventDetail::INPUT_JOYSTICK_BUTTON_DOWN:
                if (jEvent->index == GamepadPowerButtons::RB)
                {
                    g_powerModeHeld = true;
                }
                else if (g_powerModeHeld && (jEvent->index == GamepadPowerButtons::FACE_A ||
                                              jEvent->index == GamepadPowerButtons::FACE_B ||
                                              jEvent->index == GamepadPowerButtons::FACE_Y))
                {
                    GamepadPower_DoAction(jEvent->index);
                }
                break;

            case InputEventDetail::INPUT_JOYSTICK_BUTTON_UP:
                if (jEvent->index == GamepadPowerButtons::RB)
                {
                    g_powerModeHeld = false;
                }
                break;

            case InputEventDetail::INPUT_JOYSTICK_DPAD_CHANGE:
            {
                int sign = (jEvent->y < -0.5f) ? -1 : (jEvent->y > 0.5f) ? 1 : 0;
                if (g_powerModeHeld && sign != 0 && sign != g_lastDpadYSign)
                {
                    GamepadPower_CycleSystem(sign > 0 ? 1 : -1);
                }
                g_lastDpadYSign = sign;
                break;
            }

            default:
                break;
        }
    }

    super(inputEvent);
}
