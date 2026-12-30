/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The password field of the sign-in screen stays above the on-screen keyboard
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#undef NDEBUG
#include <assert.h>

#define min(a, b) ((a) < (b) ? (a) : (b))
#include "keyboard_lift.h"

int main(void)
{
    int Keyboard, Lift;

    /* None, or far enough below */
    assert(KeyboardLift(563, 605, 685, 0) == 0);
    assert(KeyboardLift(563, 605, 685, 1600) == 0);
    assert(KeyboardLift(563, 605, 685, 685) == 0);
    /* Over the message or the field */
    assert(KeyboardLift(563, 605, 685, 650) == 35);
    assert(KeyboardLift(563, 605, 685, 448) == 237);
    /* Without room for the message, the fields go to the upper edge */
    assert(KeyboardLift(250, 424, 520, 240) == 250);
    /* Moved to the upper edge of the screen, it leaves no room for the field either */
    assert(KeyboardLift(563, 605, 685, 41) == 0);

    for (Keyboard = 1; Keyboard < 1080; ++Keyboard)
    {
        Lift = KeyboardLift(563, 605, 685, Keyboard);
        assert(Lift >= 0 && Lift <= 563);
        assert(Keyboard < 605 - 563 ? !Lift : 605 - Lift <= Keyboard);
        assert(Keyboard < 685 - 563 || 685 - Lift <= Keyboard);
    }
    return 0;
}
