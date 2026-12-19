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

"""Generate the expected values (<file>.json) of the test data files.

The data files are read with nibabel (https://nipy.org/nibabel) as an
independent implementation, so that libmedio is not validated against
itself. See ../README.md for the layout of the test data.

Without arguments, the expected values of all data files which do not have
a <file>.json yet are generated. Files can also be given explicitly (path
relative to the test data directory or absolute). With --check, the
expected values of all generated files are compared with the existing
<file>.json files instead (used by the CI).

Supported formats:
  ecat/   ECAT7 image files (file types Image8/16, Volume8/16)
  nifti/  single file NIfTI-1/NIfTI-2 (.nii, .nii.gz) and header/image
          pairs (directory holding <name>.hdr and <name>.img)
  raw/    raw voxel data, described by the "layout" entry of the file in
          datasets.json (dims, data_type, byte_order)
  dicom/  DICOM image series (directory holding the slices of one series),
          read with pydicom
  interfile/  Interfile 3.3 images: a single file holding header and data,
          or a directory holding the header (.hdr, STIR: .hv) and the data file it names;
          Siemens reconstructions: a directory holding the main header (.mhdr)
          and the image headers and data files of its data sets

The ECAT7 and DICOM files also get the expected format independent header attributes
of libmedio ("attributes": DICOM keywords with the units of DICOM, see
src/CMedIOHeaderDictionary.h), converted here from the header values read by nibabel
and pydicom. The DICOM series also get the other elements of their images
("dicom_section": the section "DICOM" of the main attributes and of the attributes of
the frames), made with pydicom by ../../dicom/data/dicom_section.py.
"""

import argparse
import datetime
import json
import math
import os
import re
import sys

import numpy as np
import nibabel as nib
from nibabel import ecat
from nibabel.volumeutils import array_from_file

DATA_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# entries of a format directory which are no data files
NON_DATA_FILES = ('PLACEHOLDER.md', 'README.md')

ECAT_BLOCK_SIZE = 512

# ECAT7 file types holding image sub headers
ECAT7_IMAGE_FILE_TYPES = (2, 6, 7, 10)  # Image16, Volume8, Volume16, Image8

# ECAT7 data types stored in little endian (VAX) byte order
ECAT7_VAX_DATA_TYPES = (2, 3, 4)


def number(value):
    # convert numpy scalars to plain JSON numbers
    value = np.asarray(value).item()
    return value if isinstance(value, int) else float(value)


def stats(raw):
    # statistics of stored (unscaled) voxel values
    if np.issubdtype(raw.dtype, np.integer):
        raw_sum = int(raw.astype(np.int64).sum())
    else:
        raw_sum = float(raw.astype(np.float64).sum())
    return {'raw_min': number(raw.min()), 'raw_max': number(raw.max()), 'raw_sum': raw_sum}


#------------------------------------------------------------------------------
# format independent header attributes (see src/CMedIOHeaderDictionary.h and CMedIOHeaderMapping.h)

def float32_number(value, factor=1.0):
    """Value of a float32 field: the shortest decimal number giving the float32;
    converted with a factor, rounded to the precision of a float32 (7 significant digits)."""
    shortest = float(np.format_float_scientific(np.float32(value), unique=True))
    return shortest if factor == 1.0 else float(f'{shortest * factor:.7g}')


