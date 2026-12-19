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
"""The elements of DICOM files as JSON, made with pydicom: the reference for the
section "DICOM" of the header attributes of libmedio (docs/dicom.md), which holds
the elements of a series that are no attributes of their own.

Used by the generators of the expected values (generate_fixtures.py of this
directory and testsuite/data/tools/make_expected.py); not a part of libmedio.

    python3 dicom_section.py <file or directory>      # print the JSON of a file or series

Elements as JSON (dataset_json()): the key of an element is its keyword, or its
tag "(gggg,eeee)" if it has none (private elements, elements that are not in the
data dictionary, those of repeating groups). An element with a keyword and the
value representation of the data dictionary is given by its value: text as
string, numbers (DS, IS, US, SS, UL, SL, UV, SV, FL, FD) as numbers, tags (AT) as
"(gggg,eeee)", several values (and the value of an element that can have several)
as array, a sequence as array of its items, no value as null. All other elements
are objects: {"vr": ..., "Value": ...}, or {"vr": ..., "InlineBinary": ...} with
the bytes of the value (little endian) in Base64 for OB, OD, OF, OL, OV, OW and UN
and for numbers JSON cannot hold.

Sections of a series (sections()): the main section has the elements that are the
same in all images of the series, the section of a volume (frame) those that are
the same in its images but not in the whole series. Left out are the elements the
attributes of libmedio hold (a code sequence with more than the code of its
attribute is kept), those that describe the matrix, the stored values, their
scaling, the position of the images and the frames of a multi-frame image, group
lengths, overlays and curves, and long values.

Slices of a volume (slices()): the elements that are not the same in the images of a
volume are given with every slice, as the frame attributes of libmedio the slice has
of them and as section "DICOM" with the other ones; the attributes of the frame have
none of these.

Multi-frame images: every frame is an image of the series, whose elements are those
of the multi-frame image without its functional groups, the functional groups all
frames share and the functional groups of the frame (frame_dataset()). The
functional groups libmedio reads the position, the scaling, the times and the
attributes of a frame from (HOISTED_GROUPS) are given by the elements of their
item, the other ones as the sequences they are.
"""

import base64
import datetime
import json
import math
import os
import re
import struct
import sys

import pydicom
from pydicom.datadict import DicomDictionary
from pydicom.dataelem import RawDataElement

# value representations of the data dictionary that depend on the data set, as libmedio
# takes them (scripts/generate_dicom_dictionary.py)
IMPLICIT_VR = {'US or SS': 'US', 'OB or OW': 'OW', 'US or OW': 'OW', 'US or SS or OW': 'OW'}

BINARY_VR = {'OB': 1, 'OD': 8, 'OF': 4, 'OL': 4, 'OV': 8, 'OW': 2, 'UN': 1}
NUMBER_VR = {'US': '<H', 'SS': '<h', 'UL': '<I', 'SL': '<i', 'UV': '<Q', 'SV': '<q', 'FL': '<f', 'FD': '<d'}
SINGLE_TEXT_VR = ('LT', 'ST', 'UT', 'UR')
MAX_JSON_INTEGER = 2 ** 53

# longest value (bytes, with the items of a sequence) of an element of the main section
# and of the section of a volume
MAX_MAIN_SIZE = 1 << 20
MAX_FRAME_SIZE = 4096
# ... and of the elements of a slice
MAX_SLICE_SIZE = 256

