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
#
"""Tests the command line tool medioDicom, and with it the DICOM network client of
libmedio, against nodes of pynetdicom: an independent implementation of the protocol
that verifies, accepts and stores what libmedio sends.

    python3 medioDicomInterop.py <medioDicom> [<directory of the DICOM fixtures>]

    <medioDicom>   the program, e.g. build/bin/medioDicom-<version>
    <directory>    default: ../dicom/data

Needs pynetdicom and pydicom with numpy, and pylibjpeg with pylibjpeg-libjpeg, with
which pydicom decodes JPEG Lossless. The nodes listen at free ports of the loopback
interface (127.0.0.1): nothing leaves the machine. The files sent are the synthetic
ones of the tests of the file reader (see ../dicom/data/generate_fixtures.py).

Every file is sent to nodes that take different transfer syntaxes: the one of the
file, explicit VR little endian only, implicit VR little endian only. What a node
has stored is compared with what pydicom reads from the file: every element of the
data set, and the values of the pixels. The exit code is 0 if all checks passed.
"""

import os
import subprocess
import sys

import numpy
from pydicom import dcmread
from pydicom.filebase import DicomBytesIO
from pydicom.filewriter import write_dataset
from pydicom.uid import ExplicitVRLittleEndian, ImplicitVRLittleEndian
from pynetdicom import AE, AllStoragePresentationContexts, evt
from pynetdicom.sop_class import Verification

NATIVE = [ExplicitVRLittleEndian, ImplicitVRLittleEndian]
PIXEL_TAGS = (0x7FE00008, 0x7FE00009, 0x7FE00010)
# the offset tables of compressed frames, which decompressed pixel data does not have
OFFSET_TABLE_TAGS = (0x7FE00001, 0x7FE00002)

# file, and whether libmedio sends it to a node that takes explicit VR little endian
# only, and to one that takes implicit VR little endian only: files that can be
# converted or decompressed. A file in implicit VR, the default transfer syntax every
# node has to take, is only sent as it is.
FILES = [
    ('explicit-le.dcm', True, True),
    ('implicit-le.dcm', False, True),
    ('explicit-be.dcm', True, True),
    ('deflated.dcm', True, True),
    ('undefined-length.dcm', True, True),
    ('unknown-sequence.dcm', True, True),
    ('utf8.dcm', True, True),
    ('japanese.dcm', True, True),
    ('rle.dcm', True, True),
    ('jpeg2000.dcm', False, False),
    ('series/ct-tilted/slice1.dcm', False, True),
    ('series/intercepts/IM1.dcm', True, True),
    ('series/enhanced-pet/enhanced-pet.dcm', True, True),
    ('series/enhanced-mr-echoes/deflated.dcm', True, True),
    ('series/legacy-pet/legacy.dcm', True, True),
    ('series/float-timed/float1.dcm', True, True),
    ('series/jpeg-lossless/mr1.dcm', True, True),
    ('series/jpeg-lossless-8bit/image.dcm', True, True),
    ('series/jpeg-lossless-frames/a.dcm', True, True),
    ('series/rle-frames/dose.dcm', True, True),
]

failures = []
checks = 0


def check(condition, what):
    global checks
    checks += 1
    if not condition:
        failures.append(what)
        print('FAILED: ' + what)


class Node:
    """A node of pynetdicom at a free port of the loopback interface."""

    def __init__(self, transfer_syntaxes=None, statuses=None, storage=True, require_called=False):
        self.stored = []
        self.statuses = list(statuses) if statuses else []
        self.ae = AE(ae_title='PYNETDICOM')
        self.ae.require_called_aet = require_called
        self.ae.add_supported_context(Verification)
        if storage:
            for context in AllStoragePresentationContexts:
                self.ae.add_supported_context(context.abstract_syntax, transfer_syntaxes or NATIVE)
        self.server = self.ae.start_server(('127.0.0.1', 0), block=False, evt_handlers=[(evt.EVT_C_STORE, self.store)])
        self.port = self.server.server_address[1]

    def store(self, event):
        status = self.statuses.pop(0) if self.statuses else 0x0000
        if status in (0x0000, 0xB000, 0xB006, 0xB007):
            ds = event.dataset
            ds.file_meta = event.file_meta
            self.stored.append(ds)
        return status

    def name(self, title='PYNETDICOM'):
        return '%s@127.0.0.1:%d' % (title, self.port)

    def __enter__(self):
        return self

    def __exit__(self, *args):
        self.server.shutdown()


def run(tool, *arguments):
    process = subprocess.run([tool] + list(arguments), stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=300)
    return process.returncode, process.stdout.decode(errors='replace'), process.stderr.decode(errors='replace')


def defined_lengths(ds):
    """Sequences and items with their lengths, as libmedio encodes a data set it converts."""
    for elem in ds:
        if elem.VR == 'SQ':
            elem.is_undefined_length = False
            for item in elem.value:
                item.is_undefined_length_sequence_item = False
                defined_lengths(item)


def elements(ds):
    """The data set without its pixel data in implicit VR little endian, which holds the
    tags and the values of the elements and nothing of the encoding they came in."""
    copy = ds.copy()
    for tag in PIXEL_TAGS + OFFSET_TABLE_TAGS:
        if tag in copy:
            del copy[tag]
    defined_lengths(copy)
    buffer = DicomBytesIO()
    buffer.is_little_endian = True
    buffer.is_implicit_VR = True
    write_dataset(buffer, copy)
    return buffer.getvalue()