def iso_utc(unix_seconds):
    return datetime.datetime.fromtimestamp(unix_seconds, datetime.timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ')


def date_of_unix_time(unix_seconds):
    """Date of the nearest midnight UTC."""
    days = math.floor((unix_seconds + 43200) / 86400)
    return (datetime.date(1970, 1, 1) + datetime.timedelta(days=days)).isoformat()


def put(attributes, key, value):
    if value is not None and value != '' and value != []:
        attributes[key] = value


# ECAT7 patient orientation -> DICOM patient position
ECAT7_POSITIONS = {0: 'FFP', 1: 'HFP', 2: 'FFS', 3: 'HFS', 4: 'FFDR', 5: 'HFDR', 6: 'FFDL', 7: 'HFDL'}

# ECAT7 data units -> DICOM units
ECAT7_UNITS = {'bq/cc': 'BQML', 'bq/ml': 'BQML', 'ecat counts': 'CNTS', 'counts': 'CNTS', '1/cm': '1CM'}


# names of the elements in the DICOM code meanings of the radionuclides (e.g.
# "^18^Fluorine", context groups 18 and 4020 of DICOM PS3.16) by chemical symbol:
# the radionuclides of PET and their generators
ELEMENTS = {'C': 'Carbon', 'N': 'Nitrogen', 'O': 'Oxygen', 'F': 'Fluorine', 'Na': 'Sodium', 'Sc': 'Scandium',
            'Ti': 'Titanium', 'Mn': 'Manganese', 'Co': 'Cobalt', 'Cu': 'Copper', 'Ga': 'Gallium', 'Ge': 'Germanium',
            'As': 'Arsenic', 'Br': 'Bromine', 'Rb': 'Rubidium', 'Y': 'Yttrium', 'Zr': 'Zirconium',
            'Tc': 'Technetium', 'I': 'Iodine', 'La': 'Lanthanum', 'Tb': 'Terbium'}


def radionuclide_code(isotope):
    """RadionuclideCodeSequence (only the code meaning, e.g. "^18^Fluorine") of an
    ECAT7 isotope name ("F-18", "18F", "Tc-99m"), None for other text."""
    match = (re.fullmatch(r'(?P<symbol>[A-Za-z]{1,2})[\s_-]*(?P<mass>\d{1,3}m?)', isotope) or
             re.fullmatch(r'(?P<mass>\d{1,3}m?)[\s_-]*(?P<symbol>[A-Za-z]{1,2})', isotope))
    if not match:
        return None
    symbol = match.group('symbol').capitalize()
    if symbol not in ELEMENTS:
        raise ValueError(f'element of the isotope {isotope} is missing in ELEMENTS')
    return {'CodeMeaning': f"^{int(match.group('mass').rstrip('m'))}{'m' if match.group('mass').endswith('m') else ''}"
                           f"^{ELEMENTS[symbol]}"}


# ECAT7 reconstruction type of the image sub header -> name of the reconstruction method
# (0, filtered back projection, is also the value of a header that does not give the
# type: no attribute)
ECAT7_RECON_TYPES = {2: 'RAMP', 3: 'FAVOR', 4: 'SSRB', 5: 'MSRB', 6: 'FORE', 7: 'OSEM'}

# ECAT7 acquisition type of the main header of an image (file types 2, 6, 7 and 10)
# -> first value of the DICOM series type
ECAT7_SERIES_TYPES = {3: 'STATIC', 4: 'DYNAMIC', 5: 'GATED'}
ECAT7_IMAGE_FILE_TYPES = (2, 6, 7, 10)


def ecat7_attributes(hdr, subheaders):
    """Attributes of an ECAT7 main header and its image sub headers (units of
    ECAT7: height in cm, weight in kg, age in years, half life in s, dosage in
    Bq, thresholds in keV, times as Unix time)."""
    def text(field):
        return hdr[field].item().decode('latin-1').rstrip('\0').strip()

    def positive(field, factor=1.0):
        value = float(hdr[field])
        return float32_number(value, factor) if value > 0 else None

    m = {}
    put(m, 'PatientName', text('patient_name'))
    put(m, 'PatientID', text('patient_id'))
    birth = int(np.int32(hdr['patient_birth_date']))
    put(m, 'PatientBirthDate', date_of_unix_time(birth) if birth else None)
    sex = text('patient_sex')
    put(m, 'PatientSex', sex if sex in ('M', 'F') else None)
    age = float(hdr['patient_age'])
    put(m, 'PatientAge', f'{round(age):03d}Y' if age > 0 else None)
    put(m, 'PatientSize', positive('patient_height', 0.01))
    put(m, 'PatientWeight', positive('patient_weight'))
    put(m, 'PatientPosition', ECAT7_POSITIONS.get(int(hdr['patient_orientation'])))
    put(m, 'StudyDescription', text('study_description'))
    put(m, 'InstitutionName', text('facility_name'))
    put(m, 'ReferringPhysicianName', text('physician_name'))
    put(m, 'OperatorsName', [text('operator_name')] if text('operator_name') else None)
    put(m, 'ManufacturerModelName', str(int(hdr['system_type'])) if int(hdr['system_type']) != 0 else None)
    put(m, 'DeviceSerialNumber', text('serial_number'))
    put(m, 'AcquisitionDateTime', iso_utc(int(hdr['scan_start_time'])) if int(hdr['scan_start_time']) else None)
    put(m, 'Radiopharmaceutical', text('radiopharmaceutical'))
    put(m, 'RadiopharmaceuticalStartDateTime', iso_utc(int(hdr['dose_start_time'])) if int(hdr['dose_start_time']) else None)
    put(m, 'RadionuclideTotalDose', positive('dosage'))
    put(m, 'RadionuclideHalfLife', positive('isotope_halflife'))
    put(m, 'RadionuclidePositronFraction', positive('branching_fraction'))
    put(m, 'RadionuclideCodeSequence', radionuclide_code(text('isotope_name')))
    put(m, 'EnergyWindowLowerLimit', int(hdr['lwr_true_thres']) if int(hdr['lwr_true_thres']) > 0 else None)
    put(m, 'EnergyWindowUpperLimit', int(hdr['upr_true_thres']) if int(hdr['upr_true_thres']) > 0 else None)
    series_type = ECAT7_SERIES_TYPES.get(int(hdr['acquisition_type']))
    put(m, 'SeriesType', [series_type, 'IMAGE']
        if series_type and int(hdr['file_type']) in ECAT7_IMAGE_FILE_TYPES else None)
    # data units as text or as DICOM code (e.g. "BQML" written by ROVER)
    units = text('data_units')
    put(m, 'Units', ECAT7_UNITS.get(units.lower(), units if re.fullmatch('[A-Z0-9]{1,16}', units) else None))
    # diameter of the reconstruction (mm): the transaxial field of view (cm) of the
    # scanner divided by the zoom of the frames (not without a zoom, with different
    # zooms, or if it is just the width of the images, which says nothing)
    fov = float(hdr['transaxial_fov'])
    zooms = set(float(sh['recon_zoom']) for sh in subheaders)
    widths = set(int(sh['x_dimension']) * float(sh['x_pixel_size']) for sh in subheaders)
    if fov > 0 and len(zooms) == 1 and min(zooms) > 0:
        diameter = fov / min(zooms)
        if not (len(widths) == 1 and abs(diameter - min(widths)) <= 1e-5 * diameter):
            put(m, 'ReconstructionDiameter', float32_number(fov, 10.0 / min(zooms)))

    frames = []
    for sh in subheaders:
        f = {}
        put(f, 'ActualFrameDuration', int(sh['frame_duration']) if int(sh['frame_duration']) > 0 else None)
        put(f, 'DecayFactor', float32_number(sh['decay_corr_fctr']) if float(sh['decay_corr_fctr']) > 0 else None)
        put(f, 'ReconstructionMethod', ECAT7_RECON_TYPES.get(int(sh['recon_type'])))
        frames.append(f)

    return {'main': m, 'frames': frames}


def dicom_date(value):
    s = str(value)
    return f'{s[0:4]}-{s[4:6]}-{s[6:8]}' if len(s) == 8 else None


def dicom_time(value):
    """DICOM TM "hhmmss[.ffffff]" -> "hh:mm:ss[.ffffff]" (a zero fraction is left out)."""
    s = str(value)
    if len(s) < 6:
        return None
    t = f'{s[0:2]}:{s[2:4]}:{s[4:6]}'
    if '.' in s and int(s.split('.')[1] or 0) != 0:
        t += '.' + s.split('.')[1].rstrip('0')
    return t


def dicom_date_time(date, time, offset=None):
    """ISO 8601 date and time of a DICOM date and time (time zone only if the
    DICOM data has one)."""
    if not date or not time:
        return None
    dt = f'{dicom_date(date)}T{dicom_time(time)}'
    if offset:
        o = str(offset)
        dt += f'{o[0]}{o[1:3]}:{o[3:5]}'
    return dt


def dicom_attributes(slices_of_frames):
    """Attributes of a DICOM series: main values of the first slice, frame values
    of the first slice of every frame."""
    d = slices_of_frames[0][0]

    def text(keyword):
        value = d.get(keyword)
        return str(value).strip() if value is not None else None

    def num(keyword, ds=d):
        value = ds.get(keyword)
        return float(value) if value is not None and str(value) != '' else None

    def strings(keyword):
        value = d.get(keyword)
        if value is None or str(value) == '':
            return None
        return [str(v) for v in value] if isinstance(value, (list, tuple)) or hasattr(value, '__iter__') and not isinstance(value, str) else [str(value)]

    def code(item):
        if item is None:
            return None
        c = {k: str(item.get(k)) for k in ('CodeValue', 'CodingSchemeDesignator', 'CodingSchemeVersion', 'CodeMeaning')
             if item.get(k) is not None and str(item.get(k)) != ''}
        return c or None

    offset = d.get('TimezoneOffsetFromUTC')
    m = {}
    for keyword in ('PatientName', 'PatientID', 'PatientSex', 'PatientAge', 'PatientPosition',
                    'StudyInstanceUID', 'SeriesInstanceUID', 'FrameOfReferenceUID', 'StudyID', 'AccessionNumber',
                    'StudyDescription', 'SeriesDescription', 'InstitutionName', 'ReferringPhysicianName',
                    'RequestingPhysician', 'Manufacturer', 'ManufacturerModelName', 'DeviceSerialNumber',
                    'Units', 'DecayCorrection', 'ReconstructionMethod', 'AttenuationCorrectionMethod',
                    'ScatterCorrectionMethod', 'RandomsCorrectionMethod', 'TimezoneOffsetFromUTC'):
        put(m, keyword, text(keyword))
    put(m, 'PatientBirthDate', dicom_date(d.get('PatientBirthDate', '')))
    put(m, 'PatientSize', num('PatientSize'))
    put(m, 'PatientWeight', num('PatientWeight'))
    put(m, 'SeriesNumber', num('SeriesNumber'))
    put(m, 'OperatorsName', strings('OperatorsName'))
    put(m, 'SoftwareVersions', strings('SoftwareVersions'))
    put(m, 'CorrectedImage', strings('CorrectedImage'))
    put(m, 'SeriesType', strings('SeriesType'))
    put(m, 'ConvolutionKernel', strings('ConvolutionKernel'))
    put(m, 'AxialAcceptance', num('AxialAcceptance'))
    put(m, 'AcquisitionDateTime', dicom_date_time(d.get('AcquisitionDate'), d.get('AcquisitionTime'), offset))

    rs = d.get('RadiopharmaceuticalInformationSequence')
    if rs:
        r = rs[0]
        put(m, 'Radiopharmaceutical', str(r.get('Radiopharmaceutical', '')).strip())
        put(m, 'RadiopharmaceuticalRoute', str(r.get('RadiopharmaceuticalRoute', '')).strip())
        put(m, 'RadionuclideTotalDose', num('RadionuclideTotalDose', r))
        put(m, 'RadionuclideHalfLife', num('RadionuclideHalfLife', r))
        put(m, 'RadionuclidePositronFraction', num('RadionuclidePositronFraction', r))
        start = r.get('RadiopharmaceuticalStartDateTime')
        if start:
            s = str(start)
            put(m, 'RadiopharmaceuticalStartDateTime', dicom_date_time(s[0:8], s[8:], offset))
        else:
            # start time on the day of the acquisition
            put(m, 'RadiopharmaceuticalStartDateTime',
                dicom_date_time(d.get('AcquisitionDate'), r.get('RadiopharmaceuticalStartTime'), offset))
        put(m, 'RadionuclideCodeSequence', code(r.RadionuclideCodeSequence[0]) if r.get('RadionuclideCodeSequence') else None)
        put(m, 'RadiopharmaceuticalCodeSequence',
            code(r.RadiopharmaceuticalCodeSequence[0]) if r.get('RadiopharmaceuticalCodeSequence') else None)

    ew = d.get('EnergyWindowRangeSequence')
    if ew:
        put(m, 'EnergyWindowLowerLimit', num('EnergyWindowLowerLimit', ew[0]))
        put(m, 'EnergyWindowUpperLimit', num('EnergyWindowUpperLimit', ew[0]))

    frames = []
    for slices in slices_of_frames:
        f = {}
        put(f, 'ActualFrameDuration', num('ActualFrameDuration', slices[0]))
        put(f, 'DecayFactor', num('DecayFactor', slices[0]))
        put(f, 'DeadTimeFactor', num('DeadTimeFactor', slices[0]))
        put(f, 'ScatterFractionFactor', num('ScatterFractionFactor', slices[0]))
        frames.append(f)

    return {'main': m, 'frames': frames}


#------------------------------------------------------------------------------
# ECAT7

def ecat7_matrix_index(matrix_id):
    # decode an ECAT7 matrix id (as defined by the ECAT7 file format)
    return {
        'frame': matrix_id & 0x1FF,
        'plane': ((matrix_id >> 16) & 0xFF) + (((matrix_id >> 9) & 0x3) << 8),
        'gate': (matrix_id >> 24) & 0x3F,
        'bed': (matrix_id >> 12) & 0xF,
        'data': ((matrix_id >> 9) & 0x4) | ((matrix_id >> 30) & 0x3),
    }


def expected_ecat(path, file_info):
    img = ecat.load(path)
    hdr = img.header
    sub = img.get_subheaders()
    mlist = img.get_mlist()

    file_type = int(hdr['file_type'])
    if file_type not in ECAT7_IMAGE_FILE_TYPES:
        raise ValueError(f'ECAT7 file type {file_type} is not supported by this script, '
                         'please write the expected values by hand')

    expected = {
        'generator': f'nibabel {nib.__version__}',
        'format': 'ecat7',
        'main_header': {
            'file_type': file_type,
            'num_frames': int(hdr['num_frames']),
            'num_planes': int(hdr['num_planes']),
            'calibration_factor': number(hdr['ecat_calibration_factor']),
            'data_units': hdr['data_units'].item().decode('latin-1').rstrip('\0 '),
        },
        'matrices': [],
    }

    for i, entry in enumerate(mlist):
        if entry[0] <= 0:
            continue

        sh = sub.subheaders[i]
        code = int(sh['data_type'])
        dtype = np.dtype(ecat.data_type_codes.dtype[code])
        dtype = dtype.newbyteorder('<' if code in ECAT7_VAX_DATA_TYPES else '>')
        shape = (int(sh['x_dimension']), int(sh['y_dimension']), int(sh['z_dimension']))

        # stored voxel values without any scaling or reorientation
        raw = array_from_file(shape, dtype, sub.fileobj, offset=int(entry[1]) * ECAT_BLOCK_SIZE)

        matrix = ecat7_matrix_index(int(entry[0]))
        matrix.update({
            'data_type': code,
            'dims': list(shape),
            'pixel_size_cm': [number(sh['x_pixel_size']), number(sh['y_pixel_size']), number(sh['z_pixel_size'])],
            'scale_factor': number(sh['scale_factor']),
            'frame_start_time_ms': int(sh['frame_start_time']),
            'frame_duration_ms': int(sh['frame_duration']),
        })
        matrix.update(stats(raw))
        expected['matrices'].append(matrix)

    image_subheaders = [sub.subheaders[i] for i, entry in enumerate(mlist) if entry[0] > 0]
    expected['attributes'] = ecat7_attributes(hdr, image_subheaders)

    return expected


#------------------------------------------------------------------------------
# NIfTI

def expected_nifti(path, file_info):
    if os.path.isdir(path):
        # header/image pair stored in a dataset directory
        headers = [f for f in os.listdir(path) if f.endswith('.hdr')]
        if len(headers) != 1:
            raise ValueError('a NIfTI pair directory has to contain exactly one .hdr file')
        img = nib.load(os.path.join(path, headers[0]))
        if type(img) not in (nib.Nifti1Pair, nib.Nifti2Pair):
            raise ValueError('not a NIfTI-1/NIfTI-2 header/image pair')
        fmt = 'nifti2-pair' if isinstance(img, nib.Nifti2Pair) else 'nifti1-pair'
    else:
        img = nib.load(path)
        if type(img) not in (nib.Nifti1Image, nib.Nifti2Image):
            raise ValueError('not a single file NIfTI-1/NIfTI-2 file')
        fmt = 'nifti2' if isinstance(img, nib.Nifti2Image) else 'nifti1'

    hdr = img.header
    ndim = int(hdr['dim'][0])

    expected = {
        'generator': f'nibabel {nib.__version__}',
        'format': fmt,
        'header': {
            'dim': [int(v) for v in hdr['dim'][:ndim + 1]],
            'pixdim': [number(v) for v in hdr['pixdim'][:ndim + 1]],
            'datatype': int(hdr['datatype']),
            'bitpix': int(hdr['bitpix']),
            # nibabel moves the scaling into the data object on load
            'scl_slope': number(img.dataobj.slope),
            'scl_inter': number(img.dataobj.inter),
            'qform_code': int(hdr['qform_code']),
            'sform_code': int(hdr['sform_code']),
            'quatern': [number(hdr['quatern_b']), number(hdr['quatern_c']), number(hdr['quatern_d'])],
            'qoffset': [number(hdr['qoffset_x']), number(hdr['qoffset_y']), number(hdr['qoffset_z'])],
            'srow': [[number(v) for v in hdr[f'srow_{axis}']] for axis in 'xyz'],
            'xyzt_units': int(hdr['xyzt_units']),
            'byte_order': 'big' if hdr.endianness == '>' else 'little',
        },
        'volumes': [],
    }

    # stored (unscaled) voxel values per 3D volume
    raw = np.asanyarray(img.dataobj.get_unscaled())
    volumes = raw.reshape(raw.shape[:3] + (-1,), order='F') if raw.ndim > 3 else raw[..., np.newaxis]
    for v in range(volumes.shape[3]):
        expected['volumes'].append(stats(volumes[..., v]))

    return expected


#------------------------------------------------------------------------------
# raw voxel data

RAW_DATA_TYPES = ('uint8', 'int8', 'uint16', 'int16', 'uint32', 'int32', 'float32', 'float64')


def expected_raw(path, file_info):
    layout = file_info.get('layout')
    if not layout:
        raise ValueError('raw files need a "layout" entry (dims, data_type, byte_order) in datasets.json')
    if layout.get('data_type') not in RAW_DATA_TYPES:
        raise ValueError(f'unsupported raw data type {layout.get("data_type")} (supported: {", ".join(RAW_DATA_TYPES)})')

    dtype = np.dtype(layout['data_type']).newbyteorder('>' if layout.get('byte_order') == 'big' else '<')
    dims = [int(d) for d in layout['dims']]
    size = os.path.getsize(path)
    if size != int(np.prod(dims)) * dtype.itemsize:
        raise ValueError(f'file size {size} does not match the layout {dims} x {dtype.itemsize} bytes')

    # first dimension varies fastest
    raw = np.fromfile(path, dtype=dtype).reshape(dims, order='F')
    volumes = raw.reshape(raw.shape[:3] + (-1,), order='F') if raw.ndim > 3 else raw[..., np.newaxis]

    return {
        'generator': f'numpy {np.__version__}',
        'format': 'raw',
        'layout': layout,
        'volumes': [stats(volumes[..., v]) for v in range(volumes.shape[3])],
    }


#------------------------------------------------------------------------------
# DICOM

def dicom_volumes(path):
    """Read a DICOM image series and return (frames, normal): per frame the list of
    slices, sorted by their position along the slice normal (voxel index order:
    column, row, slice), and the slice normal."""
    import pydicom

    files = sorted(os.path.join(path, f) for f in os.listdir(path) if not f.startswith('.'))
    dcs = [pydicom.dcmread(f) for f in files]
    if len({d.SeriesInstanceUID for d in dcs}) != 1:
        raise ValueError('a DICOM directory has to contain exactly one series')

    iop = np.array([float(v) for v in dcs[0].ImageOrientationPatient])
    normal = np.cross(iop[:3], iop[3:])

    # the frame of a slice: from its Image Index (PET: (time slice - 1) * Number of
    # Slices + slice), otherwise from its Frame Reference Time; with continuous bed
    # motion every slice has its own Frame Reference Time and Actual Frame Duration
    def frame_of(d):
        if 'ImageIndex' in d and 'NumberOfSlices' in d:
            return (int(d.ImageIndex) - 1) // int(d.NumberOfSlices)
        return float(d.get('FrameReferenceTime', 0))

    frames = {}
    for d in dcs:
        frames.setdefault(frame_of(d), []).append(d)
    return [sorted(frames[t], key=lambda d: float(np.dot(normal, [float(v) for v in d.ImagePositionPatient])))
            for t in sorted(frames)], normal


def expected_dicom(path, file_info):
    import pydicom

    if not os.path.isdir(path):
        raise ValueError('DICOM data has to be stored as directory holding the slices of one series')

    frames, normal = dicom_volumes(path)
    d0 = frames[0][0]
    positions = [float(np.dot(normal, [float(v) for v in d.ImagePositionPatient])) for d in frames[0]]
    spacing = np.diff(positions)

    expected = {
        'generator': f'pydicom {pydicom.__version__}',
        'format': 'dicom',
        'header': {
            'modality': str(d0.Modality),
            'manufacturer': str(d0.get('Manufacturer', '')),
            'model': str(d0.get('ManufacturerModelName', '')),
            'rows': int(d0.Rows),
            'columns': int(d0.Columns),
            'slices': len(frames[0]),
            'frames': len(frames),
            'pixel_spacing_mm': [float(v) for v in d0.PixelSpacing],
            'slice_spacing_mm': float(np.mean(spacing)) if len(spacing) else None,
            'image_orientation': [float(v) for v in d0.ImageOrientationPatient],
            'patient_position': str(d0.get('PatientPosition', '')),
            'units': str(d0.get('Units', '')),
        },
        'frames': [],
    }

    for slices in frames:
        if len(slices) != len(frames[0]):
            raise ValueError('all frames of a DICOM series need the same number of slices')
        raw = np.stack([d.pixel_array for d in slices]).astype(np.float64)
        slope = np.array([float(d.get('RescaleSlope', 1)) for d in slices])[:, None, None]
        inter = np.array([float(d.get('RescaleIntercept', 0)) for d in slices])[:, None, None]
        scaled = raw * slope + inter
        frame = {
            'frame_reference_time_ms': float(slices[0].get('FrameReferenceTime', 0)),
            'frame_duration_ms': int(slices[0].get('ActualFrameDuration', 0)),
            'first_position_mm': [float(v) for v in slices[0].ImagePositionPatient],
            'last_position_mm': [float(v) for v in slices[-1].ImagePositionPatient],
        }
        frame.update(stats(raw.astype(np.int64) if np.all(raw == np.round(raw)) else raw))
        frame.update({'scaled_min': float(scaled.min()), 'scaled_max': float(scaled.max()), 'scaled_sum': float(scaled.sum())})
        expected['frames'].append(frame)

    expected['attributes'] = dicom_attributes(frames)

    # the other elements, as the section "DICOM" of the attributes gives them
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'dicom', 'data'))
    import dicom_section
    main, frame_sections = dicom_section.sections([[d.filename for d in slices] for slices in frames])
    expected['dicom_section'] = {'main': main, 'frames': frame_sections}

    return expected


