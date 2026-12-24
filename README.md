# Remote Dot

Turn a Kode Dot into the remote for your TV, soundbar, fan and lights. Hold it sideways, teach it each button from your old remote, and use it.

Tried on a real Dot with one TV so far. The layouts for soundbars, fans and lights, NFC tags and muting face down have only been tested in the simulator.

## What it does

- **Learns your buttons.** The app shows the layout for your device with one button lit. Press that button on your old remote and the next one lights up. Remotes that repeat or check their own signal need a single press. Others need two or three.
- **Adapts to what you teach.** Only taught buttons appear, and they grow to fill the screen. Less-used ones move to a second page when they do not fit.
- **Uses the real buttons.** On a TV, the D-pad sends the arrows, blue sends OK and red sends Back. Without arrows, the D-pad changes volume and channel.
- **Takes extra buttons.** Name any other button with the on-screen keyboard and teach it, then put your buttons in the order you like.
- **Mixes remotes.** Build one remote with buttons from several others, or copy a single button, such as the soundbar's volume, into your TV.
- **Comes in ten themes.** Five dark and five light, from the palette on the first screen.
- **Opens with a tag.** Link an NFC tag to a remote, then touch it with the upper back of the Dot.
- **Mutes face down.** If you turn it on for a remote, laying the Dot on its face sends Mute, and turning it back sends Mute again.
- **Saves its screen.** It dims after 15 seconds unused and turns off after a minute. A button still sends at once, and a touch or picking the Dot up wakes it.
- **Keeps your remotes.** Up to 16, saved on the Dot and copied to a microSD card when one is inserted.

## Limits

- The Dot's receiver hears signals around 38 kHz and cannot measure the exact frequency. Everything is sent at 38 kHz, so remotes that use another frequency may not work.
- A signal can hold up to 256 pulses. Longer ones, as some air conditioners send, are refused.
- Remotes that use radio or Bluetooth cannot be copied.

## Use it

Hold the Dot with its right edge pointing away from you. That edge holds the infrared window, and the app is drawn for this position. Aim it at the device to send, and point your old remote at it to teach.

Tap a remote's name to teach, add, rename or delete buttons. If a device misses presses, set **Send each press** to 3 times.

## Build

You need ESP-IDF 6.1.1. [Dot Keyboard](https://github.com/LuisMars/dot-keyboard) is included in `components/`.

```bash
git clone https://github.com/LuisMars/remote-dot
cd remote-dot
source ~/esp/esp-idf-v6.1.1/export.sh
idf.py build
```

The first build fetches Kode SDK v0.1.5. Before installing, check that `build/flash_args` lists a single image at `0x1a00000`. Never run `erase-flash`, because it removes KodeOS.

NFC uses STMicroelectronics code with its own licence (see [NOTICE.md](NOTICE.md)). `idf.py -DREMOTE_DOT_NFC=OFF build` leaves it out. If a build stops because the NFC reader is not configured, delete the old `sdkconfig` and build again.

## Test without a Dot

After one `idf.py reconfigure`, which fetches the libraries:

```bash
./test.sh               # signals, files, layouts and storage
./simulator.sh --test   # every screen
./simulator.sh          # a window to try the app in
```

In the window, keys 1 to 3 play three different signals, T touches the TV's tag, Y a new one, D speeds up screen saving and M picks the Dot up.

## Licence

GPL-3.0-or-later. See [LICENSE](LICENSE) and [NOTICE.md](NOTICE.md).
