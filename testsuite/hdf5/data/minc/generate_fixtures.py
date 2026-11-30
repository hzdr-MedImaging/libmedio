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

# Generates the fixtures of MINC 2 files for the tests of CHDF5File and expected.json with
# the values libmedio has to read from them.
#
# The valid files are written by the MINC tools (rawtominc), and the expected values are
# those of the MINC library: the real values of the voxels are read with mincextract, the
# description of the dimensions with mincinfo. nibabel, which reads MINC 2 files with h5py,
# has to give the same position of the voxels for the files it can read (it does not
# support frames at other than regular times). Files libmedio refuses are made with h5py.
#
# The text of the attributes ident and history, which hold the user, host, time and
# command line of the run, is replaced, and minc_version is set to a fixed text, so that
# expected.json does not depend on where and with which version the files were made; the
# content is then copied into a new file with h5py, so that nothing of the former text is
# left in the file. The MINC tools read the result (the expected values are read from it).
# The files themselves are not the same byte by byte in every run.
#
# Usage: python3 generate_fixtures.py [output directory]
# Needs the MINC tools (minc-tools), h5py, numpy and nibabel.

import json
import os
import subprocess
import sys

import h5py
import nibabel
import numpy as np

OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.abspath(__file__))

NX, NY, NZ = 4, 3, 2
MINC_VERSION = "2.4"


def values(volumes, shape=(NZ, NY, NX)):
    """voxel (i, j, k) of volume v, with i running fastest, has the value 1000 v + 100 k + 10 j + i + 0.5"""
    v, k, j, i = np.meshgrid(np.arange(volumes), np.arange(shape[0]), np.arange(shape[1]), np.arange(shape[2]),
                             indexing="ij")
    return (1000 * v + 100 * k + 10 * j + i + 0.5).astype("<f4")


def rawtominc(name, options, volumes=None, shape=(NZ, NY, NX), data=None):
    """a MINC 2 file made from float32 values with the options given"""
    raw = os.path.join(OUT, name + ".raw")
    (values(volumes or 1, shape) if data is None else data).astype("<f4").tofile(raw)
    sizes = ([str(volumes)] if volumes else []) + [str(n) for n in shape]
    subprocess.run(["rawtominc", "-2", "-clobber", "-float", "-input", name + ".raw"] + options + [name] + sizes,
                   cwd=OUT, check=True, stdout=subprocess.DEVNULL)
    os.remove(raw)
    path = os.path.join(OUT, name)
    with h5py.File(path, "r+") as f:
        root = f["minc-2.0"]
        for attribute, text in (("ident", "libmedio"), ("history", "rawtominc"), ("minc_version", MINC_VERSION)):
            if attribute in root.attrs:
                del root.attrs[attribute]
            root.attrs.create(attribute, np.bytes_(text))
    # the content copied into a new file, which has no room left with the former text
    with h5py.File(path, "r") as old, h5py.File(path + ".new", "w", libver=("earliest", "v108")) as new:
        old.copy("minc-2.0", new)
    os.replace(path + ".new", path)


GEOMETRY = ["-xstep", "2", "-ystep", "2.5", "-zstep", "3", "-xstart", "-3", "-ystart", "-2.5", "-zstart", "10"]


# valid files: the function returns the main attributes and the frame times libmedio has
# to give

def static_float(name):
    """one volume of float32 values, the planes transverse"""
    rawtominc(name, ["-ofloat", "-transverse"] + GEOMETRY)
    return {}, [(0.0, 0.0)]


def static_short(name):
    """16 bit integers with a real range per plane"""
    rawtominc(name, ["-oshort", "-transverse", "-scan_range"] + GEOMETRY)
    return {}, [(0.0, 0.0)]


def static_byte(name):
    """unsigned bytes with a valid range of their own and one real range for the image"""
    rawtominc(name, ["-obyte", "-ounsigned", "-orange", "10", "200", "-real_range", "0", "150", "-transverse"] + GEOMETRY)
    return {}, [(0.0, 0.0)]


def static_int(name):
    """32 bit integers, the planes sagittal with negative steps: read as float64"""
    rawtominc(name, ["-oint", "-sagittal", "-scan_range", "-xstep", "-2", "-ystep", "2.5", "-zstep", "-3",
                     "-xstart", "3", "-ystart", "-2.5", "-zstart", "10"], shape=(NX, NZ, NY))
    return {}, [(0.0, 0.0)]


def static_double(name):
    """float64 values"""
    rawtominc(name, ["-odouble", "-transverse"] + GEOMETRY)
    return {}, [(0.0, 0.0)]


def oblique(name):
    """coronal planes with direction cosines and without start values"""
    rawtominc(name, ["-ofloat", "-coronal", "-xstep", "2", "-ystep", "2.5", "-zstep", "3",
                     "-xdircos", "0.8", "0.6", "0", "-ydircos", "-0.6", "0.8", "0", "-zdircos", "0", "0", "1"],
              shape=(NY, NZ, NX))
    return {}, [(0.0, 0.0)]


