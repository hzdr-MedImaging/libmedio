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
"""Generates the synthetic DICOM files of this directory and expected.json, the
values pydicom reads from them, for the tests of the DICOM data set and file
reader of libmedio (testsuite/dicom/testDicomDataSet.cpp).

    python3 generate_fixtures.py [output directory]     # default: this directory

Needs pydicom and numpy (the versions the CI installs, see
.github/workflows/ci.yml). The files hold no patient data: all values are made
up. Regenerated with the same versions, expected.json is identical; the bytes of
the deflated file depend on the zlib library.

Files:
  explicit-le.dcm       explicit VR little endian, all kinds of value representations
  implicit-le.dcm       the same data set in implicit VR little endian
  explicit-be.dcm       the same data set in explicit VR big endian
  deflated.dcm          the same data set in deflated explicit VR little endian
  undefined-length.dcm  sequences and items of undefined length
  no-preamble.dcm       a data set in implicit VR without preamble and file meta information
  unknown-sequence.dcm  explicit VR with a private sequence stored as UN of undefined length
  rle.dcm               RLE Lossless: encapsulated pixel data
  latin2.dcm, cyrillic.dcm, greek.dcm, utf8.dcm, gb18030.dcm,
  japanese.dcm, korean.dcm
                        Specific Character Sets
  truncated.dcm         explicit-le.dcm cut in the middle of an element
  not-dicom.bin         no DICOM file
"""

import json
import os
import struct
import sys

import numpy as np
import pydicom
from pydicom.dataset import Dataset, FileMetaDataset
from pydicom.sequence import Sequence
from pydicom.uid import (DeflatedExplicitVRLittleEndian, ExplicitVRBigEndian, ExplicitVRLittleEndian,
                         ImplicitVRLittleEndian, RLELossless)

ROWS, COLUMNS = 3, 4
PIXELS = np.array([[-300, -2, -1, 0], [1, 2, 255, 256], [1000, 32767, -32768, 12345]], dtype='<i2')


