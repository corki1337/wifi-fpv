# Third-party parts

Everything in this repository is MIT (see [LICENSE](LICENSE)) except:

| Path | From | Licence |
|---|---|---|
| `patches/` | changes to the Linux `mt76` driver, ported from [mt-wifi-sdr](https://github.com/snokvist/mt-wifi-sdr) to Ubuntu's 6.8 kernel | BSD-3-Clause-Clear, text in `patches/LICENSE` |
| `third_party/mt7921_sdr_ioctl.h` | [mt-wifi-sdr](https://github.com/snokvist/mt-wifi-sdr), © 2026 unstablerobotgf | BSD-3-Clause-Clear, same text |
| `third_party/stb_truetype.h` | [stb](https://github.com/nothings/stb), Sean Barrett | MIT or public domain, text in the file |
| `fonts/BarlowSemiCondensed-*.ttf` | [Barlow](https://github.com/jpt/barlow), The Barlow Project Authors | SIL Open Font License 1.1, text in `fonts/OFL.txt` |

`install.sh` downloads these; they are not in this repository:

- [mt-wifi-sdr](https://github.com/snokvist/mt-wifi-sdr): the driver and the card's own firmware (BSD-3-Clause-Clear and MIT)
- the `mt76` driver source of your kernel, from Ubuntu
- GNU binutils, to assemble that firmware
