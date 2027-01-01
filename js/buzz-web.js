// buzz-web.js - Buzz! controllers in Chrome or Edge, through WebHID.
//
// The page must come from https or http://localhost, not file://.
// See demo.html.
//
// SPDX-License-Identifier: Unlicense
import {BuzzBase, VENDOR_ID, PRODUCT_IDS} from './protocol.js';

export * from './protocol.js';

const isBuzz = device =>
  device.vendorId === VENDOR_ID && PRODUCT_IDS.includes(device.productId);

/** One set of four buzzers. */
export class BuzzSet extends BuzzBase {
  #device;
  #onReport = ({data}) => this.handleReport(
    new Uint8Array(data.buffer, data.byteOffset, data.byteLength));
  #onDisconnect = ({device}) => {
    if (device === this.#device) this.emit('disconnect');
  };

  /**
   * Opens the first set. The first time, the browser asks the user to pick the
   * device, so call this from a click handler.
   * @returns {Promise<BuzzSet>}
   */
  static async open() {
    if (!navigator.hid) {
      throw new Error('WebHID needs Chrome or Edge, over https or localhost');
    }
    // A device the user already allowed opens without asking again.
    let device = (await navigator.hid.getDevices()).find(isBuzz);
    device ??= (await navigator.hid.requestDevice({
      filters: PRODUCT_IDS.map(productId => ({vendorId: VENDOR_ID, productId})),
    }))[0];
    if (!device) throw new Error('No Buzz! controllers selected');
    if (!device.opened) await device.open();
    const set = new BuzzSet(device);
    try {
      await set.setLeds(0);
    } catch (error) {
      await set.close();
      throw error;
    }
    return set;
  }

  /** Used by open(); takes an opened WebHID device. */
  constructor(device) {
    super();
    this.#device = device;
    device.addEventListener('inputreport', this.#onReport);
    navigator.hid.addEventListener('disconnect', this.#onDisconnect);
  }

  send(report) {
    return this.#device.sendReport(0, report); // report ID 0
  }

  /** Turns the LEDs off and releases the set. */
  async close() {
    this.#device.removeEventListener('inputreport', this.#onReport);
    navigator.hid.removeEventListener('disconnect', this.#onDisconnect);
    await this.setLeds(0).catch(() => {});
    await this.#device.close();
  }
}