def dynamic(name):
    """three frames at other than regular times with a real range per frame and plane, and
    the attributes of the patient and of the acquisition"""
    rawtominc(name, ["-oshort", "-transverse", "-scan_range"] + GEOMETRY +
              ["-frame_times", "0,30.5,90.5", "-frame_widths", "30.5,60,120.25",
               "-sattribute", "patient:full_name=Doe^Jane", "-sattribute", "patient:identification=4711",
               "-sattribute", "patient:birthdate=19260603", "-sattribute", "patient:sex=female",
               "-dattribute", "patient:weight=72.5",
               "-sattribute", "acquisition:tracer=FDG", "-dattribute", "acquisition:radionuclide_halflife=6586.2",
               "-dattribute", "acquisition:injection_dose=8.1", "-sattribute", "acquisition:dose_units=mCurie",
               "-sattribute", "study:start_date=20260603", "-sattribute", "study:modality=PET__"], volumes=3)
    main = {"PatientName": "Doe^Jane", "PatientID": "4711", "PatientBirthDate": "1926-06-03", "PatientSex": "F",
            "PatientWeight": 72.5, "Radiopharmaceutical": "FDG", "RadionuclideHalfLife": 6586.2,
            "RadionuclideTotalDose": 299700000,
            "MINC": {"patient": {"full_name": "Doe^Jane", "identification": "4711", "birthdate": "19260603",
                                 "sex": "female", "weight": 72.5},
                     "acquisition": {"tracer": "FDG", "radionuclide_halflife": 6586.2, "injection_dose": 8.1,
                                     "dose_units": "mCurie"},
                     "study": {"start_date": "20260603", "modality": "PET__"}}}
    return main, [(0.0, 30.5), (30.5, 60.0), (90.5, 120.25)]


def dynamic_no_times(name):
    """two frames without times, and a dose in a unit libmedio does not know"""
    rawtominc(name, ["-ofloat", "-transverse"] + GEOMETRY +
              ["-dattribute", "acquisition:injection_dose=8.1", "-sattribute", "acquisition:dose_units=furlongs"],
              volumes=2)
    return {"MINC": {"acquisition": {"injection_dose": 8.1, "dose_units": "furlongs"}}}, [(0.0, 0.0), (0.0, 0.0)]


VALID = {
    "static-float.mnc": static_float,
    "static-short.mnc": static_short,
    "static-byte.mnc": static_byte,
    "static-int.mnc": static_int,
    "static-double.mnc": static_double,
    "oblique.mnc": oblique,
    "dynamic.mnc": dynamic,
    "dynamic-no-times.mnc": dynamic_no_times,
}


# files libmedio refuses, made with h5py

def minimal(f, order="zspace,yspace,xspace", shape=(NZ, NY, NX), dtype="<f4"):
    root = f.create_group("minc-2.0")
    image = f.create_dataset("minc-2.0/image/0/image", data=np.zeros(shape, dtype=dtype))
    image.attrs["dimorder"] = np.bytes_(order)
    for name in ("xspace", "yspace", "zspace"):
        dimension = f.create_dataset("minc-2.0/dimensions/" + name, data=np.int32(0))
        dimension.attrs["step"] = np.float64(2.0)
        dimension.attrs["start"] = np.float64(0.0)
        dimension.attrs["spacing"] = np.bytes_("regular__")
    return root, image


def vector(f):
    minimal(f, order="zspace,yspace,xspace,vector_dimension", shape=(NZ, NY, NX, 3))


def two_dimensions(f):
    minimal(f, order="yspace,xspace", shape=(NY, NX))


def time_last(f):
    minimal(f, order="zspace,yspace,xspace,time", shape=(NZ, NY, NX, 2))


def same_dimension_twice(f):
    minimal(f, order="zspace,xspace,xspace")


def no_dimorder(f):
    root, image = minimal(f)
    del image.attrs["dimorder"]


def no_image(f):
    minimal(f)
    del f["minc-2.0/image/0/image"]


def no_step(f):
    minimal(f)
    del f["minc-2.0/dimensions/yspace"].attrs["step"]


def irregular(f):
    minimal(f)
    f["minc-2.0/dimensions/zspace"].attrs["spacing"] = np.bytes_("irregular")


def no_position(f):
    """two dimensions with the same direction"""
    minimal(f)
    for name in ("xspace", "yspace"):
        f["minc-2.0/dimensions/" + name].attrs["direction_cosines"] = np.array([1.0, 0.0, 0.0])


def text_as_voxels(f):
    minimal(f, dtype="S1")


def range_of_other_size(f):
    """integers with a real range for three planes of two"""
    minimal(f, dtype="<i2")
    f.create_dataset("minc-2.0/image/0/image-min", data=np.zeros(3))
    f.create_dataset("minc-2.0/image/0/image-max", data=np.ones(3))