#------------------------------------------------------------------------------
# Interfile (own parser, as nibabel does not support Interfile)

INTERFILE_NUMBER_FORMATS = {
    ('signed integer', 1): 'i1', ('signed integer', 2): 'i2', ('signed integer', 4): 'i4',
    ('unsigned integer', 1): 'u1', ('unsigned integer', 2): 'u2', ('unsigned integer', 4): 'u4',
    ('short float', 4): 'f4', ('float', 4): 'f4', ('long float', 8): 'f8',
}


def interfile_key(text):
    """The key of an Interfile line in lower case, without the leading '!' (required)
    and '%' (vendor key) and with one space before its indices ("matrix size[1]"
    of Siemens is "matrix size [1]")."""
    key = text.strip().lstrip('!%').strip().lower()
    key = re.sub(r'\s*\[\s*(\d+)\s*\]', r' [\1]', key)
    return ' '.join(key.split())


def interfile_header(path):
    """Parse an Interfile header into a list of (key, value) pairs (see
    interfile_key()), up to the "END OF INTERFILE" key. The headers of Siemens
    reconstructions have no "END OF INTERFILE" key: they end with the file."""
    with open(path, 'rb') as f:
        data = f.read()
    end = data.upper().find(b'!END OF INTERFILE')
    if end < 0 and b'\0' not in data:
        end = len(data)
    if not data.lstrip().upper().startswith(b'!INTERFILE') or end < 0:
        raise ValueError('not an Interfile header')
    entries = []
    for line in data[:end].decode('latin-1').splitlines():
        line = line.split(';', 1)[0] if line.lstrip().startswith(';') else line
        if ':=' not in line:
            continue
        key, value = line.split(':=', 1)
        entries.append((interfile_key(key), value.strip()))
    return entries


