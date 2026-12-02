#!/usr/bin/env python3
#
# libmedio - C++ I/O Library for loading/saving medical data formats
#            https://github.com/hzdr-MedImaging/libmedio
#
# Copyright (C) 2004-2026 hzdr.de and contributors
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#   http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
"""Make the compressed sinogram fixture of the Interfile tests.

The fixture is a small sinogram file holding planes copied unchanged from a
compressed ECAT8 sinogram (a phantom scan, compressor version 1.1), and the
values of the same planes. The expected values are not made with libmedio: the compressed bytes are copied as they are, the values are
read with numpy from a file holding the values of the sinogram (16 bit integers,
little endian, the data sets one after the other).

    make_sinogram_fixture.py <compressed .s> <its .s.hdr> <values> [<output directory>]

The original files are not part of the repository, so the fixture cannot be
regenerated without them. Files written:

    sinogram-ecat8.s              the compressed planes of 3 data sets
    sinogram-ecat8.s.hdr          their header (shortened, without paths)
    sinogram-ecat8.expected.json  the values that are not 0: [index in the plane, value]
"""

import json
import re
import sys
from pathlib import Path

import numpy as np

# (data set of the original file, scan data type): the prompts of two TOF bins (the second
# one has planes without counts) and the randoms; the TOF bins are the first data sets
DATA_SETS = [(0, "prompts"), (3, "prompts"), (33, "randoms")]
TOF_BINS = 2
PLANES = 4


def number(size):
    """a size as stored: one byte (1..255), or 0 and 2 bytes (big endian)"""
    return bytes([size]) if 0 < size < 256 else b"\0" + size.to_bytes(2, "big")


def planes_of(data, begin, end):
    """the compressed planes of a data set: (size, bytes following the size)"""
    planes = []
    position = begin
    while position < end:
        if data[position]:
            size = data[position]
            position += 1
        else:
            size = int.from_bytes(data[position + 1:position + 3], "big")
            position += 3
        planes.append((size, data[position:position + size - 1]))
        position += size - 1
    if position != end:
        raise SystemExit("the planes do not end with the data set")
    return planes


def main():
    if len(sys.argv) not in (4, 5):
        raise SystemExit(__doc__)
    compressed = Path(sys.argv[1]).read_bytes()
    header = Path(sys.argv[2]).read_bytes().decode("latin-1")
    output = Path(sys.argv[4]) if len(sys.argv) == 5 else Path(__file__).parent

    def key(name):
        return int(re.search(re.escape(name) + r":=(\d+)", header).group(1))

    nx, ny, nz = (key("matrix size[%d]" % i) for i in (1, 2, 3))
    sets = key("number of scan data types")
    offsets = [key("data offset in bytes[%d]" % (i + 1)) for i in range(sets)] + [len(compressed)]
    sinogram = np.memmap(sys.argv[3], dtype="<i2", mode="r").reshape(sets, nz, ny * nx)

    parts = []
    sizes = []
    expected = []
    for index, kind in DATA_SETS:
        planes = planes_of(compressed, offsets[index], offsets[index + 1])
        if len(planes) != nz:
            raise SystemExit("data set %d has %d planes" % (index + 1, len(planes)))
        # the first planes, the last one replaced by a plane without counts if there is one
        chosen = list(range(PLANES))
        empty = [p for p in range(nz) if planes[p][0] == 1]
        if empty:
            chosen[-1] = empty[0]
        parts.append(b"".join(number(planes[p][0]) + planes[p][1] for p in chosen))
        sizes += [planes[p][0] for p in chosen]
        values = []
        for p in chosen:
            plane = sinogram[index][p]
            where = np.flatnonzero(plane)
            values.append([[int(i), int(plane[i])] for i in where])
        expected.append({"scan data type": kind, "source data set": index + 1, "source planes": chosen,
                         "planes": values})

    # the directory of the sizes of all planes, then the data sets
    directory = b"".join(number(size) for size in sizes)
    data_offsets = []
    position = len(directory)
    for part in parts:
        data_offsets.append(position)
        position += len(part)

    lines = [
        "!INTERFILE:=", "%comment:=Sinogram SubHeader for ", "!originating system:=1208",
        "%SMS-MI header name space:=sinogram subheader", "%SMS-MI version number:=3.9", "",
        "!GENERAL DATA:=", "!name of data file:=sinogram-ecat8.s", "%compression:=on",
        "%compressor version:=1.100000", "", "!GENERAL IMAGE DATA:=", "image data byte order:=LITTLEENDIAN",
        "!PET data type:=emission", "data format:=sinogram", "number format:=signed integer",
        "!number of bytes per pixel:=2", "number of dimensions:=4",
        "matrix axis label[1]:=sinogram projections", "matrix axis label[2]:=sinogram views",
        "matrix axis label[3]:=number of sinograms", "matrix axis label[4]:=TOF bin",
        "matrix size[1]:=%d" % nx, "matrix size[2]:=%d" % ny,
        "matrix size[3]:=%d" % PLANES, "matrix size[4]:=%d" % TOF_BINS, "scale factor (mm/pixel) [1]:=1.600000",
        "scale factor (degree/pixel) [2]:=3.600000", "scale factor (mm/pixel) [3]:=1.645570",
        "%number of segments:=1", "%segment table:={" + str(PLANES) + "}",
        "%total number of sinograms:=" + str(PLANES), "number of scan data types:=%d" % len(DATA_SETS)]
    lines += ["scan data type description[%d]:=%s" % (i + 1, d[1]) for i, d in enumerate(DATA_SETS)]
    lines += ["data offset in bytes[%d]:=%d" % (i + 1, o) for i, o in enumerate(data_offsets)]
    lines += ["", "!IMAGE DATA DESCRIPTION:=", "!image duration (sec):=60", "!image relative start time (sec):=0", ""]

    (output / "sinogram-ecat8.s").write_bytes(directory + b"".join(parts))
    (output / "sinogram-ecat8.s.hdr").write_bytes("\r\n".join(lines).encode("latin-1"))
    document = {"matrix size": [nx, ny, PLANES], "data type": "int16", "data sets": expected}
    (output / "sinogram-ecat8.expected.json").write_text(json.dumps(document, separators=(",", ":")) + "\n")


if __name__ == "__main__":
    main()
