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

The elements as JSON ("json" of expected.json) and the sections "DICOM" of the
attributes of the series ("dicom_section", "frame_dicom_sections" of series.json)
are made by dicom_section.py of this directory, with pydicom.

Files of the data set and file reader (expected.json):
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

Series of images, one directory per series (series.json: the volumes numpy makes of
the files pydicom reads, and the frame times and attributes the series were made
with), for the tests of the series reader (testsuite/dicom/testDicomFile.cpp):
  series/pet-oblique/     PET, two frames of four slices with oblique axes, pixels that
                          are no squares, a scale factor per slice, a time zone; private
                          elements and elements that differ between the frames or the slices
  series/ct-tilted/       CT with a tilted gantry (sheared volume), implicit VR, unsigned
                          12 bit values in 16 bits with other bits set above them; private
                          elements, which have no value representation in implicit VR
  series/mr-temporal/     MR, three volumes of sagittal slices in explicit VR big endian,
                          ordered by their Temporal Position Identifier; binary values
  series/float-timed/     32 bit floating point values (Float Pixel Data), two volumes
                          ordered by their acquisition times
  series/intercepts/      slices with different Rescale Intercepts
  series/single-slice/    one image of unsigned 8 bit values
  series/two-series/      two series in one directory, signed 32 bit values