def interfile_list(value):
    """The elements of an Interfile list "{a, b, c}"."""
    value = value.strip()
    if not (value.startswith('{') and value.endswith('}')):
        return [value]
    return [element.strip() for element in value[1:-1].split(',')]


def interfile_number(value):
    """True for a number (STIR writes a factor as "quantification units")."""
    try:
        float(value)
        return True
    except ValueError:
        return False


def interfile_planes_reversed(raw, entries):
    """Siemens: compare the minimum and maximum of each plane of the data with the
    "%image info[n]" lists of the header (elements 5 and 7). True if plane k of the
    data is "image info[planes - k]", False if it is "image info[k + 1]", None if
    there is no image info or neither order matches."""
    info = {}
    for key, value in entries:
        match = re.fullmatch(r'image info \[(\d+)\]', key)
        if match:
            info[int(match.group(1))] = interfile_list(value)
    planes = raw.shape[2]
    if sorted(info) != list(range(1, planes + 1)):
        return None
    minima = raw.min(axis=(0, 1)).astype(np.float64)
    maxima = raw.max(axis=(0, 1)).astype(np.float64)

    def matches(order):
        for k, n in enumerate(order):
            if not (math.isclose(minima[k], float(info[n][4]), rel_tol=1e-4, abs_tol=1e-3)
                    and math.isclose(maxima[k], float(info[n][6]), rel_tol=1e-4, abs_tol=1e-3)):
                return False
        return True

    if matches(range(planes, 0, -1)):
        return True
    if matches(range(1, planes + 1)):
        return False
    return None


