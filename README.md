# BuzzForWindows

Use PlayStation **Buzz!** quiz buzzers in your own Windows games and tools, with
small libraries for **C**, **C#**, **Python** and **JavaScript** (Node.js and
browsers).

Windows' built-in HID driver already handles the controllers, so there is no
driver, SDK or vendor software to install. Each library is a few source files
that you copy into your project.

- [Contents](#contents)
- [Hardware](#hardware)
- [Quick start](#quick-start)
- [Buttons and LEDs](#buttons-and-leds)
- [Writing a game](#writing-a-game)
- [Threads](#threads)
- [API reference](#api-reference)
- [USB protocol](#usb-protocol)
- [Troubleshooting](#troubleshooting)
- [License](#license)

## Contents

| Folder | Language | Library | Demo | Needs |
| --- | --- | --- | --- | --- |
| [`c`](c) | C and C++ | `buzz.h`, `buzz.c` | `demo.c` | MSVC or MinGW-w64 GCC |
| [`csharp`](csharp) | C# | `BuzzSet.cs` | `Program.cs` | .NET SDK |
| [`python`](python) | Python 3.8+ | `buzz.py` | `demo.py` | Python only |
| [`js`](js) | Node.js | `buzz-node.js`, `protocol.js` | `demo-node.js` | [node-hid](https://github.com/node-hid/node-hid) |
| [`js`](js) | Browser | `buzz-web.js`, `protocol.js` | `demo.html` | Chrome or Edge |

Every demo does the same thing: press the big red button on all four buzzers,
and each one lights up.

## Hardware

A *set* is one USB device serving four buzzers. Each buzzer has a big red button,
four colour buttons (blue, orange, green and yellow) and an LED.

| USB ID | Status |
| --- | --- |
| `054C:1000` | Tested with a wired set: all 20 buttons and 4 LEDs |
| `054C:0002` | Supported (same protocol in the Linux driver), but not tested |

The tested set calls itself **Buzz** (by **Namtai**) and shows up in Windows as a
HID game controller.

## Quick start

Clone the repository, then run the demo for your language from its folder.
Tested on Windows 11.

```powershell
git clone https://github.com/MiguelCaldasMSOrg/BuzzForWindows
cd BuzzForWindows
```

### C

With MinGW-w64 GCC:

```powershell
cd c
gcc -O2 demo.c buzz.c -o demo.exe -lhid -lcfgmgr32
.\demo.exe
```

With MSVC, from a Developer PowerShell for Visual Studio:

```powershell
cd c
cl demo.c buzz.c
.\demo.exe
```

### C#

Needs the .NET 10 SDK, or a newer SDK plus the .NET 10 runtime.

```powershell
cd csharp
dotnet run
```

### Python

```powershell
cd python
python demo.py
```

### Node.js

```powershell
cd js
npm install
npm run demo
```

### Browser

WebHID needs `https` or `localhost`, so serve the folder rather than opening the
file:

```powershell
cd js
python -m http.server 8765 --bind 127.0.0.1
```

Then open <http://localhost:8765/demo.html> in Chrome or Edge, click
**Connect Buzz!** and pick **Buzz**.

## Buttons and LEDs

The code numbers players **0–3** (the demos print 1–4). Which physical buzzer has
which number depends on the set, so let players press a button to find out.

The held buttons form a 20-bit mask, five bits per player:
`bit = player × 5 + button`.

| Button | Value | Player 0 | Player 1 | Player 2 | Player 3 |
| --- | :---: | :---: | :---: | :---: | :---: |
| Red | 0 | 0 | 5 | 10 | 15 |
| Yellow | 1 | 1 | 6 | 11 | 16 |
| Green | 2 | 2 | 7 | 12 | 17 |
| Orange | 3 | 3 | 8 | 13 | 18 |
| Blue | 4 | 4 | 9 | 14 | 19 |

The LEDs are set together with a 4-bit mask: bit *n* lights player *n*, so
`0b0101` lights players 0 and 2.

## Writing a game

- **Reports are sent only on change.** A button already held when you open a set
  is noticed at the next change.
- **Presses are queued** while your code is busy (up to 64 reports in C, C# and
  Python). Call `flush` before opening a new question so that early presses
  don't count. In JavaScript, ignore events until you're ready for answers.
- **Who buzzed first:** take the first red press you receive. Presses in the
  same report can't be put in order (events just list them by player), so treat
  them as a tie: they share a `Timestamp` or `time`, or one mask in C. Times
  show when your program read a report, not when the button was pressed.
- **Closing** a set turns its LEDs off. If a program is killed before closing
  (e.g. Ctrl+C in C, C# or Node.js), LEDs may stay on until it is opened again.

## Threads

The C, C# and Python libraries are thread-safe:

- Any thread may call any function on a set, without your own locking.
- LEDs can be set, and `flush` called, while another thread waits in a read.
- If several threads read the same set, each change goes to only one of them.

To stop a thread that is waiting in a read:

| Language | Call | The waiting read |
| --- | --- | --- |
| C | `buzz_cancel(dev)`, join the thread, then `buzz_close(dev)` | Returns `-1` |
| C# | `Dispose()` | Throws `ObjectDisposedException` |
| Python | `close()` | Raises `OSError` |

In C, no thread may start a new call on a set once `buzz_close` has begun.

JavaScript runs your code and the library on one thread, so there is nothing to
synchronise.

## API reference

### C

```c
#include "buzz.h"

int main(void)
{
    uint32_t state;
    buzz *dev = buzz_open(0);

    if (!dev)
        return 1;
    while (buzz_read(dev, &state, -1) == 1)
        if (state & BUZZ_BIT(0, BUZZ_RED))
            buzz_set_leds(dev, 1u << 0);
    buzz_close(dev);
    return 0;
}
```

| Function | Description |
| --- | --- |
| `buzz *buzz_open(int index)` | Opens set `index` (0 = first) with its LEDs off; `NULL` if there is none. |
| `int buzz_read(buzz *dev, uint32_t *state, int timeout_ms)` | Waits for a change: `1` with the held buttons in `*state`, `0` on timeout, `-1` on error (e.g. unplugged) or after `buzz_cancel`. Timeout `0` polls; negative waits forever. |
| `uint32_t buzz_flush(buzz *dev)` | Discards queued changes and returns the held buttons. |
| `int buzz_set_leds(buzz *dev, unsigned mask)` | Sets the LEDs; returns `0`, or `-1` on failure. |
| `void buzz_cancel(buzz *dev)` | Makes waiting and later reads return `-1`; see [Threads](#threads). |
| `void buzz_close(buzz *dev)` | Turns the LEDs off and frees the set; `NULL` is ignored. |

Add `buzz.c` and `buzz.h` to your project and link `hid` and `cfgmgr32` (MSVC
does this automatically). Use `BUZZ_BIT(player, button)` with `BUZZ_RED` …
`BUZZ_BLUE` to test the mask. New presses are `state & ~previous`.

### C#

```csharp
using BuzzControllers;

using (var buzz = BuzzSet.Open())
{
    while (true)
        foreach (var e in buzz.Read())
            if (e.Pressed && e.Button == BuzzButton.Red)
                buzz.SetLeds(1 << e.Player);
}
```

| Member | Description |
| --- | --- |
| `BuzzSet.Open(index = 0)` | Opens a set with its LEDs off; `IOException` if there is none. |
| `BuzzSet.Find()` | Device paths of the connected sets. |
| `Read(timeoutMs = -1)` | Waits for changes and returns `BuzzEvent`s; empty on timeout. `0` polls, e.g. once per frame. |
| `Flush()` | Discards queued changes. |
| `IsPressed(player, button)`, `State` | Held buttons. |
| `SetLeds(mask)` | Sets the LEDs. |
| `Dispose()` | Turns the LEDs off and releases the set; a waiting `Read` throws. |

A `BuzzEvent` has `Player`, `Button` (`BuzzButton.Red`, `Yellow`, `Green`,
`Orange` or `Blue`), `Pressed` and `Timestamp` (`Stopwatch` ticks). Failed reads
and writes throw `IOException`. Copy `BuzzSet.cs` into your project; it also
compiles for .NET Framework and .NET Standard 2.0, so it should work in Unity
(not tested there).

### Python

```python
from buzz import BuzzSet, RED

with BuzzSet() as buzz:
    while True:
        for event in buzz.read():
            if event.pressed and event.button == RED:
                buzz.set_leds(1 << event.player)
```

| Member | Description |
| --- | --- |
| `BuzzSet(index=0)` | Opens a set with its LEDs off; `OSError` if there is none. |
| `find()` | Device paths of the connected sets. |
| `read(timeout=None)` | Waits for changes and returns `Event`s; `[]` on timeout. In seconds; `0` polls. |
| `flush()` | Discards queued changes. |
| `is_pressed(player, button)`, `state` | Held buttons. |
| `set_leds(mask)` | Sets the LEDs. |
| `close()` | Turns the LEDs off and releases the set (`with` does this); a waiting `read` raises. |

An `Event` has `player`, `button` (`RED`, `YELLOW`, `GREEN`, `ORANGE` or `BLUE`;
names in `BUTTON_NAMES`), `pressed` and `time` (`time.perf_counter()`).
`last_report` holds the latest raw report, for debugging. Copy `buzz.py` next to
your script.

### JavaScript

Copy `protocol.js` with `buzz-node.js` (needs Node.js 16+, tested with 22, and
`npm install node-hid`) or with `buzz-web.js`.

Node.js:

```js
import {BuzzSet} from './buzz-node.js';

const buzz = BuzzSet.open();
buzz.on('press', ({player, button}) => {
  if (button === 'red') buzz.setLeds(1 << player);
});
```

Browser:

```js
import {BuzzSet} from './buzz-web.js';

document.querySelector('#connect').onclick = async () => {
  const buzz = await BuzzSet.open();
  buzz.on('press', ({player}) => buzz.setLeds(1 << player));
};
```

| Member | Node.js | Browser |
| --- | --- | --- |
| `BuzzSet.open()` | `open(index = 0)`; throws if there is none | Opens the first set; returns a Promise and asks permission the first time |
| `on('press' \| 'release', handler)` | Handler gets `{player, button, time}` (`performance.now()`) | Same |
| `on('disconnect', handler)` | Handler gets the error | No argument |
| `isPressed(player, button)`, `state` | `button` is `'red'`, `'yellow'`, `'green'`, `'orange'` or `'blue'`; others throw | Same |
| `setLeds(mask)` | Immediate | Returns a Promise |
| `close()` | Turns the LEDs off and releases the set | Returns a Promise |
| `find()` | Device paths of the connected sets | Not available |

Firefox and Safari don't support WebHID.

## USB protocol

For porting to other languages. Sizes are as Windows' `ReadFile` and `WriteFile`
see them, with a leading report ID byte. (WebHID takes the report ID separately,
and node-hid omits it from input reports.)

**Input report** (6 bytes), sent when a button changes:

| Byte | Content |
| --- | --- |
| 0 | Report ID, `0x00` |
| 1–2 | X and Y axes (unused) |
| 3–5 | Button mask, little-endian (see [Buttons and LEDs](#buttons-and-leds)); the top 4 bits of byte 5 are a vendor field that reads `0xF` |

**Output report** (8 bytes):

| Byte | Content |
| --- | --- |
| 0 | Report ID, `0x00` |
| 1 | `0x00` |
| 2–5 | LEDs of players 0–3: `0xFF` on, `0x00` off |
| 6–7 | `0x00` |

The Linux kernel's
[`hid-sony`](https://github.com/torvalds/linux/blob/master/drivers/hid/hid-sony.c)
driver uses the same LED report and button order.

## Troubleshooting

- **No Buzz! controllers found:** check that the set is plugged in. Its hardware
  IDs in Device Manager should include `VID_054C&PID_1000` or
  `VID_054C&PID_0002`.
- **The browser can't connect:** use Chrome or Edge, and `http://localhost` or
  `https`, not `file://`.

## License

Public domain, under [the Unlicense](LICENSE).

PlayStation and Buzz! are trademarks of Sony Interactive Entertainment. This
project is not affiliated with or endorsed by Sony.
