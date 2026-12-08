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

# Tests of the format independent access (pmedio.Volume, pmedio.open(),
# pmedio.create()).
#
# The expected values are independent of libmedio: the values of
# testsuite/data/<format>/<file>.json (nibabel, or documented manual values)
# and the landmarks of testsuite/data/datasets.json (DICOM patient
# coordinates of voxels of the files). Tests that need the test data are
# skipped if it is not available (e.g. in the conda package test); the data
# directory can be set with MEDIO_TEST_DATA_DIR.

import json
import os
import pathlib

import numpy as np
import pytest

import pmedio

DATA_DIR = pathlib.Path(os.environ.get("MEDIO_TEST_DATA_DIR",
                                       pathlib.Path(__file__).resolve().parents[2] / "testsuite" / "data"))

needs_data = pytest.mark.skipif(not (DATA_DIR / "datasets.json").is_file(),
                                reason="test data (testsuite/data) not available")

# files of the test datasets readable by libmedio: path, key in datasets.json, expected values
READABLE = [
    ("ecat/pet-static.v", "ecat/pet-static.v", "ecat/pet-static.v.json"),
    ("ecat/pet-dynamic.v", "ecat/pet-dynamic.v", "ecat/pet-dynamic.v.json"),
    ("philips/pet-static.img", "philips/pet-static.img", "philips/pet-static.img.json"),
    ("philips/pet-static.syn", "philips/pet-static.syn", "philips/pet-static.syn.json"),
    ("philips/pet-dynamic.img", "philips/pet-dynamic.img", "philips/pet-dynamic.img.json"),
    ("philips/pet-dynamic.syn", "philips/pet-dynamic.syn", "philips/pet-dynamic.syn.json"),
    ("nifti/pet-static.nii.gz", "nifti/pet-static.nii.gz", "nifti/pet-static.nii.gz.json"),
    ("nifti/pet-static.pair/pet-static.hdr", "nifti/pet-static.pair", "nifti/pet-static.pair.json"),
    ("nifti/pet-dynamic.nii.gz", "nifti/pet-dynamic.nii.gz", "nifti/pet-dynamic.nii.gz.json"),
    ("nifti/pet-dynamic.pair/pet-dynamic.hdr", "nifti/pet-dynamic.pair", "nifti/pet-dynamic.pair.json"),
    ("interfile/pet-static.hdr", "interfile/pet-static.hdr", "interfile/pet-static.hdr.json"),
    ("interfile/pet-static.pair/pet-static.hdr", "interfile/pet-static.pair", "interfile/pet-static.pair.json"),
    ("interfile/pet-dynamic.hdr", "interfile/pet-dynamic.hdr", "interfile/pet-dynamic.hdr.json"),
    ("interfile/pet-dynamic.pair/pet-dynamic.img", "interfile/pet-dynamic.pair", "interfile/pet-dynamic.pair.json"),
    ("interfile/pet-bladder-static.siemens/pet-bladder-static.mhdr", "interfile/pet-bladder-static.siemens",
     "interfile/pet-bladder-static.siemens.json"),
    ("interfile/pet-bladder-dynamic.siemens/pet-bladder-dynamic.mhdr", "interfile/pet-bladder-dynamic.siemens",
     "interfile/pet-bladder-dynamic.siemens.json"),
]


# numpy data types of the ECAT7 data types (CECATSubHeader::Data_Type) and NIfTI datatypes
ECAT_TYPES = {1: np.uint8, 5: np.float32, 6: np.int16, 7: np.int32}
NIFTI_TYPES = {2: np.uint8, 4: np.int16, 8: np.int32, 16: np.float32, 64: np.float64,
               256: np.int8, 512: np.uint16, 768: np.uint32}


def load_json(name):
    with open(DATA_DIR / name) as f:
        return json.load(f)


def dataset_of(key):
    return pathlib.PurePosixPath(key).name.split(".")[0]