def stir_signs(orientation, rotation):
    """STIR: LPS = sign * coordinate of STIR per axis for the patient position
    (head_in/supine if not given)."""
    feet_in = orientation.strip().lower() == 'feet_in'
    prone = rotation.strip().lower() == 'prone'
    return [-1.0 if feet_in != prone else 1.0, -1.0 if prone else 1.0, 1.0 if feet_in else -1.0]


def interfile_data_sets(main_header):
    """Siemens: the (image header, data file) of the data sets of a main header
    ("%data set[n] := {0, <image header>, <data file>}"), in the order of n."""
    sets = []
    for key, value in interfile_header(main_header):
        match = re.fullmatch(r'data set \[(\d+)\]', key)
        if match:
            elements = interfile_list(value)
            if len(elements) != 3:
                raise ValueError(f'invalid data set "{value}"')
            sets.append((int(match.group(1)), elements[1], elements[2]))
    directory = os.path.dirname(main_header)
    return [(os.path.join(directory, header), os.path.join(directory, data)) for _, header, data in sorted(sets)]


def expected_interfile(path, file_info):
    main_header = None
    if os.path.isdir(path):
        main_headers = [f for f in os.listdir(path) if f.lower().endswith('.mhdr')]
        headers = [f for f in os.listdir(path) if f.lower().endswith(('.hdr', '.hv'))]
        if len(main_headers) == 1:
            main_header = os.path.join(path, main_headers[0])
        elif len(headers) != 1:
            raise ValueError('an Interfile directory has to contain exactly one .hdr/.hv file or one .mhdr file')
        header_files = [os.path.join(path, headers[0])] if main_header is None else \
            [header for header, _ in interfile_data_sets(main_header)]
    else:
        header_files = [path]

    expected = None
    for header_file in header_files:
        entries = interfile_header(header_file)
        keys = dict(entries)
        siemens = 'sms-mi header name space' in keys
        data_file = keys.get('name of data file', '')
        data_file = os.path.join(os.path.dirname(header_file), data_file) if data_file else header_file
        offset = int(keys.get('data offset in bytes', '0') or 0)
        byte_order = keys.get('imagedata byte order', keys.get('image data byte order', 'BIGENDIAN'))
        byte_order = '>' if byte_order.upper() == 'BIGENDIAN' else '<'
        units = keys.get('units', '')
        if not units and not interfile_number(keys.get('quantification units', '0')):
            units = keys['quantification units']

        # one group per frame group (dynamic data) or a single group (static data)
        groups, current = [], None
        for key, value in entries:
            if key == 'frame group number' or (key == 'matrix size [1]' and current is None):
                current = {}
                groups.append(current)
            if current is not None:
                current[key] = value

        if expected is None:
            expected = {
                'generator': 'own Interfile parser (make_expected.py)',
                'format': 'interfile',
                'header': {
                    'version_of_keys': keys.get('version of keys', ''),
                    'type_of_data': keys.get('type of data', ''),
                    'byte_order': 'big' if byte_order == '>' else 'little',
                    'data_offset': offset,
                    'units': units,
                },
                'frames': [],
            }
            if main_header is not None:
                expected['header']['data_sets'] = [[os.path.basename(h), os.path.basename(d)]
                                                   for h, d in interfile_data_sets(main_header)]

        pos = offset
        for group in groups:
            def value(*names, default=None):
                for name in names:
                    if name in group:
                        return group[name]
                for name in names:
                    if name in keys:
                        return keys[name]
                return default

            # frames of the PET proposal and STIR: "number of time frames" with the keys of
            # every frame given as "key [f]" (only outside of frame groups)
            frames = int(keys.get('number of time frames', 1) or 1) if 'frame group number' not in group else 1
            for f in range(1, frames + 1):
                dims = [int(group[f'matrix size [{i}]']) for i in (1, 2, 3)]
                fmt = INTERFILE_NUMBER_FORMATS[(value('number format', default='').lower(),
                                                int(value('number of bytes per pixel', default=0)))]
                dtype = np.dtype(fmt).newbyteorder(byte_order)
                count = int(np.prod(dims))
                if f'data offset in bytes [{f}]' in keys:
                    pos = int(keys[f'data offset in bytes [{f}]'])
                raw = np.fromfile(data_file, dtype=dtype, count=count, offset=pos)
                if raw.size != count:
                    raise ValueError('Interfile data file too short')
                raw = raw.reshape(dims, order='F')
                pos += count * dtype.itemsize
                frame = {
                    'dims': dims,
                    'number_format': fmt,
                    'pixel_size_mm': [float(group.get(f'scaling factor (mm/pixel) [{i}]',
                                                      group.get(f'scale factor (mm/pixel) [{i}]'))) for i in (1, 2, 3)],
                    'duration_s': float(keys.get(f'image duration (sec) [{f}]', value('image duration (sec)', default=0))),
                    'rescale_slope': float(keys.get(f'image scaling factor [{f}]',
                                                    group.get('data rescale slope', group.get('image slope', 1)))),
                    'rescale_offset': float(group.get('data rescale offset', group.get('image intercept', 0))),
                    'units': group.get('units', units),
                }
                if f'image relative start time (sec) [{f}]' in keys:
                    frame['start_s'] = float(keys[f'image relative start time (sec) [{f}]'])
                offset_keys = [f'first pixel offset (mm) [{i}]' for i in (1, 2, 3)]
                if all(k in keys for k in offset_keys):
                    # STIR: the position of the first voxel in the coordinates of STIR; their
                    # axes in LPS depend on the patient position, as STIR 6.3 converts its
                    # images into LPS (determined with its ITK output, docs/interfile.md)
                    signs = stir_signs(keys.get('patient orientation', ''), keys.get('patient rotation', ''))
                    frame['axis_signs_lps'] = signs
                    frame['first_voxel_lps_mm'] = [s * float(keys[k]) for s, k in zip(signs, offset_keys)]
                if siemens:
                    frame['start_s'] = float(value('image relative start time (sec)', default=0))
                    frame['planes_reversed_to_image_info'] = interfile_planes_reversed(raw, entries)
                frame.update(stats(raw))
                expected['frames'].append(frame)

    return expected


