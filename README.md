# OP-Z Companion for the M5Stack Cardputer ADV

A port of [Delorfindel/opz-esp-companion](https://github.com/Delorfindel/opz-esp-companion) to the
[M5Stack Cardputer ADV](https://docs.m5stack.com/en/core/Cardputer-Adv). It shows what your OP-Z is doing on the
Cardputer's built-in 1.14" screen, over Bluetooth. **No soldering**: the Cardputer already has the screen, battery and
USB-C.

> [!NOTE]
> **Status: tested on a real Cardputer ADV (v0.3.0).** The display, the Bluetooth link to the OP-Z, keyboard notes,
> track selection, play/stop and the mixer page (each track's LEVEL, page 4) work so far. If something looks off,
> see [troubleshooting](#troubleshooting).

## Install

There is one file, `opz-companion-cardputer-adv.bin`. Take it from the
[latest release](https://github.com/neon-xx/opz-cardputer_adv-companion/releases/latest), or build it (below).

### With M5Launcher

1. Copy `opz-companion-cardputer-adv.bin` to the SD card, or upload it from Launcher's web UI.
2. In Launcher, choose **SD**, pick the file and install it. Launcher keeps its own partitions and adds a 768 KB
   `banks` partition, where the companion stores the OP-Z project.
3. Start it from Launcher. The screen shows `SEARCHING`.

### Without Launcher

1. Open the [web installer](https://espressif.github.io/esptool-js/) in Chrome or Edge.
2. Put the Cardputer in download mode: hold **G0** (the button next to the screen), then plug in USB-C or switch it on.
3. Click **Connect**, pick the board, type `0x0` in **Flash Address**, choose the file and click **Program**.
4. Reset or power-cycle the Cardputer. The screen shows `SEARCHING`.

This replaces Launcher if it was installed. To update later without forgetting the OP-Z pairing, flash
`opz-companion-cardputer-adv-update.bin` at `0x20000`.

### Pairing

Pair it as in [step 3](#step-3-pair-it-with-your-op-z) below: close the OP-Z app everywhere, turn on the OP-Z and
press its pairing button once if nothing happens.

## Play notes from the keyboard

From v0.2 the Cardputer keyboard plays notes on the OP-Z over the same Bluetooth link, like the "computer keyboard"
in a DAW:

| Keys | Do |
|---|---|
| `A S D F G H J K L ; '` | White keys: C D E F G A B C D E F |
| `W E` `T Y U` `O P` | Black keys: C# D#, F# G# A#, C# D# |
| `Z` / `X` | Octave down / up (A plays C4 to start) |
| `C` / `V` | Velocity down / up: 20, 40, 60, 80, **100**, 127 |
| `1`–`8` | Select that track (KICK … CHORD) on the OP-Z itself: CC 102 on channel 1, value = track number |
| `ENTER` | All notes off |
| `SPACE` | Play / stop the OP-Z (MIDI start / stop) |
| `\` | MIDI in: convert CCs 32–49 from binary offset (default) or pass them straight through |
| `]` | MIDI in: channel 1 goes to the Cardputer's shown track (default) or the OP-Z's active track |

A bar at the bottom of the screen shows the octave, velocity and track for a moment after you change them.
Notes always go to the track selected on the OP-Z, on that track's MIDI channel as set on the OP-Z (or channel = track
number if it has not reported its MIDI settings yet). When the OP-Z has a non-instrument track selected (FX, TAPE,
MASTER and so on), notes stay on the last instrument track. The number keys need incoming MIDI enabled on the OP-Z. If they make no sound, check that MIDI in is enabled for that track on the OP-Z.

There is one velocity for all notes, because the keys are not pressure sensitive. Big chords can lose a note on a
matrix keyboard like this one.

## MIDI in from an M5 Unit MIDI (branch `unit-midi`)

Plug an [M5 Unit MIDI](https://docs.m5stack.com/en/unit/Unit-MIDI) (SAM2695) into the Cardputer's Grove port and set
its switch to **BYPASS**. Whatever arrives at its MIDI IN socket goes straight on to the OP-Z over Bluetooth:

- **Forwarded:** notes, CCs, program change, pitch bend, aftertouch, clock, start, continue and stop.
- **Dropped:** SysEx (OP-Z SysEx can change or wipe project data), active sensing and system reset.
- **Relative CCs 32–49:** the OP-Z reads these as two's complement (1 = +1, 127 = −1). Controllers such as the
  Launchkey MK4 send binary offset (65 = +1, 63 = −1), so they are converted by default. A centred value (64) is
  dropped, since it means no movement.
- **Track routing (`]`):** what happens to channel 1, switched with `]` (the bar shows MIDI IN TRACK):
  - **CARDPUTER** (default): notes, aftertouch, pitch bend and parameter CCs (1–18 and 32–49) on channel 1 go to
    the track the Cardputer shows. A note-off goes where its note-on went, so changing track mid-note can't leave a
    note hanging. Turn the OP-Z's **channel one to active** setting **off** for this.
  - **OP-Z ACTIVE**: channel 1 passes unchanged and the OP-Z's own **channel one to active** setting routes it.
  - Either way, other channels, mutes, transport and the other CCs pass unchanged.
- **Track select:** CC 102 on channel 1 (value = track counted from 1) is passed on, and the Cardputer switches to
  that track at once, as it does for its own 1–8 keys. Selecting a track on the OP-Z itself shows up when the OP-Z
  reports it.
- **Page follow:** a parameter CC from MIDI in switches the screen to the page that parameter is on (for example
  filter cutoff on the LFO page jumps to the first page), when it is for the track on screen.
- **`\`** switches CCs 32–49 between converted (default, the bar shows OFFSET TO 2S COMP) and straight
  pass-through (STRAIGHT THRU), for controllers that already send two's complement.

Both `\` and `]` are back to their defaults after a restart.

The serial log prints a `midi-in` line every 2 s with bytes received and messages forwarded, converted and dropped.

### USB MIDI keyboard

A class-compliant USB MIDI keyboard on the Cardputer's USB-C port works the same way (same rules, same `\` and `]` modes). The
Cardputer is the USB host, so it can't power itself from that port: use a powered USB OTG hub that feeds both the
Cardputer and the keyboard. One MIDI device at a time; the bar shows USB MIDI CONNECTED when one is found.

The ESP32-S3 has only one USB port, so while it is a USB host the serial log and USB flashing stop. **Hold `` ` ``
while the Cardputer starts** to keep host mode off (the bar shows USB MIDI OFF (KEY HELD)). Installing from
M5Launcher's SD card is not affected.

## Build

You need ESP-IDF v5.5.x (`make bootstrap` installs v5.5.6 on macOS; any v5.5 install works on Linux):

```sh
make build-cardputer                              # firmware/build-cardputer/opz-companion-cardputer-adv.bin
make flash-cardputer PORT=/dev/cu.usbmodemXXXX    # or /dev/ttyACM0 on Linux
make monitor-cardputer PORT=/dev/cu.usbmodemXXXX  # logs, 115200
```

The Cardputer build needs no downloads from the Espressif component registry. `make menuconfig-cardputer` →
*OP-Z Companion* has the brightness (`OPZ_BRIGHTNESS`, default 128) and *Rotate the picture by 180 degrees*.

| File | Use |
|---|---|
| `firmware/build-cardputer/opz-companion-cardputer-adv.bin` | M5Launcher, or esptool at `0x0` (erases the pairing) |
| `firmware/build-cardputer/opz-companion-cardputer-adv-update.bin` | esptool at `0x20000`, without Launcher (keeps the pairing) |

## What changed from upstream

The Cardputer ADV's ESP32-S3FN8 has **no PSRAM**, unlike the S3 boards upstream targets. It uses the same design as
the upstream XIAO ESP32-C6 build instead:

- The pattern bank streams through a 768 KB `banks` flash partition (`partitions.cardputer.csv`) instead of PSRAM.
  It is typed `spiffs` and marked non-empty by `tools/make_cardputer_bin.py`, because M5Launcher only keeps
  FAT/SPIFFS/LittleFS data partitions and shrinks empty ones to its default size.
- The UI rasterizes directly at panel density into one 240×135 framebuffer in internal RAM. It shows the XIAO's
  layout at 75%: screens lay out at 480×270 and draw at 1/2 (`OPZ_RENDER_SCALE_NUM/DEN`; the XIAO C6 keeps 2/3).
- The backlight PWM runs at 256 Hz, as M5GFX drives it (`BOARD_LCD_BL_HZ`); at 20 kHz this backlight stays dark.
- New board `OPZ_BOARD_CARDPUTER_ADV` in `board_config.h`. It uses ST7789V2 on SPI2: SCLK 36, MOSI 35, CS 37, DC 34,
  RST 33 and backlight 38, with a panel offset of 40/53. Battery sense is on GPIO10.
- `BOARD_FLASH_BANK` and `BOARD_XIAO_C6_ANTENNA` replace the C6-only checks in `app_main.cpp`, so any board without
  PSRAM can use the flash-backed path. The XIAO C6 and XIAO S3 builds are unchanged and still compile.
- The ST7789 accepts odd row counts (the panel is 135 rows); the even-row rule now applies to the RM67162 only.
- Narrow-panel text fallbacks: shorter connection status lines and shortened parameter names, used only when the
  full text does not fit.

Unlike upstream, which only displays, this fork also sends MIDI notes from the keyboard
([above](#play-notes-from-the-keyboard)). `core/src/note_keys.cpp` holds the layout and note logic, with host tests.
`firmware/main/cardputer_keys.h` is the TCA8418 keyboard driver, set up the way M5Stack's M5Cardputer library does it.

## Troubleshooting

These are the settings to try if the screen looks wrong on your unit:

| What you see | What to change |
|---|---|
| Black screen | Uncomment `BOARD_LCD_SELF_TEST` in `board_config.h` for a red, green, blue, white test at boot |
| Picture upside down | menuconfig → *Rotate the picture by 180 degrees* |
| Picture shifted by a line or two, or a stripe of noise at one edge | `BOARD_LCD_GAP_*` / `BOARD_LCD_FLIP_GAP_*` in `firmware/components/board/include/board_config.h` (try 52 ↔ 53) |
| Red and blue swapped | `BOARD_LCD_BGR` set to 1 in the same file |
| Restarts after connecting | Check the serial log: `min heap` is printed every 2 s. Internal RAM is tighter than on the C6 |
| Wrong battery voltage in the log | `BOARD_BAT_DIVIDER` (the divider value is provisional) |

---

*The original README follows. Its wiring, shopping list and power sections are for the XIAO build and do not apply
to the Cardputer.*

# OP-Z Embedded Companion

**A small screen for your Teenage Engineering OP-Z that you can build yourself.** It connects over Bluetooth and shows
what the OP-Z is doing: the current track, its sounds, the mixer, the steps, the project and the tempo. You need no
phone and no computer once it is built.

![The OP-Z with the companion screen, and six of its pages](docs/images/hero.png)

![Twelve more pages: lead, snare, sample, tape, chord, perc, send, FX, arpeggio, tempo, perform and project](docs/images/screens.png)

## Can I build it?

If you can solder eight wires, yes.

- **No programming.** The firmware is ready to download and installs from a web page.
- **Nothing changes on your OP-Z.** It keeps its stock firmware, and the recommended version only needs a cable.

![How it works: the OP-Z sends its state over Bluetooth to a small board, which draws it on the screen](docs/images/overview.png)

The companion is a display, not a controller: you keep playing and editing on the OP-Z.

**How finished is it?** It is a working prototype. It was confirmed with a real OP-Z, but long sessions and some rarer
screens still need testing ([detailed status](docs/PROGRESS.md)).

## Shopping list

| You need | What to look for |
|---|---|
| **Board** | [Seeed Studio XIAO ESP32-C6](https://wiki.seeedstudio.com/xiao_esp32c6_getting_started/). Buy it without pins soldered on if you want a thin build |
| **Screen** | A 1.9" IPS screen on a blue board, **ST7789**, 170 × 320, with 8 pins named `GND VCC SCL SDA RES DC CS BLK`. Many shops sell it; it is the same as the [LCDWIKI MSP1901](https://www.lcdwiki.com/1.9inch_IPS_Module) |
| **USB-C cable** | A data cable, not a charge-only one |
| **Power** | A USB-C to USB-C cable to the OP-Z. There are [other choices](#step-4-choose-how-to-power-it) |
| **And** | 8 short wires and a soldering iron with a fine tip |

Take the **C6**: the ready-made files only work on this board.

## Step 1: install the firmware

Do it before you solder, to check that the board works.

1. Download `opz-companion-xiao-esp32c6-full.bin` from the
   [latest release](https://github.com/Delorfindel/opz-esp-companion/releases/latest).
2. Open the [web installer](https://espressif.github.io/esptool-js/) in **Chrome or Edge** on a computer. Safari does
   not work.
3. Plug the XIAO into the computer. Click **Connect** and pick the board in the list. It is often called
   *USB JTAG/serial debug unit*.
4. In **Flash Address**, type `0x0`. Choose the file you downloaded, then click **Program**.
5. When it is done, unplug the board and plug it back in.

**The board is not in the list?** Unplug it, hold its small BOOT button, and plug it back in while you hold the button.
Try another cable too.

**To update later,** do the same with `opz-companion-xiao-esp32c6-update.bin` and the address `0x20000`. Your companion
will remember your OP-Z. The *full* file makes it forget the pairing. Both replace the firmware that was on the board.

## Step 2: connect the screen

Unplug the board, then solder these eight wires.

![Wiring diagram: eight wires between the screen and the XIAO](docs/images/wiring.png)

| Screen | XIAO |
|---|---|
| GND | GND |
| VCC | **3V3**, not 5V |
| SCL | D8 |
| SDA | D10 |
| RES | D2 |
| DC | D9 |
| CS | D1 |
| BLK | D0 |

Check that VCC goes to **3V3** and that no solder joins two pads, then plug in the USB cable. The screen shows
`SEARCHING`. If it stays black, see [If something goes wrong](#if-something-goes-wrong).

## Step 3: pair it with your OP-Z

1. Close the OP-Z app on your phone, tablet and computer. The OP-Z talks to one device at a time.
2. Turn on the OP-Z with Bluetooth enabled, then power the companion. The screen shows `SEARCHING`.
3. If nothing happens after a few seconds, press the pairing button on the back of the OP-Z once.
4. The screen shows `SYNCING` while it receives your project, then the current track.

The companion remembers your OP-Z and looks for it each time it starts.

## Step 4: choose how to power it

**Version A is the recommended one**: a single USB-C cable to the OP-Z, with nothing more to solder.

![Four ways to power the companion](docs/images/power.png)

| Version | Power comes from | Good for | Status |
|---|---|---|---|
| [**A. One cable to the OP-Z**](#a-one-cable-to-the-op-z-recommended) | The OP-Z, over USB-C | **Most builds**: one cable, no battery | Works, recommended |
| [B. Charger or power bank](#b-charger-or-power-bank) | Any USB-C power | Saving the OP-Z battery | Works |
| [C. Its own battery](#c-its-own-battery) | A 3.7 V LiPo | Wireless use | Not tested |
| [D. Inside the OP-Z bay](#d-inside-the-op-z-bay) | The OP-Z battery, through the module contacts | A built-in look | Works, for experienced makers |

The music data always travels over Bluetooth, even in version A. The USB port of the XIAO only brings power and
installs the firmware.

> [!WARNING]
> **Use one power source at a time.** Never plug USB into the XIAO while its battery pads are connected to the OP-Z.
> The XIAO has its own battery charger, which would push current into the OP-Z and its battery.

### A. One cable to the OP-Z (recommended)

Connect the XIAO to the OP-Z with a USB-C to USB-C cable.

The OP-Z [gives only a little power](https://teenage.engineering/guides/op-z/usb), 100 mA at most. The light of the
screen alone takes about 43 mA at full brightness, and Bluetooth adds short peaks. It works, but if your companion
restarts, lower the brightness ([how to change it](#for-developers)). This version also drains the OP-Z battery and
takes its only USB port.

### B. Charger or power bank

Plug the XIAO into any 5 V USB source: a phone charger, a power bank or a computer. It was tested with a USB-C
charger. Some power banks turn off when the load is this small.

### C. Its own battery

Solder a 3.7 V LiPo battery **with built-in protection** to the two pads under the XIAO, with a switch on the red wire.

![Battery wiring: plus goes through a switch to BAT+, minus goes to BAT−](docs/images/battery.png)

- BAT− is on the D8 side, and BAT+ is on the D5 side.
- **Check plus and minus twice.** Swapped wires can destroy the board.
- The XIAO charges the battery from its USB-C port, with the switch on.
- The switch turns the companion off: the board has none. The screen does not show the battery level.

### D. Inside the OP-Z bay

The OP-Z has a small bay for expansion modules, with gold contacts. Some of them carry its battery voltage, which can
feed the companion.

> [!CAUTION]
> **You modify your OP-Z at your own risk.** A short circuit on a lithium battery can start a fire. Build version A
> first, and skip this one if you are not used to fine soldering.

![Bay wiring: contact 8 through a switch to BAT+, contact 6 to BAT−, contact 9 joined to contact 5](docs/images/bay.png)

| OP-Z contact | Connect to |
|---|---|
| 7 or 8 (battery +, VBAT) | XIAO BAT+, through a switch |
| 5 or 6 (battery −, GND) | XIAO BAT− |
| 9 (LOCK) | GND, contact 5 or 6. Without it, the OP-Z gives no power |

The numbers come from [neoqix's pinout](https://github.com/neoqix/OPZ-module-interface). There are two ways to reach
the contacts:

- **Pogo pins**, small spring contacts that press on the bay. Nothing is soldered to the OP-Z. You need to make your own
  holder: there is no ready-made part here yet.
- **Solder** three wires to the contacts. Remove the OP-Z battery first, work fast, and check that no solder joins 5 and
  7. Too much heat can lift the contacts for good.

Open the switch before you plug USB into the XIAO. Leave the other contacts alone: they use 1.8 V signals. Two things
are not documented: how much current the bay can give, and whether it turns off with the OP-Z.

## If something goes wrong

| What you see | What to try |
|---|---|
| The screen stays black | Check three wires first: VCC on 3V3, BLK on D0, RES on D2 |
| It stays on `SEARCHING` | Close the OP-Z app everywhere, then press the pairing button of the OP-Z once |
| It restarts when the screen lights up | The power source is too weak. Try version B |
| The picture is upside down | Turn the screen around, or [change the setting](#for-developers) |
| Red and blue are swapped | Your screen is a variant. [Change the setting](#for-developers) |
| The web installer does not find the board | Use Chrome or Edge and a data cable, then try the BOOT button as in [step 1](#step-1-install-the-firmware) |

Still stuck? [Open an issue](https://github.com/Delorfindel/opz-esp-companion/issues) with a photo of your wiring and
what the screen shows.

## For developers

You do not need this part to build a companion. It covers the command line, the settings and the code.

<details>
<summary><b>Install from the command line</b></summary>

```sh
python3 -m pip install esptool
python3 -m esptool --chip esp32c6 -p PORT write_flash 0x0 opz-companion-xiao-esp32c6-full.bin
```

`PORT` looks like `/dev/cu.usbmodem1101` on macOS, `/dev/ttyACM0` on Linux and `COM3` on Windows.

| File | Address | Use |
|---|---|---|
| `opz-companion-xiao-esp32c6-full.bin` | `0x0` | First install. Erases the stored pairing |
| `opz-companion-xiao-esp32c6-update.bin` | `0x20000` | Update. Keeps the stored pairing |

</details>

<details>
<summary><b>Build from source and change the settings</b></summary>

A Mac is the tested build machine. You need the Xcode Command Line Tools and [Homebrew](https://brew.sh):

```sh
git clone https://github.com/Delorfindel/opz-esp-companion.git
cd opz-esp-companion
make bootstrap                 # once: build tools and ESP-IDF v5.5.6
make flash-c6 PORT=/dev/cu.usbmodemXXXX
make monitor-c6 PORT=/dev/cu.usbmodemXXXX   # logs
```

| To change | Where |
|---|---|
| Brightness | `make menuconfig-c6`, *OP-Z Companion*, `OPZ_BRIGHTNESS` |
| Picture rotated by 180° | `make menuconfig-c6`, *OP-Z Companion*, *Rotate the picture by 180 degrees* |
| Red and blue swapped | `BOARD_LCD_BGR` set to 1 in `firmware/components/board/include/board_config.h` |
| Other pads | The pin constants in the same `board_config.h` |

Run `make flash-c6` again after a change. See [development](docs/development.md#firmware) for the other commands.

</details>

<details>
<summary><b>Pin numbers and other boards</b></summary>

| Screen | XIAO ESP32-C6 pad | GPIO |
|---|---|---|
| SCL | D8 | 19 |
| SDA | D10 | 18 |
| RES | D2 | 2 |
| DC | D9 | 20 |
| CS | D1 | 1 |
| BLK | D0 | 0 |

The screen uses 4-wire SPI at 3.3 V. The XIAO ESP32-C6 has 4 MB of flash, and no USB host or MIDI mode: its USB port can
only power, flash and log.

The XIAO ESP32-S3 and the Waveshare ESP32-S3-AMOLED-1.91 also build, but have not been tried on hardware. Their wiring is
different: see [boards and wiring](docs/hardware.md).

</details>

<details>
<summary><b>Try it without hardware</b></summary>

The simulator runs the same code on macOS with a virtual OP-Z, or with a real one over USB:

```sh
make bootstrap
make run-simulator
```

Keys, USB mode, tests and repository layout are in [docs/development.md](docs/development.md).

</details>

<details>
<summary><b>What it sends to the OP-Z</b></summary>

The companion only listens: every musical edit happens on the OP-Z. It sends four StateSync messages, used to join the
session, request and acknowledge the project, and read the MIDI settings ([protocol](docs/protocol.md)).

</details>

**Documentation:** [Boards and wiring](docs/hardware.md) · [Bluetooth](docs/ble.md) ·
[Architecture](docs/ARCHITECTURE.md) · [Protocol](docs/protocol.md) · [Screens](docs/ui.md) ·
[Development](docs/development.md) · [Testing](docs/testing.md) · [Status](docs/PROGRESS.md)

## Credits and licence

The protocol work builds on [Galax-z](https://github.com/Luisga521/Galax-z) and
[OP-FREE](https://github.com/mutlisensor/op-free). See [all sources and notices](docs/UPSTREAM.md).

[MIT licence](LICENSE), except the OP-Z track and step icons ([notice](third_party/licenses/OP-Z-app-icons.txt)) and
the picture of the OP-Z at the top of this page, which are © Teenage Engineering. This project is not
affiliated with or endorsed by Teenage Engineering.
