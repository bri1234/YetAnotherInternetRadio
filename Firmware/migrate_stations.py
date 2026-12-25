"""Convert an old 4m2m LittleFS partition dump offline. Requires littlefs-python."""
import argparse
from pathlib import Path
import struct
import zlib

from littlefs import LittleFS, UserContext


def record(a, b, c, data=b""):
    header = struct.pack("<III", a, b, c)
    return header + struct.pack("<I", zlib.crc32(header + data)) + data


def convert(partition):
    if len(partition) != 0x1FA000:
        raise ValueError("Expected the 4m2m partition, starting at 0x200000")
    start = 0x10000
    slot = 6 * 4096
    image = bytearray(b"\xff" * (14 * 4096))
    if partition[start:start + len(image)] != image:
        raise ValueError("Destination is not blank. Use the web editor to import an export.")
    fs = LittleFS(context=UserContext(buffer=bytearray(partition)), mount=False,
                  block_size=8192, block_count=253, read_size=64, prog_size=64,
                  cache_size=64, lookahead_size=64)
    fs.mount()
    files = fs.listdir("/")

    def read(name, default):
        if name not in files:
            return default
        with fs.open(name, "rb") as f:
            return f.read()

    if "stations.tsv" not in files and "stations.bak" not in files:
        raise ValueError("No previous list found")
    for pos, name, generation in [(0, "stations.tsv", 2), (slot, "stations.bak", 1)]:
        if name in files:
            rows = read(name, b"")
            if len(rows) > 22500 or (rows and not rows.endswith(b"\n")):
                raise ValueError("Bad list size or missing newline in " + name)
            data = record(0x31524159, generation, len(rows), rows)
            image[pos:pos + len(data)] = data
    key, = struct.unpack("<I", read("last", bytes(4)))
    image[2 * slot:2 * slot + 16] = record(1, key, read("lang", b"d") == b"e")
    return image


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("partition", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    result = convert(args.partition.read_bytes())
    with args.output.open("xb") as dest:
        dest.write(result)
    print("Station image ready for offset 0x210000 (4 MiB NodeMCU only).")