class Expected:
    """Expected frames of a test file: dimensions, voxel size (mm), stored
    value statistics, physical scale (physical value = stored x scale +
    intercept) and frame timing (s, None if the file has none)."""

    def __init__(self, key, json_name):
        e = load_json(json_name)
        dataset = dataset_of(key)
        self.intercept = 0.0
        if e["format"] == "interfile":
            # own parser of make_expected.py (the values in the units of the file, e.g.
            # kBq/cc for pet-dynamic of PMOD)
            frames = e["frames"]
            self.dims = frames[0]["dims"]
            self.dtype = np.dtype(frames[0]["number_format"]).type
            self.voxel_size = frames[0]["pixel_size_mm"]
            self.stats = [(f["raw_min"], f["raw_max"], f["raw_sum"]) for f in frames]
            self.scales = [f["rescale_slope"] for f in frames]
            self.intercept = frames[0]["rescale_offset"]
            if (DATA_DIR / f"ecat/{dataset}.v.json").is_file():
                ecat_frames = load_json(f"ecat/{dataset}.v.json")["matrices"]
                self.timing = [(f["frame_start_time_ms"] / 1000.0, f["frame_duration_ms"] / 1000.0) for f in ecat_frames]
            else:
                self.timing = [(f.get("start_s", 0.0), f["duration_s"]) for f in frames]
            # PMOD writes the planes from inferior to superior, Siemens from superior to inferior
            self.orientation = "LPI" if "data_sets" in e["header"] else "LPS"
            self.landmarks = self._landmarks(dataset, key)
            return

        ecat = load_json(f"ecat/{dataset}.v.json")
        calibration = ecat["main_header"]["calibration_factor"]
        ecat_frames = ecat["matrices"]

        if e["format"] == "ecat7":
            m = e["matrices"]
            self.dims = m[0]["dims"]
            self.dtype = ECAT_TYPES[m[0]["data_type"]]
            self.voxel_size = [10.0 * s for s in m[0]["pixel_size_cm"]]
            self.stats = [(f["raw_min"], f["raw_max"], f["raw_sum"]) for f in m]
            self.scales = [f["scale_factor"] * calibration for f in m]
            self.timing = [(f["frame_start_time_ms"] / 1000.0, f["frame_duration_ms"] / 1000.0) for f in m]
            self.orientation = "LPI"
        elif e["format"].startswith("philips"):
            # the same stored values as the ECAT7 file of the dataset (see datasets.json)
            self.dims = e["dims"]
            self.dtype = np.dtype(e["data_type"]).type
            self.voxel_size = e["pixel_size_mm"]
            self.stats = [(f["raw_min"], f["raw_max"], f["raw_sum"]) for f in e["volumes"]]
            self.scales = [f["scale_factor"] * calibration for f in ecat_frames]
            self.timing = [(f["frame_start_time_ms"] / 1000.0, f["frame_duration_ms"] / 1000.0) for f in ecat_frames]
            self.orientation = "LPI"
        else:
            h = e["header"]
            self.dims = h["dim"][1:4]
            self.dtype = NIFTI_TYPES[h["datatype"]]
            self.voxel_size = h["pixdim"][1:4]
            self.stats = [(f["raw_min"], f["raw_max"], f["raw_sum"]) for f in e["volumes"]]
            slope = h["scl_slope"] if h["scl_slope"] != 0.0 else 1.0
            self.scales = [slope] * len(self.stats)
            self.intercept = h["scl_inter"]
            self.timing = None
            if h["sform_code"] > 0:
                # nibabel: RAS affine of the sform -> LPS
                # (LPS: +x towards left, +y towards posterior, +z towards superior)
                lps = np.diag([-1.0, -1.0, 1.0]) @ np.array(h["srow"])
                code = ""
                for a in range(3):
                    r = int(np.argmax(np.abs(lps[:3, a])))
                    code += ("RL", "AP", "IS")[r][int(lps[r, a] > 0)]
                self.orientation = code
            else:
                # files without qform and sform: first axis towards patient left,
                # second towards posterior, third towards superior (CNIFTIConverter.h)
                self.orientation = "LPS"

        self.landmarks = self._landmarks(dataset, key)

    @staticmethod
    def _landmarks(dataset, key):
        landmarks = []
        for lm in load_json("datasets.json")["datasets"][dataset].get("landmarks", []):
            if key in lm["voxel"]:
                landmarks.append((lm["voxel"][key], np.array(lm["world_mm"])))
        return landmarks


