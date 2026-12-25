# SPDX-License-Identifier: GPL-3.0-only
"""Compare raw serial test captures from one or more boots against the flashed BIN."""
import argparse
from pathlib import Path
import re
import statistics
import struct
import sys


def image_crc(image):
    # ESP8266 elf2bin uses the non-reflected polynomial, no final XOR.
    table = []
    for value in range(256):
        x = value << 24
        for _ in range(8):
            x = ((x << 1) ^ (0x04C11DB7 if x & 0x80000000 else 0)) & 0xFFFFFFFF
        table.append(x)
    crc = 0xFFFFFFFF
    for byte in image[:0x1010] + bytes(8) + image[0x1018:]:
        crc = ((crc << 8) & 0xFFFFFFFF) ^ table[(crc >> 24) ^ byte]
    return crc


def check(log, image, seconds):
    data = log.read_bytes()
    size, crc = struct.unpack_from("<II", image, 0x1010)
    mhz, clk, mux = {0: (40, 0x1001, 0), 15: (80, 0x80000000, 256)}[image[3] & 15]
    faults = []

    def require(ok, label):
        if not ok:
            faults.append(label)

    require(size == len(image) and image[2] == 2, "image length / DIO")
    boot = re.findall(rb"flash boot=1 bytes=(\d+) crc=(\w+) us=\d+ MHz=(\d+) cpu=160", data)
    require(len(boot) == 1 and data.count(b"flash boot=") == 1 and
            boot[0] == (str(size).encode(), b"%08x" % crc, str(mhz).encode()), "boot CRC / clock")
    require(data.count(b"audio only storage=1 station=") == 1, "storage or reset")
    clocks = re.findall(rb"clk=(\w+) mux=(\w+)", data)
    passes = re.findall(rb"flash passes=(\d+) errors=(\d+) crc=(\w+)", data)
    require(len(clocks) == len(passes) + 1 and
            all(int(c, 16) == clk and int(m, 16) & 256 == mux for c, m in clocks), "SPI registers")
    require(passes and all(int(n) == i and int(err) == 0 and int(value, 16) == crc
                           for i, (n, err, value) in enumerate(passes, 1)), "runtime CRC")
    require(not re.search(rb"(?:Exception \(|wdt reset|Fatal exception)", data), "crash")
    for field in (b"dma", b"refill", b"retry", b"wifi", b"rxMiss", b"txMiss", b"oom", b"lwFail"):
        values = re.findall(rb"\b" + field + rb"=(\d+)", data)
        require(values and not any(map(int, values)), field.decode())
    frames = [(int(t), int(f), int(e)) for t, f, e in
              re.findall(rb"ms=(\d+) hz=\d+ f=(\d+) pcm=\d+ err=(\d+)", data) if int(f)]
    require(frames and frames[-1][0] >= seconds * 1000, "playback or duration")
    require(all(0 < b[0] - a[0] < 8000 and b[1] > a[1] and b[2] == a[2]
                for a, b in zip(frames, frames[1:])), "frame progress / decoder errors")
    decode = [int(x) for x in re.findall(rb"dec_us=(\d+)", data) if int(x)]
    print(log.name, mhz, "MHz,", len(passes), "CRC passes,",
          statistics.median(decode) if decode else "-", "us/frame,",
          "failures: " + ", ".join(faults) if faults else "OK")
    return not faults


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("logs", nargs="+", type=Path)
    parser.add_argument("--min-seconds", type=int, default=0, help="Minimum last audio timestamp per boot")
    args = parser.parse_args()
    binary = args.image.read_bytes()
    if (len(binary) < 0x1018 or binary[2:4] not in (b"\x02\x40", b"\x02\x4f")
            or binary[4098:4100] != binary[2:4]
            or image_crc(binary) != struct.unpack_from("<I", binary, 0x1014)[0]):
        sys.exit("Unexpected BIN format or invalid CRC")
    results = [check(log, binary, args.min_seconds) for log in args.logs]
    sys.exit(0 if all(results) else 1)