# the attributes of libmedio (src/CMedIOHeaderDictionary.cpp): keywords of the main and
# the frame attributes, and the sequences whose first item holds some of them
MAIN_ATTRIBUTES = [
    'PatientName', 'PatientID', 'PatientBirthDate', 'PatientSex', 'PatientAge', 'PatientSize', 'PatientWeight',
    'PatientPosition', 'StudyInstanceUID', 'SeriesInstanceUID', 'FrameOfReferenceUID', 'StudyID', 'SeriesNumber',
    'AccessionNumber', 'AcquisitionDateTime', 'TimezoneOffsetFromUTC', 'StudyDescription', 'SeriesDescription', 'InstitutionName',
    'ReferringPhysicianName', 'RequestingPhysician', 'OperatorsName', 'Manufacturer', 'ManufacturerModelName',
    'DeviceSerialNumber', 'SoftwareVersions', 'SeriesType', 'Units', 'DecayCorrection', 'DecayCorrectionDateTime',
    'CorrectedImage', 'ReconstructionMethod', 'ReconstructionDiameter', 'AttenuationCorrectionMethod',
    'ScatterCorrectionMethod', 'RandomsCorrectionMethod', 'ConvolutionKernel', 'AxialAcceptance',
]
FRAME_ATTRIBUTES = ['ActualFrameDuration', 'FrameReferenceTime', 'DecayFactor', 'DeadTimeFactor', 'ScatterFractionFactor']
SEQUENCE_ATTRIBUTES = {
    'RadiopharmaceuticalInformationSequence': [
        'Radiopharmaceutical', 'RadiopharmaceuticalRoute', 'RadiopharmaceuticalStartDateTime',
        'RadionuclideTotalDose', 'RadionuclideHalfLife', 'RadionuclidePositronFraction',
        'RadionuclideCodeSequence', 'RadiopharmaceuticalCodeSequence'],
    'EnergyWindowRangeSequence': ['EnergyWindowLowerLimit', 'EnergyWindowUpperLimit'],
}
CODE_FIELDS = ('CodeValue', 'CodingSchemeDesignator', 'CodingSchemeVersion', 'CodeMeaning')

# elements describing the matrix, the stored values, their scaling and the position of an
# image, which libmedio gives with the volumes
LAYOUT = [
    'SpecificCharacterSet', 'SOPInstanceUID', 'InstanceNumber', 'ImagePositionPatient', 'ImageOrientationPatient',
    'SliceLocation', 'SpacingBetweenSlices', 'NumberOfTemporalPositions', 'SamplesPerPixel',
    'PhotometricInterpretation', 'PlanarConfiguration', 'NumberOfFrames', 'Rows', 'Columns', 'PixelSpacing',
    'BitsAllocated', 'BitsStored', 'HighBit', 'PixelRepresentation', 'SmallestImagePixelValue',
    'LargestImagePixelValue', 'RescaleIntercept', 'RescaleSlope', 'NumberOfSlices', 'NumberOfTimeSlices',
    'ImageIndex', 'DataSetTrailingPadding',
    # the frames of a multi-frame image: their order, their positions and their scaling
    'EnergyWindowVector', 'DetectorVector', 'PhaseVector', 'RotationVector', 'RRIntervalVector',
    'TimeSlotVector', 'SliceVector', 'AngularViewVector', 'TimeSliceVector',
    'StackID', 'InStackPositionNumber', 'DimensionIndexValues', 'DimensionOrganizationSequence',
    'DimensionIndexSequence', 'DimensionOrganizationType', 'GridFrameOffsetVector', 'DoseGridScaling',
]

# multi-frame images: the functional groups, and those that are given by the elements of
# their item
FUNCTIONAL_GROUPS = ('SharedFunctionalGroupsSequence', 'PerFrameFunctionalGroupsSequence')
HOISTED_GROUPS = (
    'PixelMeasuresSequence', 'FrameContentSequence', 'PlanePositionSequence', 'PlaneOrientationSequence',
    'PixelValueTransformationSequence', 'FrameVOILUTSequence', 'PETFrameCorrectionFactorsSequence',
    'UnassignedSharedConvertedAttributesSequence', 'UnassignedPerFrameConvertedAttributesSequence',
)


def tag_string(tag):
    return '(%04X,%04X)' % (int(tag) >> 16, int(tag) & 0xFFFF)


def dictionary_entry(tag):
    """(VR, value multiplicity, keyword) of a standard element that is not one of a
    repeating group, None for all others."""
    entry = DicomDictionary.get(int(tag))
    if entry is None or not entry[4]:
        return None
    return IMPLICIT_VR.get(entry[0], entry[0]), entry[1], entry[4]


def json_key(tag):
    entry = dictionary_entry(tag)
    return entry[2] if entry else tag_string(tag)