def pixels(ds):
    return ds.pixel_array if any(tag in ds for tag in PIXEL_TAGS) else None


def compare(name, original, stored, what):
    """What a node stored is the SOP instance of the file."""
    check(elements(original) == elements(stored), '%s, %s: the elements of the data set' % (name, what))
    a = pixels(original)
    if a is None:
        check(pixels(stored) is None, '%s, %s: no pixel data' % (name, what))
    elif stored.file_meta.TransferSyntaxUID.is_compressed and stored.file_meta.TransferSyntaxUID.name.startswith('JPEG 2000'):
        # (the JPEG 2000 file of the fixtures holds no image: the bytes of its pixel data)
        check(original.PixelData == stored.PixelData, '%s, %s: the bytes of the pixel data' % (name, what))
    else:
        b = pixels(stored)
        check(b is not None and a.dtype == b.dtype and a.shape == b.shape and numpy.array_equal(a, b),
              '%s, %s: the values of the pixels' % (name, what))


def read(data, name):
    ds = dcmread(os.path.join(data, *name.split('/')), force=True)
    if not hasattr(ds, 'file_meta') or 'TransferSyntaxUID' not in ds.file_meta:
        ds.file_meta.TransferSyntaxUID = ImplicitVRLittleEndian
    return ds


def test_echo(tool):
    with Node() as node:
        code, out, err = run(tool, 'echo', node.name())
        check(code == 0 and out.strip() == node.name() + ' answered' and err == '', 'echo: %r %r %r' % (code, out, err))
    with Node(require_called=True) as node:
        code, out, err = run(tool, 'echo', node.name('SOMEONE-ELSE'))
        check(code == 1 and 'called AE title not recognized' in err, 'echo with a wrong AE title: %r %r' % (code, err))
    with Node() as node:
        pass
    code, out, err = run(tool, 'echo', '-t', '5', node.name())
    check(code == 1 and 'cannot connect' in err, 'echo without a node: %r %r' % (code, err))


def test_files(tool, data):
    for name, explicit, implicit in FILES:
        path = os.path.join(data, *name.split('/'))
        original = read(data, name)
        syntax = original.file_meta.TransferSyntaxUID

        # a node that takes the transfer syntax of the file gets the file as it is
        own = [syntax] if syntax not in NATIVE else []
        with Node(own + NATIVE) as node:
            code, out, err = run(tool, 'send', node.name(), path)
            check(code == 0 and len(node.stored) == 1, '%s as it is: %r %r' % (name, code, err))
            if len(node.stored) == 1:
                stored = node.stored[0]
                if syntax.is_little_endian and not syntax.is_deflated:
                    check(stored.file_meta.TransferSyntaxUID == syntax, '%s as it is: the transfer syntax' % name)
                compare(name, original, stored, 'as it is')

        # nodes that take one transfer syntax only
        for only, convertible in ((ExplicitVRLittleEndian, explicit), (ImplicitVRLittleEndian, implicit)):
            with Node([only]) as node:
                code, out, err = run(tool, 'send', node.name(), path)
                if convertible:
                    check(code == 0 and len(node.stored) == 1, '%s in %s: %r %r' % (name, only.name, code, err))
                    if len(node.stored) == 1:
                        check(node.stored[0].file_meta.TransferSyntaxUID == only, '%s in %s: the transfer syntax' % (name, only.name))
                        compare(name, original, node.stored[0], 'in ' + only.name)
                else:
                    check(code == 1 and not node.stored and 'does not accept the SOP class' in err,
                          '%s in %s is refused: %r %r' % (name, only.name, code, err))


def test_series(tool, data):
    # the files of a directory over one association, in the order of their names
    directory = os.path.join(data, 'series', 'pet-oblique')
    names = sorted(name for name in os.listdir(directory))
    with Node() as node:
        code, out, err = run(tool, 'send', '-v', node.name(), directory)
        check(code == 0 and len(node.stored) == len(names), 'a series: %r %r, %d files' % (code, err, len(node.stored)))
        check(out.count('stored: ') == len(names) and ('has stored %d files' % len(names)) in out, 'a series: %r' % out)
        for name, stored in zip(names, node.stored):
            original = dcmread(os.path.join(directory, name))
            check(original.SOPInstanceUID == stored.SOPInstanceUID, 'a series: the order of %s' % name)
            compare('series/pet-oblique/' + name, original, stored, 'in a series')

    # a node that stores two files, the second one with a warning, and refuses the third one
    paths = [os.path.join(directory, name) for name in names[:4]]
    with Node(statuses=[0x0000, 0xB000, 0xA700]) as node:
        code, out, err = run(tool, 'send', node.name(), *paths)
        check(code == 1 and len(node.stored) == 2, 'a refused file: %r, %d files' % (code, len(node.stored)))
        check('warning: coercion of data elements (0xb000)' in err and 'refused: out of resources (0xa700)' in err and
              '2 of 4 files were stored before' in err and 'has stored 2 files' in err, 'a refused file: %r' % err)

    # a node without the Storage service: nothing is sent
    with Node(storage=False) as node:
        code, out, err = run(tool, 'send', node.name(), directory)
        check(code == 1 and not node.stored and 'does not accept the SOP class' in err, 'no storage: %r %r' % (code, err))


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    tool = sys.argv[1]
    data = sys.argv[2] if len(sys.argv) > 2 else os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir,
                                                               'dicom', 'data')
    test_echo(tool)
    test_files(tool, data)
    test_series(tool, data)
    print('%d checks, %d failed' % (checks, len(failures)))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
