# RO-m4p

Reading-only firmware for the **Metalio E-Ink 4 Plus** (ESP32-S31, 684×1216 e-ink, 16 grey levels). The whole application is written from scratch in C on ESP-IDF 6.1; only the panel driver is the vendor's code.

- EPUB and TXT, with bold, italic, headings, images (baseline JPEG, PNG), table of contents, bookmarks, go-to-percent, and a saved position per book
- Home screen with the current book, recent books and favourites; library and file browser
- File transfer over Wi-Fi (web page, QR code) or USB (the SD card shows up as a drive)
- Vietnamese and English interface, extra fonts from the SD card, portrait or landscape reading
- Sleep screen pictures, auto sleep, auto power off, front light with warmth
- Firmware updates from the SD card

## Install

**Web installer: <https://hoangecg.github.io/RO-m4p/>**

Open it in Chrome or Edge on a computer, connect the device with a USB-C data cable, click **Install** and pick the port. If no port shows up, turn the device off, hold the **AI** button and press **POWER**.

Books and files on the SD card are not touched. The card must be FAT32.

### Update

Download `ro_m4p.bin` from [docs/firmware](docs/firmware), copy it to the root of the SD card, then on the device open Settings › System › Update firmware from SD. The web installer works for updates too.

## Back up and restore the original firmware

Installing replaces the vendor firmware. Make a backup first if you want to be able to go back. You need Python with `pip install esptool pyserial`.

```
python tools/backup_flash.py COM3 original.bin
```

Use your own port name (`COM3` on Windows, `/dev/cu.usbmodem*` on macOS, `/dev/ttyACM*` on Linux). The file is 16 MB and contains your device's settings, including saved Wi-Fi passwords, so do not share it.

To restore:

```
esptool --chip esp32s31 -p COM3 --no-stub write-flash 0 original.bin
```

On Windows, if esptool loses the port, run `python tools/esptool-win.py` with the same arguments instead.

## Using the device

| Button | Action |
|---|---|
| POWER, press | Sleep / wake |
| POWER, hold 3 s | Power off |
| AI, press | While reading: open the menu. Elsewhere: back |
| AI, hold | Front light on / off |
| Vol+ / Vol− | Previous / next page |
| HOME (bezel) | Home screen; from home, back to the book |
| PREV / NEXT (bezel) | Previous / next page |

While reading, tap for the next page, double-tap for the menu, swipe to turn pages. In lists and settings, swipe right to go back.

SD card folders:

| Folder | Contents |
|---|---|
| `/books` | Books shown in the library |
| `/fonts` | Extra TTF / OTF fonts (up to 9) |
| `/waiting_screen` | PNG / JPEG pictures for the sleep screen |

**Transfer files:** open Transfer on the home screen. Over Wi-Fi, join a network or let the device create one, then open the address on the screen in a browser. Over USB, choose Connect USB and the SD card appears as a drive on the computer.

## Build from source

Requires ESP-IDF **v6.1** (ESP32-S31 is a preview target there).

```
cd firmware
idf.py --preview set-target esp32s31    # once per clone
idf.py build
idf.py -p <port> flash
```

On Windows, flash with `tools/esptool-win.py` if `idf.py flash` loses the port:

```
python ..\tools\esptool-win.py --chip esp32s31 -p COM3 --no-stub write-flash 0x2000 build\bootloader\bootloader.bin 0x8000 build\partition_table\partition-table.bin 0xc10000 build\ota_data_initial.bin 0x10000 build\ro_m4p.bin
```

To publish a new build on the web installer, copy those four `.bin` files into `docs/firmware/` and push.

| Path | Contents |
|---|---|
| `firmware/main/` | The application |
| `firmware/components/vendor_epd/` | Vendor panel driver, unmodified |
| `tools/` | Python scripts: backup, flashing on Windows, logs, icon generation |
| `docs/` | Web installer, hardware notes, development log |

Detailed developer notes (source map, settings, serial test commands, known pitfalls) are in Vietnamese: [docs/NOTES.vi.md](docs/NOTES.vi.md) and [docs/PLAN.md](docs/PLAN.md).

## License

RO-m4p is released under the [MIT License](LICENSE). It includes:

- Metalio panel code from [CloudZao/Metalio-E-INK4-Plus](https://github.com/CloudZao/Metalio-E-INK4-Plus): MIT ([LICENSE.vendor](firmware/components/vendor_epd/LICENSE.vendor))
- [EPDiy](https://github.com/vroland/epdiy): LGPL-3.0 ([LICENSE.epdiy](firmware/components/vendor_epd/LICENSE.epdiy))
- Grey waveform tables: Apache-2.0 ([LICENSE.gray8](firmware/components/vendor_epd/boards/common/display/epdiy/waveforms/LICENSE.gray8))
- Roboto fonts: [LICENSE.Roboto](firmware/main/fonts/LICENSE.Roboto)

Screen refresh approach and parts of the interface design follow [CrossPoint](https://github.com/crosspoint-reader/crosspoint-reader).
