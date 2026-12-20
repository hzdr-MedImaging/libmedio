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

Needs pydicom and numpy, and pylibjpeg with pylibjpeg-libjpeg, with which pydicom
decodes the JPEG images made here (the versions the CI installs, see
.github/workflows/ci.yml). The files hold no patient data: all values are made
up. Regenerated with the same versions, expected.json and series.json are
identical; the bytes of the deflated files (deflated.dcm, also the one of
series/enhanced-mr-echoes) depend on the zlib library.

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
  jpeg2000.dcm          the data set of rle.dcm with the transfer syntax JPEG 2000 Image
                        Compression (Lossless Only), whose pixel data is not decoded (its
                        fragment is no JPEG 2000 image); not in expected.json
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

Multi-frame images, whose frames are the slices of the volumes:
  series/enhanced-pet/    Enhanced PET, one file with two frames of three slices with oblique
                          axes: the position, scale factor, times and correction factors of
                          every frame in its functional groups; the unit of the values in a
                          real world value mapping, the corrections in the elements of the
                          Enhanced PET image (Decay Corrected, ..., Decay Correction DateTime)
  series/enhanced-mr/     Enhanced MR, a volume of four slices in two files (implicit VR),
                          unsigned 12 bit values, shared scaling with an intercept
  series/legacy-pet/      Legacy Converted Enhanced PET in explicit VR big endian: the
                          elements of the converted images (frame times, Image Index) in the
                          unassigned converted attributes
  series/nm-tomo/         NM, reconstructed tomographic slices (RECON TOMO) stacked against
                          the normal of the first slice (negative Spacing Between Slices)
  series/nm-gated/        NM, RECON GATED TOMO: two time slots of three slices
  series/enhanced-mr-echoes/
                          Enhanced MR in deflated explicit VR little endian, two echoes of two
                          slices that only their Dimension Index Values tell apart; the frames
                          are not stored in this order
  series/enhanced-mr-cine/
                          Enhanced MR, two cardiac phases of two slices: the acquisition in
                          the functional groups of an Enhanced MR image (MR Timing and Related
                          Parameters, MR FOV/Geometry, MR Echo, MR Modifier, MR Imaging
                          Modifier, the coils, MR Averages, MR Image Frame Type, Cardiac
                          Synchronization) and in the elements of its MR Pulse Sequence
                          Module, which single MR images tell with other elements
  series/enhanced-ct/     Enhanced CT, three slices of unsigned 12 bit values in Hounsfield
                          units: the acquisition in the functional groups of an Enhanced CT
                          image (CT Acquisition Type and Details, CT Table Dynamics, CT
                          Position, CT Geometry, CT Reconstruction, CT Exposure, CT X-Ray
                          Details, CT Image Frame Type)
  series/rt-dose/         RT Dose, unsigned 32 bit values with Dose Grid Scaling, the planes
                          at the offsets of the Grid Frame Offset Vector
  series/rt-dose-z/       RT Dose whose Grid Frame Offset Vector holds the z coordinates of
                          the planes, which lie against their normal

Compressed pixel data (encapsulated: the frames in fragments):
  series/rle/             PET in RLE Lossless: three slices of signed 16 bit values with a
                          scale factor each, a fragment per file
  series/rle-frames/      RT Dose in RLE Lossless: three frames of unsigned 16 bit values in a
                          file, with a Basic Offset Table
  series/jpeg-lossless/   MR in JPEG Lossless, first-order prediction (Process 14, Selection
                          Value 1): three slices of unsigned 12 bit values in 16 bits
  series/jpeg-lossless-frames/
                          Enhanced MR in JPEG Lossless (Process 14): seven frames of signed 16
                          bit values in three files, coded with the predictors 1 to 7 and two
                          Huffman codes. The frames are found with the Basic Offset Table
                          (a.dcm: two fragments per frame), the Extended Offset Table (b.dcm)
                          and the end of the JPEG images (c.dcm: two fragments per frame,
                          restart intervals)
  series/jpeg-lossless-8bit/
                          one image of unsigned 8 bit values in JPEG Lossless

Values in other units, gated series and a medium:
  series/pet-philips/     PET with its values in counts (Units CNTS) and the private elements
                          of Philips with the factors to Bq/ml and to the SUV
  series/pet-philips-suv/ the same in implicit VR little endian, where the private elements
                          have no value representation, with the factor to the SUV only
  series/pet-gated/       PET, a gated series (Series Type GATED): three time slots of three
                          slices with their Trigger Time; the files are not in this order
  series/mr-cine/         MR, three phases of two slices that only their Trigger Time tells
                          apart
  series/media/           a medium: the file set pydicom writes of a PET and an MR series,
                          with its DICOMDIR. The record of a third series is not in use, its
                          file is not there.
  series/pet-bed-motion/  PET, a whole body scan with continuous bed motion: one volume of
                          eight slices with their own Acquisition Time, Actual Frame
                          Duration, Frame Reference Time, Decay Factor and Scatter Fraction
                          Factor

Multi-frame images that are no volumes:
  series/no-volumes/      multi-frame images of four series that cannot be read as volumes
                          (not in series.json): planar NM images (nm-planar.dcm), an Enhanced
                          MR image without the functional groups of one of its frames
                          (groups-missing.dcm), a multi-frame secondary capture
                          (secondary-capture.dcm) and RT Dose with oblique planes whose
                          offsets are z coordinates (rt-dose-oblique.dcm)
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
from pydicom.fileset import FileSet
from pydicom.sequence import Sequence
from pydicom.uid import (DeflatedExplicitVRLittleEndian, ExplicitVRBigEndian, ExplicitVRLittleEndian,
                         ImplicitVRLittleEndian, JPEG2000Lossless, JPEGLossless, JPEGLosslessSV1, RLELossless)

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


def series_dataset(series, number, sop_class, modality, description=None, image_type=('ORIGINAL', 'PRIMARY')):
    """The elements all images and multi-frame images of the series have."""
    ds = Dataset()
    ds.SpecificCharacterSet = 'ISO_IR 100'
    ds.ImageType = list(image_type)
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
    ds.FrameOfReferenceUID = STUDY_UID + '.0'
    return ds


def set_pixels(ds, pixels, bits_stored=None):
    """The pixels of an image (rows x columns) or of the frames of a multi-frame image
    (frames x rows x columns) and the elements that describe them."""
    ds.SamplesPerPixel = 1
    ds.PhotometricInterpretation = 'MONOCHROME2'
    if pixels.ndim == 3:
        ds.NumberOfFrames = str(pixels.shape[0])
    ds.Rows = pixels.shape[-2]
    ds.Columns = pixels.shape[-1]
    if pixels.dtype.kind == 'f':
        ds.BitsAllocated = 32
        ds.FloatPixelData = pixels.astype('<f4').tobytes()
    else:
        ds.BitsAllocated = pixels.dtype.itemsize * 8
        ds.BitsStored = bits_stored or ds.BitsAllocated
        ds.HighBit = ds.BitsStored - 1
        ds.PixelRepresentation = 1 if pixels.dtype.kind == 'i' else 0
        ds.PixelData = pixels.astype(pixels.dtype.newbyteorder('<')).tobytes()


def series_image(series, number, sop_class, modality, position, orientation, spacing, pixels,
                 bits_stored=None, description=None):
    """An image of a series: the elements all images have."""
    ds = series_dataset(series, number, sop_class, modality, description)
    ds.ImagePositionPatient = [ds_number(x) for x in position]
    ds.ImageOrientationPatient = [ds_number(x) for x in orientation]
    ds.PixelSpacing = [ds_number(x) for x in spacing]
    set_pixels(ds, pixels, bits_stored)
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
        'attributes': {'AcquisitionDateTime': '2026-06-03T17:04:56.25+02:00', 'TimezoneOffsetFromUTC': '+0200',
                       'RadiopharmaceuticalStartDateTime': '2026-06-02T23:50:00+02:00',
                       'Radiopharmaceutical': 'FDG', 'RadionuclideTotalDose': 250000000, 'Units': 'BQML',
                       'PatientName': 'Series^Test', 'ManufacturerModelName': 'Synthetic'},
        'frame_attributes': [{'ActualFrameDuration': 10000, 'FrameReferenceTime': 5000, 'DecayFactor': 1.001},
                             {'ActualFrameDuration': 30000, 'FrameReferenceTime': 25000, 'DecayFactor': 1.002,
                              'ScatterFractionFactor': 0.375}],
        # (the slices of the first frame differ in it)
        'no_frame_attributes': [['ScatterFractionFactor'], []]}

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

    make_multiframe_series(out, made)
    make_compressed_series(out, made)
    make_scaled_and_gated_series(out, made)
    make_media(out, made)
    make_bed_motion_series(out, made)
    return made


# ---------------------------------------------------------------------------------------
# multi-frame images: the frames of an image are slices of the volumes

def one_item(**elements):
    """A sequence with one item that has these elements."""
    item = Dataset()
    for keyword, value in elements.items():
        setattr(item, keyword, value)
    return Sequence([item])