GENERATORS = {
    'ecat': expected_ecat,
    'nifti': expected_nifti,
    'raw': expected_raw,
    'dicom': expected_dicom,
    'interfile': expected_interfile,
}


#------------------------------------------------------------------------------

def data_files(data_dir):
    # all data files/directories of the format directories (relative paths)
    result = []
    for fmt in sorted(os.listdir(data_dir)):
        fmt_dir = os.path.join(data_dir, fmt)
        if fmt == 'tools' or not os.path.isdir(fmt_dir):
            continue
        for name in sorted(os.listdir(fmt_dir)):
            if name.startswith('.') or name.endswith('.json') or name in NON_DATA_FILES:
                continue
            result.append(f'{fmt}/{name}')
    return result


def listed_files(data_dir):
    # file path -> (dataset name, file entry)
    with open(os.path.join(data_dir, 'datasets.json'), encoding='utf-8') as f:
        datasets = json.load(f).get('datasets', {})
    return {path: (name, info) for name, dataset in datasets.items()
            for path, info in dataset.get('files', {}).items()}


def compare(expected, existing, path='', rel_tol=1e-9):
    """Differences between newly generated and existing expected values
    (numbers with a relative tolerance, the generator version is ignored)."""
    if isinstance(expected, dict) and isinstance(existing, dict):
        differences = []
        for key in sorted(set(expected) | set(existing)):
            if key == 'generator' and path == '':
                continue
            if key not in expected or key not in existing:
                differences.append(f'{path}/{key}: only in the {"existing" if key in existing else "new"} values')
            else:
                differences += compare(expected[key], existing[key], f'{path}/{key}', rel_tol)
        return differences
    if isinstance(expected, list) and isinstance(existing, list):
        if len(expected) != len(existing):
            return [f'{path}: {len(existing)} entries instead of {len(expected)}']
        differences = []
        for i, (a, b) in enumerate(zip(expected, existing)):
            differences += compare(a, b, f'{path}[{i}]', rel_tol)
        return differences
    if isinstance(expected, (int, float)) and isinstance(existing, (int, float)) \
            and not isinstance(expected, bool) and not isinstance(existing, bool):
        if abs(expected - existing) <= rel_tol * max(1.0, abs(expected), abs(existing)):
            return []
    elif expected == existing:
        return []
    return [f'{path}: {existing!r} instead of {expected!r}']


