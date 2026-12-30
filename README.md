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
| Arch | 7.2 | **Works**: [reported on kernel 7.2.11](https://github.com/corki1337/wifi-fpv/issues/3) with an MT7922 |
| Debian 13 | 6.12 | Driver and app build; **nobody has received a picture yet** |

Only the standard kernels work: on Arch `linux` and `linux-lts`, not `zen` or `hardened`. Image-based systems such as
Silverblue and Bazzite don't. If you try Debian, or another kernel, [tell us how it went](https://github.com/corki1337/wifi-fpv/issues/new/choose).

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

Press **Find drones**. The app checks every channel and shows a picture from each drone it finds. Under each one are two
buttons: **Low delay** for flying, **Spectate** for watching. You can choose one before the search is over, or pick a
channel yourself.

![The start screen with two drones found](docs/start.png)

Then there is only the picture. Move the mouse and a bar appears at the bottom; it hides again by itself. The arrow at its left
end goes back to the start screen. While the app receives, this computer's Wi-Fi and Bluetooth are off. Wi-Fi comes back when you press
**Stop and give Wi-Fi back** on the start screen or close the window, Bluetooth about half a minute later.

- **Phone** shows a QR code: scan it to watch on any phone in your home network. The computer needs a network cable for this.
- **Record** (the red dot) saves video to `Videos/FPV`, as H.264 if your ffmpeg can write it.
- **Signal** (the number in dB) shows the last minute of signal quality, how often the picture was lost, and which antenna is doing the
  work. Good for range tests. It also measures the delay with your own drone and screen: **Measure** for what is on now,
  **Compare settings** for six settings one after another, in about a minute. The window flashes black and white while it does.

![The Signal panel](docs/signal.png)

| Key | | Key | |
|---|---|---|---|
| `F` | full screen | `T` | Signal |
| `←` `→` | channel | `P` | Phone |
| `S` | find drones | `L` | measure the delay |
| `H` | back to the start screen | `O` | Picture |
| `V` | Low delay / Spectate | `1` to `5` | the five looks |
| `R` | record | `X` | compare with the picture as received |
| `I` | save picture | `N` | noise reduction |
| `B` `E` | vivid colour, sharp edges | `Y` `M` | no tearing, smooth motion |

On the start screen, `Enter` starts the search or opens the first drone, and `1` to `8` open the others. Rest the mouse on a
button to see what it does and its key. The start screen is light or dark like your desktop.

### Low delay, Spectate and looks

**Low delay** draws every line as soon as it arrives. **Spectate** shows whole pictures, with everything below turned on.
Each keeps its own settings, so changing one leaves the other alone.

**Picture** shows your own video in five looks, from as received to vivid or black and white: click the one you like. Under them are
sliders for **Sharpness**, **Colour** and **Brightness**. **More** has the rest, and **Compare**, which shows the picture as
received on the left half. Sharpness, AI, Smooth and Compare need whole pictures, so they are only in Spectate.

![The Picture panel](docs/picture.png)

| Setting | What it does | Delay |
|---|---|---|
| Whole pictures | shows a picture once it is complete, and uses both fields where nothing moves | about 10 ms |
| No tearing | waits for the monitor, so a picture is never shown half and half | half a refresh: 3 ms at 165 Hz, 8 ms at 60 Hz |
| Smooth | adds pictures in between, on a monitor faster than the video | about 11 ms |
| Noise: AI | a small neural network removes the noise and hides dropouts | about 3 to 5 ms |
| Sharpness | draws the picture larger, with sharp edges | under 2 ms |
| Colour | stronger colour and contrast | none |

The panel shows how much later Spectate is on your computer; that is an estimate. With a made-up signal on an RTX 4060 Ti and a 165 Hz
monitor, Spectate measured 30 ms more than Low delay, and the same without Smooth 21 ms more. Spectate and the Colour and Brightness
sliders need OpenGL. Recordings and the phone get the plain picture.

The neural network runs on the graphics card and needs nothing else installed. It takes 1.6 ms per field on an RTX 4060 Ti; the
app measures it when you first use it and leaves it off where it is too slow. It was trained on simulated radio signals, and it can
blur or lose fine detail such as thin branches, so don't fly by it.

It also repairs dropouts, the dashed black and white lines of a weak analog signal: where a line suddenly differs from the last
picture and its neighbours don't, it is filled in from the last picture, moved along with the camera. Single lines mostly
disappear; a dense bunch of them only fades. What is filled in is a sixtieth of a second old or older, not what the camera sees now:
on a very weak signal a digit that changes on the screen can take up to 0.15 seconds to show.

A second network then draws the clean picture one and a half times larger with sharp edges (`E` turns it off). It looks at every
2x2 pixels and decides how much to use of each of 24 small filters: sharpen across an edge in one of eight directions, smooth
along it, and so on. It also mixes in its own last picture where the two agree, so fine detail
flickers less. It takes 1.9 ms per field on the same card; where that is too slow, an ordinary filter does the sharpening.
Analog colour is about four times blurrier than brightness, so its edges are moved onto the sharp edges of the brightness.

## How good is it?

Measured on one setup: a Ryzen 7 7700, its built-in MT7922, and a 65 mm whoop sending 10 mW.

- **Delay in Low delay, from the drone's camera to the screen: 22 ms typical, 15 ms at best, in a well-lit room.** In a dim room
  it was 36 to 39 ms, and turning on the light brought it back, so give the camera enough light. The app measures this itself, by
  flashing the window and watching for the flash in the received picture. Its own share is about 1 ms.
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

If the card stops answering, or Wi-Fi finds no networks afterwards, shut the computer down and unplug it for about 30 seconds.
A restart isn't enough, and neither is shutting down with the power still connected. It happens rarely, and why isn't known.

[Open an issue](https://github.com/corki1337/wifi-fpv/issues/new/choose) and paste what `tools/report.sh` prints. Reports from an MT7925, or from Debian, are
especially welcome, good or bad.

## Credits

This stands on [mt-wifi-sdr](https://github.com/snokvist/mt-wifi-sdr) by snokvist and
[mt7922-sdr](https://github.com/unstablerobotgf/mt7922-sdr) by unstablerobotgf, who made the card work as a radio.
Their work in turn builds on ideas from [BirriaSDR](https://github.com/luigifcruz/BirriaSDR) by Luigi Cruz, which does this with MT7921 USB adapters.

The experimental MT7925 driver is based on the one in [WLAN Commander Sensor](https://github.com/WiFivomFranMan/wlan-commander-sensor) by Kevin Franzen.

## Licence

MIT. Exceptions are in [THIRD_PARTY.md](THIRD_PARTY.md).
