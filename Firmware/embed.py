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

"""Store the web page in program flash so USB uploads preserve LittleFS."""

import gzip
import subprocess
from pathlib import Path

Import("env")
out = Path(env.subst("$BUILD_DIR")) / "generated"
out.mkdir(exist_ok=True, parents=True)
page = gzip.compress(Path("web/index.html").read_bytes(), compresslevel=9, mtime=0)
header = out / "page.h"
data = "static const uint8_t page[] PROGMEM = {" + ",".join(map(str, page)) + "};\n"
if not header.exists() or header.read_text() != data:
    header.write_text(data)
env.Append(CPPPATH=[str(out)])


def split_frame(build, node):
    """Build a libmad unit with a frame layout that allows its large arrays in IRAM."""
    source = Path(node.srcnode().get_abspath())
    # Generate a private header for the pinned decoder, leaving the package intact.
    frame = (source.parent / "frame.h").read_text()
    for old, new in [
        ("sbsample[2][36][32]", "(*sbsample)[36][32]"),
        ("overlap[2][32][18]", "(*overlap)[32][18]"),
        ("xr_raw[576 * 2]", "*xr_raw"),
    ]:
        if frame.count(old) != 1:
            raise RuntimeError("Unexpected libmad layout. Check ESP8266Audio version.")
        frame = frame.replace(old, new)
    frame = '#include "config.h"\n' + frame
    frame = frame.replace('include "', 'include "libmad/')
    dest = out / "radio_frame.h"
    if not dest.exists() or dest.read_text() != frame:
        dest.write_text(frame)
    # Force the same struct layout in every C translation unit.
    return build.Object(
        node,
        CCFLAGS=build["CCFLAGS"] + ["-include", str(dest)],
        CPPPATH=build["CPPPATH"] + [str(source.parent.parent)],
    )


env.AddBuildMiddleware(split_frame, "*/ESP8266Audio/src/libmad/*.c")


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
        if line.endswith((" _text_end", " _lit4_end"))
    }
    start = (addresses["_text_end"] + 32) & ~7
    free = 0x4010C000 - start
    print("Audio workspace: 18432 of %d spare IRAM bytes" % free)
    if start < addresses["_lit4_end"] or free < 18432:
        raise RuntimeError("Insufficient IRAM for decoder workspace")


env.AddPostAction(
    "$BUILD_DIR/${PROGNAME}.elf",
    env.VerboseAction(check_iram, "Checking decoder IRAM"),
)