INVALID = {
    "vector.mnc": (vector, "several components per voxel"),
    "two-dimensions.mnc": (two_dimensions, "has the dimensions yspace,xspace"),
    "time-last.mnc": (time_last, "has the dimensions zspace,yspace,xspace,time"),
    "same-dimension-twice.mnc": (same_dimension_twice, "has the dimensions zspace,xspace,xspace"),
    "no-dimorder.mnc": (no_dimorder, "dimorder"),
    "no-image.mnc": (no_image, "/minc-2.0/image/0/image is missing"),
    "no-step.mnc": (no_step, "yspace of the MINC image has no regular step"),
    "irregular.mnc": (irregular, "zspace of the MINC image has no regular step"),
    "no-position.mnc": (no_position, "no position of the voxels"),
    "text-as-voxels.mnc": (text_as_voxels, "no numbers"),
    "range-of-other-size.mnc": (range_of_other_size, "image-min and image-max"),
}


def mincinfo(path, *arguments):
    return subprocess.run(["mincinfo"] + list(arguments) + [path], check=True, capture_output=True, text=True).stdout.split()


def read_back(path, main, times):
    """the content of a valid file as the MINC library reads it"""
    names = mincinfo(path, "-vardims", "image")      # the dimensions of the image in their order
    lengths = {name: int(mincinfo(path, "-dimlength", name)[0]) for name in names}
    count = lengths.get("time", 1)
    spatial = [name for name in names if name != "time"]
    assert len(times) == count

    # the position of the voxels (see the MINC documentation): voxel index i of a dimension
    # is at start + i x step along its direction cosines, in coordinates with x towards the
    # right, y towards anterior and z towards superior; libmedio uses LPS (x and y negated)
    # and takes the last dimension of the image as first voxel axis
    affine = np.zeros((3, 4))
    for axis, name in enumerate(reversed(spatial)):
        def attribute(key, default):
            result = subprocess.run(["mincinfo", "-attvalue", name + ":" + key, path], capture_output=True, text=True)
            return [float(v) for v in result.stdout.split()] if result.returncode == 0 else default
        step = attribute("step", None)[0]
        start = attribute("start", [0.0])[0]
        cosines = np.array(attribute("direction_cosines", np.eye(3)[["xspace", "yspace", "zspace"].index(name)].tolist()))
        affine[:, axis] = cosines * step * [-1, -1, 1]
        affine[:, 3] += cosines * start * [-1, -1, 1]

    # nibabel gives the same position (RAS, the axes in the order of the file)
    try:
        ras = nibabel.load(path).affine
    except ValueError:
        ras = None          # frames at other than regular times
    if ras is not None and count == 1:
        lps = (np.diag([-1.0, -1.0, 1.0, 1.0]) @ ras)[:3]
        assert np.allclose(lps[:, [2, 1, 0, 3]], affine), path

    # the real values as the MINC library gives them, in the type libmedio returns them:
    # float32 for integers of up to 16 bits and float32, otherwise float64
    with h5py.File(path, "r") as f:
        stored = f["minc-2.0/image/0/image"].dtype
        version = f["minc-2.0"].attrs["minc_version"].decode()
    single = stored.itemsize <= 2 or (stored.kind == "f" and stored.itemsize == 4)
    extracted = subprocess.run(["mincextract", "-float" if single else "-double", "-little-endian", path],
                               check=True, capture_output=True).stdout
    data = np.frombuffer(extracted, dtype="<f4" if single else "<f8").reshape(count, -1)

    return {
        "valid": True,
        "layout": "minc",
        "version": version,
        "dimensions": [lengths[name] for name in reversed(spatial)],
        "datatype": "float32" if single else "float64",
        "units": None,
        "first_gate_frames": list(range(1, count + 1)),
        "attributes": main,
        "volumes": [{"frame": k + 1, "gate": 1, "bed": 0, "start": times[k][0], "duration": times[k][1],
                     "affine": affine.tolist(),
                     "values": data[k].astype(float).tolist(),
                     "attributes": {"ActualFrameDuration": int(round(times[k][1] * 1000))}} for k in range(count)],
    }


def main():
    files = {}
    for name, make in VALID.items():
        attributes, times = make(name)
        files[name] = read_back(os.path.join(OUT, name), attributes, times)
    for name, (make, reason) in INVALID.items():
        with h5py.File(os.path.join(OUT, name), "w", libver=("earliest", "v108")) as f:
            make(f)
        files[name] = {"valid": False, "reason": reason}

    expected = {"generator": "manual, MINC tools and nibabel (generate_fixtures.py)", "files": files}
    with open(os.path.join(OUT, "expected.json"), "w", encoding="utf-8") as f:
        json.dump(expected, f, indent=1, ensure_ascii=False)
        f.write("\n")


if __name__ == "__main__":
    main()