def base_dataset(charset='ISO_IR 100', name='Müller^Jörg'):
    ds = Dataset()
    ds.SpecificCharacterSet = charset
    ds.ImageType = ['ORIGINAL', 'PRIMARY', 'AXIAL']
    ds.SOPClassUID = '1.2.840.10008.5.1.4.1.1.128'
    ds.SOPInstanceUID = '1.2.826.0.1.3680043.8.498.1'
    ds.StudyDate = '20260603'
    ds.StudyTime = '170456.250000'
    ds.AcquisitionDateTime = '20260603170456.5+0200'
    ds.Modality = 'PT'
    ds.Manufacturer = 'libmedio test'
    ds.StudyDescription = 'Synthetic data set'
    ds.PatientName = name
    ds.PatientID = 'TEST-0001'
    ds.PatientBirthDate = '19700101'
    ds.PatientSex = 'O'
    ds.PatientAge = '056Y'
    ds.PatientWeight = '72.5'
    ds.PatientComments = 'first line\r\nsecond line with a \\ backslash'      # LT: one value
    ds.SliceThickness = '3.27'
    ds.StudyInstanceUID = '1.2.826.0.1.3680043.8.498.2'
    ds.SeriesInstanceUID = '1.2.826.0.1.3680043.8.498.3'
    ds.SeriesNumber = '7'
    ds.InstanceNumber = '12'
    ds.ImagePositionPatient = ['-100.5', '-200.25', '33.125']
    ds.ImageOrientationPatient = ['1', '0', '0', '0', '1', '0']
    ds.SamplesPerPixel = 1
    ds.PhotometricInterpretation = 'MONOCHROME2'
    ds.Rows = ROWS
    ds.Columns = COLUMNS
    ds.PixelSpacing = ['2.5', '1.25']
    ds.BitsAllocated = 16
    ds.BitsStored = 16
    ds.HighBit = 15
    ds.PixelRepresentation = 1
    ds.SmallestImagePixelValue = -32768          # US or SS: signed with Pixel Representation 1
    ds.LargestImagePixelValue = 32767
    ds.RescaleIntercept = '0'
    ds.RescaleSlope = '1.25'
    ds.FrameIncrementPointer = [0x00181063, 0x00540080]      # AT
    ds.add_new(0x00189087, 'FD', 123.456789012345)           # Diffusion b-value
    ds.add_new(0x00720076, 'FL', [1.5, -2.25])               # Selector FL Value
    ds.add_new(0x0072007E, 'SS', [-5, 6])                    # Selector SS Value
    ds.add_new(0x00720078, 'UL', [0, 4294967295])            # Selector UL Value
    ds.add_new(0x0072007C, 'SL', [-2147483648, 2147483647])  # Selector SL Value
    ds.add_new(0x00720082, 'SV', [-9007199254740992])        # Selector SV Value
    ds.add_new(0x00720083, 'UV', [9007199254740992])         # Selector UV Value

    # sequences: two items, and a sequence in an item
    code = Dataset()
    code.CodeValue = 'C-111A1'
    code.CodingSchemeDesignator = 'SRT'
    code.CodeMeaning = '^18^Fluorine'
    item = Dataset()
    item.Radiopharmaceutical = 'FDG'
    item.RadionuclideTotalDose = '60780000'
    item.RadionuclideHalfLife = '6586.2'
    item.RadionuclideCodeSequence = Sequence([code])
    second = Dataset()
    second.Radiopharmaceutical = 'second item'
    ds.RadiopharmaceuticalInformationSequence = Sequence([item, second])
    window = Dataset()
    window.EnergyWindowLowerLimit = '435'
    window.EnergyWindowUpperLimit = '585'
    ds.EnergyWindowRangeSequence = Sequence([window])
    ds.AnatomicRegionSequence = Sequence([])     # an empty sequence

    # a private block
    block = ds.private_block(0x0009, 'LIBMEDIO TEST', create=True)
    block.add_new(0x01, 'LO', 'private text')
    block.add_new(0x02, 'FD', [1.0, 2.5])
    block.add_new(0x03, 'OB', bytes(range(7)) + b'\x00')
    block.add_new(0x04, 'US', 65535)

    ds.PixelData = PIXELS.tobytes()
    return ds


def file_meta(ds, transfer_syntax):
    meta = FileMetaDataset()
    meta.MediaStorageSOPClassUID = ds.SOPClassUID
    meta.MediaStorageSOPInstanceUID = ds.SOPInstanceUID
    meta.TransferSyntaxUID = transfer_syntax
    ds.file_meta = meta


def save(ds, path, transfer_syntax):
    file_meta(ds, transfer_syntax)
    if transfer_syntax == ExplicitVRBigEndian:
        ds.PixelData = PIXELS.astype('>i2').tobytes()
    ds.save_as(path, implicit_vr=(transfer_syntax == ImplicitVRLittleEndian),
               little_endian=(transfer_syntax != ExplicitVRBigEndian), enforce_file_format=True)


def charset_dataset(charset, name, description):
    ds = Dataset()
    ds.SpecificCharacterSet = charset
    ds.SOPClassUID = '1.2.840.10008.5.1.4.1.1.128'
    ds.SOPInstanceUID = '1.2.826.0.1.3680043.8.498.10'
    ds.Modality = 'PT'
    ds.StudyDescription = description
    ds.PatientName = name
    item = Dataset()
    item.Radiopharmaceutical = description      # an item inherits the character set
    ds.RadiopharmaceuticalInformationSequence = Sequence([item])
    return ds