def date_time(seconds):
    """DT of the time these seconds after 2026-06-03 17:04:56.25."""
    total = 17 * 3600 + 4 * 60 + 56.25 + seconds
    return '20260603%02d%02d%s' % (total // 3600, total % 3600 // 60, ('%05.2f' % (total % 60)).rstrip('0').rstrip('.'))


def make_multiframe_series(out, made):
    directory = lambda name: os.path.join(out, 'series', name)

    # Enhanced PET: 2 frames x 3 slices with oblique axes in one file. The frames are not
    # stored in the order of the volumes; position, scaling and times of every frame are in
    # its functional groups, what all frames share in the shared ones.
    row, column, normal = rotation(-25, 10)
    origin = np.array([12.5, -80.0, -35.75])
    times = [(0.0, 10.0), (10.0, 30.0)]              # start and duration of the frames (s)
    order = [(t, k) for k in (2, 0, 1) for t in (1, 0)]
    pixels = np.stack([series_values(200 + t * 3 + k, -100, 30000) for t, k in order]).astype('<i2')
    ds = series_dataset(9, 1, '1.2.840.10008.5.1.4.1.1.130', 'PT', 'Enhanced PET', ('ORIGINAL', 'PRIMARY', 'VOLUME', 'NONE'))
    ds.AcquisitionDateTime = date_time(0)
    ds.ContentQualification = 'RESEARCH'
    # the corrections, as an Enhanced PET image tells them: of a series of single images they
    # are the terms of Corrected Image, and Decay Correction START (the values are corrected
    # to the start of the acquisition)
    ds.DecayCorrected = 'YES'
    ds.AttenuationCorrected = 'YES'
    ds.ScatterCorrected = 'YES'
    ds.DeadTimeCorrected = 'YES'
    ds.GantryMotionCorrected = 'NO'
    ds.PatientMotionCorrected = 'NO'
    ds.CountLossNormalizationCorrected = 'YES'
    ds.RandomsCorrected = 'YES'
    ds.NonUniformRadialSamplingCorrected = 'NO'
    ds.SensitivityCalibrated = 'YES'
    ds.DetectorNormalizationCorrection = 'YES'
    ds.DecayCorrectionDateTime = date_time(0)
    ds.RadiopharmaceuticalInformationSequence = one_item(
        Radiopharmaceutical='FDG', RadiopharmaceuticalStartDateTime='20260603162000', RadionuclideTotalDose='250000000',
        RadionuclideHalfLife='6586.2')
    ds.DimensionOrganizationSequence = one_item(DimensionOrganizationUID=STUDY_UID + '.9.100')
    ds.DimensionIndexSequence = Sequence([
        one_item(DimensionOrganizationUID=STUDY_UID + '.9.100', DimensionIndexPointer=0x00209128,
                 FunctionalGroupPointer=0x00209111)[0],
        one_item(DimensionOrganizationUID=STUDY_UID + '.9.100', DimensionIndexPointer=0x00209057,
                 FunctionalGroupPointer=0x00209111)[0]])
    set_pixels(ds, pixels)
    shared = Dataset()
    shared.PlaneOrientationSequence = one_item(ImageOrientationPatient=[ds_number(x) for x in list(row) + list(column)])
    shared.PixelMeasuresSequence = one_item(PixelSpacing=['2.25', '1.5'], SliceThickness='3.5')
    shared.PETFrameTypeSequence = one_item(FrameType=['ORIGINAL', 'PRIMARY', 'VOLUME', 'NONE'])
    ds.SharedFunctionalGroupsSequence = Sequence([shared])
    frames = []
    for n, (t, k) in enumerate(order):
        start, duration = times[t]
        slope = 0.25 * (k + 1) + t
        frame = Dataset()
        frame.PlanePositionSequence = one_item(ImagePositionPatient=[ds_number(x) for x in origin + k * 3.5 * normal])
        frame.FrameContentSequence = one_item(
            FrameAcquisitionDateTime=date_time(start), FrameReferenceDateTime=date_time(start + duration / 2),
            FrameAcquisitionDuration=duration * 1000.0, FrameAcquisitionNumber=t + 1, StackID='1',
            InStackPositionNumber=k + 1, TemporalPositionIndex=t + 1, DimensionIndexValues=[t + 1, k + 1])
        frame.PixelValueTransformationSequence = one_item(RescaleIntercept='0', RescaleSlope=ds_number(slope),
                                                          RescaleType='US')
        frame.PETFrameCorrectionFactorsSequence = one_item(
            PrimaryPromptsCountsAccumulated=str(100000 + 1000 * n), SliceSensitivityFactor='1',
            DecayFactor=ds_number(1.01 + 0.02 * t), ScatterFractionFactor='0.3', DeadTimeFactor=ds_number(1.05 + 0.01 * t))
        # the unit of the values: becquerels per millilitre
        mapping = one_item(RealWorldValueIntercept=0.0, RealWorldValueSlope=slope, LUTExplanation='activity concentration',
                           LUTLabel='BQML')
        mapping[0].add_new(0x00409216, 'SS', -32768)          # Real World Value First Value Mapped
        mapping[0].add_new(0x00409211, 'SS', 32767)           # Real World Value Last Value Mapped
        mapping[0].MeasurementUnitsCodeSequence = one_item(CodeValue='Bq/ml', CodingSchemeDesignator='UCUM',
                                                           CodeMeaning='Becquerels/milliliter')
        frame.RealWorldValueMappingSequence = mapping
        frames.append(frame)
    ds.PerFrameFunctionalGroupsSequence = Sequence(frames)
    save_series_image(ds, directory('enhanced-pet'), 'enhanced-pet.dcm')
    made['enhanced-pet'] = {
        'frame_start_s': [0, 10], 'frame_duration_s': [10, 30],
        'attributes': {'AcquisitionDateTime': '2026-06-03T17:04:56.25', 'Units': 'BQML', 'Radiopharmaceutical': 'FDG',
                       'RadiopharmaceuticalStartDateTime': '2026-06-03T16:20:00', 'RadionuclideHalfLife': 6586.2,
                       'PatientName': 'Series^Test', 'DecayCorrection': 'START',
                       'DecayCorrectionDateTime': '2026-06-03T17:04:56.25',
                       'CorrectedImage': ['DECY', 'ATTN', 'SCAT', 'DTIM', 'CLN', 'RAN', 'DCAL', 'NORM']},
        'frame_attributes': [{'ActualFrameDuration': 10000, 'DecayFactor': 1.01, 'DeadTimeFactor': 1.05,
                              'ScatterFractionFactor': 0.3},
                             {'ActualFrameDuration': 30000, 'DecayFactor': 1.03, 'DeadTimeFactor': 1.06,
                              'ScatterFractionFactor': 0.3}]}

    # Enhanced MR: a volume of 4 coronal slices in two files of two frames, implicit VR.
    # Unsigned 12 bit values; the values have a real world value mapping, but no pixel value
    # transformation.
    for number, slices in ((1, (3, 0)), (2, (1, 2))):
        pixels = np.stack([series_values(220 + k, 0, 4095) for k in slices]).astype('<u2')
        ds = series_dataset(10, number, '1.2.840.10008.5.1.4.1.1.4.1', 'MR', 'Enhanced MR',
                            ('ORIGINAL', 'PRIMARY', 'T1 MAP', 'NONE'))
        ds.AcquisitionDateTime = '20260603171500'
        ds.PulseSequenceName = 'synthetic'
        set_pixels(ds, pixels, bits_stored=12)
        shared = Dataset()
        shared.PlaneOrientationSequence = one_item(ImageOrientationPatient=['1', '0', '0', '0', '0', '-1'])
        shared.PixelMeasuresSequence = one_item(PixelSpacing=['1.75', '1.25'], SliceThickness='2', SpacingBetweenSlices='2.5')
        shared.MRTimingAndRelatedParametersSequence = one_item(RepetitionTime=2500.0, FlipAngle=12.0)
        mapping = one_item(RealWorldValueIntercept=10.0, RealWorldValueSlope=2.0, LUTExplanation='T1', LUTLabel='T1')
        mapping[0].add_new(0x00409216, 'US', 0)
        mapping[0].add_new(0x00409211, 'US', 4095)
        mapping[0].MeasurementUnitsCodeSequence = one_item(CodeValue='ms', CodingSchemeDesignator='UCUM',
                                                           CodeMeaning='millisecond')
        shared.RealWorldValueMappingSequence = mapping
        ds.SharedFunctionalGroupsSequence = Sequence([shared])
        frames = []
        for k in slices:
            frame = Dataset()
            frame.PlanePositionSequence = one_item(ImagePositionPatient=['-25', ds_number(10.0 + 2.5 * k), '40'])
            frame.FrameContentSequence = one_item(FrameAcquisitionDateTime='20260603171500', StackID='1',
                                                  InStackPositionNumber=k + 1, DimensionIndexValues=[1, k + 1])
            frame.MREchoSequence = one_item(EffectiveEchoTime=4.5 + k)
            frames.append(frame)
        ds.PerFrameFunctionalGroupsSequence = Sequence(frames)
        save_series_image(ds, directory('enhanced-mr'), 'mr%d.dcm' % number, ImplicitVRLittleEndian)
    made['enhanced-mr'] = {'frame_start_s': [0], 'frame_duration_s': [0],
                           'attributes': {'AcquisitionDateTime': '2026-06-03T17:15:00'}, 'frame_attributes': [{}]}

    # Legacy Converted Enhanced PET in explicit VR big endian: 2 frames x 2 slices. The
    # elements of the converted images that have no functional group of their own are in
    # the unassigned converted attributes: the frame times, Image Index, the unit.
    frame_times = [(5000, 10000), (25000, 30000)]    # Frame Reference Time, Actual Frame Duration (ms)
    order = [(0, 1), (0, 0), (1, 1), (1, 0)]
    pixels = np.stack([series_values(240 + t * 2 + k, 0, 20000) for t, k in order]).astype('<i2')
    ds = series_dataset(11, 1, '1.2.840.10008.5.1.4.1.1.128.1', 'PT', 'Legacy converted PET',
                        ('ORIGINAL', 'PRIMARY', 'VOLUME', 'NONE'))
    set_pixels(ds, pixels)
    shared = Dataset()
    shared.PlaneOrientationSequence = one_item(ImageOrientationPatient=['1', '0', '0', '0', '1', '0'])
    shared.PixelMeasuresSequence = one_item(PixelSpacing=['2', '2'], SliceThickness='3')
    shared.UnassignedSharedConvertedAttributesSequence = one_item(
        AcquisitionDate='20260603', AcquisitionTime='170456.25', Units='BQML', DecayCorrection='START',
        SeriesType=['DYNAMIC', 'IMAGE'], NumberOfSlices=2, NumberOfTimeSlices=2,
        RadiopharmaceuticalInformationSequence=one_item(Radiopharmaceutical='FDG', RadionuclideHalfLife='6586.2'))
    ds.SharedFunctionalGroupsSequence = Sequence([shared])
    frames = []
    for t, k in order:
        frame = Dataset()
        frame.PlanePositionSequence = one_item(ImagePositionPatient=['-30', '-20', ds_number(-10.0 + 3.0 * k)])
        frame.FrameContentSequence = one_item(StackID='1', InStackPositionNumber=k + 1, DimensionIndexValues=[t + 1, k + 1])
        frame.PixelValueTransformationSequence = one_item(RescaleIntercept='0', RescaleSlope=ds_number(1.5 + t + 0.5 * k),
                                                          RescaleType='US')
        frame.UnassignedPerFrameConvertedAttributesSequence = one_item(
            FrameReferenceTime=str(frame_times[t][0]), ActualFrameDuration=str(frame_times[t][1]),
            ImageIndex=t * 2 + k + 1, DecayFactor=ds_number(1.001 + 0.001 * t))
        frames.append(frame)
    ds.PerFrameFunctionalGroupsSequence = Sequence(frames)
    save_series_image(ds, directory('legacy-pet'), 'legacy.dcm', ExplicitVRBigEndian)
    made['legacy-pet'] = {
        'frame_start_s': [0, 10], 'frame_duration_s': [10, 30],
        'attributes': {'AcquisitionDateTime': '2026-06-03T17:04:56.25', 'Units': 'BQML', 'DecayCorrection': 'START',
                       'Radiopharmaceutical': 'FDG'},
        'frame_attributes': [{'ActualFrameDuration': 10000, 'FrameReferenceTime': 5000, 'DecayFactor': 1.001},
                             {'ActualFrameDuration': 30000, 'FrameReferenceTime': 25000, 'DecayFactor': 1.002}]}

    # NM: 4 reconstructed slices. The position and orientation of the first frame are those
    # of the detector, the other slices follow at the Spacing Between Slices along the
    # normal of the first one, here against it (negative spacing).
    pixels = np.stack([series_values(260 + k, 0, 65535) for k in range(4)]).astype('<u2')
    ds = series_dataset(12, 1, '1.2.840.10008.5.1.4.1.1.20', 'NM', 'NM tomography',
                        ('ORIGINAL', 'PRIMARY', 'RECON TOMO', 'EMISSION'))
    ds.AcquisitionDate = '20260603'
    ds.AcquisitionTime = '171000'
    ds.SliceThickness = '4.8'
    ds.SpacingBetweenSlices = '-4.8'
    ds.ActualFrameDuration = '20000'
    ds.PixelSpacing = ['4.8', '4.8']
    ds.FrameIncrementPointer = [0x00540080]
    ds.NumberOfDetectors = 1
    ds.DetectorInformationSequence = one_item(ImagePositionPatient=['-12', '-9.6', '55.5'],
                                              ImageOrientationPatient=['1', '0', '0', '0', '1', '0'])
    ds.SliceVector = [1, 2, 3, 4]
    ds.NumberOfSlices = 4
    set_pixels(ds, pixels)
    save_series_image(ds, directory('nm-tomo'), 'nm.dcm')
    made['nm-tomo'] = {'frame_start_s': [0], 'frame_duration_s': [20],
                       'attributes': {'AcquisitionDateTime': '2026-06-03T17:10:00'},
                       'frame_attributes': [{'ActualFrameDuration': 20000}]}

    # NM, gated: 2 time slots x 3 coronal slices; the frames of a slice follow in the order
    # of the time slots
    pixels = np.stack([series_values(270 + n, 0, 1000) for n in range(6)]).astype('<u2')
    ds = series_dataset(13, 1, '1.2.840.10008.5.1.4.1.1.20', 'NM', 'Gated NM tomography',
                        ('ORIGINAL', 'PRIMARY', 'RECON GATED TOMO', 'EMISSION'))
    ds.SliceThickness = '3'
    ds.SpacingBetweenSlices = '3'
    ds.PixelSpacing = ['3', '3']
    ds.FrameIncrementPointer = [0x00540060, 0x00540070, 0x00540080]
    ds.NumberOfDetectors = 1
    ds.DetectorInformationSequence = one_item(ImagePositionPatient=['-7.5', '20', '9'],
                                              ImageOrientationPatient=['1', '0', '0', '0', '0', '-1'])
    ds.RRIntervalVector = [1] * 6
    ds.NumberOfRRIntervals = 1
    ds.TimeSlotVector = [1, 1, 1, 2, 2, 2]
    ds.NumberOfTimeSlots = 2
    ds.SliceVector = [3, 2, 1, 3, 2, 1]
    ds.NumberOfSlices = 3
    set_pixels(ds, pixels)
    save_series_image(ds, directory('nm-gated'), 'gated.dcm')
    made['nm-gated'] = {'frame_start_s': [0, 0], 'frame_duration_s': [0, 0], 'attributes': {}, 'frame_attributes': [{}, {}]}

    # RT Dose: 3 planes of unsigned 32 bit values at the offsets of the Grid Frame Offset
    # Vector along the normal, the dose is the value times Dose Grid Scaling
    pixels = np.stack([series_values(280 + k, 0, 700000) for k in range(3)]).astype('<u4')
    ds = series_dataset(14, 1, '1.2.840.10008.5.1.4.1.1.481.2', 'RTDOSE', 'Dose')
    ds.ImagePositionPatient = ['-15', '-12.5', '-4']
    ds.ImageOrientationPatient = ['1', '0', '0', '0', '1', '0']
    ds.PixelSpacing = ['2.5', '2.5']
    ds.SliceThickness = ''
    ds.FrameIncrementPointer = [0x3004000C]
    ds.DoseUnits = 'GY'
    ds.DoseType = 'PHYSICAL'
    ds.DoseSummationType = 'PLAN'
    ds.GridFrameOffsetVector = ['0', '2.5', '5']
    ds.DoseGridScaling = '0.0001'
    set_pixels(ds, pixels)
    save_series_image(ds, directory('rt-dose'), 'dose.dcm')
    made['rt-dose'] = {'frame_start_s': [0], 'frame_duration_s': [0], 'attributes': {}, 'frame_attributes': [{}]}

    # RT Dose whose offsets are the z coordinates of its planes (the first one is not 0): the
    # planes follow each other towards smaller z, which is along their normal here
    pixels = np.stack([series_values(300 + k, 0, 50000) for k in range(3)]).astype('<u2')
    ds = series_dataset(17, 1, '1.2.840.10008.5.1.4.1.1.481.2', 'RTDOSE', 'Dose at z coordinates')
    ds.ImagePositionPatient = ['-15', '12.5', '-4']
    ds.ImageOrientationPatient = ['1', '0', '0', '0', '-1', '0']
    ds.PixelSpacing = ['2.5', '2.5']
    ds.SliceThickness = ''
    ds.FrameIncrementPointer = [0x3004000C]
    ds.DoseUnits = 'GY'
    ds.DoseType = 'PHYSICAL'
    ds.DoseSummationType = 'PLAN'
    ds.GridFrameOffsetVector = ['-4', '-6.5', '-9']
    ds.DoseGridScaling = '0.002'
    set_pixels(ds, pixels)
    save_series_image(ds, directory('rt-dose-z'), 'dose.dcm')
    made['rt-dose-z'] = {'frame_start_s': [0], 'frame_duration_s': [0], 'attributes': {}, 'frame_attributes': [{}]}

    # Enhanced MR: two echoes x two slices in a deflated data set. The frames have no times;
    # the echoes are told apart by the Dimension Index Values (echo, position in the stack)
    # only, and the frames of a slice are not stored in the order of the echoes.
    order = [(1, 0), (0, 0), (0, 1), (1, 1)]             # (echo, slice) of the frames
    pixels = np.stack([series_values(310 + e * 2 + k, 0, 4000) for e, k in order]).astype('<u2')
    ds = series_dataset(16, 1, '1.2.840.10008.5.1.4.1.1.4.1', 'MR', 'Enhanced MR, two echoes',
                        ('ORIGINAL', 'PRIMARY', 'M', 'NONE'))
    ds.AcquisitionDateTime = '20260603172000'
    ds.DimensionOrganizationSequence = one_item(DimensionOrganizationUID=STUDY_UID + '.16.100')
    ds.DimensionIndexSequence = Sequence([
        one_item(DimensionOrganizationUID=STUDY_UID + '.16.100', DimensionIndexPointer=0x00189082,
                 FunctionalGroupPointer=0x00189114)[0],          # Effective Echo Time of the MR Echo Sequence
        one_item(DimensionOrganizationUID=STUDY_UID + '.16.100', DimensionIndexPointer=0x00209057,
                 FunctionalGroupPointer=0x00209111)[0]])         # In-Stack Position Number of the Frame Content
    set_pixels(ds, pixels)
    shared = Dataset()
    shared.PlaneOrientationSequence = one_item(ImageOrientationPatient=['1', '0', '0', '0', '1', '0'])
    shared.PixelMeasuresSequence = one_item(PixelSpacing=['1.5', '1.5'], SliceThickness='4')
    ds.SharedFunctionalGroupsSequence = Sequence([shared])
    frames = []
    for e, k in order:
        frame = Dataset()
        frame.PlanePositionSequence = one_item(ImagePositionPatient=['-10', '-10', ds_number(5.0 + 4.0 * k)])
        frame.FrameContentSequence = one_item(StackID='1', InStackPositionNumber=k + 1, DimensionIndexValues=[e + 1, k + 1])
        frame.MREchoSequence = one_item(EffectiveEchoTime=10.0 + 20.0 * e)
        frames.append(frame)
    ds.PerFrameFunctionalGroupsSequence = Sequence(frames)
    save_series_image(ds, directory('enhanced-mr-echoes'), 'deflated.dcm', DeflatedExplicitVRLittleEndian)
    made['enhanced-mr-echoes'] = {'frame_start_s': [0, 0], 'frame_duration_s': [0, 0],
                                  'attributes': {'AcquisitionDateTime': '2026-06-03T17:20:00'}, 'frame_attributes': [{}, {}]}

    # Enhanced MR with what an Enhanced MR image tells about its acquisition: two cardiac
    # phases x two slices, told apart by the trigger delay of the Cardiac Synchronization
    # group (the first dimension). The values are those of a segmented, spoiled gradient
    # echo sequence with an inversion pulse; a functional group has a private element.
    order = [(0, 0), (1, 0), (0, 1), (1, 1)]             # (phase, slice) of the frames
    delays = [50.0, 350.25]                              # trigger delay of the phases (ms)
    pixels = np.stack([series_values(320 + c * 2 + k, 0, 4095) for c, k in order]).astype('<u2')
    ds = series_dataset(26, 1, '1.2.840.10008.5.1.4.1.1.4.1', 'MR', 'Enhanced MR, cardiac phases',
                        ('ORIGINAL', 'PRIMARY', 'CARDIAC', 'NONE'))
    ds.AcquisitionDateTime = '20260603173000'
    ds.ContentQualification = 'RESEARCH'
    ds.PixelPresentation = 'MONOCHROME'
    ds.VolumetricProperties = 'VOLUME'
    ds.VolumeBasedCalculationTechnique = 'NONE'
    ds.ComplexImageComponent = 'MAGNITUDE'
    ds.AcquisitionContrast = 'T1'
    ds.MagneticFieldStrength = '3'
    ds.ResonantNucleus = '1H'
    # (MR Pulse Sequence Module)
    ds.PulseSequenceName = 'cine_fl2d'
    ds.MRAcquisitionType = '2D'
    ds.EchoPulseSequence = 'GRADIENT'
    ds.MultiPlanarExcitation = 'NO'
    ds.PhaseContrast = 'NO'
    ds.TimeOfFlightContrast = 'NO'
    ds.SteadyStatePulseSequence = 'NONE'
    ds.EchoPlanarPulseSequence = 'NO'
    ds.SaturationRecovery = 'NO'
    ds.SpectrallySelectedSuppression = 'FAT'
    ds.OversamplingPhase = '2D'
    ds.GeometryOfKSpaceTraversal = 'RECTILINEAR'
    ds.RectilinearPhaseEncodeReordering = 'CENTRIC'
    ds.SegmentedKSpaceTraversal = 'PARTIAL'
    ds.NumberOfKSpaceTrajectories = 1
    # (Cardiac and Respiratory Synchronization Modules)
    ds.CardiacSynchronizationTechnique = 'PROSPECTIVE'
    ds.CardiacSignalSource = 'ECG'
    ds.CardiacRRIntervalSpecified = 857.4
    ds.RespiratoryMotionCompensationTechnique = 'BREATH_HOLD'
    ds.DimensionOrganizationSequence = one_item(DimensionOrganizationUID=STUDY_UID + '.26.100')
    ds.DimensionIndexSequence = Sequence([
        one_item(DimensionOrganizationUID=STUDY_UID + '.26.100', DimensionIndexPointer=0x00209153,
                 FunctionalGroupPointer=0x00189118)[0],          # Nominal Cardiac Trigger Delay Time
        one_item(DimensionOrganizationUID=STUDY_UID + '.26.100', DimensionIndexPointer=0x00209057,
                 FunctionalGroupPointer=0x00209111)[0]])         # In-Stack Position Number
    set_pixels(ds, pixels, bits_stored=12)
    shared = Dataset()
    shared.PlaneOrientationSequence = one_item(ImageOrientationPatient=['1', '0', '0', '0', '1', '0'])
    shared.PixelMeasuresSequence = one_item(PixelSpacing=['1.25', '1.25'], SliceThickness='6', SpacingBetweenSlices='8')
    shared.MRImageFrameTypeSequence = one_item(
        FrameType=['ORIGINAL', 'PRIMARY', 'CARDIAC', 'NONE'], PixelPresentation='MONOCHROME', VolumetricProperties='VOLUME',
        VolumeBasedCalculationTechnique='NONE', ComplexImageComponent='MAGNITUDE', AcquisitionContrast='T1')
    timing = one_item(RepetitionTime='35.5', FlipAngle='40', EchoTrainLength='1', RFEchoTrainLength=0,
                      GradientEchoTrainLength=1, GradientOutputType='DB_DT', GradientOutput=21.5)
    timing[0].SpecificAbsorptionRateSequence = Sequence([
        one_item(SpecificAbsorptionRateDefinition='IEC_HEAD', SpecificAbsorptionRateValue=1.25)[0],
        one_item(SpecificAbsorptionRateDefinition='IEC_WHOLE_BODY', SpecificAbsorptionRateValue=0.45)[0]])
    timing[0].add_new(0x00190010, 'LO', 'LIBMEDIO TEST')
    timing[0].add_new(0x00191001, 'DS', '7.5')
    shared.MRTimingAndRelatedParametersSequence = timing
    shared.MRFOVGeometrySequence = one_item(
        InPlanePhaseEncodingDirection='COLUMN', MRAcquisitionFrequencyEncodingSteps=256,
        MRAcquisitionPhaseEncodingStepsInPlane=192, PercentSampling='75', PercentPhaseFieldOfView='100')
    shared.MRModifierSequence = one_item(
        InversionRecovery='YES', InversionTimes=[850.5], FlowCompensation='VELOCITY', FlowCompensationDirection='PHASE',
        Spoiling='RF', T2Preparation='NO', SpectrallySelectedExcitation='NONE', SpatialPresaturation='SLAB',
        PartialFourier='YES', PartialFourierDirection='PHASE', ParallelAcquisition='NO')
    shared.MRImagingModifierSequence = one_item(
        MagnetizationTransfer='NONE', BloodSignalNulling='NO', Tagging='NONE', TransmitterFrequency=[123.25],
        PixelBandwidth='130')
    shared.MRReceiveCoilSequence = one_item(ReceiveCoilName='Head_32', ReceiveCoilManufacturerName='',
                                            ReceiveCoilType='MULTICOIL', QuadratureReceiveCoil='NO')
    shared.MRTransmitCoilSequence = one_item(TransmitCoilName='Body', TransmitCoilManufacturerName='',
                                             TransmitCoilType='BODY')
    shared.MRAveragesSequence = one_item(NumberOfAverages='2')
    shared.MREchoSequence = one_item(EffectiveEchoTime=1.6)
    ds.SharedFunctionalGroupsSequence = Sequence([shared])
    frames = []
    for c, k in order:
        frame = Dataset()
        frame.PlanePositionSequence = one_item(ImagePositionPatient=['-20', '-15', ds_number(-12.0 + 8.0 * k)])
        frame.FrameContentSequence = one_item(StackID='1', InStackPositionNumber=k + 1, DimensionIndexValues=[c + 1, k + 1])
        frame.CardiacSynchronizationSequence = one_item(
            NominalPercentageOfCardiacPhase=round(100.0 * delays[c] / 857.4, 2), NominalCardiacTriggerDelayTime=delays[c],
            IntervalsAcquired='12', IntervalsRejected='1', HeartRate='70', RRIntervalTimeNominal=857.4,
            LowRRValue='700', HighRRValue='1000')
        frames.append(frame)
    ds.PerFrameFunctionalGroupsSequence = Sequence(frames)
    save_series_image(ds, directory('enhanced-mr-cine'), 'cine.dcm')
    made['enhanced-mr-cine'] = {'frame_start_s': [0, 0], 'frame_duration_s': [0, 0],
                                'attributes': {'AcquisitionDateTime': '2026-06-03T17:30:00'}, 'frame_attributes': [{}, {}]}

    # Enhanced CT: three axial slices of unsigned 12 bit values, in Hounsfield units by the
    # Pixel Value Transformation all frames share. What a CT image tells about its
    # acquisition is in the functional groups of the Enhanced CT image: the same of all
    # frames, but the table position and the exposure of every frame.
    pixels = np.stack([series_values(330 + k, 0, 4095) for k in range(3)]).astype('<u2')
    ds = series_dataset(27, 1, '1.2.840.10008.5.1.4.1.1.2.1', 'CT', 'Enhanced CT', ('ORIGINAL', 'PRIMARY', 'VOLUME', 'NONE'))
    ds.AcquisitionDateTime = '20260603174000'
    ds.ContentQualification = 'RESEARCH'
    ds.PixelPresentation = 'MONOCHROME'
    ds.VolumetricProperties = 'VOLUME'
    ds.VolumeBasedCalculationTechnique = 'NONE'
    ds.AcquisitionNumber = '2'
    set_pixels(ds, pixels, bits_stored=12)
    shared = Dataset()
    shared.PlaneOrientationSequence = one_item(ImageOrientationPatient=['1', '0', '0', '0', '1', '0'])
    shared.PixelMeasuresSequence = one_item(PixelSpacing=['0.75', '0.75'], SliceThickness='1.5', SpacingBetweenSlices='1.5')
    shared.PixelValueTransformationSequence = one_item(RescaleIntercept='-1024', RescaleSlope='1', RescaleType='HU')
    shared.CTImageFrameTypeSequence = one_item(
        FrameType=['ORIGINAL', 'PRIMARY', 'VOLUME', 'NONE'], PixelPresentation='MONOCHROME', VolumetricProperties='VOLUME',
        VolumeBasedCalculationTechnique='NONE')
    shared.CTAcquisitionTypeSequence = one_item(AcquisitionType='SPIRAL', ConstantVolumeFlag='NO', FluoroscopyFlag='NO')
    shared.CTAcquisitionDetailsSequence = one_item(
        RotationDirection='CW', RevolutionTime=0.5, SingleCollimationWidth=0.6, TotalCollimationWidth=38.4,
        TableHeight='155.5', GantryDetectorTilt='0', DataCollectionDiameter='500')
    shared.CTTableDynamicsSequence = one_item(TableSpeed=46.08, TableFeedPerRotation=23.04, SpiralPitchFactor=0.6)
    shared.CTGeometrySequence = one_item(DistanceSourceToDetector='1085.6', DistanceSourceToDataCollectionCenter=595.0)
    shared.CTReconstructionSequence = one_item(
        ReconstructionAlgorithm='ITERATIVE', ConvolutionKernel='Br40', ConvolutionKernelGroup='SOFT_TISSUE',
        ReconstructionDiameter='350', ReconstructionFieldOfView=[350.0, 350.0], ReconstructionPixelSpacing=[0.75, 0.75],
        ReconstructionAngle=360.0, ImageFilter='NONE')
    shared.CTXRayDetailsSequence = one_item(KVP='120', FocalSpots='1.2', FilterType='FLAT', FilterMaterial='ALUMINUM')
    ds.SharedFunctionalGroupsSequence = Sequence([shared])
    frames = []
    for k in range(3):
        z = -45.0 + 1.5 * k
        frame = Dataset()
        frame.PlanePositionSequence = one_item(ImagePositionPatient=['-2.25', '-1.5', ds_number(z)])
        frame.FrameContentSequence = one_item(StackID='1', InStackPositionNumber=k + 1, DimensionIndexValues=[1, k + 1])
        frame.CTPositionSequence = one_item(TablePosition=120.0 + 1.5 * k, DataCollectionCenterPatient=[0.0, 0.0, z],
                                            ReconstructionTargetCenterPatient=[0.0, 0.375, z])
        # (the exposure of the slices 0 and 2 has no whole numbers, the one of slice 1 has)
        current = [250.5, 260.0, 271.25][k]
        frame.CTExposureSequence = one_item(
            ExposureTimeInms=[833.4, 833.0, 833.4][k], XRayTubeCurrentInmA=current,
            ExposureInmAs=[208.767, 217.0, 226.06][k], ExposureModulationType='ANGULAR', CTDIvol=12.3 + 0.25 * k)
        frames.append(frame)
    ds.PerFrameFunctionalGroupsSequence = Sequence(frames)
    save_series_image(ds, directory('enhanced-ct'), 'ct.dcm')
    made['enhanced-ct'] = {'frame_start_s': [0], 'frame_duration_s': [0],
                           'attributes': {'AcquisitionDateTime': '2026-06-03T17:40:00'}, 'frame_attributes': [{}]}

    # Multi-frame images that are no volumes, each a series of its own in one directory;
    # they cannot be read and are not described in series.json.

    # NM, planar: two images of two energy windows, which are no slices of a volume
    pixels = np.stack([series_values(290 + n, 0, 255) for n in range(2)]).astype('<u2')
    ds = series_dataset(15, 1, '1.2.840.10008.5.1.4.1.1.20', 'NM', 'Planar NM', ('ORIGINAL', 'PRIMARY', 'STATIC', 'EMISSION'))
    ds.PixelSpacing = ['4', '4']
    ds.FrameIncrementPointer = [0x00540010, 0x00540020]
    ds.EnergyWindowVector = [1, 2]
    ds.NumberOfEnergyWindows = 2
    ds.DetectorVector = [1, 1]
    ds.NumberOfDetectors = 1
    set_pixels(ds, pixels)
    save_series_image(ds, directory('no-volumes'), 'nm-planar.dcm')

    # Enhanced MR with two frames, but the functional groups of one frame only
    pixels = np.stack([series_values(292 + n, 0, 255) for n in range(2)]).astype('<u2')
    ds = series_dataset(18, 1, '1.2.840.10008.5.1.4.1.1.4.1', 'MR', 'Functional groups missing',
                        ('ORIGINAL', 'PRIMARY', 'M', 'NONE'))
    set_pixels(ds, pixels)
    shared = Dataset()
    shared.PlaneOrientationSequence = one_item(ImageOrientationPatient=['1', '0', '0', '0', '1', '0'])
    shared.PixelMeasuresSequence = one_item(PixelSpacing=['1.5', '1.5'], SliceThickness='4')
    ds.SharedFunctionalGroupsSequence = Sequence([shared])
    frame = Dataset()
    frame.PlanePositionSequence = one_item(ImagePositionPatient=['-10', '-10', '5'])
    ds.PerFrameFunctionalGroupsSequence = Sequence([frame])
    save_series_image(ds, directory('no-volumes'), 'groups-missing.dcm')

    # a multi-frame secondary capture: its frames have no positions
    pixels = np.stack([series_values(294 + n, 0, 255) for n in range(2)]).astype('<u2')
    ds = series_dataset(19, 1, '1.2.840.10008.5.1.4.1.1.7.3', 'OT', 'Secondary capture')
    set_pixels(ds, pixels)
    save_series_image(ds, directory('no-volumes'), 'secondary-capture.dcm')

    # RT Dose whose offsets are z coordinates, although its planes are not axial
    row, column, _ = rotation(0, 30)
    pixels = np.stack([series_values(296 + n, 0, 255) for n in range(2)]).astype('<u2')
    ds = series_dataset(20, 1, '1.2.840.10008.5.1.4.1.1.481.2', 'RTDOSE', 'Oblique dose')
    ds.ImagePositionPatient = ['-15', '-12.5', '-4']
    ds.ImageOrientationPatient = [ds_number(x) for x in list(row) + list(column)]
    ds.PixelSpacing = ['2.5', '2.5']
    ds.FrameIncrementPointer = [0x3004000C]
    ds.GridFrameOffsetVector = ['-4', '-1.5']
    ds.DoseGridScaling = '0.0001'
    set_pixels(ds, pixels)
    save_series_image(ds, directory('no-volumes'), 'rt-dose-oblique.dcm')


# ---------------------------------------------------------------------------------------
# compressed pixel data
def compressed_values(seed, rows, columns, low, high):
    """Made up values of an image in the range low...high (the extremes are among them),
    with areas of equal values and neighbours that are half of the range apart."""
    n = rows * columns
    values = (np.arange(n, dtype=np.int64) * 7919 + seed * 104729) % (high - low + 1) + low
    values[:n // 3] = low + (high - low) // 4               # an area of equal values
    values[n // 3:n // 3 + columns] = np.arange(columns) + low + seed
    middle = low + (high - low + 1) // 2
    values[-4:] = [low, middle, high, middle - 1]
    return values.reshape(rows, columns)


def jpeg_lossless(pixels, precision, predictor=1, point_transform=0, restart_lines=0, code_lengths=None):
    """A lossless JPEG image (ITU-T T.81 annex H, Huffman coding, start of frame SOF3) of
    the values of an image, taken as unsigned values of `precision` bits.

    Every sample is coded as its difference to a prediction from its neighbours to the left
    (a), above (b) and above to the left (c): the Huffman code of the number of bits of the
    difference, followed by these bits. code_lengths gives the lengths of the Huffman codes
    of the numbers of bits 0...16 (default: 5 bits each). With restart_lines the scan has
    restart intervals of that many lines. pydicom has no encoder of this format; it reads the
    images made here with the decoder of pylibjpeg-libjpeg."""
    rows, columns = pixels.shape
    samples = ((pixels.astype(np.int64) & ((1 << precision) - 1)) >> point_transform).tolist()

    # the Huffman code (T.81 annex C): codes in the order of their lengths
    lengths = code_lengths or [5] * 17
    order = sorted(range(17), key=lambda category: (lengths[category], category))
    counts = [sum(1 for category in order if lengths[category] == length) for length in range(1, 17)]
    codes, code, previous = {}, 0, lengths[order[0]]
    for category in order:
        code <<= lengths[category] - previous
        previous = lengths[category]
        codes[category] = code
        code += 1

    scan = bytearray()
    state = {'bits': 0, 'count': 0}

    def put(value, count):
        state['bits'] = (state['bits'] << count) | value
        state['count'] += count
        while state['count'] >= 8:
            state['count'] -= 8
            byte = (state['bits'] >> state['count']) & 0xFF
            scan.append(byte)
            if byte == 0xFF:
                scan.append(0)                 # a byte FF of the data is followed by a byte 00
        state['bits'] &= (1 << state['count']) - 1

    def fill():
        if state['count']:
            put((1 << (8 - state['count'])) - 1, 8 - state['count'])

    first = True                               # the first line of the scan or of a restart interval
    for y in range(rows):
        if restart_lines and y and y % restart_lines == 0:
            fill()
            scan.extend((0xFF, 0xD0 + (y // restart_lines - 1) % 8))
            first = True
        for x in range(columns):
            if x == 0:
                prediction = (1 << (precision - point_transform - 1)) if first else samples[y - 1][0]
            elif first:
                prediction = samples[y][x - 1]
            else:
                a, b, c = samples[y][x - 1], samples[y - 1][x], samples[y - 1][x - 1]
                prediction = (a, b, c, a + b - c, a + ((b - c) >> 1), b + ((a - c) >> 1), (a + b) >> 1)[predictor - 1]
            difference = (samples[y][x] - prediction) & 0xFFFF           # modulo 65536: -32767...32768
            if difference > 32768:
                difference -= 65536
            category = 16 if difference == 32768 else abs(difference).bit_length()
            put(codes[category], lengths[category])
            if 0 < category < 16:
                put(difference if difference > 0 else difference + (1 << category) - 1, category)
        first = False
    fill()

    image = b'\xFF\xD8'
    image += b'\xFF\xC3' + struct.pack('>HBHHBBBB', 11, precision, rows, columns, 1, 1, 0x11, 0)
    image += b'\xFF\xC4' + struct.pack('>HB', 2 + 1 + 16 + 17, 0) + bytes(counts) + bytes(order)
    if restart_lines:
        image += b'\xFF\xDD' + struct.pack('>HH', 4, restart_lines * columns)
    image += b'\xFF\xDA' + struct.pack('>HBBBBBB', 8, 1, 1, 0, predictor, 0, point_transform)
    return image + bytes(scan) + b'\xFF\xD9'


def encapsulate(ds, frames, fragments=1, offset_table=None):
    """The compressed frames as the encapsulated pixel data of the data set (PS3.5 A.4): an
    item with the Basic Offset Table and the frames in `fragments` fragments each.
    offset_table: 'basic' (the offsets of the frames in the first item) or
    'extended' (in the Extended Offset Table of the data set); without, the first item is
    empty."""
    items, offsets, sizes = b'', [], []
    for frame in frames:
        offsets.append(len(items))
        sizes.append(len(frame))
        size = -(-len(frame) // fragments)
        size += size % 2
        for start in range(0, len(frame), size):
            fragment = frame[start:start + size]
            fragment += b'\0' * (len(fragment) % 2)        # fragments have an even length
            items += b'\xFE\xFF\x00\xE0' + struct.pack('<I', len(fragment)) + fragment
    table = struct.pack('<%dI' % len(offsets), *offsets) if offset_table == 'basic' else b''
    if offset_table == 'extended':
        ds.add_new(0x7FE00001, 'OV', struct.pack('<%dQ' % len(offsets), *offsets))      # Extended Offset Table
        ds.add_new(0x7FE00002, 'OV', struct.pack('<%dQ' % len(sizes), *sizes))          # ... Lengths
    # (pydicom writes the delimiter behind a value of undefined length)
    ds.add_new(0x7FE00010, 'OB', b'\xFE\xFF\x00\xE0' + struct.pack('<I', len(table)) + table + items)
    ds['PixelData'].is_undefined_length = True


def rle_compress(ds, pixels):
    """Compress the pixel data of the data set with the RLE encoder of pydicom."""
    uid = ds.SOPInstanceUID
    file_meta(ds, ExplicitVRLittleEndian)
    ds.compress(RLELossless, pixels, encoding_plugin='pydicom')
    ds.SOPInstanceUID = uid                                # (compress() makes a new one)
    ds.file_meta.MediaStorageSOPInstanceUID = uid


def save_compressed(ds, directory, name):
    os.makedirs(directory, exist_ok=True)
    ds.save_as(os.path.join(directory, name), implicit_vr=False, little_endian=True, enforce_file_format=True)


def make_compressed_series(out, made):
    directory = lambda name: os.path.join(out, 'series', name)
    rows, columns = 6, 10
    nothing = {'frame_start_s': [0], 'frame_duration_s': [0], 'attributes': {}, 'frame_attributes': [{}]}

    # RLE Lossless: PET, three slices of signed 16 bit values (two segments per frame)
    for k in range(3):
        pixels = compressed_values(400 + k, rows, columns, -32768, 32767).astype('<i2')
        ds = series_image(21, k + 1, '1.2.840.10008.5.1.4.1.1.128', 'PT', (-12.0, -8.0, 30.0 + 2.5 * k),
                          (1, 0, 0, 0, 1, 0), (1.5, 1.5), pixels, description='PET, RLE Lossless')
        ds.SliceThickness = '2.5'
        ds.RescaleIntercept = '0'
        ds.RescaleSlope = ds_number(0.25 * (k + 1))
        ds.Units = 'BQML'
        ds.SeriesType = ['STATIC', 'IMAGE']
        ds.NumberOfSlices = 3
        ds.ImageIndex = k + 1
        ds.FrameReferenceTime = '30000'
        ds.ActualFrameDuration = '60000'
        ds.DecayCorrection = 'START'
        rle_compress(ds, pixels)
        save_compressed(ds, directory('rle'), 'pet%d.dcm' % (k + 1))
    made['rle'] = {'frame_start_s': [0], 'frame_duration_s': [60], 'attributes': {'Units': 'BQML'},
                   'frame_attributes': [{'ActualFrameDuration': 60000, 'FrameReferenceTime': 30000}]}

    # RLE Lossless: RT Dose, three frames of unsigned 16 bit values in a file
    pixels = np.stack([compressed_values(410 + k, rows, columns, 0, 65535) for k in range(3)]).astype('<u2')
    ds = series_dataset(22, 1, '1.2.840.10008.5.1.4.1.1.481.2', 'RTDOSE', 'Dose, RLE Lossless')
    ds.ImagePositionPatient = ['-15', '-12.5', '-4']
    ds.ImageOrientationPatient = ['1', '0', '0', '0', '1', '0']
    ds.PixelSpacing = ['2.5', '2.5']
    ds.SliceThickness = ''
    ds.FrameIncrementPointer = [0x3004000C]
    ds.DoseUnits = 'GY'
    ds.DoseType = 'PHYSICAL'
    ds.DoseSummationType = 'PLAN'
    ds.GridFrameOffsetVector = ['0', '3', '6']
    ds.DoseGridScaling = '0.001'
    set_pixels(ds, pixels)
    rle_compress(ds, pixels)
    save_compressed(ds, directory('rle-frames'), 'dose.dcm')
    made['rle-frames'] = dict(nothing)

    # JPEG Lossless, first-order prediction: MR, three slices of unsigned 12 bit values
    for k in range(3):
        pixels = compressed_values(420 + k, rows, columns, 0, 4095).astype('<u2')
        ds = series_image(23, k + 1, '1.2.840.10008.5.1.4.1.1.4', 'MR', (-12.0, -8.0, 30.0 + 4.0 * k),
                          (1, 0, 0, 0, 1, 0), (1.5, 1.5), pixels, bits_stored=12, description='JPEG Lossless')
        ds.SliceThickness = '4'
        encapsulate(ds, [jpeg_lossless(pixels, 12)])
        file_meta(ds, JPEGLosslessSV1)
        save_compressed(ds, directory('jpeg-lossless'), 'mr%d.dcm' % (k + 1))
    made['jpeg-lossless'] = dict(nothing)

    # JPEG Lossless: Enhanced MR, seven frames of signed 16 bit values in three files, coded
    # with the predictors 1 to 7. The frames of the first file have two fragments each, a
    # Basic Offset Table and Huffman codes of 2 to 16 bits; those of the second one a fragment
    # each (as the Extended Offset Table requires); those of the last one two fragments each
    # without offset table, and restart intervals of two lines.
    long_codes = [2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 16, 16]
    files = (('a.dcm', (2, 0, 4), 2, 'basic', {'code_lengths': long_codes}),
             ('b.dcm', (6, 1), 1, 'extended', {}),
             ('c.dcm', (5, 3), 2, None, {'restart_lines': 2}))
    predictor = 1
    for number, (name, slices, fragments, offset_table, options) in enumerate(files):
        pixels = np.stack([compressed_values(430 + k, rows, columns, -32768, 32767) for k in slices]).astype('<i2')
        ds = series_dataset(24, number + 1, '1.2.840.10008.5.1.4.1.1.4.1', 'MR', 'Enhanced MR, JPEG Lossless',
                            ('ORIGINAL', 'PRIMARY', 'M', 'NONE'))
        ds.AcquisitionDateTime = '20260603173000'
        set_pixels(ds, pixels)
        shared = Dataset()
        shared.PlaneOrientationSequence = one_item(ImageOrientationPatient=['1', '0', '0', '0', '1', '0'])
        shared.PixelMeasuresSequence = one_item(PixelSpacing=['1.5', '1.5'], SliceThickness='4')
        shared.PixelValueTransformationSequence = one_item(RescaleIntercept='0', RescaleSlope='0.5', RescaleType='US')
        ds.SharedFunctionalGroupsSequence = Sequence([shared])
        frames, compressed = [], []
        for n, k in enumerate(slices):
            frame = Dataset()
            frame.PlanePositionSequence = one_item(ImagePositionPatient=['-10', '-10', ds_number(5.0 + 4.0 * k)])
            frame.FrameContentSequence = one_item(StackID='1', InStackPositionNumber=k + 1)
            frames.append(frame)
            compressed.append(jpeg_lossless(pixels[n], 16, predictor, **options))
            predictor += 1
        ds.PerFrameFunctionalGroupsSequence = Sequence(frames)
        encapsulate(ds, compressed, fragments, offset_table)
        file_meta(ds, JPEGLossless)
        save_compressed(ds, directory('jpeg-lossless-frames'), name)
    made['jpeg-lossless-frames'] = {'frame_start_s': [0], 'frame_duration_s': [0],
                                    'attributes': {'AcquisitionDateTime': '2026-06-03T17:30:00'}, 'frame_attributes': [{}]}

    # JPEG Lossless: one image of unsigned 8 bit values (samples of 8 bits in the bytes of
    # the values), predictor 7
    pixels = compressed_values(440, rows, columns, 0, 255).astype('u1')
    ds = series_image(25, 1, '1.2.840.10008.5.1.4.1.1.7', 'OT', (-20.0, -15.0, 7.5), (1, 0, 0, 0, 1, 0),
                      (2.0, 2.0), pixels, description='JPEG Lossless, 8 bits')
    ds.SliceThickness = '5'
    encapsulate(ds, [jpeg_lossless(pixels, 8, 7)])
    file_meta(ds, JPEGLossless)
    save_compressed(ds, directory('jpeg-lossless-8bit'), 'image.dcm')
    made['jpeg-lossless-8bit'] = dict(nothing, slice_thickness_mm=5.0)


# ---------------------------------------------------------------------------------------
# private scale factors, gated series, a medium with a DICOMDIR

PHILIPS_CREATOR = 'Philips PET Private Group'


def private_factor(ds):
    """The factor of the private elements of Philips for PET images with their values in
    counts: (7053,xx09) to Bq/ml if the image has it, otherwise (7053,xx00) to the SUV, as
    the QIBA describes the calculation of the SUV. 1 for other images."""
    if ds.get('Units') != 'CNTS':
        return 1.0
    try:
        block = ds.private_block(0x7053, PHILIPS_CREATOR)
    except KeyError:
        return 1.0
    for element in (0x09, 0x00):
        if element in block:
            value = block[element].value
            if isinstance(value, bytes):        # no value representation in implicit VR
                value = value.decode('ascii').strip('\0 ')
            if float(value) > 0:
                return float(value)
    return 1.0


def pet_image(series, number, position, pixels, slope, description):
    """A PET image with axial slices: the elements the images of these series share."""
    ds = series_image(series, number, '1.2.840.10008.5.1.4.1.1.128', 'PT', position, (1, 0, 0, 0, 1, 0),
                      (2.0, 2.0), pixels, description=description)
    ds.SliceThickness = '3'
    ds.RescaleIntercept = '0'
    ds.RescaleSlope = ds_number(slope)
    ds.DecayCorrection = 'START'
    item = Dataset()
    item.RadionuclideHalfLife = '6586.2'
    ds.RadiopharmaceuticalInformationSequence = Sequence([item])
    return ds


def gated_pet_images(series, slots, slices, description):
    """A gated PET series: the images of the time slots of one R-R interval. All of them
    were acquired during the same time."""
    images = []
    for slot in range(slots):
        for k in range(slices):
            index = slot * slices + k + 1
            pixels = series_values(500 + 10 * series + index, 0, 30000).astype('<i2')
            ds = pet_image(series, index, (-8.0, -6.0, 50.0 + 3.0 * k), pixels, 0.5 + 0.125 * index, description)
            ds.Units = 'BQML'
            ds.SeriesType = ['GATED', 'IMAGE']
            ds.NumberOfSlices = slices
            ds.NumberOfRRIntervals = 1
            ds.NumberOfTimeSlots = slots
            ds.ImageIndex = index
            ds.FrameReferenceTime = '150000'
            ds.ActualFrameDuration = '300000'
            ds.TriggerTime = ds_number(250.5 * slot)
            ds.FrameTime = '250.5'
            ds.BeatRejectionFlag = 'Y'
            ds.LowRRValue = '700'
            ds.HighRRValue = '1100'
            ds.IntervalsAcquired = str(400 - slot)
            ds.IntervalsRejected = str(10 + slot)
            images.append(ds)
    return images


def cine_images(series, phases, slices, description):
    """MR images of the phases of the heart cycle: only the Trigger Time tells them apart."""
    images = []
    for phase in range(phases):
        for k in range(slices):
            number = phase * slices + k + 1
            pixels = series_values(600 + 10 * series + number, 0, 4095).astype('<u2')
            ds = series_image(series, number, '1.2.840.10008.5.1.4.1.1.4', 'MR', (-8.0, -6.0, 5.0 * k),
                              (1, 0, 0, 0, 1, 0), (1.5, 1.5), pixels, bits_stored=12, description=description)
            ds.SliceThickness = '5'
            ds.AcquisitionDate = '20260603'
            ds.AcquisitionTime = '170500'
            ds.TriggerTime = ds_number(40.25 * phase)
            ds.NominalInterval = '850'
            ds.CardiacNumberOfImages = phases
            images.append(ds)
    return images


def make_scaled_and_gated_series(out, made):
    directory = lambda name: os.path.join(out, 'series', name)

    # PET of Philips: counts, with the factors to Bq/ml and to the SUV; and with the
    # factor to the SUV only, in implicit VR
    for name, series, syntax, factors, units in (
            ('pet-philips', 31, ExplicitVRLittleEndian, {0x00: '0.000345', 0x09: '1234.5'}, 'BQML'),
            ('pet-philips-suv', 32, ImplicitVRLittleEndian, {0x00: '0.00025', 0x09: '0'}, 'GML')):
        for k in range(3):
            pixels = series_values(480 + 10 * series + k, 0, 32767).astype('<i2')
            ds = pet_image(series, k + 1, (-8.0, -6.0, 20.0 + 3.0 * k), pixels, 0.75 + 0.5 * k,
                           'PET in counts, private factors')
            ds.Manufacturer = 'Philips Medical Systems'
            ds.Units = 'CNTS'
            ds.SeriesType = ['STATIC', 'IMAGE']
            ds.NumberOfSlices = 3
            ds.ImageIndex = k + 1
            ds.FrameReferenceTime = '60000'
            ds.ActualFrameDuration = '120000'
            block = ds.private_block(0x7053, PHILIPS_CREATOR, create=True)
            for element in sorted(factors):
                block.add_new(element, 'DS', factors[element])
            save_series_image(ds, directory(name), 'pet%d.dcm' % (k + 1), syntax)
        made[name] = {'frame_start_s': [0], 'frame_duration_s': [120], 'attributes': {'Units': units},
                      'frame_attributes': [{'ActualFrameDuration': 120000, 'FrameReferenceTime': 60000}]}

    # a gated PET series: three time slots, whose images are not stored in this order
    images = gated_pet_images(33, 3, 3, 'Gated PET')
    for ds in images:
        save_series_image(ds, directory('pet-gated'), 'IM%04d.dcm' % ((int(ds.ImageIndex) * 4) % 9 + 1))
    made['pet-gated'] = {'frame_start_s': [0, 0, 0], 'frame_duration_s': [300, 300, 300],
                         'attributes': {'Units': 'BQML', 'SeriesType': ['GATED', 'IMAGE']},
                         'frame_attributes': [{'ActualFrameDuration': 300000, 'FrameReferenceTime': 150000}] * 3}

    # the phases of an MR series
    for ds in cine_images(34, 3, 2, 'MR cine'):
        save_series_image(ds, directory('mr-cine'), 'mr%d.dcm' % (7 - int(ds.InstanceNumber)))
    made['mr-cine'] = {'frame_start_s': [0, 0, 0], 'frame_duration_s': [0, 0, 0], 'attributes': {},
                       'frame_attributes': [{}, {}, {}]}


def make_media(out, made):
    """A medium: the file set pydicom writes of two series, with its DICOMDIR. A third
    series was deleted from it: its record is not in use, its file is gone."""
    directory = os.path.join(out, 'series', 'media')
    file_set = FileSet()
    file_set.ID = 'LIBMEDIO'
    file_set.UID = STUDY_UID + '.200'
    pet = gated_pet_images(35, 2, 2, 'Gated PET of a medium')
    cine = cine_images(36, 2, 2, 'MR cine of a medium')
    deleted = cine_images(37, 1, 1, 'Deleted from the medium')
    for ds in pet + cine + deleted:
        ds.StudyID = '1'
        file_meta(ds, ExplicitVRLittleEndian)
        file_set.add(ds)
    file_set.write(directory)

    # the files pydicom finds with the DICOMDIR are those of the directories of the medium
    written = FileSet(os.path.join(directory, 'DICOMDIR'))
    paths = sorted(os.path.relpath(str(instance.path), directory).replace(os.sep, '/') for instance in written)
    found = sorted(os.path.relpath(os.path.join(root, name), directory).replace(os.sep, '/')
                   for root, _, names in os.walk(directory) for name in names if name != 'DICOMDIR')
    assert paths == found and len(paths) == len(pet + cine + deleted)

    gone = [instance for instance in written if instance.SeriesInstanceUID == deleted[0].SeriesInstanceUID]
    assert len(gone) == 1
    dicomdir = pydicom.dcmread(os.path.join(directory, 'DICOMDIR'))
    records = [record for record in dicomdir.DirectoryRecordSequence
               if record.get('ReferencedSOPInstanceUIDInFile') == deleted[0].SOPInstanceUID]
    assert len(records) == 1
    records[0].RecordInUseFlag = 0
    dicomdir.save_as(os.path.join(directory, 'DICOMDIR'))
    os.remove(str(gone[0].path))
    os.rmdir(os.path.dirname(str(gone[0].path)))

    made['media'] = {'series': {
        str(pet[0].SeriesInstanceUID): {
            'frame_start_s': [0, 0], 'frame_duration_s': [300, 300],
            'attributes': {'Units': 'BQML', 'SeriesType': ['GATED', 'IMAGE']},
            'frame_attributes': [{'ActualFrameDuration': 300000, 'FrameReferenceTime': 150000}] * 2},
        str(cine[0].SeriesInstanceUID): {
            'frame_start_s': [0, 0], 'frame_duration_s': [0, 0], 'attributes': {}, 'frame_attributes': [{}, {}]}}}


def functional_group(ds, frame, sequence, keyword, default=None):
    """The value of an element of a functional group of a frame of a multi-frame image: of
    the groups of the frame, or of those all frames share."""
    for groups in (ds.PerFrameFunctionalGroupsSequence[frame], ds.SharedFunctionalGroupsSequence[0]):
        if sequence in groups and keyword in groups[sequence][0]:
            return groups[sequence][0][keyword].value
    return default


def stored_values(ds, made):
    """The stored values of the images of a file: images x pixels."""
    if 'FloatPixelData' in ds:
        return np.frombuffer(ds.FloatPixelData, dtype='<f4').astype(np.float64).reshape(1, -1)
    values = ds.pixel_array.astype(np.int64).reshape(int(ds.get('NumberOfFrames', 1)), -1)
    if 'bits_stored' in made:
        values = values & ((1 << made['bits_stored']) - 1)
    return values


def make_bed_motion_series(out, made):
    """A whole body PET series acquired with continuous bed motion: one volume whose slices
    were in the field of view at times of their own, the first and last ones for a shorter
    time. Every slice has its Acquisition Time, Actual Frame Duration, Frame Reference Time
    (the time the activity has its mean of the slice at, which is before the middle of its
    acquisition) and Decay Factor, and the slices of a part of the scan their Scatter
    Fraction Factor, as the series of such scans have them. The slice that was acquired
    first is the last one of the volume."""
    half_life = 6586.2
    decay = np.log(2.0) / half_life
    # start (s) after the start of the series and duration (ms) of the slices; the scan
    # lasts 435 s
    starts = [0.0, 0.0, 0.0, 40.958, 120.5, 200.25, 290.0, 375.915]
    durations = [59085, 99145, 109954, 118935, 118935, 118935, 109954, 59085]
    scatter = ['25.6481', '25.6481', '25.6481', '27.1054', '27.1054', '27.1054', '24.9', '24.9']
    slices = len(starts)
    assert max(start + duration / 1000.0 for start, duration in zip(starts, durations)) == 435.0
    series_start = 16 * 3600 + 50 * 60 + 4.958           # 16:50:04.958

    def time_value(seconds):
        return '%02d%02d%06.3f' % (int(seconds) // 3600, int(seconds) // 60 % 60, seconds % 60)

    for n in range(slices):
        duration = durations[n] / 1000.0
        within = decay * duration / (1.0 - np.exp(-decay * duration))     # the decay within the slice
        pixels = series_values(900 + n, 0, 30000).astype('<i2')
        ds = pet_image(38, n + 1, (-8.0, -6.0, 51.0 - 3.0 * n), pixels, 0.5 + 0.25 * n, 'PET, continuous bed motion')
        ds.StudyDate = ds.SeriesDate = ds.AcquisitionDate = '20261113'
        ds.StudyTime = '164648.898'
        ds.SeriesTime = time_value(series_start)
        ds.AcquisitionTime = time_value(series_start + starts[n])
        ds.Units = 'BQML'
        ds.SeriesType = ['WHOLE BODY', 'IMAGE']
        ds.CorrectedImage = ['NORM', 'DTIM', 'ATTN', 'SCAT', 'DECY', 'RAN']
        ds.NumberOfSlices = slices
        ds.ImageIndex = n + 1
        ds.ActualFrameDuration = str(durations[n])
        ds.FrameReferenceTime = ds_number((starts[n] + np.log(within) / decay) * 1000.0)
        ds.DecayFactor = '%.6g' % (np.exp(decay * starts[n]) * within)
        ds.ScatterFractionFactor = scatter[n]
        save_series_image(ds, directory_of(out, 'pet-bed-motion'), 'IM%04d.dcm' % ((n * 3) % slices + 1))
    # The volume lasts from the first start to the last end of its slices. Its attributes
    # have none of the values its slices differ in; the acquisition started with the
    # slice that was acquired first.
    made['pet-bed-motion'] = {
        'frame_start_s': [0], 'frame_duration_s': [435],
        'attributes': {'AcquisitionDateTime': '2026-11-13T16:50:04.958', 'SeriesType': ['WHOLE BODY', 'IMAGE'],
                       'DecayCorrection': 'START', 'Units': 'BQML'},
        'frame_attributes': [{'ActualFrameDuration': 435000}],
        'no_frame_attributes': [['FrameReferenceTime', 'DecayFactor', 'ScatterFractionFactor']]}


def directory_of(out, name):
    return os.path.join(out, 'series', name)


def slices_of(name, ds, made):
    """The slices a file holds: an image, or the frames of a multi-frame image. Of every
    slice its position, the directions and spacing of its rows and columns, its scaling,
    what tells the volumes apart, and its stored values."""
    def numbers(values):
        return np.array([float(x) for x in values])

    values = stored_values(ds, made)
    if 'NumberOfFrames' not in ds:
        if 'ImageIndex' in ds:
            time = (int(ds.ImageIndex) - 1) // int(ds.NumberOfSlices)
        elif 'TemporalPositionIdentifier' in ds:
            time = int(ds.TemporalPositionIdentifier)
        elif 'TriggerTime' in ds:
            time = float(ds.TriggerTime)
        else:
            time = float(str(ds.get('AcquisitionDateTime', '0')))
        # (counts of Philips are given in the unit of their private factor)
        factor = private_factor(ds)
        return [{'name': name, 'frame': None, 'position': numbers(ds.ImagePositionPatient),
                 'orientation': numbers(ds.ImageOrientationPatient), 'spacing': numbers(ds.PixelSpacing),
                 'slope': float(ds.get('RescaleSlope', 1)) * factor,
                 'intercept': float(ds.get('RescaleIntercept', 0)) * factor,
                 'time': time, 'values': values[0]}]

    slices = []
    for frame in range(int(ds.NumberOfFrames)):
        if 'PerFrameFunctionalGroupsSequence' in ds:
            # an Enhanced image: the functional groups of the frames. The elements of
            # converted images are in the unassigned converted attributes.
            group = lambda sequence, keyword, default=None: functional_group(ds, frame, sequence, keyword, default)
            position = numbers(group('PlanePositionSequence', 'ImagePositionPatient'))
            orientation = numbers(group('PlaneOrientationSequence', 'ImageOrientationPatient'))
            spacing = numbers(group('PixelMeasuresSequence', 'PixelSpacing'))
            if group('PixelValueTransformationSequence', 'RescaleSlope') is not None:
                slope = float(group('PixelValueTransformationSequence', 'RescaleSlope'))
                intercept = float(group('PixelValueTransformationSequence', 'RescaleIntercept'))
            else:
                slope = float(group('RealWorldValueMappingSequence', 'RealWorldValueSlope', 1))
                intercept = float(group('RealWorldValueMappingSequence', 'RealWorldValueIntercept', 0))
            index = group('UnassignedPerFrameConvertedAttributesSequence', 'ImageIndex')
            if index is not None:
                time = (int(index) - 1) // int(group('UnassignedSharedConvertedAttributesSequence', 'NumberOfSlices'))
            elif group('FrameContentSequence', 'TemporalPositionIndex') is not None:
                time = int(group('FrameContentSequence', 'TemporalPositionIndex'))
            elif 'DimensionIndexSequence' in ds:
                # the Dimension Index Values that are not the position of the frame in its stack
                time = tuple(int(value) for value, dimension in zip(group('FrameContentSequence', 'DimensionIndexValues'),
                                                                    ds.DimensionIndexSequence)
                             if dimension.DimensionIndexPointer != 0x00209057)
            else:
                time = 0
        elif 'GridFrameOffsetVector' in ds:
            # RT Dose: the planes at their offsets from the first one along the normal, or,
            # if the first offset is not 0, at the z coordinates the offsets are
            orientation = numbers(ds.ImageOrientationPatient)
            offsets = numbers(ds.GridFrameOffsetVector)
            along = np.cross(orientation[:3], orientation[3:]) if offsets[0] == 0 else np.array([0.0, 0.0, 1.0])
            position = numbers(ds.ImagePositionPatient) + (offsets[frame] - offsets[0]) * along
            spacing, slope, intercept, time = numbers(ds.PixelSpacing), float(ds.DoseGridScaling), 0.0, 0
        else:
            # NM: the slices of the Slice Vector, from the position of the detector along
            # the normal; the other vectors tell the volumes apart
            detector = ds.DetectorInformationSequence[0]
            orientation = numbers(detector.ImageOrientationPatient)
            position = (numbers(detector.ImagePositionPatient) + (int(ds.SliceVector[frame]) - 1) *
                        float(ds.SpacingBetweenSlices) * np.cross(orientation[:3], orientation[3:]))
            spacing, slope, intercept = numbers(ds.PixelSpacing), 1.0, 0.0
            time = int(ds.TimeSlotVector[frame]) if 'TimeSlotVector' in ds else 0
        slices.append({'name': name, 'frame': frame + 1, 'position': position, 'orientation': orientation,
                       'spacing': spacing, 'slope': slope, 'intercept': intercept, 'time': time, 'values': values[frame]})
    return slices


def series_expected(directory, made):
    """The series of a directory (of a medium: of its directories) as numpy makes their
    volumes of the files pydicom reads:
    slices ordered along the normal of the images, the volumes of a series in the order
    of the files given by the image index of PET, the temporal position or the time. The
    frames of multi-frame images are slices like the images of the other files."""
    by_series = {}
    names = sorted(os.path.relpath(os.path.join(root, name), directory).replace(os.sep, '/')
                   for root, _, files in os.walk(directory) for name in files if name != 'DICOMDIR')
    for name in names:
        ds = pydicom.dcmread(os.path.join(directory, name))
        by_series.setdefault(str(ds.SeriesInstanceUID), []).append((name, ds))

    result = []
    all_made = made
    for uid in sorted(by_series):
        # (the series of a medium were made differently)
        made = all_made.get('series', {}).get(uid, all_made)
        first = by_series[uid][0][1]
        images = [image for name, ds in by_series[uid] for image in slices_of(name, ds, made)]
        row, column = images[0]['orientation'][:3], images[0]['orientation'][3:]
        normal = np.cross(row, column)
        spacing = images[0]['spacing']

        def location(image):
            return float(np.dot(image['position'], normal))

        keys = sorted(set(image['time'] for image in images))
        volumes = []
        slice_positions = []
        for key in keys:
            members = sorted((image for image in images if image['time'] == key), key=location)
            positions = [image['position'] for image in members]
            slice_positions.append(positions)
            if len(members) > 1:
                step = (positions[-1] - positions[0]) / (len(members) - 1)
            else:
                step = normal * made['slice_thickness_mm']
            affine = np.column_stack([row * spacing[1], column * spacing[0], step, positions[0]])

            stored, physical, slopes, intercepts = [], [], [], []
            for image in members:
                slopes.append(image['slope'])
                intercepts.append(image['intercept'])
                stored += [float(v) for v in image['values']]
                physical += [float(v) * image['slope'] + image['intercept'] for v in image['values']]
            volume = {'files': [image['name'] for image in members],
                      'affine': [[float(x) for x in line] for line in affine],
                      'values': physical}
            if members[0]['frame'] is not None:
                # the number of the frame of every slice in its file
                volume['frames'] = [image['frame'] for image in members]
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
        images_of_volumes = [
            [os.path.join(directory, name) if frame is None else (os.path.join(directory, name), frame - 1)
             for name, frame in zip(volume['files'], volume.get('frames', [None] * len(volume['files'])))]
            for volume in volumes]
        main_section, frame_sections = dicom_section.sections(images_of_volumes)
        # the slices of the volumes whose slices have elements of their own, with their positions
        frame_slices = dicom_section.slices(images_of_volumes)
        for objects, positions in zip(frame_slices, slice_positions):
            for slice_object, position in zip(objects or [], positions):
                slice_object['ImagePositionPatient'] = [float(x) for x in position]
        result.append({
            'dicom_section': main_section, 'frame_dicom_sections': frame_sections, 'frame_slices': frame_slices,
            'series_instance_uid': uid, 'modality': str(first.Modality), 'sop_class_uid': str(first.SOPClassUID),
            'description': str(first.SeriesDescription), 'number': int(first.SeriesNumber), 'images': len(images),
            'columns': int(first.Columns), 'rows': int(first.Rows), 'slices': len(images) // len(keys),
            'data_type': data_type, 'volumes': volumes,
            'frame_start_s': made['frame_start_s'], 'frame_duration_s': made['frame_duration_s'],
            'attributes': made['attributes'], 'frame_attributes': made['frame_attributes'],
            # attributes the frames do not have: those their slices differ in
            'no_frame_attributes': made.get('no_frame_attributes', [[] for _ in made['frame_attributes']])})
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

    # the same file as one of a transfer syntax that is not decoded
    ds.file_meta.TransferSyntaxUID = JPEG2000Lossless
    ds.save_as(path('jpeg2000.dcm'), enforce_file_format=True)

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

    # (the series that cannot be read are not described)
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
