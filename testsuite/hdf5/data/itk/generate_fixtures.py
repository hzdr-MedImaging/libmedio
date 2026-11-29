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

# Generates the fixtures of ITK images in HDF5 files for the tests of CHDF5File and
# expected.json with the values libmedio has to read from them.
#
# The files are written with h5py as itk::HDF5ImageIO writes them (so that they do not
# depend on the version of ITK), and the expected values are those ITK reads from them:
# the values and the position of the voxels come from SimpleITK, which reads every valid
# file. The files ITK refuses or libmedio does not support are listed with the reason
# libmedio gives.
#
# Usage: python3 generate_fixtures.py [output directory]
# Needs h5py, numpy and SimpleITK.

import json
import os
import sys

import h5py
import numpy as np
import SimpleITK as sitk

OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.abspath(__file__))

# ITK stores strings of variable length with the character set ASCII (whatever bytes they
# hold) and cannot read strings declared as UTF-8
TEXT = h5py.string_dtype("ascii")
NX, NY, NZ = 4, 3, 2
ITK_VERSION = "5.4.0"
# direction of the voxel axes x, y and z (rows) in LPS coordinates: oblique in the x-y plane
C, S = 0.8, 0.6
DIRECTIONS = np.array([[C, S, 0.0], [-S, C, 0.0], [0.0, 0.0, -1.0]])
ORIGIN = np.array([-3.0, -2.5, 10.0])
SPACING = np.array([2.0, 2.5, 3.0])

TYPES = {"<f4": "FLOAT", "<f8": "DOUBLE", "<i2": "SHORT", "<u4": "UINT"}


def values(volumes, dtype):
    """voxel (x, y, z) of volume v has the value 1000 v + 100 z + 10 y + x (+ 0.5 for floats)"""
    v, z, y, x = np.meshgrid(np.arange(volumes), np.arange(NZ), np.arange(NY), np.arange(NX), indexing="ij")
    data = 1000 * v + 100 * z + 10 * y + x
    if np.dtype(dtype).kind == "f":
        data = data + 0.5
    return data.astype(dtype)


def string(group, name, value):
    """a string as ITK stores it: a dataset of one string of variable length"""
    group.create_dataset(name, data=np.array([value.encode("utf-8")], dtype=object), dtype=TEXT)


def image(f, dtype="<f4", volumes=None, origin=None, spacing=None, directions=None, data=None):
    """an image with three dimensions (volumes: None) or with four"""
    string(f, "ITKVersion", ITK_VERSION)
    string(f, "HDFVersion", "HDF5 library version: 1.12.1")
    group = f.create_group("ITKImage/0")
    n = 3 if volumes is None else 4
    if data is None:
        data = values(1 if volumes is None else volumes, dtype)
        if volumes is None:
            data = data[0]
    if origin is None:
        origin = ORIGIN if n == 3 else np.append(ORIGIN, 0.0)
    if spacing is None:
        spacing = SPACING if n == 3 else np.append(SPACING, 1.0)
    if directions is None:
        directions = np.eye(n)
        directions[:3, :3] = DIRECTIONS
    group.create_dataset("Dimension", data=np.array(data.shape[::-1][:n], dtype="<u8"))
    group.create_dataset("Origin", data=np.asarray(origin, dtype="<f8"))
    group.create_dataset("Spacing", data=np.asarray(spacing, dtype="<f8"))
    group.create_dataset("Directions", data=np.asarray(directions, dtype="<f8"))
    string(group, "VoxelType", TYPES.get(dtype, "FLOAT"))
    group.create_dataset("VoxelData", data=data, chunks=(1,) + data.shape[1:], compression="gzip")
    return group.create_group("MetaData")


# valid files: the function returns the main attributes, the attributes of every frame,
# the units and the frame times libmedio has to give

def static_float(f):
    """one volume of float32 values with oblique axes and metadata as other programs
    store it: text only, also for the numbers of the dictionary"""
    meta = image(f)
    string(meta, "PatientName", "Müller^Hans")
    string(meta, "PatientWeight", "72.5")
    string(meta, "SeriesNumber", "4")
    string(meta, "Units", "BQML")
    string(meta, "Comment", "an entry libmedio does not know")
    string(meta, "PatientSize", "tall")      # no number: left out
    main = {"PatientName": "Müller^Hans", "PatientWeight": 72.5, "SeriesNumber": 4, "Units": "BQML",
            "Comment": "an entry libmedio does not know"}
    return main, [{"ActualFrameDuration": 0}], "BQML", [(0.0, 0.0)]


def static_short(f):
    """signed 16 bit integers without metadata: read as float32"""
    image(f, dtype="<i2")
    return {}, [{"ActualFrameDuration": 0}], None, [(0.0, 0.0)]


