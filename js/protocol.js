// protocol.js - the Buzz! USB protocol, shared by the Node and browser libraries.
//
// Input report (without its report ID): X, Y, then a 20-bit button mask in
// three little-endian bytes, five buttons per buzzer. Output report: 0, one
// byte per LED (0xFF on, 0x00 off), 0, 0.
//
// SPDX-License-Identifier: Unlicense
export const VENDOR_ID = 0x054c; // Sony
export const PRODUCT_IDS = [0x0002, 0x1000]; // Buzz! (tested: 0x1000)
export const PLAYERS = 4;
// In the order the hardware reports them.
export const BUTTONS = ['red', 'yellow', 'green', 'orange', 'blue'];

/**
 * Button state, events and LEDs, common to both libraries. Subclasses provide
 * send(data) for output reports and pass input reports to handleReport(data).
 */
export class BuzzBase {
  #handlers = {press: [], release: [], disconnect: []};
  state = 0; // bit (player * 5 + button index) is set while held

  /**
   * Adds a listener.
   * @param {'press'|'release'|'disconnect'} name
   * @param {Function} handler press and release receive {player, button, time}
   * @returns {this} so that calls can be chained
   */
  on(name, handler) {
    this.#handlers[name].push(handler);
    return this;
  }

  /** Whether a button, e.g. 'red', is currently held. */
  isPressed(player, button) {
    const index = BUTTONS.indexOf(button);
    if (index < 0) throw new RangeError(`Unknown button: ${button}`);
    return Boolean(this.state >> (player * BUTTONS.length + index) & 1);
  }

  /**
   * Sets all four LEDs: bit n of mask lights player n's LED.
   * Returns a Promise in the browser and nothing in Node.
   */
  setLeds(mask) {
    const leds = [0, 1, 2, 3].map(player => mask >> player & 1 ? 0xff : 0);
    return this.send(new Uint8Array([0, ...leds, 0, 0]));
  }

  /** Calls every listener for an event. */
  emit(name, value) {
    for (const handler of this.#handlers[name]) handler(value);
  }

  /**
   * Emits one event for each button changed by an input report. Events from
   * one report share a time (performance.now()): they can't be put in order.
   */
  handleReport(data) {
    // data[0] and data[1] are the unused X and Y axes; the top four bits of
    // data[4] are a vendor-defined field.
    const state = data[2] | data[3] << 8 | (data[4] & 0x0f) << 16;
    const changed = state ^ this.state;
    this.state = state;
    const time = performance.now();
    for (let bit = 0; bit < PLAYERS * BUTTONS.length; bit++) {
      if (!(changed >> bit & 1)) continue;
      this.emit(state >> bit & 1 ? 'press' : 'release', {
        player: Math.floor(bit / BUTTONS.length),
        button: BUTTONS[bit % BUTTONS.length],
        time,
      });
    }
  }
}
