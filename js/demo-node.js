// demo-node.js - press the red button on all four buzzers; each one lights up.
// Run with: npm install, then npm run demo
//
// SPDX-License-Identifier: Unlicense
import {BuzzSet} from './buzz-node.js';

const buzz = BuzzSet.open();
let lit = 0; // LED mask

console.log('Press the red button on every buzzer.');
buzz
  .on('press', ({player, button}) => {
    console.log(`player ${player + 1} ${button} down`);
    if (button !== 'red' || lit === 0b1111) return;
    buzz.setLeds(lit |= 1 << player);
    if (lit === 0b1111) {
      console.log('All four buzzers work!');
      setTimeout(() => buzz.close(), 1000); // closing lets Node exit
    }
  })
  .on('release', ({player, button}) => {
    console.log(`player ${player + 1} ${button} up`);
  })
  .on('disconnect', () => {
    console.error('Buzz! controllers lost');
    process.exitCode = 1;
    buzz.close();
  });