def check_landmarks(volume, landmarks):
    """Distances between the landmarks (the files do not all store the
    absolute position of the cropped volume)."""
    for a in range(len(landmarks)):
        for b in range(a + 1, len(landmarks)):
            (va, wa), (vb, wb) = landmarks[a], landmarks[b]
            d = np.array(volume.position(*vb)) - np.array(volume.position(*va))
            assert d == pytest.approx(wb - wa, abs=0.1)


def ecat_landmarks(volume, dataset):
    """Landmarks of the ECAT7 file of a dataset as voxels of a volume
    without permuted axes (flipped axes are mapped)."""
    reference = "LPI"
    result = []
    for voxel, world in Expected(f"ecat/{dataset}.v", f"ecat/{dataset}.v.json").landmarks:
        v = [voxel[a] if volume.orientation[a] == reference[a] else volume.shape[a] - 1 - voxel[a] for a in range(3)]
        result.append((v, world))
    return result


#=============================================================================================
# reading the files of the test datasets

@needs_data
@pytest.mark.parametrize(("path", "key", "json_name"), READABLE, ids=[r[1] for r in READABLE])
def test_read_datasets(path, key, json_name):
    expected = Expected(key, json_name)

    with pmedio.open(DATA_DIR / path) as f:
        assert not f.writable
        # absolute, the same file (resolve() would also resolve symbolic links, which the name keeps)
        assert pathlib.Path(f.filename).is_absolute()
        assert pathlib.Path(f.filename).samefile(DATA_DIR / path)
        assert f.frame_numbers() == list(range(1, len(expected.stats) + 1))

        for k, n in enumerate(f.frame_numbers()):
            v = f.read_volume(n)
            assert isinstance(v, pmedio.Volume)
            assert v.shape == tuple(expected.dims)
            assert v.dtype == expected.dtype
            assert v.voxel_size == pytest.approx(expected.voxel_size, rel=1e-5)
            assert v.orientation == expected.orientation

            stored = v.stored()
            assert stored.shape == tuple(expected.dims)
            raw_min, raw_max, raw_sum = expected.stats[k]
            assert stored.min() == pytest.approx(raw_min, rel=1e-6)
            assert stored.max() == pytest.approx(raw_max, rel=1e-6)
            assert float(stored.sum(dtype=np.float64)) == pytest.approx(raw_sum, rel=1e-9)

            # physical values with the scale factor of the frame
            assert v.scale_factor == pytest.approx(expected.scales[k], rel=1e-5)
            assert v.intercept == expected.intercept
            values = v.values()
            assert values.dtype == np.float32
            assert float(values.sum(dtype=np.float64)) == pytest.approx(raw_sum * expected.scales[k] + v.intercept * stored.size,
                                                                       rel=1e-5)

            if expected.timing is not None:
                assert (v.frame_start, v.frame_duration) == pytest.approx(expected.timing[k], abs=1e-3)

            check_landmarks(v, expected.landmarks)

        # the default frame is the first one
        assert np.array_equal(f.read_volume().stored(), f.read_volume(f.frame_numbers()[0]).stored())


