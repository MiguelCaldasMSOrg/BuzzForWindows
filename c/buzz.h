/* buzz.h - PlayStation Buzz! controllers on Windows.

   A "set" is one USB device serving four buzzers (players 0-3). Each buzzer
   has a big red button, four colour buttons and an LED. Windows' own HID
   driver is used, so nothing needs installing.

   Thread safety: any thread may call any function on an open set, and LEDs
   can be set while another thread waits in buzz_read. If several threads
   read, each change goes to only one of them. buzz_close waits for calls in
   progress, but no thread may start a new call once it has begun, so stop
   reader threads with buzz_cancel and join them first.

   SPDX-License-Identifier: Unlicense */
#ifndef BUZZ_H
#define BUZZ_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BUZZ_PLAYERS 4
#define BUZZ_BUTTONS 5

/* The buttons of one buzzer, in the order the hardware reports them. */
typedef enum {
    BUZZ_RED, BUZZ_YELLOW, BUZZ_GREEN, BUZZ_ORANGE, BUZZ_BLUE
} buzz_button;

/* Button states are 20-bit masks, five bits per player. This is the bit for
   one button of one player, e.g. (state & BUZZ_BIT(0, BUZZ_RED)). */
#define BUZZ_BIT(player, button) (1u << ((player) * BUZZ_BUTTONS + (button)))

/* An open set. Opaque; see buzz.c. */
typedef struct buzz buzz;

/* Opens the index-th connected set (0 = first) and turns its LEDs off.
   Returns NULL if there is no such set or it cannot be opened. */
buzz *buzz_open(int index);

/* Waits up to timeout_ms for the held buttons to change (0 = only poll,
   negative = wait forever). Returns:
      1  they changed; *state is the new mask of held buttons
      0  nothing changed in time; *state is left alone
     -1  the set was unplugged or failed, or buzz_cancel was called */
int buzz_read(buzz *dev, uint32_t *state, int timeout_ms);

/* Discards changes queued since the last read, e.g. presses made before a
   new question was shown. Returns the mask of buttons held now. */
uint32_t buzz_flush(buzz *dev);

/* Sets all four LEDs: bit n of mask lights player n's LED.
   Returns 0 on success, -1 on failure. */
int buzz_set_leds(buzz *dev, unsigned mask);

/* Makes buzz_read return -1, both for reads waiting now and later ones. Use
   it to stop a reader thread before buzz_close. LEDs can still be set. */
void buzz_cancel(buzz *dev);

/* Turns the LEDs off, releases the set and frees dev. NULL is ignored.
   See "Thread safety" above. */
void buzz_close(buzz *dev);

#ifdef __cplusplus
}
#endif

#endif