"""

import json
import os
import struct
import sys

import numpy as np
import pydicom

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dicom_section  # noqa: E402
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


# ---------------------------------------------------------------------------------------
# series of images

SERIES_ROWS, SERIES_COLUMNS = 5, 6
STUDY_UID = '1.2.826.0.1.3680043.8.498.100'


def series_values(seed, low, high):
    """Made up values of an image in the range low...high (the extremes are among them)."""
    n = SERIES_ROWS * SERIES_COLUMNS
    values = (np.arange(n, dtype=np.int64) * 7919 + seed * 104729) % (high - low + 1) + low
    values[seed % n] = low
    values[(seed * 7 + 3) % n] = high
    return values.reshape(SERIES_ROWS, SERIES_COLUMNS)


def ds_number(value):
    """A decimal string (DS) of at most 16 characters."""
    text = ('%.6f' % value).rstrip('0').rstrip('.')
    return '0' if text in ('', '-0') else text


def series_image(series, number, sop_class, modality, position, orientation, spacing, pixels,
                 bits_stored=None, description=None):
    """An image of a series: the elements all images have."""
    ds = Dataset()
    ds.SpecificCharacterSet = 'ISO_IR 100'
    ds.ImageType = ['ORIGINAL', 'PRIMARY']
    ds.SOPClassUID = sop_class
    ds.SOPInstanceUID = '%s.%d.%d' % (STUDY_UID, series, number)
    ds.StudyDate = '20260603'
    ds.SeriesDate = '20260603'
    ds.StudyTime = '170000'
    ds.SeriesTime = '170456.000000'
    ds.Modality = modality
    ds.Manufacturer = 'libmedio test'
    ds.SeriesDescription = description or 'Synthetic series %d' % series
    ds.ManufacturerModelName = 'Synthetic'
    ds.PatientName = 'Series^Test'
    ds.PatientID = 'TEST-0002'
    ds.PatientBirthDate = '19700101'
    ds.PatientSex = 'O'
    ds.PatientWeight = '72.5'
    ds.StudyInstanceUID = STUDY_UID
    ds.SeriesInstanceUID = '%s.%d' % (STUDY_UID, series)
    ds.SeriesNumber = str(series)
    ds.InstanceNumber = str(number)
    ds.PatientPosition = 'HFS'
    ds.ImagePositionPatient = [ds_number(x) for x in position]
    ds.ImageOrientationPatient = [ds_number(x) for x in orientation]
    ds.FrameOfReferenceUID = STUDY_UID + '.0'
    ds.SamplesPerPixel = 1
    ds.PhotometricInterpretation = 'MONOCHROME2'
    ds.Rows = SERIES_ROWS
    ds.Columns = SERIES_COLUMNS
    ds.PixelSpacing = [ds_number(x) for x in spacing]
    if pixels.dtype.kind == 'f':
        ds.BitsAllocated = 32
        ds.FloatPixelData = pixels.astype('<f4').tobytes()
    else:
        ds.BitsAllocated = pixels.dtype.itemsize * 8
        ds.BitsStored = bits_stored or ds.BitsAllocated
        ds.HighBit = ds.BitsStored - 1
        ds.PixelRepresentation = 1 if pixels.dtype.kind == 'i' else 0
        ds.PixelData = pixels.astype(pixels.dtype.newbyteorder('<')).tobytes()
    return ds


def save_series_image(ds, directory, name, transfer_syntax=ExplicitVRLittleEndian):
    os.makedirs(directory, exist_ok=True)
    file_meta(ds, transfer_syntax)
    if transfer_syntax == ExplicitVRBigEndian and 'PixelData' in ds:
        native = np.frombuffer(ds.PixelData, dtype='<i%d' % (ds.BitsAllocated // 8))
        ds.PixelData = native.astype(native.dtype.newbyteorder('>')).tobytes()
    ds.save_as(os.path.join(directory, name), implicit_vr=(transfer_syntax == ImplicitVRLittleEndian),
               little_endian=(transfer_syntax != ExplicitVRBigEndian), enforce_file_format=True)


def rotation(degrees_z, degrees_x):
    """Directions of the rows and columns of images turned around z and then x."""
    z, x = np.radians(degrees_z), np.radians(degrees_x)
    turn_z = np.array([[np.cos(z), -np.sin(z), 0], [np.sin(z), np.cos(z), 0], [0, 0, 1]])
    turn_x = np.array([[1, 0, 0], [0, np.cos(x), -np.sin(x)], [0, np.sin(x), np.cos(x)]])
    m = turn_x @ turn_z
    return m[:, 0], m[:, 1], m[:, 2]


def make_series(out):
    """Writes the series; returns what series.json tells about how they were made:
    the frame times (s) and attributes."""
    made = {}
    directory = lambda name: os.path.join(out, 'series', name)

    # PET: 2 frames x 4 slices with oblique axes. The files are not in the order of the slices.
    row, column, normal = rotation(30, 20)
    origin = np.array([-40.5, -30.25, 100.0])
    frames = [(5000, 10000), (25000, 30000)]       # Frame Reference Time, Actual Frame Duration (ms)
    slices = 4
    for frame, (reference, duration) in enumerate(frames):
        for k in range(slices):
            index = frame * slices + (slices - k)        # Image Index 1 is the last slice of the first frame
            pixels = series_values(index, -200, 32767).astype('<i2')
            ds = series_image(1, index, '1.2.840.10008.5.1.4.1.1.128', 'PT', origin + k * 3.0 * normal,
                              list(row) + list(column), (2.5, 1.25), pixels, description='Oblique PET')
            ds.AcquisitionDate = '20260603'
            ds.AcquisitionTime = '170456.250000'
            ds.TimezoneOffsetFromUTC = '+0200'
            ds.SliceThickness = '3'
            ds.RescaleIntercept = '0'
            ds.RescaleSlope = ds_number(0.5 + 0.25 * k + frame)
            ds.Units = 'BQML'
            ds.SeriesType = ['DYNAMIC', 'IMAGE']
            ds.NumberOfSlices = slices
            ds.NumberOfTimeSlices = len(frames)
            ds.ImageIndex = index
            ds.FrameReferenceTime = str(reference)
            ds.ActualFrameDuration = str(duration)
            ds.DecayCorrection = 'START'
            ds.DecayFactor = ds_number(1.0 + 0.001 * (frame + 1))
            item = Dataset()
            item.Radiopharmaceutical = 'FDG'
            item.RadiopharmaceuticalStartTime = '235000.000000'     # later than the series: the day before
            item.RadionuclideTotalDose = '250000000'
            item.RadionuclideHalfLife = '6586.2'
            item.RadiopharmaceuticalVolume = '2.5'                   # no attribute of libmedio
            ds.RadiopharmaceuticalInformationSequence = Sequence([item])

            # other elements. The same in all images: text beyond ASCII, no value, several
            # values, a sequence with a sequence, private elements
            ds.AccessionNumber = ''
            ds.PerformingPhysicianName = 'Müller^Jörg'
            ds.WindowCenter = ['1000', '250.5']
            ds.WindowWidth = '2000'
            ds.CollimatorType = 'NONE'
            ds.ImageComments = ' two lines\r\nwith a \\ backslash'
            code = Dataset()
            code.CodeValue = 'F-10450'
            code.CodingSchemeDesignator = '99SDM'
            code.CodeMeaning = 'recumbent'
            modifier = Dataset()
            modifier.CodeValue = 'F-10340'
            modifier.CodingSchemeDesignator = '99SDM'
            modifier.CodeMeaning = 'supine'
            code.PatientOrientationModifierCodeSequence = Sequence([modifier])
            ds.PatientOrientationCodeSequence = Sequence([code])
            block = ds.private_block(0x0009, 'LIBMEDIO TEST', create=True)
            block.add_new(0x01, 'LO', 'private text')
            block.add_new(0x02, 'DS', ['1.5', '-2.25'])
            block.add_new(0x03, 'OB', bytes(range(6)))
            block.add_new(0x04, 'SQ', Sequence([modifier]))
            # the same in the images of a frame: a value of 4096 bytes is the longest one
            ds.AcquisitionNumber = str(frame + 1)
            ds.DoseCalibrationFactor = ds_number(31923500 + 1000.5 * frame)
            ds.ScatterFractionFactor = ds_number(0.25 + 0.125 * frame) if frame == 1 or k != 2 else '0.5'
            block.add_new(0x10, 'LO', 'frame %d' % (frame + 1))
            block.add_new(0x11, 'OB', bytes((i * (frame + 3)) % 251 for i in range(4096)))
            block.add_new(0x12, 'OB', bytes((i * (frame + 5)) % 241 for i in range(4098)))
            # different in the images of a frame, or missing in some of them
            ds.ContentTime = '1704%02d' % (56 + index % 3)
            block.add_new(0x20, 'US', index)
            if k != 1:
                block.add_new(0x21, 'LO', 'not in every image')
            save_series_image(ds, directory('pet-oblique'), 'IM%04d.dcm' % ((index * 5) % 8 + 1))
    made['pet-oblique'] = {
        'frame_start_s': [0, 10], 'frame_duration_s': [10, 30],
        'attributes': {'AcquisitionDateTime': '2026-06-03T17:04:56.25+02:00',
                       'RadiopharmaceuticalStartDateTime': '2026-06-02T23:50:00+02:00',
                       'Radiopharmaceutical': 'FDG', 'RadionuclideTotalDose': 250000000, 'Units': 'BQML',
                       'PatientName': 'Series^Test', 'ManufacturerModelName': 'Synthetic'},
        'frame_attributes': [{'ActualFrameDuration': 10000, 'FrameReferenceTime': 5000, 'DecayFactor': 1.001},
                             {'ActualFrameDuration': 30000, 'FrameReferenceTime': 25000, 'DecayFactor': 1.002}]}

    # CT with a tilted gantry: the slices are tilted, the table moves along z. Unsigned 12 bit
    # values with other bits above them, which are no part of the values.
    tilt = np.radians(15)
    for k in range(5):
        values = series_values(20 + k, 0, 4095)
        garbage = (np.arange(values.size).reshape(values.shape) * (k + 3)) % 16
        ds = series_image(2, k + 1, '1.2.840.10008.5.1.4.1.1.2', 'CT', (-60.0, -45.5, -20.0 + 2.0 * k),
                          (1, 0, 0, 0, np.cos(tilt), -np.sin(tilt)), (0.75, 0.75),
                          (values | (garbage << 12)).astype('<u2'), bits_stored=12, description='Tilted CT')
        ds.SliceThickness = '2'
        ds.GantryDetectorTilt = '15'
        ds.RescaleIntercept = '-1024'
        ds.RescaleSlope = '1'
        ds.RescaleType = 'HU'
        ds.KVP = '120'
        ds.ReferringPhysicianName = ''
        ds.SmallestImagePixelValue = 0
        ds.LargestImagePixelValue = 4095
        block = ds.private_block(0x0019, 'LIBMEDIO TEST', create=True)
        block.add_new(0x01, 'LO', 'private text')
        block.add_new(0x02, 'US', [3, 65535])
        save_series_image(ds, directory('ct-tilted'), 'slice%d.dcm' % (5 - k), ImplicitVRLittleEndian)
    made['ct-tilted'] = {'frame_start_s': [0], 'frame_duration_s': [0], 'bits_stored': 12,
                         'attributes': {'PatientID': 'TEST-0002'}, 'frame_attributes': [{}]}

    # MR: 3 volumes x 3 sagittal slices, acquired at the same time as far as the images tell
    for volume in range(3):
        for k in range(3):
            number = volume * 3 + k + 1
            pixels = series_values(40 + number, 0, 3000).astype('<i2')
            ds = series_image(3, 10 - number, '1.2.840.10008.5.1.4.1.1.4', 'MR', (-12.0 + 4.0 * k, -50.0, 70.0),
                              (0, 1, 0, 0, 0, -1), (1.5, 2.0), pixels, description='Dynamic MR')
            ds.AcquisitionDate = '20260603'
            ds.AcquisitionTime = '171500'
            ds.SliceThickness = '4'
            ds.SpacingBetweenSlices = '4'
            ds.TemporalPositionIdentifier = str(volume + 1)
            ds.NumberOfTemporalPositions = '3'
            ds.RepetitionTime = '2500'
            ds.EchoTime = '30.5'
            ds.AcquisitionMatrix = [0, 6, 5, 0]                           # US
            ds.FrameIncrementPointer = [0x00200100]                       # AT
            ds.add_new(0x00189087, 'FD', 800.5)                           # Diffusion b-value
            ds.add_new(0x00720076, 'FL', [1.5, -2.25])                    # Selector FL Value
            ds.add_new(0x00720069, 'OW', struct.pack('>4H', 1, 2, 3, 0xFFFE))     # Selector OW Value
            block = ds.private_block(0x0029, 'LIBMEDIO TEST', create=True)
            block.add_new(0x01, 'OW', struct.pack('>3H', 256 + volume, 2, 3))
            block.add_new(0x02, 'FD', [0.1, volume + 0.5])
            block.add_new(0x03, 'OF', struct.pack('>2f', 1.5, -0.25))
            save_series_image(ds, directory('mr-temporal'), 'mr.%d.dcm' % number, ExplicitVRBigEndian)
    made['mr-temporal'] = {'frame_start_s': [0, 0, 0], 'frame_duration_s': [0, 0, 0],
                           'attributes': {'AcquisitionDateTime': '2026-06-03T17:15:00'},
                           'frame_attributes': [{}, {}, {}]}

    # floating point values, 2 volumes x 2 coronal slices acquired 12.5 s after each other
    for volume in range(2):
        for k in range(2):
            number = volume * 2 + k + 1
            pixels = (series_values(60 + number, -1000, 1000) * 0.125 + 0.03125).astype('<f4')
            ds = series_image(4, number, '1.2.840.10008.5.1.4.1.1.7', 'OT', (-30.0, 10.0 + 5.0 * k, 25.0),
                              (1, 0, 0, 0, 0, -1), (3.0, 3.0), pixels, description='Floating point values')
            ds.AcquisitionDateTime = '20260603171500.5' if volume == 0 else '20260603171513'
            ds.SliceThickness = '5'
            save_series_image(ds, directory('float-timed'), 'float%d.dcm' % number)
    made['float-timed'] = {'frame_start_s': [0, 12.5], 'frame_duration_s': [0, 0],
                           'attributes': {'AcquisitionDateTime': '2026-06-03T17:15:00.5'},
                           'frame_attributes': [{}, {}]}

    # slices with different intercepts: the volume has no common scaling of its stored values
    for k in range(3):
        pixels = series_values(80 + k, -500, 500).astype('<i2')
        ds = series_image(5, k + 1, '1.2.840.10008.5.1.4.1.1.2', 'CT', (-10.0, -10.0, 5.0 + 1.5 * k),
                          (1, 0, 0, 0, 1, 0), (1.0, 1.0), pixels, description='Different intercepts')
        ds.SliceThickness = '1.5'
        ds.RescaleIntercept = ds_number(-1000.0 + 250.5 * k)
        ds.RescaleSlope = ds_number(1.0 + 0.5 * k)
        save_series_image(ds, directory('intercepts'), 'IM%d.dcm' % (k + 1))
    made['intercepts'] = {'frame_start_s': [0], 'frame_duration_s': [0], 'physical': True,
                          'attributes': {}, 'frame_attributes': [{}]}

    # one image: the slice thickness is the size of its voxels along the normal
    pixels = series_values(90, 0, 255).astype('u1')
    ds = series_image(6, 1, '1.2.840.10008.5.1.4.1.1.7', 'OT', (-20.0, -15.0, 7.5), (1, 0, 0, 0, 1, 0),
                      (2.0, 2.0), pixels, description='Single slice')
    ds.SliceThickness = '3.27'
    save_series_image(ds, directory('single-slice'), 'image.dcm')
    made['single-slice'] = {'frame_start_s': [0], 'frame_duration_s': [0], 'slice_thickness_mm': 3.27,
                            'attributes': {}, 'frame_attributes': [{}]}

    # two series in one directory
    for series, modality in ((7, 'CT'), (8, 'MR')):
        for k in range(2):
            pixels = series_values(100 + series * 2 + k, -100000, 100000).astype('<i4')
            ds = series_image(series, k + 1, '1.2.840.10008.5.1.4.1.1.7', modality,
                              (-5.0, -5.0, 2.0 * k + series), (1, 0, 0, 0, 1, 0), (1.0, 1.0), pixels,
                              description='Series %d of two' % (series - 6))
            ds.SliceThickness = '2'
            ds.RescaleIntercept = '0'
            ds.RescaleSlope = '0.001'
            save_series_image(ds, directory('two-series'), '%s%d.dcm' % (modality.lower(), k + 1))
    made['two-series'] = {'frame_start_s': [0], 'frame_duration_s': [0],
                          'attributes': {}, 'frame_attributes': [{}]}

    return made


def series_expected(directory, made):
    """The series of a directory as numpy makes their volumes of the files pydicom reads:
    slices ordered along the normal of the images, the volumes of a series in the order
    of the files given by the image index of PET, the temporal position or the time."""
    by_series = {}
    for name in sorted(os.listdir(directory)):
        ds = pydicom.dcmread(os.path.join(directory, name))
        by_series.setdefault(str(ds.SeriesInstanceUID), []).append((name, ds))

    result = []
    for uid in sorted(by_series):
        images = by_series[uid]
        first = images[0][1]
        orientation = np.array([float(x) for x in first.ImageOrientationPatient])
        row, column = orientation[:3], orientation[3:]
        normal = np.cross(row, column)
        spacing = [float(x) for x in first.PixelSpacing]

        def location(image):
            return float(np.dot([float(x) for x in image[1].ImagePositionPatient], normal))

        def time_key(image):
            ds = image[1]
            if 'ImageIndex' in ds:
                return (int(ds.ImageIndex) - 1) // int(ds.NumberOfSlices)
            if 'TemporalPositionIdentifier' in ds:
                return int(ds.TemporalPositionIdentifier)
            return float(str(ds.get('AcquisitionDateTime', '0')))

        keys = sorted(set(time_key(image) for image in images))
        volumes = []
        for key in keys:
            members = sorted((image for image in images if time_key(image) == key), key=location)
            positions = [np.array([float(x) for x in ds.ImagePositionPatient]) for _, ds in members]
            if len(members) > 1:
                step = (positions[-1] - positions[0]) / (len(members) - 1)
            else:
                step = normal * made['slice_thickness_mm']
            affine = np.column_stack([row * spacing[1], column * spacing[0], step, positions[0]])

            stored, physical, slopes, intercepts = [], [], [], []
            for _, ds in members:
                if 'FloatPixelData' in ds:
                    values = np.frombuffer(ds.FloatPixelData, dtype='<f4').astype(np.float64)
                else:
                    values = ds.pixel_array.astype(np.int64).flatten()
                    if 'bits_stored' in made:
                        values = values & ((1 << made['bits_stored']) - 1)
                slope = float(ds.get('RescaleSlope', 1))
                intercept = float(ds.get('RescaleIntercept', 0))
                slopes.append(slope)
                intercepts.append(intercept)
                stored += [float(v) for v in values]
                physical += [float(v) * slope + intercept for v in values]
            volume = {'files': [name for name, _ in members],
                      'affine': [[float(x) for x in line] for line in affine],
                      'values': physical}
            if made.get('physical'):
                # (no common intercept: the volume holds the physical values)
                volume.update({'scale_factors': [1.0] * len(members), 'intercept': 0.0, 'stored': physical})
            else:
                volume.update({'scale_factors': slopes, 'intercept': intercepts[0], 'stored': stored})
            volumes.append(volume)

        if 'FloatPixelData' in first or made.get('physical'):
            data_type = 'float32'
        else:
            data_type = ('int' if first.PixelRepresentation else 'uint') + str(first.BitsAllocated)
        main_section, frame_sections = dicom_section.sections(
            [[os.path.join(directory, name) for name in volume['files']] for volume in volumes])
        result.append({
            'dicom_section': main_section, 'frame_dicom_sections': frame_sections,
            'series_instance_uid': uid, 'modality': str(first.Modality), 'sop_class_uid': str(first.SOPClassUID),
            'description': str(first.SeriesDescription), 'number': int(first.SeriesNumber), 'images': len(images),
            'columns': int(first.Columns), 'rows': int(first.Rows), 'slices': len(images) // len(keys),
            'data_type': data_type, 'volumes': volumes,
            'frame_start_s': made['frame_start_s'], 'frame_duration_s': made['frame_duration_s'],
            'attributes': made['attributes'], 'frame_attributes': made['frame_attributes']})
    return result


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
        'json': dicom_section.dataset_json(pydicom.dcmread(path, force=True, stop_before_pixels=True)),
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

    made = make_series(out)
    series = {'generator': 'pydicom %s, numpy' % pydicom.__version__, 'directories': {}}
    for name in sorted(made):
        series['directories'][name] = series_expected(os.path.join(out, 'series', name), made[name])
    with open(path('series.json'), 'w', encoding='utf-8', newline='\n') as f:
        json.dump(series, f, indent=1, ensure_ascii=False, sort_keys=True)
        f.write('\n')

    print('wrote %d files, expected.json, %d series and series.json into %s'
          % (len(names), sum(len(x) for x in series['directories'].values()), out))


if __name__ == '__main__':
    main()
