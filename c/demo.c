/* demo.c - press the red button on all four buzzers; each one lights up.

   MinGW-w64 GCC:
     gcc -O2 demo.c buzz.c -o demo.exe -lhid -lcfgmgr32
   MSVC (Developer Command Prompt):
     cl demo.c buzz.c

   SPDX-License-Identifier: Unlicense */
#include <stdio.h>
#include <windows.h>
#include "buzz.h"

int main(void)
{
    static const char *names[] = {"red", "yellow", "green", "orange", "blue"};
    uint32_t state = 0, previous = 0; /* held buttons: now and before */
    unsigned lit = 0;                 /* LED mask */
    int player, button;
    buzz *dev = buzz_open(0);

    if (!dev) {
        fputs("No Buzz! controllers found\n", stderr);
        return 1;
    }
    setvbuf(stdout, NULL, _IONBF, 0); /* show output at once, even if piped */
    puts("Press the red button on every buzzer.");
    while (lit != 0xF) { /* until all four LEDs are on */
        if (buzz_read(dev, &state, -1) < 0) {
            fputs("Buzz! controllers lost\n", stderr);
            break;
        }
        for (player = 0; player < BUZZ_PLAYERS; player++) {
            for (button = 0; button < BUZZ_BUTTONS; button++) {
                uint32_t bit = BUZZ_BIT(player, button);

                if (!((state ^ previous) & bit)) /* unchanged */
                    continue;
                printf("player %d %s %s\n", player + 1, names[button],
                       state & bit ? "down" : "up");
                if (button == BUZZ_RED && (state & bit))
                    buzz_set_leds(dev, lit |= 1u << player);
            }
        }
        previous = state;
    }
    if (lit == 0xF) {
        puts("All four buzzers work!");
        Sleep(1000);
    }
    buzz_close(dev);
    return lit == 0xF ? 0 : 1;
}