def stored_elements(ds, little_endian=True, implicit=False):
    """The elements of a data set as (tag, VR, element of pydicom, bytes, size): the bytes
    of the value as they are stored (None: of a sequence, or not known), swapped to little
    endian for the binary value representations, and the size of the value in bytes."""
    result = []
    for tag in sorted(ds.keys()):
        raw = ds.get_item(tag)
        stored = raw.value if isinstance(raw, RawDataElement) and isinstance(raw.value, bytes) else None
        elem = ds[tag]
        vr = elem.VR
        if vr != 'SQ' and stored is not None:
            # a private element of a data set in implicit VR has no value representation
            # libmedio knows, and one stored as UN is not given another one
            file_vr = raw.VR
            if file_vr == 'UN' or (file_vr is None and tag.is_private and not tag.is_private_creator):
                vr = 'UN'
        if vr == 'SQ':
            size = 0
            for item in elem.value:
                size += sum(e[4] for e in stored_elements(item, little_endian, implicit))
            result.append((tag, vr, elem, None, size))
            continue
        if stored is None:
            value = elem.value
            stored = bytes(value) if isinstance(value, (bytes, bytearray)) else None
        if stored is not None and not little_endian and BINARY_VR.get(vr, 1) > 1:
            width = BINARY_VR[vr]
            if len(stored) % width == 0:
                stored = b''.join(stored[i:i + width][::-1] for i in range(0, len(stored), width))
        result.append((tag, vr, elem, stored, len(stored) if stored is not None else 0))
    return result


def plain_value(vr, elem, stored, multiple, little_endian=True, implicit=False):
    """The JSON value of an element; (False, None) if it has to be given by its bytes."""
    if vr == 'SQ':
        return True, [dataset_json(item, little_endian, implicit) for item in elem.value]
    if vr in BINARY_VR:
        return False, None
    value = elem.value
    if value is None or (not isinstance(value, (int, float)) and len(str(value)) == 0 and elem.VM == 0):
        return True, None
    values = list(value) if elem.VM > 1 else [value]

    def one_or_array(items):
        return items if (multiple or len(items) != 1) else items[0]

    if vr in NUMBER_VR:
        numbers = []
        for v in values:
            if vr in ('FL', 'FD'):
                v = float(v)
                if not math.isfinite(v):
                    return False, None
            else:
                v = int(v)
                if abs(v) > MAX_JSON_INTEGER:
                    return False, None
            numbers.append(v)
        return True, one_or_array(numbers)
    if vr == 'AT':
        return True, one_or_array([tag_string(v) for v in values])
    if vr in SINGLE_TEXT_VR:
        text = str(value).rstrip(' \0')
        if vr == 'UR':
            text = text.strip()
        return True, (text if text else None)

    texts = [str(v).strip(' \0') for v in values]
    if len(texts) == 1 and not texts[0]:
        return True, None
    if vr in ('DS', 'IS'):
        pattern = r'[+-]?[0-9]+' if vr == 'IS' else r'[+-]?([0-9]+\.?[0-9]*|\.[0-9]+)([eE][+-]?[0-9]+)?'
        if all(re.fullmatch(pattern, t) for t in texts):
            numbers = [int(t) if vr == 'IS' else float(t) for t in texts]
            if all(math.isfinite(n) and (vr == 'DS' or abs(n) <= MAX_JSON_INTEGER) for n in numbers):
                return True, one_or_array(numbers)
    return True, one_or_array(texts)


def packed(vr, elem):
    """The bytes (little endian) of the binary numbers of an element."""
    values = list(elem.value) if elem.VM > 1 else [elem.value]
    return b''.join(struct.pack(NUMBER_VR[vr], v) for v in values)


def element_json(tag, vr, elem, stored, little_endian=True, implicit=False):
    entry = dictionary_entry(tag)
    ok, value = plain_value(vr, elem, stored, bool(entry) and entry[1] != '1', little_endian, implicit)
    if ok and entry and entry[0] == vr:
        return value
    if ok:
        return {'vr': vr, 'Value': value}
    if stored is None:
        stored = packed(vr, elem)
    return {'vr': vr, 'InlineBinary': base64.b64encode(stored).decode('ascii')}