@needs_data
def test_read_errors(tmp_path):
    with pytest.raises(FileNotFoundError):
        pmedio.open(tmp_path / "missing.v")
    with pytest.raises(ValueError, match="not a supported image file"):
        pmedio.open(DATA_DIR / "datasets.json")
    with pytest.raises(TypeError):
        pmedio.open(42)
    # HDF5 files (here only the signature of the format, also after a user block) are
    # identified; these are no images
    for name, offset in (("image.h5", 0), ("userblock.h5", 512)):
        (tmp_path / name).write_bytes(bytes(offset) + b"\x89HDF\r\n\x1a\n" + bytes(504))
        with pytest.raises(ValueError, match="is an HDF5 file"):
            pmedio.open(tmp_path / name)
    assert pmedio.Format.HDF5 == "hdf5"

    # compressed data of another compressor version: identified as Interfile, not read
    (tmp_path / "sino-0.s.hdr").write_bytes(
        b"!INTERFILE:=\r\n%SMS-MI header name space:=sinogram subheader\r\n"
        b"!name of data file:=sino-0.s\r\n%compression:=on\r\n%compressor version:=2.000000\r\n"
        b"data format:=sinogram\r\nnumber format:=signed integer\r\n!number of bytes per pixel:=2\r\n"
        b"matrix size[1]:=4\r\nmatrix size[2]:=2\r\nmatrix size[3]:=5\r\nmatrix size[4]:=3\r\n")
    (tmp_path / "sino-0.s").write_bytes(bytes(100))
    for name in ("sino-0.s.hdr", "sino-0.s"):
        with pytest.raises(ValueError, match="is an Interfile file: .* are compressed"):
            pmedio.open(tmp_path / name)

    # not compressed: every data set (the prompts of a TOF bin, randoms) is a frame
    values = np.arange(4 * 2 * 5 * 3, dtype="<i2")
    (tmp_path / "plain.s").write_bytes(values.tobytes())
    (tmp_path / "plain.s.hdr").write_bytes(
        b"!INTERFILE:=\r\n%SMS-MI header name space:=sinogram subheader\r\n"
        b"!name of data file:=plain.s\r\n%compression:=off\r\nimage data byte order:=LITTLEENDIAN\r\n"
        b"data format:=sinogram\r\nnumber format:=signed integer\r\n!number of bytes per pixel:=2\r\n"
        b"matrix size[1]:=4\r\nmatrix size[2]:=2\r\nmatrix size[3]:=5\r\nmatrix size[4]:=2\r\n"
        b"number of scan data types:=3\r\nscan data type description[1]:=prompts\r\n"
        b"scan data type description[2]:=prompts\r\nscan data type description[3]:=randoms\r\n"
        b"data offset in bytes[1]:=0\r\ndata offset in bytes[2]:=80\r\ndata offset in bytes[3]:=160\r\n")
    with pmedio.open(tmp_path / "plain.s") as sinogram:
        assert sinogram.frame_numbers() == [1, 2, 3]
        for frame in (1, 2, 3):
            stored = sinogram.read_volume(frame).stored()
            assert stored.shape == (4, 2, 5) and stored.dtype == np.int16
            assert np.array_equal(stored, values[(frame - 1) * 40:frame * 40].reshape(5, 2, 4).transpose(2, 1, 0))
        sections = [frame["Interfile"] for frame in sinogram.attributes()["Frames"]]
        assert [s["scan data type"] for s in sections] == ["prompts", "prompts", "randoms"]
        assert [s.get("TOF bin") for s in sections] == [1, 2, None]

    f = pmedio.open(DATA_DIR / "ecat/pet-dynamic.v")
    for frame in (0, 4):
        with pytest.raises(RuntimeError, match=f"unable to read frame {frame}"):
            f.read_volume(frame)
    with pytest.raises(ValueError, match="opened for reading"):
        f.write_volume(f.read_volume(1), 1)

    f.close()
    assert f.closed
    with pytest.raises(ValueError, match="closed file"):
        f.frame_numbers()
    f.close()  # closing again is fine


#=============================================================================================
# pmedio.Volume