def static_uint(f):
    """unsigned 32 bit integers above 2^24 and 2^31: read as float64"""
    data = values(1, "<u4")[0] + np.uint32(4000000000)
    meta = image(f, dtype="<u4", data=data)
    meta.create_dataset("PatientWeight", data=np.array([70.25]))        # a number of ITK
    meta.create_dataset("Matrix", data=np.array([1.0, 2.0, 3.0]))       # an array of ITK
    return {"PatientWeight": 70.25, "Matrix": [1, 2, 3]}, [{"ActualFrameDuration": 0}], None, [(0.0, 0.0)]


def static_double(f):
    """float64 values"""
    image(f, dtype="<f8")
    return {}, [{"ActualFrameDuration": 0}], None, [(0.0, 0.0)]


def dynamic(f):
    """three frames without metadata: the fourth axis gives the start of the first frame
    (origin) and the duration of the frames (spacing) in seconds"""
    image(f, volumes=3, origin=np.append(ORIGIN, 10.0), spacing=np.append(SPACING, 30.0))
    return {}, [{"ActualFrameDuration": 30000}] * 3, None, [(10.0, 30.0), (40.0, 30.0), (70.0, 30.0)]


def dynamic_no_times(f):
    """two frames with a negative step of the fourth axis: no frame times"""
    directions = np.eye(4)
    directions[:3, :3] = DIRECTIONS
    directions[3, 3] = -1.0
    image(f, volumes=2, directions=directions)
    return {}, [{"ActualFrameDuration": 0}] * 2, None, [(0.0, 0.0), (0.0, 0.0)]


def dynamic_medio(f):
    """three frames with the attributes of libmedio: the JSON object with the frame
    attributes and the frame times, and entries of their own, which are the valid ones"""
    meta = image(f, volumes=3, spacing=np.append(SPACING, 1.0))
    stored = {"PatientWeight": 70.0, "Units": "CNTS", "StudyDescription": "dynamic study",
              "AcquisitionDateTime": "2026-06-03T17:04:56+02:00", "ECAT7": {"Study_Type": "DYNAMIC"},
              "FrameTimesStart": [0.0, 30.5, 90.5], "FrameDuration": [30.5, 60.0, 120.25],
              "Frames": [{"DecayFactor": 1.0 + 0.01 * k, "ECAT7": {"Annotation": "frame %d" % k}} for k in range(3)]}
    string(meta, "MEDIO_JSON", json.dumps(stored))
    meta.create_dataset("PatientWeight", data=np.array([72.5]))
    string(meta, "Units", "BQML")
    main = {"PatientWeight": 72.5, "Units": "BQML", "StudyDescription": "dynamic study",
            "AcquisitionDateTime": "2026-06-03T17:04:56+02:00", "ECAT7": {"Study_Type": "DYNAMIC"}}
    frames = [{"ActualFrameDuration": [30500, 60000, 120250][k], "DecayFactor": 1.0 + 0.01 * k,
               "ECAT7": {"Annotation": "frame %d" % k}} for k in range(3)]
    return main, frames, "BQML", [(0.0, 30.5), (30.5, 60.0), (90.5, 120.25)]


def medio_times_incomplete(f):
    """the JSON object gives the times of two of three frames: those of the fourth axis"""
    meta = image(f, volumes=3, spacing=np.append(SPACING, 20.0))
    string(meta, "MEDIO_JSON", json.dumps({"FrameTimesStart": [0.0, 30.0], "FrameDuration": [30.0, 60.0],
                                           "Frames": [{"DecayFactor": 1.5}]}))
    return {}, [{"ActualFrameDuration": 20000}] * 3, None, [(0.0, 20.0), (20.0, 20.0), (40.0, 20.0)]


VALID = {
    "static-float.h5": static_float,
    "static-short.h5": static_short,
    "static-uint.h5": static_uint,
    "static-double.h5": static_double,
    "dynamic.h5": dynamic,
    "dynamic-no-times.h5": dynamic_no_times,
    "dynamic-medio.h5": dynamic_medio,
    "medio-times-incomplete.h5": medio_times_incomplete,
}


# files libmedio refuses

def vector(f):
    """three components per voxel: VoxelData has one dimension more than the image"""
    data = np.zeros((NZ, NY, NX, 3), dtype="<f4")
    image(f, data=data[..., 0])
    del f["ITKImage/0/VoxelData"]
    f.create_dataset("ITKImage/0/VoxelData", data=data)


