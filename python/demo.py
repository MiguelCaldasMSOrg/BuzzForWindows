"""Demo: press the red button on all four buzzers; each one lights up.

Run with: python demo.py

SPDX-License-Identifier: Unlicense
"""
import time

from buzz import BUTTON_NAMES, RED, BuzzSet

with BuzzSet() as buzz:
    print('Press the red button on every buzzer.', flush=True)
    lit = 0  # LED mask
    while lit != 0b1111:  # until all four LEDs are on
        for event in buzz.read():  # waits for a button to change
            print(f'player {event.player + 1} {BUTTON_NAMES[event.button]}',
                  'down' if event.pressed else 'up', flush=True)
            if event.pressed and event.button == RED:
                lit |= 1 << event.player
                buzz.set_leds(lit)
    print('All four buzzers work!')
    time.sleep(1)