@pytest.mark.parametrize("dtype", [np.uint8, np.int8, np.int16, np.uint16, np.int32, np.uint32, np.float32, np.float64])
def test_volume_from_array(dtype):
    # a C ordered array: indexing [i, j, k] has to stay the same
    data = (np.arange(4 * 3 * 2) % 100).astype(dtype).reshape((4, 3, 2))
    affine = [[2.0, 0, 0, 10], [0, -3.0, 0, 20], [0, 0, -4.0, 30]]
    v = pmedio.Volume(data, affine=affine, scale_factor=0.5, intercept=1.0, frame_start=60, frame_duration=30)

    assert v.shape == (4, 3, 2)
    assert len(v) == 24
    assert v.dtype == np.dtype(dtype)
    assert np.array_equal(v.stored(), data)
    assert v.stored().dtype == np.dtype(dtype)

    values = v.values()
    assert values.dtype == (np.float64 if dtype == np.float64 else np.float32)
    assert np.allclose(values, data.astype(np.float64) * 0.5 + 1.0)

    assert np.array_equal(v.affine, np.array(affine))
    assert v.voxel_size == pytest.approx((2.0, 3.0, 4.0))
    assert v.orientation == "LAI"
    assert v.position(1, 2, 1) == pytest.approx((12.0, 14.0, 26.0))
    assert (v.frame_start, v.frame_duration) == (60.0, 30.0)
    assert repr(v) == f"<pmedio.Volume 4x3x2 {np.dtype(dtype).name} LAI>"


def test_volume_defaults_and_errors():
    v = pmedio.Volume()
    assert not v
    assert repr(v) == "<pmedio.Volume (empty)>"
    with pytest.raises(ValueError, match="no data"):
        v.stored()

    v = pmedio.Volume(np.zeros((2, 2, 2), dtype=np.int16))
    assert v
    assert np.array_equal(v.affine, np.eye(3, 4))
    assert v.scale_factor == 1.0
    assert v.intercept == 0.0

    # big endian data is converted into the byte order of this machine
    big = np.arange(8, dtype=">i2").reshape((2, 2, 2))
    assert np.array_equal(pmedio.Volume(big).stored(), big)

    with pytest.raises(TypeError, match="unsupported data type 'int64'"):
        pmedio.Volume(np.zeros((2, 2, 2), dtype=np.int64))
    with pytest.raises(TypeError, match="unsupported data type 'bool'"):
        pmedio.Volume(np.zeros((2, 2, 2), dtype=bool))
    with pytest.raises(ValueError, match="3D array"):
        pmedio.Volume(np.zeros((2, 2), dtype=np.int16))
    with pytest.raises(ValueError, match="3 x 4 or 4 x 4"):
        pmedio.Volume(np.zeros((2, 2, 2), dtype=np.int16), affine=np.eye(3))
    with pytest.raises(ValueError, match="0 0 0 1"):
        v.affine = [[1, 0, 0, 0], [0, 1, 0, 0], [0, 0, 1, 0], [0, 0, 1, 1]]
    # None and other objects that are no affine
    for affine in (None, "abc", 5):
        with pytest.raises(ValueError, match="3 x 4 or 4 x 4"):
            v.affine = affine

    # a 4 x 4 affine
    v.affine = [[1, 0, 0, 5], [0, 1, 0, 6], [0, 0, 1, 7], [0, 0, 0, 1]]
    assert v.position(0, 0, 0) == pytest.approx((5.0, 6.0, 7.0))


def test_volume_physical_values_too_large():
    # 1024 x 1024 x 513 uint8 voxels (538 MB) are 2.16 GB as float32, more
    # than the voxel data of a volume can hold (formerly a crash)
    v = pmedio.Volume(np.zeros((1024, 1024, 513), dtype=np.uint8))
    with pytest.raises(ValueError, match="larger than 2 GiB"):
        v.values()
    with pytest.raises(ValueError, match="larger than 2 GiB"):
        v.convert_to_physical_values()
    assert v.dtype == np.uint8
    assert v.shape == (1024, 1024, 513)


