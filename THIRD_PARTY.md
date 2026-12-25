# Third-party parts

Everything in this repository is MIT (see [LICENSE](LICENSE)) except:

| Path | From | Licence |
|---|---|---|
| `patches/` | changes to the Linux `mt76` driver, ported from [mt-wifi-sdr](https://github.com/snokvist/mt-wifi-sdr) to Ubuntu's 6.8 kernel and to 7.3 and later, and a timer fix for mt-wifi-sdr itself | BSD-3-Clause-Clear, text in `patches/LICENSE` |
| `third_party/mt7921_sdr_ioctl.h` | [mt-wifi-sdr](https://github.com/snokvist/mt-wifi-sdr), © 2026 unstablerobotgf | BSD-3-Clause-Clear, same text |
| `mt7925/` | based on the MT7925 driver patch in [WLAN Commander Sensor](https://github.com/WiFivomFranMan/wlan-commander-sensor) 2.1.51 (`tools/mt7925-sdr`), © 2026 Kevin Franzen, changed December 2026 | GPL-2.0, text in `mt7925/COPYING` |
| `third_party/stb_truetype.h` | [stb](https://github.com/nothings/stb), Sean Barrett | MIT or public domain, text in the file |
| `fonts/Figtree-*.ttf` | [Figtree](https://github.com/erikdkennedy/figtree), The Figtree Project Authors | SIL Open Font License 1.1, text in `fonts/OFL.txt` |

`install.sh` downloads these; they are not in this repository:

- [mt-wifi-sdr](https://github.com/snokvist/mt-wifi-sdr): the driver and the card's own firmware (BSD-3-Clause-Clear and MIT)
- the `mt76` driver source of your kernel, from Ubuntu or the stable Linux tree
- GNU binutils, to assemble that firmware

## Training data of the noise reduction networks (`ai/`)

The networks were trained on clips of the [REDS dataset](https://seungjunnah.github.io/Datasets/reds) by Seungjun Nah et al.
(NTIRE 2019 Challenge on Video Deblurring and Super-Resolution), CC BY 4.0, resized and passed through a simulated analog
transmission. The clips themselves are not part of this repository.
