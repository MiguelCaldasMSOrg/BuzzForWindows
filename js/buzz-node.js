// buzz-node.js - Buzz! controllers from Node.js, through node-hid.
//
//   const buzz = BuzzSet.open();
//   buzz.on('press', ({player}) => buzz.setLeds(1 << player));
//
// SPDX-License-Identifier: Unlicense
import HID from 'node-hid';
import {BuzzBase, VENDOR_ID, PRODUCT_IDS} from './protocol.js';

export * from './protocol.js';

/** Device paths of the connected Buzz! sets. */
export function find() {
  return HID.devices()
    .filter(d => d.vendorId === VENDOR_ID && PRODUCT_IDS.includes(d.productId))
    .map(d => d.path);
}

/** One set of four buzzers. */
export class BuzzSet extends BuzzBase {
  #device;

  /** Opens the index-th connected set (0 = first). Throws if there is none. */
  static open(index = 0) {
    const path = find()[index];
    if (!path) throw new Error('No Buzz! controllers found');
    return new BuzzSet(new HID.HID(path));
  }

  /** Used by open(); takes an opened node-hid device. */
  constructor(device) {
    super();
    this.#device = device;
    // node-hid already strips the report ID from input reports.
    device.on('data', data => this.handleReport(data));
    device.on('error', error => this.emit('disconnect', error));
    try {
      this.setLeds(0);
    } catch (error) {
      device.close();
      throw error;
    }
  }

  send(report) {
    this.#device.write([0, ...report]); // leading report ID 0
  }

  /** Turns the LEDs off and releases the set. */
  close() {
    try {
      this.setLeds(0);
    } catch {
      // already unplugged
    }
    this.#device.close();
  }
}