def test_volume_plane_scale_factors():
    data = np.ones((2, 2, 3), dtype=np.int16)
    v = pmedio.Volume(data)
    v.set_scale_factor(1, 2.0)
    v.set_scale_factor(2, 4.0)
    assert v.scale_factors == [1.0, 2.0, 4.0]
    with pytest.raises(ValueError, match="different scale factors"):
        _ = v.scale_factor
    assert np.array_equal(v.values()[0, 0, :], [1.0, 2.0, 4.0])
    with pytest.raises(IndexError):
        v.set_scale_factor(3, 1.0)

    v.convert_to_physical_values()
    assert v.dtype == np.float32
    assert v.scale_factors == [1.0, 1.0, 1.0]
    assert np.array_equal(v.stored()[1, 1, :], [1.0, 2.0, 4.0])

    v.scale_factor = 3.0
    assert v.scale_factors == [3.0, 3.0, 3.0]


@pytest.mark.parametrize("orientation", ["RAS", "LPI", "SAR", "IRP"])
def test_volume_reorient(orientation):
    # LPI volume with an offset; every voxel has to keep its value at its position
    data = np.arange(5 * 4 * 3, dtype=np.int32).reshape((5, 4, 3))
    affine = np.array([[2.0, 0, 0, -4], [0, 3.0, 0, 7], [0, 0, -1.5, 100]])
    v = pmedio.Volume(data, affine=affine)
    assert v.orientation == "LPI"

    assert v.reorient(orientation) is False
    assert v.orientation == orientation
    assert sorted(v.shape) == sorted(data.shape)

    inverse = np.linalg.inv(np.vstack([v.affine, [0, 0, 0, 1]]))
    for i, j, k in [(0, 0, 0), (4, 3, 2), (1, 2, 0), (3, 0, 1)]:
        p = np.append(affine @ [i, j, k, 1], 1.0)
        target = np.rint(inverse @ p)[:3].astype(int)
        assert v.stored()[tuple(target)] == data[i, j, k]

    with pytest.raises(ValueError, match="invalid orientation"):
        v.reorient("LLL")


def test_volume_reorient_oblique():
    c, s = np.cos(np.radians(10)), np.sin(np.radians(10))
    v = pmedio.Volume(np.zeros((2, 2, 2), dtype=np.int16), affine=[[c, -s, 0, 0], [s, c, 0, 0], [0, 0, 1, 0]])
    assert v.reorient("RAS") is True
    assert v.orientation == "RAS"


#=============================================================================================
# writing (pmedio.create())

TARGETS = [".v", ".nii", ".nii.gz", ".hdr", ".img", ".syn"]
SOURCES = [
    ("ecat/pet-dynamic.v", "ecat/pet-dynamic.v", "ecat/pet-dynamic.v.json"),
    ("philips/pet-static.syn", "philips/pet-static.syn", "philips/pet-static.syn.json"),
    ("nifti/pet-dynamic.nii.gz", "nifti/pet-dynamic.nii.gz", "nifti/pet-dynamic.nii.gz.json"),
]

FORMATS = {".v": pmedio.Format.ECAT, ".nii": pmedio.Format.NIFTI, ".nii.gz": pmedio.Format.NIFTI,
           ".hdr": pmedio.Format.NIFTI, ".img": pmedio.Format.Philips, ".syn": pmedio.Format.Philips}