def unknown_sequence(path):
    """Explicit VR little endian with the private element (0009,1010) stored with the VR
    UN and undefined length: a sequence encoded in implicit VR little endian (PS3.5 6.2.2)."""
    ds = Dataset()
    ds.SOPClassUID = '1.2.840.10008.5.1.4.1.1.128'
    ds.SOPInstanceUID = '1.2.826.0.1.3680043.8.498.20'
    ds.Modality = 'PT'
    ds.add_new(0x00090010, 'LO', 'LIBMEDIO TEST')
    ds.add_new(0x00091011, 'LO', 'behind the sequence')
    ds.PatientName = 'Unknown^Sequence'
    file_meta(ds, ExplicitVRLittleEndian)
    ds.save_as(path, implicit_vr=False, little_endian=True, enforce_file_format=True)

    def implicit(tag, value):
        if len(value) % 2:
            value += b' '
        return struct.pack('<HHI', tag >> 16, tag & 0xFFFF, len(value)) + value

    # one item of undefined length and one with a length
    first = implicit(0x00080060, b'PT') + implicit(0x00100010, b'In^Item')
    second = implicit(0x00080060, b'CT')
    sequence = (struct.pack('<HH2sHI', 0x0009, 0x1010, b'UN', 0, 0xFFFFFFFF) +
                struct.pack('<HHI', 0xFFFE, 0xE000, 0xFFFFFFFF) + first + struct.pack('<HHI', 0xFFFE, 0xE00D, 0) +
                struct.pack('<HHI', 0xFFFE, 0xE000, len(second)) + second +
                struct.pack('<HHI', 0xFFFE, 0xE0DD, 0))

    # insert it in front of the element (0009,1011)
    data = open(path, 'rb').read()
    marker = struct.pack('<HH2s', 0x0009, 0x1011, b'LO')
    pos = data.index(marker)
    with open(path, 'wb') as f:
        f.write(data[:pos] + sequence + data[pos:])


def element_json(elem):
    e = {'tag': '(%04X,%04X)' % (elem.tag.group, elem.tag.element), 'vr': elem.VR}
    if elem.VR == 'SQ':
        e['items'] = [[element_json(x) for x in item] for item in elem.value]
        return e
    value = elem.value
    if elem.VR in ('OB', 'OW', 'OF', 'OD', 'OL', 'OV', 'UN'):
        e['length'] = len(value)
        e['hex'] = bytes(value).hex()
        return e
    values = list(value) if elem.VM > 1 else ([] if elem.VM == 0 else [value])
    if elem.VR == 'AT':
        e['numbers'] = [int(v) for v in values]
    elif elem.VR in ('US', 'SS', 'UL', 'SL', 'UV', 'SV', 'FL', 'FD', 'DS', 'IS'):
        e['numbers'] = [float(v) for v in values]
    else:
        e['text'] = [str(v) for v in values]
    return e