def process(data_dir, rel_path, listed, check=False):
    """Generate the expected values of a data file and write them to
    <file>.json, or (check) compare them with the existing <file>.json.
    Returns False if the check found differences."""
    fmt = rel_path.split('/')[0]
    if fmt not in GENERATORS:
        raise ValueError(f'no generator for format directory "{fmt}" (supported: {", ".join(GENERATORS)}), '
                         'please write the expected values by hand')

    dataset = os.path.basename(rel_path).split('.')[0]
    listed_dataset, file_info = listed.get(rel_path, (None, {}))
    if listed_dataset != dataset:
        print(f'{rel_path}: warning: not listed under dataset "{dataset}" in datasets.json')

    expected = GENERATORS[fmt](os.path.join(data_dir, rel_path), file_info)
    json_path = os.path.join(data_dir, rel_path + '.json')

    if check:
        if not os.path.exists(json_path):
            print(f'{rel_path}.json: missing')
            return False
        with open(json_path, encoding='utf-8') as f:
            existing = json.load(f)
        differences = compare(expected, existing)
        for difference in differences:
            print(f'{rel_path}.json{difference}')
        if not differences:
            print(f'{rel_path}.json: up to date')
        return not differences

    with open(json_path, 'w', encoding='utf-8') as f:
        json.dump(expected, f, indent=2, ensure_ascii=False)
        f.write('\n')
    print(f'{rel_path}.json written')
    return True