@needs_data
@pytest.mark.parametrize("suffix", TARGETS)
@pytest.mark.parametrize(("path", "key", "json_name"), SOURCES, ids=[s[1] for s in SOURCES])
def test_write_formats(tmp_path, path, key, json_name, suffix):
    expected = Expected(key, json_name)
    out_path = tmp_path / ("out" + suffix)

    with pmedio.open(DATA_DIR / path) as source:
        with pmedio.create(out_path, like=source) as out:
            assert out.writable
            assert out.format == FORMATS[suffix]
            with pytest.raises(ValueError, match="created for writing"):
                out.read_volume(1)
            for k, n in enumerate(source.frame_numbers()):
                out.write_volume(source.read_volume(n), k + 1)

    with pmedio.open(out_path) as f:
        assert f.format == FORMATS[suffix]
        assert f.frame_numbers() == list(range(1, len(expected.stats) + 1))
        for k, n in enumerate(f.frame_numbers()):
            v = f.read_volume(n)
            assert v.shape == tuple(expected.dims)
            assert v.voxel_size == pytest.approx(expected.voxel_size, rel=1e-5)

            # the physical values of the source (one quantization step of requantized voxels)
            raw_sum = expected.stats[k][2]
            values = v.values().astype(np.float64)
            assert values.sum() == pytest.approx(raw_sum * expected.scales[k], rel=1e-4)
            assert values.max() == pytest.approx(expected.stats[k][1] * expected.scales[k], rel=1e-4)

            if expected.timing is not None:
                assert (v.frame_start, v.frame_duration) == pytest.approx(expected.timing[k], abs=1e-3)

            check_landmarks(v, ecat_landmarks(v, dataset_of(key)))


@needs_data
@pytest.mark.parametrize("suffix", TARGETS)
def test_write_numpy_volume(tmp_path, suffix):
    # a volume built from numpy in RAS order (nibabel convention) with the
    # geometry, data type and scale factor of the source: every value has to
    # keep its position in the voxel order of the target
    with pmedio.open(DATA_DIR / "ecat/pet-static.v") as source:
        v = source.read_volume(1)
        v.reorient("RAS")
        data = np.asfortranarray(v.stored()[::-1, :, ::-1])  # other values at the positions
        mine = pmedio.Volume(data, affine=v.affine, scale_factor=v.scale_factor,
                             frame_start=12.5, frame_duration=1799.25)

        with pmedio.create(tmp_path / ("out" + suffix), like=source) as out:
            out.write_volume(mine, 1)

    with pmedio.open(tmp_path / ("out" + suffix)) as f:
        w = f.read_volume(1)
        assert w.orientation in ("LPI", "LPS")
        w.reorient("RAS")
        assert np.allclose(w.affine, mine.affine, atol=1e-3)
        assert np.allclose(w.values(), mine.values(), rtol=1e-6)
        assert (w.frame_start, w.frame_duration) == pytest.approx((12.5, 1799.25), abs=1e-3)


@needs_data
@pytest.mark.parametrize("suffix", [".nii", ".nii.gz", ".hdr"])
def test_write_nifti_frame_timing(tmp_path, suffix):
    # NIfTI headers only describe equally spaced volumes: the timing of every
    # volume is stored as JSON metadata, also if the volumes are written in
    # another order and have a timing of their own
    timing = [(0.0, 30.0), (30.125, 59.75), (90.0, 90.0)]
    with pmedio.open(DATA_DIR / "ecat/pet-dynamic.v") as source:
        with pmedio.create(tmp_path / ("out" + suffix), like=source) as out:
            for n in (3, 1, 2):
                v = source.read_volume(n)
                v.frame_start, v.frame_duration = timing[n - 1]
                out.write_volume(v, n)

    with pmedio.open(tmp_path / ("out" + suffix)) as f:
        assert [(f.read_volume(n).frame_start, f.read_volume(n).frame_duration) for n in f.frame_numbers()] == timing