def dataset_json(ds, little_endian=None, implicit=None):
    """All elements of a data set as JSON object."""
    if little_endian is None:
        little_endian = bool(getattr(ds, 'original_encoding', (None, True))[1] is not False)
    if implicit is None:
        implicit = bool(getattr(ds, 'original_encoding', (False, None))[0])
    return {json_key(tag): element_json(tag, vr, elem, stored, little_endian, implicit)
            for tag, vr, elem, stored, _ in stored_elements(ds, little_endian, implicit)}


# ---------------------------------------------------------------------------------------
# the sections of a series

def is_layout(tag):
    """Elements that are never part of a section."""
    group, element = int(tag) >> 16, int(tag) & 0xFFFF
    if element == 0 or group in (0x0002, 0x7FE0) or (group & 0xFF01) in (0x5000, 0x6000):
        return True
    entry = dictionary_entry(tag)
    return bool(entry) and entry[2] in LAYOUT


def is_represented(elem):
    """True if libmedio gives the value of the element of one of its attributes as that
    attribute: it has a value of the kind of the attribute. A code sequence with more than
    the code (other items, other elements) is kept."""
    if elem.VR == 'SQ':
        return (len(elem.value) == 1 and all(e.keyword in CODE_FIELDS for e in elem.value[0]) and
                any(str(elem.value[0].get(field, '')).strip() for field in CODE_FIELDS))
    values = [str(v).strip(' \0') for v in (elem.value if elem.VM > 1 else [elem.value]) if v is not None]
    if not any(values):
        return False
    if elem.VR in ('DS', 'IS'):
        try:
            return math.isfinite(float(values[0]))
        except ValueError:
            return False
    if elem.VR == 'DA':
        digits = values[0].replace('.', '').replace('-', '')
        try:
            return bool(re.fullmatch(r'\d{8}', digits)) and bool(datetime.date(int(digits[:4]), int(digits[4:6]),
                                                                             int(digits[6:])))
        except ValueError:
            return False
    if elem.VR == 'DT':
        match = re.fullmatch(r'(\d{4})(\d{2})(\d{2})(\d{2})(\d{2})(\d{2})?(\.\d{1,6})?([+-]\d{4})?', values[0])
        if not match:
            return False
        try:
            datetime.datetime(int(match.group(1)), int(match.group(2)), int(match.group(3)), int(match.group(4)),
                              int(match.group(5)), int(match.group(6) or 0))
        except ValueError:
            return False
        return True
    return True


def without_attributes(ds, entries, keywords):
    """Removes the elements of attributes from the JSON object of a data set."""
    for keyword in keywords:
        if keyword in ds and keyword in entries and is_represented(ds[keyword]):
            del entries[keyword]


def frame_dataset(ds, frame):
    """The elements of a frame of a multi-frame image with functional groups, as those of
    an image (see above); the data set itself for all other images."""
    if not any(keyword in ds for keyword in FUNCTIONAL_GROUPS):
        return ds

    result = pydicom.Dataset()

    def take(source, tag):
        # (the element as it was read, with the value representation of the file)
        result[tag] = source.get_item(tag)

    for tag in ds.keys():
        if pydicom.datadict.keyword_for_tag(tag) not in FUNCTIONAL_GROUPS:
            take(ds, tag)
    groups = [ds.SharedFunctionalGroupsSequence[0]] if 'SharedFunctionalGroupsSequence' in ds else []
    if 'PerFrameFunctionalGroupsSequence' in ds:
        groups.append(ds.PerFrameFunctionalGroupsSequence[frame])
    for group in groups:
        for tag in group.keys():
            if pydicom.datadict.keyword_for_tag(tag) in HOISTED_GROUPS and len(group[tag].value) > 0:
                item = group[tag].value[0]
                for nested in item.keys():
                    take(item, nested)
            else:
                take(group, tag)
    return result