def remove_placeholders(data_dir, listed):
    # remove the PLACEHOLDER.md of format directories whose files all exist
    for fmt in {path.split('/')[0] for path in listed}:
        placeholder = os.path.join(data_dir, fmt, 'PLACEHOLDER.md')
        complete = all(os.path.exists(os.path.join(data_dir, p)) for p in listed if p.startswith(fmt + '/'))
        if complete and os.path.exists(placeholder):
            os.remove(placeholder)
            print(f'{fmt}/PLACEHOLDER.md removed')


def is_manual(json_path):
    """True for expected values written by hand ("generator": "manual")."""
    try:
        with open(json_path, encoding='utf-8') as f:
            return json.load(f).get('generator') == 'manual'
    except (OSError, ValueError):
        return False


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('files', nargs='*', metavar='FILE', help='data files (default: all without .json)')
    parser.add_argument('--force', action='store_true', help='regenerate existing expected values')
    parser.add_argument('--check', action='store_true',
                        help='compare the expected values of all generated files with the existing '
                             '<file>.json instead of writing them (files with "generator": "manual" are skipped)')
    parser.add_argument('--data-dir', default=DATA_DIR, help='test data directory (default: %(default)s)')
    args = parser.parse_args()

    data_dir = os.path.abspath(args.data_dir)
    listed = listed_files(data_dir)

    if args.files:
        files = [os.path.relpath(os.path.abspath(f) if os.path.exists(f) else os.path.join(data_dir, f), data_dir)
                 for f in args.files]
        files = [f.replace(os.sep, '/') for f in files]
    elif args.check:
        files = [f for f in data_files(data_dir) if not is_manual(os.path.join(data_dir, f + '.json'))]
    else:
        files = [f for f in data_files(data_dir)
                 if args.force or not os.path.exists(os.path.join(data_dir, f + '.json'))]

    failed = False
    for rel_path in files:
        try:
            if not process(data_dir, rel_path, listed, check=args.check):
                failed = True
        except Exception as e:  # report all files before failing
            print(f'{rel_path}: error: {e}', file=sys.stderr)
            failed = True

    if args.check:
        print('expected values differ from the data files' if failed else 'all expected values are up to date')
        return 1 if failed else 0

    remove_placeholders(data_dir, listed)

    pending = [p for p in listed if not os.path.exists(os.path.join(data_dir, p))]
    for path in pending:
        print(f'{path}: listed in datasets.json but missing')

    with open(os.path.join(data_dir, 'datasets.json'), encoding='utf-8') as f:
        if 'TODO' in f.read():
            print('datasets.json: note: still contains TODO entries')

    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