@needs_data
def test_write_errors(tmp_path):
    source = pmedio.open(DATA_DIR / "ecat/pet-static.v")

    # existing files are replaced only with overwrite=True
    target = tmp_path / "out.v"
    pmedio.create(target, like=source).close()
    with pytest.raises(FileExistsError):
        pmedio.create(target, like=source)
    pmedio.create(str(target), like=source, overwrite=True).close()

    with pytest.raises(ValueError, match="unknown file format"):
        pmedio.create(tmp_path / "out.xyz", like=source)
    with pytest.raises(ValueError, match="cannot be written"):
        pmedio.create(tmp_path / "out.xyz", like=source, format=pmedio.Format.ConcordeMicropet)

    out = pmedio.create(tmp_path / "out.nii", like=source)
    with pytest.raises(ValueError, match="opened for reading"):
        pmedio.create(tmp_path / "other.v", like=out)

    # the dimensions have to match the main header written
    with pytest.raises(RuntimeError, match="unable to write frame 1"):
        out.write_volume(pmedio.Volume(np.zeros((2, 2, 2), dtype=np.float32)), 1)
    # a NIfTI file without its voxel data is not left behind
    with pytest.raises(ValueError, match="only 0 of the 1 frames"):
        out.close()
    assert not (tmp_path / "out.nii").exists()

    # the format given explicitly
    with pmedio.create(tmp_path / "ecat.data", like=source, format=pmedio.Format.ECAT) as f:
        assert f.format == pmedio.Format.ECAT


def test_volume_attributes():
    """A volume holds the header attributes of its frame as dict."""
    v = pmedio.Volume(np.zeros((4, 3, 2), dtype=np.float32))
    assert v.attributes == {}
    v.attributes = {"DecayFactor": 1.25, "ECAT7": {"Filter_Code": 1}}
    assert v.attributes == {"DecayFactor": 1.25, "ECAT7": {"Filter_Code": 1}}
    # a copy: changes of it do not change the volume
    v.attributes["DecayFactor"] = 2.0
    assert v.attributes["DecayFactor"] == 1.25
    v.reorient("RAS")
    assert v.attributes["DecayFactor"] == 1.25
    v.attributes = None
    assert v.attributes == {}
    with pytest.raises(TypeError):
        v.attributes = [1, 2]


@pytest.mark.parametrize("suffix, stored", [
    (".v", {"DecayFactor"}),            # ECAT7 image sub header
    (".img", {"DeadTimeFactor"}),       # Philips sub header
    (".hv", {"DecayFactor", "DeadTimeFactor", "FrameReferenceTime"}),  # keys of libmedio
    (".h5", {"DecayFactor", "DeadTimeFactor", "FrameReferenceTime"}),
])
def test_write_volume_attributes(tmp_path, suffix, stored):
    """write_volume() stores the attributes the format has a place for; the volume wins
    over the attributes that describe it."""
    if suffix == ".h5" and pmedio.hdf5_version() is None:
        pytest.skip("pmedio without HDF5 support")
    values = {"DecayFactor": 1.25, "DeadTimeFactor": 1.5, "FrameReferenceTime": 19000.0}
    data = np.arange(24, dtype=np.float32).reshape(4, 3, 2) + 1
    path = tmp_path / ("attributes" + suffix)
    with pmedio.create(path, frames=2) as out:
        for k in range(2):
            v = pmedio.Volume(data, affine=np.eye(3, 4), frame_start=10.0 + 20.0 * k, frame_duration=20.0)
            attributes = {key: value + k for key, value in values.items()}
            attributes.update({"ActualFrameDuration": 99000, "ECAT7": {"X_Dimension": 99, "Scale_Factor": 99.0},
                               "Philips": {"xdim": 99}, "Interfile": {"matrix size [1]": 99}})
            v.attributes = attributes
            out.write_volume(v, k + 1)

    with pmedio.open(path) as f:
        frames = f.attributes()["Frames"]
        for k, number in enumerate(f.frame_numbers()):
            v = f.read_volume(number)
            v.reorient("LPS")
            assert v.shape == (4, 3, 2)
            np.testing.assert_array_equal(v.values(), data)
            assert v.frame_duration == 20.0
            assert v.attributes == frames[k]
            assert v.attributes["ActualFrameDuration"] == 20000
            for key, value in values.items():
                if key in stored:
                    assert v.attributes[key] == pytest.approx(value + k, rel=1e-6)
                else:
                    assert v.attributes.get(key) != pytest.approx(value + k, rel=1e-6)


def test_formats():
    assert pmedio.Format is pmedio.MedIOImage.FormatType
    assert pmedio.Format.NIFTI != pmedio.Format.ECAT
