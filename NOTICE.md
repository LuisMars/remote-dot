# Remote Dot licence notices

Remote Dot is distributed under [GPL-3.0-or-later](LICENSE), with the additional permission below. The project adapts the [Kode app template](https://github.com/kodediy/kode-app-template) into an infrared remote control. The app code, simulator and artwork were added in December 2026.

The build fetches the [Kode SDK](https://github.com/kodediy/kode-sdk/blob/v0.1.5/NOTICE.md) separately. Its component licences include GPL-3.0-or-later, the SIL Open Font License for the UI fonts and separate terms for STMicroelectronics code. Consult the SDK notice and individual dependency licences before distributing a compiled image.

Text entry uses [Dot Keyboard](https://github.com/LuisMars/dot-keyboard), distributed under GPL-3.0-only. A compiled image that contains it is therefore distributed under GPL version 3. The copy in `components/dot_keyboard` carries the same additional permission as this app, in [its own notice](components/dot_keyboard/NOTICE.md).

## Phosphor Icons

The icons are [Phosphor Icons](https://phosphoricons.com) 2.1.1 under the MIT licence. The files used are in `tools/phosphor/`, with the licence, and `main/icon_masks.h` holds their rendered masks.

```
MIT License

Copyright (c) 2023 Phosphor Icons

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Original template notice

## The code of Kode

Copyright (C) 2026 Kode.

This program is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.

The file `LICENSE` holds the full text of the GNU General Public License, version 3.

### Additional permission under GNU GPL version 3 section 7

If you modify this Program, or any covered work, by linking or combining it with the RF Abstraction Layer (RFAL) and the ST25R3916 driver of STMicroelectronics (or a modified version of those libraries), containing parts covered by the terms of the STMicroelectronics SLA0051 licence, the licensors of this Program grant you additional permission to convey the resulting work. Corresponding Source for a non-source form of such a combination shall include the source code for the parts of RFAL and of the ST25R3916 driver used as well as that of the covered work.

If you change the code of Kode, you can remove this permission from your version. Section 7 of the GNU General Public License allows this.

### Trademarks, under GNU GPL version 3 section 7(e)

This licence gives no right to use the names Kode, Kode Dot, kodeOS and Kody, or the character Kody, as trademarks. `TRADEMARKS.md` in the repository `kodediy/.github` says how you can use them.

## An app that starts from this template

Your app is your code. The SDK that it links is GPL-3.0-or-later, so your app is too. The SDK's NFC is built on RFAL: give your own code the same additional permission, as this file does, so that your app can be shared with RFAL in it.

## The SDK

The SDK is not in this repository: the ESP-IDF component manager downloads it when you build. Its `NOTICE.md` says which licence applies to each of its parts.
