# Wi-Fi FPV

[![Tests](https://github.com/corki1337/wifi-fpv/actions/workflows/test.yml/badge.svg)](https://github.com/corki1337/wifi-fpv/actions/workflows/test.yml)

**Watch analog 5.8 GHz FPV video with the Wi-Fi card already inside your PC.** No receiver, no goggles, no USB dongle.

![The app showing a synthetic test signal](docs/live.png)

<sub>The screenshots show a generated test signal, decoded by the app like a real one.</sub>

It switches a MediaTek MT7922 Wi-Fi card to a mode where it hands over raw radio samples, and decodes the drone's
analog picture in software. When you stop, the card goes back to being a Wi-Fi card. It only receives.

## What you need

| | |
|---|---|
| **Card** | MediaTek **MT7922** (also sold as AMD RZ616) and **MT7921** (AMD RZ608), both used with real drones. **MT7925** (AMD RZ717): [experimental](#mt7925-experimental). |
| **System** | 64-bit Linux: **Ubuntu** 22.04 or 24.04 and relatives that use its kernel, **Debian** 13, **Fedora** or **Arch**. See [which are tested](#which-systems-are-tested). |
| **Drone** | Analog video, NTSC or PAL, in colour. PAL has only been tested with a generated signal. HDZero, DJI and Walksnail don't work. |

Which card do I have? Run `lspci -nn | grep -i network` and look for `14c3:7922`, `14c3:0616`, `14c3:7961` or `14c3:0608` (MT7925: `14c3:7925`, `14c3:0717`).

## Install

```sh
git clone https://github.com/corki1337/wifi-fpv && wifi-fpv/install.sh
```

This builds the driver for your kernel, then the app, and adds **Wi-Fi FPV** to your applications menu. The first time
takes a few minutes. It asks for your password when it needs it.

- **To update,** run `cd wifi-fpv && git pull && ./install.sh`. The app tells you when there is a new version: it asks GitHub when it opens, unless started with `--no-update-check`.
- **After a kernel update,** the driver is built again by itself, in the background, a few minutes after the restart. It needs the internet. If it fails, run `wifi-fpv/install.sh` again.
- **With Secure Boot on,** the first install asks you to set a one-time password and restart, once, so your computer trusts the driver.
- **To remove it,** run `wifi-fpv/install.sh --uninstall`.

### Which systems are tested?

| System | Kernel | |
|---|---|---|
| Ubuntu 22.04 | 6.8 | **Works**, used with a real drone |
| Ubuntu 24.04, Linux Mint 22 | 7.0 | **Works**: [reported on Mint 22.3](https://github.com/corki1337/wifi-fpv/issues/1) with an MT7921 |
| Fedora | 7.3, 7.4 | **Works**: [reported on Fedora 45](https://github.com/corki1337/wifi-fpv/issues/2), kernel 7.3, with an MT7921 |
| Debian 13, Arch | 6.12, 6.18, 7.3, 7.4 | Driver and app build; **nobody has received a picture yet** |

Only the standard kernels work: on Arch `linux` and `linux-lts`, not `zen` or `hardened`. Image-based systems such as
Silverblue and Bazzite don't. If you try one of the untested ones, [tell us how it went](https://github.com/corki1337/wifi-fpv/issues/new/choose).

### MT7925 (experimental)

```sh
wifi-fpv/install.sh --experimental
```

**This driver has never run on a real card.** It is built on code that received Wi-Fi signals with an MT7925 on a small ARM
board, and has only been tested here against a software model of the card. It may show nothing, or freeze the computer until
you restart it, so save your work first. It writes nothing permanent to the card.

Expect less than from an MT7922: it uses one antenna, and can't lower the card's sensitivity, so keep the drone a few metres
away. If you have this card, your [report](https://github.com/corki1337/wifi-fpv/issues/new/choose) decides whether this
becomes a normal feature. `wifi-fpv/install.sh --uninstall` removes it.

## Use

Press **Start**, then **Find signal**, or pick your channel on the dial. While it receives, this computer's Wi-Fi and
Bluetooth are off. Wi-Fi comes back when you press **Stop** or close the window, Bluetooth about half a minute later.

- **Phone** shows a QR code: scan it to watch on any phone in your home network. The computer needs a network cable for this.
- **Record** saves video to `Videos/FPV`, as H.264 if your ffmpeg can write it.
- **Signal** shows the last minute of signal quality, how often the picture was lost, and which antenna is doing the
  work. Good for range tests. It also measures the delay with your own drone and screen.

![The Signal panel](docs/signal.png)

| Key | | Key | |
|---|---|---|---|
| `F` | full screen | `T` | Signal panel |
| `←` `→` | channel | `P` | Phone |
| `S` | find signal | `L` | measure the delay |
| `R` | record | `C` | colour |
| `I` | save picture | `N` | noise reduction |

## How good is it?

Measured on one setup: a Ryzen 7 7700, its built-in MT7922, and a 65 mm whoop sending 10 mW.

- **Delay, from the drone's camera to the screen: about 20 ms typical, 13 to 15 ms at best.** The app measured this itself, by flashing the
  window and watching for the flash in the received picture. The app's own share is about 2 ms.
- **Range:** a clean colour picture from the next room, at 29 to 30 dB. Maximum range hasn't been tested.
- **CPU:** about 15% of this 8-core processor.

Don't race or fly beyond line of sight with it. It's for watching.

## Try it without a card

```sh
sudo apt install build-essential pkg-config libsdl2-dev libjpeg-dev python3-numpy
./build.sh
tools/testsignal.py test.bin
./wifi-fpv --file test.bin --ant 1 --start
```

`tools/test.sh` decodes several such signals, clean and noisy, and checks the pictures.

## How it works

1. A modified `mt76` driver from [mt-wifi-sdr](https://github.com/snokvist/mt-wifi-sdr) loads its own small firmware
   onto the card, which then streams 40 million samples a second from each antenna.
2. The card cuts out the exact middle of its band, so the app tunes 9 MHz to the side and shifts back in software.
3. The two antennas are combined by signal quality, then FM is demodulated, sync is tracked through noise, and NTSC
   or PAL colour is decoded against the colour burst.
4. Lines go to the screen 8 at a time, as they arrive, without waiting for a full picture.

`src/main.cpp` is the receiver and web server, `src/ui.h` the window, and `app/helper` the only part that runs as root.

## Other cards and Windows

- **On Windows,** use a USB adapter with RTL8812BU (TP-Link Archer T3U Plus, T4U v3 and others) and one of these apps:
  [PlayRX](https://github.com/scerstt/PlayRX) (Windows, Mac) or
  [FPV_Snowcatcher](https://github.com/Astro-Pete/fpv-snowcatcher) (Windows, Mac, Linux). For Android and Quest there is
  [Kepyur](https://github.com/gilankpam/kepyur). USB adapters don't work with this app.
- **Windows with the built-in card** isn't possible yet: it needs a Windows driver that nobody has written.
- **Intel, Qualcomm, Realtek and Broadcom built-in cards** don't work. Each would need its own firmware and driver.
- **Swapping the card:** if yours sits in an M.2 slot, you can often replace it with an MT7922. Check first: some laptops
  have the card soldered on, or only accept certain models.

## Is it legal?

Receiving is all this app does. Your **transmitter** is another matter: rules differ by country. In the EU, for example,
licence-free use is 5725 to 5875 MHz at up to 25 mW, which leaves out channels such as R1, R2, R7 and R8.

## Something wrong, or it works on another card?

[Open an issue](https://github.com/corki1337/wifi-fpv/issues/new/choose) and paste what `tools/report.sh` prints. Reports from an MT7925, or from Debian or Arch, are
especially welcome, good or bad.

## Credits

This stands on [mt-wifi-sdr](https://github.com/snokvist/mt-wifi-sdr) by snokvist and
[mt7922-sdr](https://github.com/unstablerobotgf/mt7922-sdr) by unstablerobotgf, who made the card work as a radio.
Their work in turn builds on ideas from [BirriaSDR](https://github.com/luigifcruz/BirriaSDR) by Luigi Cruz, which does this with MT7921 USB adapters.

The experimental MT7925 driver is based on the one in [WLAN Commander Sensor](https://github.com/WiFivomFranMan/wlan-commander-sensor) by Kevin Franzen.

## Licence

MIT. Exceptions are in [THIRD_PARTY.md](THIRD_PARTY.md).