def expected_of(path):
    ds = pydicom.dcmread(path, force=True)
    ds.decode()

    syntax = ds.file_meta.get('TransferSyntaxUID') if hasattr(ds, 'file_meta') else None
    if syntax is None:
        syntax = ImplicitVRLittleEndian if ds.is_implicit_VR else ExplicitVRLittleEndian
    e = {
        'readable': True,
        'transfer_syntax': str(syntax),
        'meta': [element_json(x) for x in getattr(ds, 'file_meta', [])],
        'elements': [element_json(x) for x in ds if x.tag != 0x7FE00010],
    }
    if 'PixelData' in ds:
        if not hasattr(ds, 'file_meta') or 'TransferSyntaxUID' not in ds.file_meta:
            ds.file_meta = FileMetaDataset()
            ds.file_meta.TransferSyntaxUID = syntax
        encapsulated = pydicom.uid.UID(syntax).is_encapsulated
        e['pixel'] = {'tag': '(7FE0,0010)', 'encapsulated': encapsulated, 'length': len(ds.PixelData),
                      'values': [int(v) for v in ds.pixel_array.flatten()]}
    return e


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.abspath(__file__))
    os.makedirs(out, exist_ok=True)
    path = lambda name: os.path.join(out, name)

    save(base_dataset(), path('explicit-le.dcm'), ExplicitVRLittleEndian)
    save(base_dataset(), path('implicit-le.dcm'), ImplicitVRLittleEndian)
    save(base_dataset(), path('explicit-be.dcm'), ExplicitVRBigEndian)
    save(base_dataset(), path('deflated.dcm'), DeflatedExplicitVRLittleEndian)

    ds = base_dataset()
    for keyword in ('RadiopharmaceuticalInformationSequence', 'EnergyWindowRangeSequence', 'AnatomicRegionSequence'):
        ds[keyword].is_undefined_length = True
        for item in ds[keyword].value:
            item.is_undefined_length_sequence_item = True
    nested = ds.RadiopharmaceuticalInformationSequence[0]
    nested['RadionuclideCodeSequence'].is_undefined_length = True
    nested.RadionuclideCodeSequence[0].is_undefined_length_sequence_item = True
    save(ds, path('undefined-length.dcm'), ExplicitVRLittleEndian)

    ds = base_dataset()
    ds.save_as(path('no-preamble.dcm'), implicit_vr=True, little_endian=True, enforce_file_format=False)

    unknown_sequence(path('unknown-sequence.dcm'))

    ds = base_dataset()
    file_meta(ds, ExplicitVRLittleEndian)
    ds.compress(RLELossless, PIXELS.astype('<i2'), encoding_plugin='pydicom')
    ds.SOPInstanceUID = '1.2.826.0.1.3680043.8.498.1'      # (compress() makes a new one)
    ds.file_meta.MediaStorageSOPInstanceUID = ds.SOPInstanceUID
    ds.save_as(path('rle.dcm'), enforce_file_format=True)

    charsets = {
        'latin2.dcm': ('ISO_IR 101', 'Novák^Jiří', 'Příliš žluťoučký'),
        'cyrillic.dcm': ('ISO_IR 144', 'Иванов^Иван',
                         'ПЭТ исследование'),
        'greek.dcm': ('ISO_IR 126', 'Διονυσιος', 'αβγ'),
        'utf8.dcm': ('ISO_IR 192', 'Müller^Jörg=山田^太郎',
                     'Ärztliche Untersuchung – テスト'),
        'gb18030.dcm': ('GB18030', 'Wang^XiaoDong=王^小东', '第一行文字'),
        'japanese.dcm': (['', 'ISO 2022 IR 87'], 'Yamada^Tarou=山田^太郎=やまだ^たろう',
                         'Study'),
        'korean.dcm': (['', 'ISO 2022 IR 149'], 'Hong^Gildong=洪^吉洞=홍^길동', 'Study'),
    }
    for name, (charset, person, description) in charsets.items():
        ds = charset_dataset(charset, person, description)
        file_meta(ds, ExplicitVRLittleEndian)
        ds.save_as(path(name), implicit_vr=False, little_endian=True, enforce_file_format=True)

    data = open(path('explicit-le.dcm'), 'rb').read()
    with open(path('truncated.dcm'), 'wb') as f:
        f.write(data[:700])
    with open(path('not-dicom.bin'), 'wb') as f:
        f.write(bytes((i * 7) % 256 for i in range(400)))

    names = ['explicit-le.dcm', 'implicit-le.dcm', 'explicit-be.dcm', 'deflated.dcm', 'undefined-length.dcm',
             'no-preamble.dcm', 'unknown-sequence.dcm', 'rle.dcm'] + list(charsets) + ['truncated.dcm', 'not-dicom.bin']
    expected = {'generator': 'pydicom %s' % pydicom.__version__, 'files': {}}
    for name in names:
        if name in ('not-dicom.bin', 'truncated.dcm'):
            # (pydicom reads the elements in front of the cut of a truncated file)
            expected['files'][name] = {'readable': False}
        else:
            expected['files'][name] = expected_of(path(name))
    with open(path('expected.json'), 'w', encoding='utf-8', newline='\n') as f:
        json.dump(expected, f, indent=1, ensure_ascii=False, sort_keys=True)
        f.write('\n')
    print('wrote %d files and expected.json into %s' % (len(names), out))


if __name__ == '__main__':
    main()
