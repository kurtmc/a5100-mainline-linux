#!/usr/bin/env python3
"""Prints the table of white_kelvin() in mainline/initramfs/white.h: gains for red and blue, 256 is 1, for light of 2500 K, 3000 K .. 10000 K."""
CAMERA = [[.5991, -.1456, -.0455], [-.4764, 1.2135, .2980], [-.0707, .1425, .6701]]  # XYZ to the sensor's colours, dcraw's matrix for "Sony ILCE-6"


def colour(t):
    """x and y of daylight (CIE), or below 4000 K of a hot body (Kim and others)."""
    if t >= 4000:
        x = -4.6070e9 / t**3 + 2.9678e6 / t**2 + .09911e3 / t + .244063 if t <= 7000 else -2.0064e9 / t**3 + 1.9018e6 / t**2 + .24748e3 / t + .23704
        return x, -3 * x * x + 2.87 * x - .275
    x = -.2661239e9 / t**3 - .2343589e6 / t**2 + .8776956e3 / t + .179910
    return x, -.9549476 * x**3 - 1.37418593 * x**2 + 2.09137015 * x - .16748867


def gains(t):
    x, y = colour(t)
    red, green, blue = (sum(m * v for m, v in zip(row, (x / y, 1, (1 - x - y) / y))) for row in CAMERA)
    return round(256 * green / red), round(256 * green / blue)


if __name__ == "__main__":
    print(", ".join("{ %d, %d }" % gains(t) for t in range(2500, 10001, 500)))