def two_dimensions(f):
    string(f, "ITKVersion", ITK_VERSION)
    group = f.create_group("ITKImage/0")
    group.create_dataset("Dimension", data=np.array([NX, NY], dtype="<u8"))
    group.create_dataset("Origin", data=np.zeros(2))
    group.create_dataset("Spacing", data=np.ones(2))
    group.create_dataset("Directions", data=np.eye(2))
    group.create_dataset("VoxelData", data=np.zeros((NY, NX), dtype="<f4"))


def other_dimension(f):
    image(f)
    del f["ITKImage/0/Dimension"]
    f.create_dataset("ITKImage/0/Dimension", data=np.array([NX, NY, NZ + 1], dtype="<u8"))


def no_voxels(f):
    image(f)
    del f["ITKImage/0/VoxelData"]


def no_origin(f):
    image(f)
    del f["ITKImage/0/Origin"]


def directions_of_other_size(f):
    image(f)
    del f["ITKImage/0/Directions"]
    f.create_dataset("ITKImage/0/Directions", data=np.eye(4))


def no_position(f):
    """two axes with the same direction"""
    directions = DIRECTIONS.copy()
    directions[1] = directions[0]
    image(f, directions=directions)


def time_in_space(f):
    """the fourth axis has a direction in space"""
    directions = np.eye(4)
    directions[:3, :3] = DIRECTIONS
    directions[3, 0] = 0.5
    image(f, volumes=2, directions=directions)


def text_as_voxels(f):
    image(f)
    del f["ITKImage/0/VoxelData"]
    f.create_dataset("ITKImage/0/VoxelData", data=np.full((NZ, NY, NX), "a", dtype="S1"))


INVALID = {
    "vector.h5": (vector, "several components per voxel"),
    "two-dimensions.h5": (two_dimensions, "2 dimensions"),
    "other-dimension.h5": (other_dimension, "Dimension"),
    "no-voxels.h5": (no_voxels, "VoxelData"),
    "no-origin.h5": (no_origin, "Origin"),
    "directions-of-other-size.h5": (directions_of_other_size, "Directions"),
    "no-position.h5": (no_position, "no position of the voxels"),
    "time-in-space.h5": (time_in_space, "fourth axis"),
    "text-as-voxels.h5": (text_as_voxels, "no numbers"),
}


def read_back(path, main, frames, units, times):
    """the content of a valid file as ITK reads it"""
    itk = sitk.ReadImage(path)
    n = itk.GetDimension()
    data = sitk.GetArrayFromImage(itk)             # [t][z][y][x]
    if n == 3:
        data = data[np.newaxis]
    count = data.shape[0]
    assert len(frames) == count and len(times) == count

    # the affine: the position of voxel (0, 0, 0) and the steps along the axes
    def position(i, j, k):
        return np.array(itk.TransformIndexToPhysicalPoint((i, j, k) + (0,) * (n - 3)))[:3]

    zero = position(0, 0, 0)
    affine = np.column_stack([position(1, 0, 0) - zero, position(0, 1, 0) - zero, position(0, 0, 1) - zero, zero])

    with h5py.File(path, "r") as f:
        version = f["ITKVersion"][0].decode()
        size = f["ITKImage/0/VoxelData"].dtype.itemsize
        kind = f["ITKImage/0/VoxelData"].dtype.kind
    return {
        "valid": True,
        "layout": "itk",
        "version": version,
        "dimensions": [int(v) for v in itk.GetSize()[:3]],
        # integers of up to 16 bits and float32 are read as float32, everything else as float64
        "datatype": "float32" if size <= 2 or (kind == "f" and size == 4) else "float64",
        "units": units,
        "first_gate_frames": list(range(1, count + 1)),
        "attributes": main,
        "volumes": [{"frame": k + 1, "gate": 1, "bed": 0, "start": times[k][0], "duration": times[k][1],
                     "affine": affine.astype(float).tolist(),
                     # x running fastest
                     "values": data[k].astype(float).ravel().tolist(),
                     "attributes": frames[k]} for k in range(count)],
    }


def main():
    files = {}
    for name, make in VALID.items():
        path = os.path.join(OUT, name)
        with h5py.File(path, "w", libver=("earliest", "v108")) as f:
            attributes, frames, units, times = make(f)
        files[name] = read_back(path, attributes, frames, units, times)
    for name, (make, reason) in INVALID.items():
        with h5py.File(os.path.join(OUT, name), "w", libver=("earliest", "v108")) as f:
            make(f)
        files[name] = {"valid": False, "reason": reason}

    expected = {"generator": "manual and SimpleITK (generate_fixtures.py)", "files": files}
    with open(os.path.join(OUT, "expected.json"), "w", encoding="utf-8") as f:
        json.dump(expected, f, indent=1, ensure_ascii=False)
        f.write("\n")


if __name__ == "__main__":
    main()
