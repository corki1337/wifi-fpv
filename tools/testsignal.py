#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Make a synthetic analog FPV signal (NTSC or PAL in colour, FM, 40 MS/s), to try the app without a card or a drone.

    tools/testsignal.py test.bin [--pal] [--snr 20] [--move] [--cut 3]      then      ./wifi-fpv --file test.bin --ant 1 --start

--snr is the signal to noise ratio in dB over the whole 40 MHz. The file is about 30 MB (0.2 s) and plays in a loop.
--move swings the scene from side to side, up to 21 pixels from one field to the next.
--cut leaves out that many milliseconds in the middle, as when the card stops for a moment.
"""
import argparse
import numpy as np

FS, W, H = 40e6, 640, 480


def scene():
    """A race course at dusk: RGB, 0..1"""
    y, x = np.mgrid[0:H, 0:W].astype(np.float32); x = (x - W / 2) / H; y = y / H
    hor = .56 + .10 * x                                       # the quad is banking a little
    up = np.clip((hor - y) / .56, 0, 1)[..., None]
    img = np.array([.98, .66, .38]) * (1 - up) + np.array([.16, .30, .55]) * up
    sun = np.hypot(x + .34, y - .40); img += np.clip(1 - sun / .32, 0, 1)[..., None] ** 2 * np.array([.5, .35, .1]); img[sun < .05] = (1, .95, .8)
    ridge = hor - .05 - .035 * np.sin(5 * x + 1) - .02 * np.sin(13 * x)
    img[y > ridge] = (.20, .27, .33)
    d = np.clip((y - hor) / .45, 1e-3, 1); g = y > hor
    grass = np.array([.20, .36, .16]) * (.75 + .5 * d[..., None]) * (1 + .10 * np.sign(np.sin(3 / d + .4)))[..., None]
    img[g] = grass[g]
    path = g & (np.abs(x - .10 * (1 - d)) < .02 + .20 * d); img[path] = (np.array([.52, .44, .33]) * (.8 + .3 * d[..., None]))[path]

    def gate(cx, base, s, col):
        ox, oy = np.abs(x - cx) / s, (base - y) / s
        out, hole = (ox < .62) & (oy > 0) & (oy < 1.15), (ox < .46) & (oy < .97)
        frame = out & ~hole; img[frame] = col
        img[frame & (np.floor((x - cx) / s * 6 + (base - y) / s * 6) % 2 == 0)] = np.array(col) * .72
    gate(.085, .60, .10, (.20, .55, .85)); gate(-.42, .72, .20, (.93, .80, .20)); gate(.12, .97, .52, (.92, .36, .14))
    return np.clip(img, 0, 1)


def composite(pal, move=False):
    """Video in IRE. The length is one after which both a whole number of samples and of colour cycles have passed"""
    if pal:
        n, LINE, SC, lines, npulse, first, sync, burst_ire = 6400000, 64e-6, 4433618.75, 625, 5, (22, 335), -42.86, 21.43
    else:
        n, LINE, SC, lines, npulse, first, sync, burst_ire = 8008000, 1001 / 15750e3, 315e6 / 88, 525, 6, (20, 283), -40, 20
    t = np.arange(n) / FS; half = LINE / 2
    k = np.floor(t / half + 1e-9).astype(np.int64); u = t - k * half; f = k % (2 * lines); fld = f >= lines; h = f - lines * fld
    ln = k // 2; tau = t - ln * LINE; sw = np.where(ln % 2, -1, 1) if pal else 1; ln = ln % lines
    v = np.zeros(n, np.float32)
    lead = 0 if pal else npulse                               # PAL counts its lines from the broad pulses, NTSC from the narrow ones
    tail = h >= 2 * lines // 2 - npulse if pal else np.zeros(n, bool)
    vb = (h < lead + 2 * npulse) | tail; broad = (h >= lead) & (h < lead + npulse)
    v[vb & ~broad & (u < 2.3e-6)] = sync; v[broad & (u < half - 4.7e-6)] = sync
    pic = ~vb & ~((h == lead + 2 * npulse) & (f % 2 == 1)); v[pic & (tau < 4.7e-6)] = sync
    th = 2 * np.pi * SC * t; b = pic & (tau > 5.6e-6) & (tau < 7.85e-6)
    # colour is U sin + V cos; written here with -U on the cosine, which only turns the whole phase circle
    if pal:
        v[b] += burst_ire * np.cos(th[b] - np.pi / 4 * sw[b])
    else:
        v[b] += burst_ire * np.cos(th[b])
    rgb = scene(); Y = rgb @ [.299, .587, .114]; U, V = .492 * (rgb[..., 2] - Y), .877 * (rgb[..., 0] - Y)
    box = np.ones(14) / 14; U, V = (np.apply_along_axis(np.convolve, 1, c, box, 'same') for c in (U, V))
    rows = 576 if pal else 480; row = 2 * (ln - np.where(fld, first[1], first[0])) + fld; col = (tau - 10.2e-6) / 51.5e-6 * W
    on = pic & (row >= 0) & (row < rows) & (col >= 0) & (col < W - 1); r, c, a = row[on] * H // rows, col[on].astype(int), th[on]
    if move:
        c = np.clip(c + np.round(40 * np.sin(2 * np.pi * (k[on] // lines) / (n / FS / half / lines))).astype(int), 0, W - 1)
    v[on] = 100 * (Y[r, c] - U[r, c] * np.cos(a) + V[r, c] * np.sin(a) * (sw[on] if pal else 1))
    return v


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('out'); ap.add_argument('--pal', action='store_true'); ap.add_argument('--snr', type=float, default=25); ap.add_argument('--move', action='store_true'); ap.add_argument('--cut', type=float, default=0); a = ap.parse_args()
    dev = (composite(a.pal, a.move) - 30) * 5e6 / 140                      # 5 MHz from sync to white
    ph = np.cumsum(dev) * 2 * np.pi / FS; ph -= np.linspace(0, ph[-1] % (2 * np.pi), ph.size)   # no click at the loop
    rng = np.random.default_rng(1); s = 10 ** (-a.snr / 20) / np.sqrt(2)
    iq = [np.clip((g(ph) + s * rng.standard_normal(ph.size)) * 2400, -8191, 8191).astype(np.int32) & 0x3ffc for g in (np.cos, np.sin)]
    iq = (iq[0] << 16 | iq[1]).astype('<u4'); m = int(iq.size * .47); np.concatenate([iq[:m], iq[m + int(a.cut * 40000):]]).tofile(a.out)


if __name__ == '__main__':
    main()
