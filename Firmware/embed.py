# Yet Another Internet Radio
# Copyright (C) 2026 Torsten Brischalle
# Date: 2026-12-18
# SPDX-License-Identifier: GPL-3.0-only
#
# This program is free software. You can redistribute it and/or modify
# it under the terms of the GNU General Public License, version 3,
# as published by the Free Software Foundation.
#
# This program is distributed in the hope that it will be useful, but
# WITHOUT ANY WARRANTY, including the implied warranties of MERCHANTABILITY
# or FITNESS FOR A PARTICULAR PURPOSE. See LICENSE for the full text.

"""Store the web page in program flash so USB uploads preserve station data."""

import gzip
import subprocess
from pathlib import Path

Import("env")
out = Path(env.subst("$BUILD_DIR")) / "generated"
out.mkdir(exist_ok=True, parents=True)
header = out / "page.h"
data = ""
for name, filename in [("page", "index.html"), ("setupPage", "setup.html")]:
    page = gzip.compress((Path("web") / filename).read_bytes(), compresslevel=9, mtime=0)
    data += "static const uint8_t " + name + "[] PROGMEM = {" + ",".join(map(str, page)) + "};\n"
if not header.exists() or header.read_text() != data:
    header.write_text(data)
env.Append(CPPPATH=[str(out)])


# PlatformIO compiles src/libmad directly. Exclude the second copy shipped
# with the I2S output library, which has a different mad_frame layout.
env.AddBuildMiddleware(lambda build, node: None, "*/ESP8266Audio/src/libmad/*.c")


def check_iram(source, target, env):
    """Check that the linked ELF leaves aligned IRAM space for the decoder arrays."""
    symbols = subprocess.check_output(
        [env.subst("$CXX").replace("g++", "nm"), str(target[0])],
        env=env["ENV"],
        text=True,
    )
    addresses = {
        line.split()[-1]: int(line.split()[0], 16)
        for line in symbols.splitlines()
        if line.endswith((" _text_end", " _lit4_end", " radio_iram_bytes", " _irom0_text_start", " dct32", " D", " synth_full"))
    }
    # elf2bin places mapped flash at file offset 0x1010. Raising the
    # alignment of a single table can silently shift the whole section.
    if addresses["_irom0_text_start"] != 0x40201010:
        raise RuntimeError("Unexpected mapped flash offset")
    if not (0x40201010 <= addresses["dct32"] < addresses["synth_full"] < addresses["D"]
            and addresses["D"] + 2176 - addresses["dct32"] <= 16384):
        raise RuntimeError("Keep the MP3 synthesis window next to its code in flash")
    start = (addresses["_text_end"] + 32) & ~7
    free = 0x4010C000 - start
    required = addresses["radio_iram_bytes"]
    print("Audio workspace: %d of %d spare IRAM bytes" % (required, free))
    if start < addresses["_lit4_end"] or free < required:
        raise RuntimeError("Insufficient IRAM for decoder workspace")


env.AddPostAction(
    "$BUILD_DIR/${PROGNAME}.elf",
    env.VerboseAction(check_iram, "Checking decoder IRAM"),
)