def image_entries(path, frame=None):
    """The elements of an image that can be part of a section: key -> (comparable form,
    JSON value, size), and the data set. frame: the frame (from 0) of a multi-frame image."""
    ds = pydicom.dcmread(path, stop_before_pixels=True)
    little_endian = ds.original_encoding[1] is not False
    implicit = bool(ds.original_encoding[0])
    if frame is not None:
        ds = frame_dataset(ds, frame)
    entries = {}
    for tag, vr, elem, stored, size in stored_elements(ds, little_endian, implicit):
        if is_layout(tag):
            continue
        value = element_json(tag, vr, elem, stored, little_endian, implicit)
        entries[json_key(tag)] = (json.dumps([vr, value], sort_keys=True), value, size)
    return entries, ds


def common(images, keys, max_size):
    """The entries with these keys that all images have with the same value."""
    result = {}
    for key in keys:
        first = images[0].get(key)
        if first is not None and first[2] <= max_size and all(image.get(key, (None,))[0] == first[0]
                                                              for image in images):
            result[key] = first[1]
    return result


def strip_attributes(section, ds, with_main):
    """Removes the attributes of libmedio from a section; ds is an image of it."""
    without_attributes(ds, section, FRAME_ATTRIBUTES + (MAIN_ATTRIBUTES if with_main else []))
    if not with_main:
        return
    for sequence, keywords in SEQUENCE_ATTRIBUTES.items():
        if sequence not in section or sequence not in ds or len(ds[sequence].value) == 0:
            continue
        items = section[sequence]
        without_attributes(ds[sequence].value[0], items[0], keywords)
        if len(items) == 1 and not items[0]:
            del section[sequence]


def sections(volumes):
    """The section "DICOM" of the main attributes and of the attributes of every volume of
    a series; volumes: the files of every volume, or for the frames of multi-frame images
    (file, frame from 0)."""
    images = [[image_entries(*path) if isinstance(path, tuple) else image_entries(path) for path in files]
              for files in volumes]
    every = [entries for volume in images for entries, _ in volume]
    keys = sorted(set(key for entries in every for key in entries))

    main = common(every, keys, MAX_MAIN_SIZE)
    frames = []
    for volume in images:
        section = common([entries for entries, _ in volume], [key for key in keys if key not in main],
                         MAX_FRAME_SIZE)
        strip_attributes(section, volume[0][1], False)
        frames.append(section)
    strip_attributes(main, images[0][0][1], True)
    return main, frames


def slices(volumes):
    """The elements of the slices of every volume (given as for sections()) that are not
    the same in all of its slices: a list with an object per slice, which holds its frame
    attributes among them and the other ones as section "DICOM"; None for a volume whose
    slices have no such elements."""
    images = [[image_entries(*path) if isinstance(path, tuple) else image_entries(path) for path in files]
              for files in volumes]
    every = [entries for volume in images for entries, _ in volume]
    keys = sorted(set(key for entries in every for key in entries))
    main = common(every, keys, MAX_MAIN_SIZE)

    result = []
    for volume in images:
        shared = common([entries for entries, _ in volume], [key for key in keys if key not in main], MAX_FRAME_SIZE)
        objects = []
        for entries, ds in volume:
            own = {key: entry[1] for key, entry in entries.items()
                   if key not in main and key not in shared and entry[2] <= MAX_SLICE_SIZE}
            slice_object = {}
            for keyword in FRAME_ATTRIBUTES:
                if keyword in own and is_represented(ds[keyword]):
                    slice_object[keyword] = own.pop(keyword)
            if own:
                slice_object['DICOM'] = own
            objects.append(slice_object)
        result.append(objects if any(objects) else None)
    return result


if __name__ == '__main__':
    target = sys.argv[1]
    if os.path.isdir(target):
        names = sorted(os.path.join(target, name) for name in os.listdir(target))
        print(json.dumps(sections([names])[0], indent=1, ensure_ascii=False, sort_keys=True))
    else:
        print(json.dumps(dataset_json(pydicom.dcmread(target, stop_before_pixels=True)), indent=1,
                         ensure_ascii=False, sort_keys=True))
