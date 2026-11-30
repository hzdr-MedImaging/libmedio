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

# Tests of the HDF5 layout (docs/hdf5.md) with h5py as independent implementation:
# - the test datasets written by the prototype testsuite/hdf5/tools/medio2hdf5.py are
#   checked with testsuite/hdf5/tools/check_hdf5.py and read back with h5py; the checker
#   has to refuse files that violate the layout,
# - libmedio reads these files as h5py reads them,
# - the files libmedio writes pass the checker and are read with h5py.

import importlib.util
import json
import os
import pathlib
import shutil
import subprocess

import numpy as np
import pytest

import pmedio
from test_volume import DATA_DIR, READABLE, needs_data

h5py = pytest.importorskip("h5py")

TOOLS = pathlib.Path(__file__).resolve().parents[2] / "testsuite" / "hdf5" / "tools"
pytestmark = pytest.mark.skipif(not TOOLS.is_dir(), reason="testsuite/hdf5/tools is not available")


def tool(name):
    spec = importlib.util.spec_from_file_location(name, TOOLS / (name + ".py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


@pytest.fixture(scope="module")
def medio2hdf5():
    return tool("medio2hdf5")


@pytest.fixture(scope="module")
def check_hdf5():
    return tool("check_hdf5")


@needs_data
@pytest.mark.parametrize(("path", "key", "json_name"), READABLE, ids=[r[1] for r in READABLE])
def test_datasets_follow_the_layout(path, key, json_name, tmp_path, medio2hdf5, check_hdf5):
    target = tmp_path / "image.h5"
    medio2hdf5.convert(DATA_DIR / path, target)
    assert [p.name for p in tmp_path.iterdir()] == ["image.h5"]
    assert check_hdf5.check(target).errors == []

    with pmedio.open(DATA_DIR / path) as source, h5py.File(target, "r") as f:
        frames = source.frame_numbers()
        attributes = source.attributes()
        data = f["image/data"]
        assert f["image/volumes/Frame"][()].tolist() == list(frames)
        assert data.shape[0] == len(frames)
        for k, n in enumerate(frames):
            volume = source.read_volume(n)
            # [z][y][x] of the file is (x, y, z) of the volume
            np.testing.assert_array_equal(data[k].transpose(2, 1, 0), volume.values())
            assert f["image/volumes/FrameTimesStart"][k] == volume.frame_start
            assert f["image/volumes/FrameDuration"][k] == volume.frame_duration
        np.testing.assert_array_equal(f["image/affine"][()], source.read_volume(frames[0]).affine)
        assert json.loads(f["header/json"][()]) == attributes
        assert ("Units" in data.attrs) == ("Units" in attributes)
        for name, value in f["header"].attrs.items():
            if isinstance(value, np.ndarray):
                assert [v.decode() if isinstance(v, bytes) else v for v in value] == attributes[name]
            else:
                assert (value.decode() if isinstance(value, bytes) else value) == attributes[name]


def hdf5_support(tmp_path):
    """True if libmedio was built with HDF5 support (it cannot open HDF5 files otherwise)"""
    return pmedio.hdf5_version() is not None


# pmedio.hdf5_version() tells whether HDF5 files can be read and written
def test_hdf5_version(tmp_path):
    version = pmedio.hdf5_version()
    path = tmp_path / "other.h5"
    with h5py.File(path, "w") as f:
        f.attrs["Format"] = "other"
    with pytest.raises(ValueError, match="is an HDF5 file") as error:
        pmedio.open(path)

    if version is None:
        assert "without HDF5 support" in str(error.value)
        with pytest.raises(Exception):
            pmedio.save(tmp_path / "image.h5", np.zeros((2, 2, 2), dtype=np.float32))
        assert [p.name for p in tmp_path.iterdir()] == ["other.h5"]
    else:
        # major.minor.release of a version libmedio supports (1.10 or newer)
        numbers = [int(n) for n in version.split(".")]
        assert len(numbers) == 3 and (numbers[0], numbers[1]) >= (1, 10)
        assert "without HDF5 support" not in str(error.value)
        pmedio.save(tmp_path / "image.h5", np.zeros((2, 2, 2), dtype=np.float32))
        assert pmedio.load(tmp_path / "image.h5").format == pmedio.Format.HDF5


# libmedio reads the files written by the prototype as h5py reads them
@needs_data
@pytest.mark.parametrize(("path", "key", "json_name"), READABLE, ids=[r[1] for r in READABLE])
def test_libmedio_reads_the_layout(path, key, json_name, tmp_path, medio2hdf5):
    if not hdf5_support(tmp_path):
        pytest.skip("libmedio was built without HDF5 support")
    target = tmp_path / "image.h5"
    medio2hdf5.convert(DATA_DIR / path, target)

    with h5py.File(target, "r") as f, pmedio.open(target) as image:
        assert image.format == pmedio.Format.HDF5
        data = f["image/data"]
        frames = f["image/volumes/Frame"][()].tolist()
        assert image.frame_numbers() == frames
        orientation = image.read_volume(frames[0]).orientation
        for k, n in enumerate(frames):
            volume = image.read_volume(n)
            values = volume.values()
            assert values.dtype == data.dtype
            np.testing.assert_array_equal(values, data[k].transpose(2, 1, 0))
            np.testing.assert_array_equal(volume.stored(), values)
            np.testing.assert_array_equal(volume.affine, f["image/affine"][()])
            assert volume.frame_start == f["image/volumes/FrameTimesStart"][k]
            assert volume.frame_duration == f["image/volumes/FrameDuration"][k]

        # the typed attributes of the file, and every key of its JSON object without one
        attributes = image.attributes()
        for name, value in f["header"].attrs.items():
            if isinstance(value, np.ndarray):
                assert attributes[name] == [v.decode() if isinstance(v, bytes) else v for v in value]
            else:
                assert attributes[name] == (value.decode() if isinstance(value, bytes) else value)
        stored = json.loads(f["header/json"][()])
        for name, value in stored.items():
            if name not in ("Frames", "NIfTI", "FrameTimesStart", "FrameDuration"):
                assert attributes[name] == value, name
        assert len(attributes["Frames"]) == len(frames)
        for k, frame in enumerate(attributes["Frames"]):
            assert frame["ActualFrameDuration"] == round(f["image/volumes/FrameDuration"][k] * 1000)
            for name in ("DecayFactor", "FrameReferenceTime"):
                if name in f["image/volumes"]:
                    assert frame[name] == pytest.approx(f["image/volumes/" + name][k], rel=1e-12)

    # the whole image at once, and converted into another format
    loaded = pmedio.load(target)
    with h5py.File(target, "r") as f:
        np.testing.assert_array_equal(loaded.data, np.transpose(f["image/data"][()], (3, 2, 1, 0)))
    converted = tmp_path / "image.nii.gz"
    loaded.save(converted)
    np.testing.assert_array_equal(pmedio.load(converted, orientation=orientation).data, loaded.data)


# files written by libmedio follow the layout: the checker (h5py, independent of libmedio)
# accepts them, and h5py reads the values, positions, timing and attributes of the source
@needs_data
@pytest.mark.parametrize(("path", "key", "json_name"), READABLE, ids=[r[1] for r in READABLE])
def test_libmedio_writes_the_layout(path, key, json_name, tmp_path, check_hdf5):
    if not hdf5_support(tmp_path):
        pytest.skip("libmedio was built without HDF5 support")
    target = tmp_path / "image.h5"

    with pmedio.open(DATA_DIR / path) as source:
        frames = source.frame_numbers()
        attributes = source.attributes()
        with pmedio.create(target, like=source) as out:
            assert out.format == pmedio.Format.HDF5
            for n in frames:
                out.write_volume(source.read_volume(n), n)
            # the file gets its name when it is complete
            assert not target.exists()
        assert [p.name for p in tmp_path.iterdir()] == ["image.h5"]

        result = check_hdf5.check(target)
        assert result.errors == []
        assert not [w for w in result.warnings if "variable-length" in w or "not part of the layout" in w]

        with h5py.File(target, "r") as f:
            assert f.attrs["Format"] == "MEDIO-IMAGE"
            assert f.attrs["Creator"].startswith("libmedio ")
            data = f["image/data"]
            assert data.dtype == np.dtype("<f4")
            assert f["image/volumes/Frame"][()].tolist() == list(frames)
            assert "Gate" not in f["image/volumes"] and "Bed" not in f["image/volumes"]
            for k, n in enumerate(frames):
                # written in the voxel order of ECAT7 with the physical values
                volume = source.read_volume(n)
                volume.reorient("LPI")
                np.testing.assert_array_equal(data[k].transpose(2, 1, 0), volume.values().astype(np.float32))
                np.testing.assert_allclose(f["image/affine"][()], volume.affine, rtol=1e-6, atol=1e-3)
                assert f["image/volumes/FrameTimesStart"][k] == pytest.approx(volume.frame_start, abs=1e-3)
                assert f["image/volumes/FrameDuration"][k] == pytest.approx(volume.frame_duration, abs=1e-3)

            # the unit in both notations, or none
            assert ("Units" in data.attrs) == ("units" in data.attrs)
            if attributes.get("Units") in ("BQML", "KBQCC"):
                assert data.attrs["Units"] == attributes["Units"]
                assert data.attrs["units"] == {"BQML": "Bq/mL", "KBQCC": "kBq/mL"}[attributes["Units"]]

            # the attributes of the dictionary are typed attributes
            typed = dict(f["header"].attrs)
            for name, value in attributes.items():
                entry = pmedio.dictionary_entry(name)
                if entry is None or entry["scope"] != "main" or entry["vr"] == "SQ":
                    continue
                stored = typed.pop(name)
                if isinstance(value, list):
                    assert list(stored) == value
                elif isinstance(value, str):
                    assert stored == value
                else:
                    assert stored == value and stored.dtype == (np.int32 if entry["vr"] in ("IS", "US", "UL") else np.float64)
            assert typed == {}

            # and all attributes are in the JSON object, with those of the frames
            stored = json.loads(f["header/json"][()])
            for name, value in attributes.items():
                if name not in ("Frames", "NIfTI", "FrameTimesStart", "FrameDuration"):
                    assert stored[name] == value, name
            assert len(stored["Frames"]) == len(frames)
            for name in ("DecayFactor", "FrameReferenceTime"):
                source_frames = attributes.get("Frames", [])
                if source_frames and all(name in frame for frame in source_frames):
                    np.testing.assert_allclose(f["image/volumes/" + name][()], [frame[name] for frame in source_frames],
                                               rtol=1e-12)

        # read again by libmedio: the attributes of the source
        with pmedio.open(target) as back:
            for name, value in attributes.items():
                if name not in ("Frames", "NIfTI", "FrameTimesStart", "FrameDuration"):
                    assert back.attributes()[name] == value, name


def test_save_and_create_hdf5(tmp_path, check_hdf5):
    if not hdf5_support(tmp_path):
        pytest.skip("libmedio was built without HDF5 support")
    rng = np.random.default_rng(1)
    values = (rng.random((5, 4, 3, 2)) * 1000).astype(np.float64)
    affine = np.array([[2.0, 0, 0, -4], [0, 2.5, 0, -3], [0, 0, -3.0, 10]])
    image = pmedio.Image(values, affine=affine, frame_start=[0, 60], frame_duration=[60, 120],
                         attributes={"PatientWeight": 72.5, "Units": "BQML", "SeriesNumber": 7})
    for name in ("image.h5", "image.hdf5", "image.hdf"):
        path = tmp_path / name
        image.save(path)
        assert check_hdf5.check(path).errors == []
        with h5py.File(path, "r") as f:
            # float64 values stay float64
            assert f["image/data"].dtype == np.dtype("<f8")
            assert f["header"].attrs["SeriesNumber"] == 7 and f["header"].attrs["SeriesNumber"].dtype == np.int32
            assert f["image/volumes/FrameDuration"][()].tolist() == [60, 120]
        back = pmedio.load(path)
        assert back.format == pmedio.Format.HDF5
        assert back.attributes["PatientWeight"] == 72.5
        assert back.frame_start == [0, 60] and back.frame_duration == [60, 120]
        # the voxels of the image are in the order libmedio writes (LPI): the same values
        np.testing.assert_array_equal(back.data, values)
        np.testing.assert_array_equal(back.affine, affine)
        path.unlink()

    # existing files are replaced only with overwrite=True, and only by a complete file
    path = tmp_path / "image.h5"
    path.write_bytes(b"existing")
    with pytest.raises(FileExistsError):
        image.save(path)
    assert path.read_bytes() == b"existing"
    image.save(path, overwrite=True)
    assert check_hdf5.check(path).errors == []
    assert sorted(p.name for p in tmp_path.iterdir()) == ["image.h5"]

    # the format given explicitly
    other = tmp_path / "image.dat"
    image.save(other, format=pmedio.Format.HDF5)
    assert pmedio.load(other).format == pmedio.Format.HDF5


# the defined terms of DICOM Units (0054,1001) with the UCUM codes DICOM PS3.3 C.8.9.1.1.3
# (edition 2026e) gives for them, here with the symbol L of the litre as the layout writes
# it (DICOM: l); STDDEV has no code in DICOM, KBQCC is a term of libmedio
DICOM_UNITS = {
    "CNTS": "{counts}", "NONE": "1", "CM2": "cm2", "CM2ML": "cm2/mL", "PCNT": "%", "CPS": "{counts}/s",
    "BQML": "Bq/mL", "MGMINML": "mg/min/mL", "UMOLMINML": "umol/min/mL", "MLMING": "mL/min/g",
    "MLG": "mL/g", "1CM": "/cm", "UMOLML": "umol/mL", "PROPCNTS": "{propcounts}",
    "PROPCPS": "{propcounts}/s", "MLMINML": "mL/min/mL", "MLML": "mL/mL", "GML": "g/mL",
}


@pytest.mark.parametrize("term, ucum", sorted({**DICOM_UNITS, "STDDEV": "{stddev}", "KBQCC": "kBq/mL"}.items()))
def test_units_of_the_layout(tmp_path, check_hdf5, medio2hdf5, term, ucum):
    """libmedio writes every term of Units with its UCUM notation, and reads it back."""
    assert medio2hdf5.UCUM[term] == ucum and check_hdf5.UCUM[term] == ucum
    if not hdf5_support(tmp_path):
        pytest.skip("libmedio was built without HDF5 support")
    path = tmp_path / "units.h5"
    image = pmedio.Image(np.ones((4, 3, 2, 1), dtype=np.float32), attributes={"Units": term})
    image.save(path)
    result = check_hdf5.check(path)
    assert result.errors == [] and not [w for w in result.warnings if "nit" in w]
    with h5py.File(path, "r") as f:
        assert f.attrs["FormatVersion"] == "1.0"
        assert f["image/data"].attrs["Units"] == term
        assert f["image/data"].attrs["units"] == ucum
        assert f["header"].attrs["Units"] == term
    assert pmedio.load(path).attributes["Units"] == term


def test_other_units(tmp_path, check_hdf5):
    """A unit that is no term of the layout is kept with the header only; the checker
    names units that do not belong to their term."""
    assert set(check_hdf5.UCUM) == set(DICOM_UNITS) | {"STDDEV", "KBQCC"}
    if not hdf5_support(tmp_path):
        pytest.skip("libmedio was built without HDF5 support")
    path = tmp_path / "other.h5"
    pmedio.Image(np.ones((4, 3, 2, 1), dtype=np.float32), attributes={"Units": "FURLONGS"}).save(path)
    with h5py.File(path, "r") as f:
        assert "Units" not in f["image/data"].attrs and "units" not in f["image/data"].attrs
        assert f["header"].attrs["Units"] == "FURLONGS"
    assert check_hdf5.check(path).errors == []
    assert pmedio.load(path).attributes["Units"] == "FURLONGS"

    text = h5py.string_dtype("utf-8")
    for units, warned in (("Bq/ml", False), ("Bq/mL", False), ("kBq/mL", True)):
        valid_file(path)
        with h5py.File(path, "r+") as f:
            f["image/data"].attrs.modify("units", np.array(units, dtype=text))
        result = check_hdf5.check(path)
        assert result.errors == []
        assert bool([w for w in result.warnings if "is not the unit of Units" in w]) == warned
    with h5py.File(path, "r+") as f:
        f["image/data"].attrs.modify("Units", np.array("FURLONGS", dtype=text))
    assert [w for w in check_hdf5.check(path).warnings if "none of the terms" in w]


# an HDF5 file gets its name when it is closed: if that fails, close() says so
@needs_data
def test_failed_completion_is_reported(tmp_path):
    if not hdf5_support(tmp_path):
        pytest.skip("libmedio was built without HDF5 support")
    volume = pmedio.Volume(np.ones((4, 3, 2), dtype=np.float32), affine=np.eye(3, 4))

    def occupy(path):
        # a directory that cannot be replaced by the new file
        path.mkdir()
        (path / "content").write_text("kept")

    # close()
    target = tmp_path / "close.h5"
    out = pmedio.create(target)
    out.write_volume(volume, 1)
    occupy(target)
    with pytest.raises(OSError, match="unable to complete .*close.h5"):
        out.close()
    assert out.closed
    out.close()   # reported once

    # leaving the with block
    target = tmp_path / "with.h5"
    with pytest.raises(OSError, match="unable to complete"):
        with pmedio.create(target) as out:
            out.write_volume(volume, 1)
            occupy(target)

    # an exception on its way is not replaced
    target = tmp_path / "exception.h5"
    with pytest.raises(KeyError):
        with pmedio.create(target) as out:
            out.write_volume(volume, 1)
            occupy(target)
            raise KeyError("other")

    # nothing but the directories is left, with their content
    assert sorted(p.name for p in tmp_path.iterdir()) == ["close.h5", "exception.h5", "with.h5"]
    for name in ("close.h5", "exception.h5", "with.h5"):
        assert [p.name for p in (tmp_path / name).iterdir()] == ["content"]

    # a file with the main header of a source but without a volume is not written
    target = tmp_path / "empty.h5"
    with pmedio.open(DATA_DIR / "ecat/pet-static.v") as source:
        with pytest.raises(OSError, match="unable to complete .*no volume"):
            with pmedio.create(target, like=source):
                pass
    assert not target.exists()

    # a file created without a source and without a volume is removed silently, like the
    # files of the other formats
    target = tmp_path / "pending.h5"
    with pmedio.create(target):
        pass
    assert not target.exists()


def test_other_hdf5_files_are_refused(tmp_path):
    if not hdf5_support(tmp_path):
        pytest.skip("libmedio was built without HDF5 support")
    path = tmp_path / "other.h5"
    with h5py.File(path, "w") as f:
        f.create_dataset("entry/data/data", data=np.zeros((2, 3, 4), dtype="<f4"))
    with pytest.raises(ValueError, match="is an HDF5 file.*another layout"):
        pmedio.open(path)
    with pytest.raises(ValueError, match="is an HDF5 file"):
        pmedio.load(path)


def test_images_written_by_itk(tmp_path):
    """libmedio reads the HDF5 files ITK writes (itk::HDF5ImageIO): the values and the
    position of every voxel are those ITK itself gives for the file."""
    sitk = pytest.importorskip("SimpleITK")
    if not hdf5_support(tmp_path):
        pytest.skip("libmedio was built without HDF5 support")

    def affine_of(image):
        """3 x 4 affine of the first three axes from the positions ITK gives"""
        n = image.GetDimension()
        zero = np.array(image.TransformIndexToPhysicalPoint((0,) * n))[:3]
        steps = []
        for axis in range(3):
            index = [0] * n
            index[axis] = 1
            steps.append(np.array(image.TransformIndexToPhysicalPoint(tuple(index)))[:3] - zero)
        return np.column_stack(steps + [zero])

    rng = np.random.default_rng(7)
    cases = {
        "float.h5": (rng.random((5, 4, 3)).astype(np.float32) * 1000, np.float32),          # [z][y][x]
        "short.h5": (rng.integers(-3000, 3000, (5, 4, 3)).astype(np.int16), np.float32),
        "ushort.h5": (rng.integers(0, 60000, (5, 4, 3)).astype(np.uint16), np.float32),
        "int.h5": (rng.integers(-2**31, 2**31 - 1, (5, 4, 3)).astype(np.int32), np.float64),
        "double.h5": (rng.random((5, 4, 3)) * 1e6, np.float64),
        "dynamic.h5": (rng.random((6, 5, 4, 3)).astype(np.float32), np.float32),            # [t][z][y][x]
    }
    for name, (array, dtype) in cases.items():
        image = sitk.GetImageFromArray(array, isVector=False)
        n = image.GetDimension()
        image.SetOrigin((-30.5, 12.25, 100.0) + ((20.0,) if n == 4 else ()))
        image.SetSpacing((2.0, 2.5, 3.25) + ((45.0,) if n == 4 else ()))
        # oblique axes, the third towards feet
        direction = np.eye(n)
        direction[:3, :3] = [[0.8, -0.6, 0.0], [0.6, 0.8, 0.0], [0.0, 0.0, -1.0]]
        image.SetDirection(direction.ravel().tolist())
        image.SetMetaData("PatientName", "Doe^Jane")
        image.SetMetaData("PatientWeight", "72.5")
        path = tmp_path / name
        sitk.WriteImage(image, str(path), useCompression=(name != "float.h5"))

        read = sitk.ReadImage(str(path))
        expected = sitk.GetArrayFromImage(read)
        expected = expected[np.newaxis] if n == 3 else expected
        loaded = pmedio.load(path)
        assert loaded.format == pmedio.Format.HDF5
        assert loaded.data.dtype == dtype
        np.testing.assert_array_equal(loaded.data, expected.transpose(3, 2, 1, 0).astype(dtype))
        np.testing.assert_allclose(loaded.affine, affine_of(read), rtol=1e-12, atol=1e-9)
        assert loaded.attributes["PatientName"] == "Doe^Jane"
        assert loaded.attributes["PatientWeight"] == 72.5
        if n == 4:
            # origin and spacing of the fourth axis: start of the first frame and duration (s)
            assert loaded.frame_start == [20.0 + 45.0 * k for k in range(6)]
            assert loaded.frame_duration == [45.0] * 6
        else:
            assert loaded.frame_start == [0.0] and loaded.frame_duration == [0.0]

        # converted into the layout of libmedio: the same values at the same positions
        loaded.save(tmp_path / (name + ".medio.h5"))
        converted = pmedio.load(tmp_path / (name + ".medio.h5"))
        np.testing.assert_array_equal(converted.data, loaded.data)
        np.testing.assert_allclose(converted.affine, loaded.affine, rtol=1e-12, atol=1e-9)
        assert converted.frame_start == loaded.frame_start and converted.frame_duration == loaded.frame_duration
        assert converted.attributes["PatientWeight"] == 72.5

    # images with several components per voxel are refused
    vector = sitk.GetImageFromArray(np.zeros((2, 3, 4, 3), dtype=np.float32), isVector=True)
    sitk.WriteImage(vector, str(tmp_path / "vector.h5"))
    with pytest.raises(ValueError, match="several components per voxel"):
        pmedio.open(tmp_path / "vector.h5")


def itk_affine(image):
    """3 x 4 affine of the first three axes from the positions ITK gives"""
    n = image.GetDimension()
    zero = np.array(image.TransformIndexToPhysicalPoint((0,) * n))[:3]
    steps = []
    for axis in range(3):
        index = [0] * n
        index[axis] = 1
        steps.append(np.array(image.TransformIndexToPhysicalPoint(tuple(index)))[:3] - zero)
    return np.column_stack(steps + [zero])


@needs_data
@pytest.mark.parametrize("path, key, json_name", READABLE)
def test_itk_reads_the_images_libmedio_writes(path, key, json_name, tmp_path):
    """Every test dataset written as image of ITK (layout="itk") is read by ITK with the
    values and positions of the source, and by libmedio with all it had."""
    sitk = pytest.importorskip("SimpleITK")
    if not hdf5_support(tmp_path):
        pytest.skip("libmedio was built without HDF5 support")
    source = pmedio.load(DATA_DIR / path, orientation="LPI")
    target = tmp_path / "image.h5"
    source.save(target, layout="itk")

    # what ITK reads: the values [t][z][y][x] and the position of every voxel
    image = sitk.ReadImage(str(target))
    frames = len(source)
    assert image.GetDimension() == (3 if frames == 1 else 4)
    assert image.GetSize()[:3] == source.data.shape[:3]
    values = sitk.GetArrayFromImage(image)
    values = values[np.newaxis] if frames == 1 else values
    np.testing.assert_array_equal(values.transpose(3, 2, 1, 0), source.data.astype(values.dtype))
    np.testing.assert_allclose(itk_affine(image), source.affine, rtol=1e-6, atol=1e-3)

    # the attributes of the dictionary as text entries of the metadata, as ITK gives them
    attributes = source.attributes
    for name in ("PatientName", "PatientID", "Units", "AcquisitionDateTime"):
        if name in attributes:
            assert image.GetMetaData(name) == attributes[name]
    if "PatientWeight" in attributes:
        assert float(image.GetMetaData("PatientWeight")) == attributes["PatientWeight"]
    stored = json.loads(image.GetMetaData("MEDIO_JSON"))
    assert stored["FrameTimesStart"] == source.frame_start and stored["FrameDuration"] == source.frame_duration

    # the file itself, as ITK writes its own: strings of one element declared as ASCII
    with h5py.File(target, "r") as f:
        group = f["ITKImage/0"]
        assert "Format" not in f.attrs and "image" not in f
        assert group["Dimension"][()].tolist() == list(source.data.shape[:3]) + ([frames] if frames > 1 else [])
        assert group["VoxelData"].shape == ((frames,) if frames > 1 else ()) + source.data.shape[2::-1]
        assert group["VoxelType"][0] in (b"FLOAT", b"DOUBLE")
        for name, entry in group["MetaData"].items():
            assert entry.shape == (1,) and h5py.check_string_dtype(entry.dtype).encoding == "ascii", name

    # libmedio reads the image with its frame times and attributes
    with pmedio.open(target) as f:
        assert f.format == pmedio.Format.HDF5 and f.layout == "itk"
    back = pmedio.load(target, orientation="LPI")
    np.testing.assert_array_equal(back.data, source.data.astype(back.data.dtype))
    np.testing.assert_allclose(back.affine, source.affine, rtol=1e-6, atol=1e-3)
    assert back.frame_start == source.frame_start and back.frame_duration == source.frame_duration
    for name, value in attributes.items():
        if name not in ("NIfTI", "FrameTimesStart", "FrameDuration"):
            assert back.attributes[name] == value, name


def test_layout_of_hdf5_files(tmp_path):
    """The layout is an option of new HDF5 files: the default is the layout of libmedio."""
    sitk = pytest.importorskip("SimpleITK")
    if not hdf5_support(tmp_path):
        pytest.skip("libmedio was built without HDF5 support")
    rng = np.random.default_rng(3)
    data = rng.random((4, 3, 2, 3)).astype(np.float32)
    affine = np.array([[2.0, 0, 0, -4], [0, 2.5, 0, -3], [0, 0, -3.0, 10]])
    attributes = {"PatientWeight": 72.5, "PatientName": "Müller^Hans", "Units": "BQML", "SeriesNumber": 7,
                  "CorrectedImage": ["DECY", "ATTN"],
                  "RadionuclideCodeSequence": {"CodeValue": "C-111A1", "CodingSchemeDesignator": "SRT"}}
    regular = pmedio.Image(data, affine=affine, frame_start=[10, 40, 70], frame_duration=[30, 30, 30], attributes=attributes)
    irregular = pmedio.Image(data, affine=affine, frame_start=[0, 30, 90], frame_duration=[30, 60, 120], attributes=attributes)

    for name, layout, expected in (("default.h5", None, "medio"), ("medio.h5", "medio", "medio"), ("itk.h5", "itk", "itk"),
                                   ("upper.h5", "ITK", "itk")):
        regular.save(tmp_path / name, layout=layout)
        with pmedio.open(tmp_path / name) as f:
            assert f.layout == expected
    pmedio.save(tmp_path / "function.h5", regular, layout="itk")
    with pmedio.create(tmp_path / "created.h5", layout="itk") as out:
        assert out.layout == "itk"
        out.write_volume(regular.volume(0), 1)
    with pmedio.open(tmp_path / "function.h5") as a, pmedio.open(tmp_path / "created.h5") as b:
        assert a.layout == "itk" and b.layout == "itk" and len(b.frame_numbers()) == 1

    # the fourth axis of ITK: start of the first frame and duration of equally long frames
    # that follow each other, otherwise origin 0 and spacing 1; the times are in the JSON
    image = sitk.ReadImage(str(tmp_path / "itk.h5"))
    assert image.GetOrigin()[3] == 10.0 and image.GetSpacing()[3] == 30.0
    irregular.save(tmp_path / "irregular.h5", layout="itk")
    image = sitk.ReadImage(str(tmp_path / "irregular.h5"))
    assert image.GetOrigin()[3] == 0.0 and image.GetSpacing()[3] == 1.0
    assert pmedio.load(tmp_path / "irregular.h5").frame_start == [0.0, 30.0, 90.0]
    assert pmedio.load(tmp_path / "irregular.h5").frame_duration == [30.0, 60.0, 120.0]
    # several values of a key are one text separated by backslashes, a code is in the JSON only
    assert image.GetMetaData("CorrectedImage") == "DECY\\ATTN"
    assert image.GetMetaData("PatientWeight") == "72.5" and image.GetMetaData("SeriesNumber") == "7"
    assert image.GetMetaData("PatientName") == "Müller^Hans"
    assert not image.HasMetaDataKey("RadionuclideCodeSequence")
    read = pmedio.load(tmp_path / "irregular.h5").attributes
    assert [frame["ActualFrameDuration"] for frame in read.pop("Frames")] == [30000, 60000, 120000]
    assert read == irregular.attributes

    # a program that changes an entry changes the attribute: the entries are the valid ones
    with h5py.File(tmp_path / "irregular.h5", "r+") as f:
        del f["ITKImage/0/MetaData/PatientWeight"]
        f["ITKImage/0/MetaData"].create_dataset("PatientWeight", data=np.array([b"80.25"], dtype=object),
                                                dtype=h5py.string_dtype("ascii"))
    assert pmedio.load(tmp_path / "irregular.h5").attributes["PatientWeight"] == 80.25

    # the layout is no property of other formats, and there are no other layouts
    with pytest.raises(ValueError, match="only HDF5 files have a layout"):
        regular.save(tmp_path / "image.nii", layout="itk")
    with pytest.raises(ValueError, match="unknown layout"):
        regular.save(tmp_path / "other.h5", layout="nexus")
    with pytest.raises(TypeError):
        regular.save(tmp_path / "other.h5", layout=1)
    assert not (tmp_path / "image.nii").exists() and not (tmp_path / "other.h5").exists()
    regular.save(tmp_path / "image.nii")
    with pmedio.open(tmp_path / "image.nii") as f:
        assert f.layout is None

    # an image of ITK has one position of the voxels: frames at other positions are refused
    with pmedio.create(tmp_path / "moved.h5", layout="itk") as out:
        out.write_volume(regular.volume(0), 1)
        moved = regular.volume(1)
        moved.affine = affine + np.array([[0, 0, 0, 0], [0, 0, 0, 0], [0, 0, 0, 50.0]])
        with pytest.raises(RuntimeError):
            out.write_volume(moved, 2)


MINC_FIXTURES = pathlib.Path(__file__).resolve().parents[2] / "testsuite" / "hdf5" / "data" / "minc"


@pytest.mark.skipif(not (MINC_FIXTURES / "expected.json").is_file(), reason="testsuite/hdf5/data/minc is not available")
def test_minc2_files(tmp_path):
    """libmedio reads MINC 2 files (written by the MINC tools) like nibabel does: the real
    values and the position of every voxel."""
    nibabel = pytest.importorskip("nibabel")
    if not hdf5_support(tmp_path):
        pytest.skip("libmedio was built without HDF5 support")
    expected = json.loads((MINC_FIXTURES / "expected.json").read_text(encoding="utf-8"))["files"]
    compared = 0
    for name, entry in expected.items():
        path = MINC_FIXTURES / name
        if not entry["valid"]:
            with pytest.raises(ValueError, match="is an HDF5 file"):
                pmedio.open(path)
            continue
        with pmedio.open(path) as f:
            assert f.format == pmedio.Format.HDF5 and f.layout == "minc"
        image = pmedio.load(path)
        assert image.frame_start == [v["start"] for v in entry["volumes"]]
        assert image.frame_duration == [v["duration"] for v in entry["volumes"]]

        try:
            reference = nibabel.load(str(path))
        except ValueError:
            continue        # nibabel does not read frames at other than regular times
        values = np.asarray(reference.dataobj)                       # the axes in the order of the file
        values = values[np.newaxis] if values.ndim == 3 else values
        np.testing.assert_allclose(image.data.transpose(3, 2, 1, 0), values, rtol=1e-6)
        # nibabel: RAS, voxel axes in the order of the file; libmedio: LPS, the last axis first
        lps = (np.diag([-1.0, -1.0, 1.0, 1.0]) @ reference.affine)[:3]
        spatial = lps[:, [-2, -3, -4, -1]] if lps.shape[1] == 4 else lps
        np.testing.assert_allclose(image.affine, spatial, rtol=1e-9, atol=1e-9)
        compared += 1

        # converted into the own layout and into NIfTI, the values keep their positions
        image.save(tmp_path / (name + ".h5"))
        converted = pmedio.load(tmp_path / (name + ".h5"), orientation=image.volume(0).orientation)
        np.testing.assert_allclose(converted.data, image.data, rtol=1e-6)
        np.testing.assert_allclose(converted.affine, image.affine, rtol=1e-6, atol=1e-3)
        assert converted.attributes.get("MINC") == image.attributes.get("MINC")
    assert compared >= 5


def minc_tools_affine(path):
    """3 x 4 affine (LPS, the last dimension of the file first) from what mincinfo tells
    about the dimensions of a MINC 2 file, and the number of frames (0: no dimension time)"""
    def mincinfo(*arguments):
        return subprocess.run(["mincinfo"] + list(arguments) + [str(path)], check=True, capture_output=True, text=True).stdout.split()
    names = mincinfo("-vardims", "image")
    frames = int(mincinfo("-dimlength", "time")[0]) if names[0] == "time" else 0
    ras = np.zeros((3, 4))
    for axis, name in enumerate(reversed(names[-3:])):
        step = float(mincinfo("-attvalue", name + ":step")[0])
        start = float(mincinfo("-attvalue", name + ":start")[0])
        cosines = np.array([float(v) for v in mincinfo("-attvalue", name + ":direction_cosines")])
        ras[:, axis] = cosines * step
        ras[:, 3] += cosines * start
    return np.diag([-1.0, -1.0, 1.0]) @ ras, frames


def assert_same_voxels(values, affine, data, source_affine):
    """The values [frame][z][y][x] of a file with the positions of affine (3 x 4, x first)
    are the values data[x][y][z][frame] at the positions of source_affine, whatever the
    order and direction of the voxel axes of the file are."""
    values = values.transpose(3, 2, 1, 0)
    assert values.shape[3] == data.shape[3] and values.dtype == data.dtype
    index = np.indices(values.shape[:3]).reshape(3, -1)
    world = affine[:, :3] @ index + affine[:, 3:]
    source = np.linalg.solve(source_affine[:, :3], world - source_affine[:, 3:])
    np.testing.assert_allclose(source, np.rint(source), atol=1e-6)
    source = np.rint(source).astype(int)
    assert source.min() >= 0 and (source.max(axis=1) < np.array(data.shape[:3])).all()
    assert len(np.unique(np.ravel_multi_index(source, data.shape[:3]))) == data[..., 0].size
    np.testing.assert_array_equal(values.reshape(-1, data.shape[3]), data[tuple(source)])


def check_minc_file(path, data, affine, frame_start, frame_duration):
    """What other programs read from a MINC 2 file libmedio wrote: h5py (the file as it
    is), nibabel and, if they are installed, the MINC tools. data is [x][y][z][frame] at
    the positions of affine; returns True if the MINC tools were there."""
    nibabel = pytest.importorskip("nibabel")
    frames = data.shape[3]
    regular = frames > 1 and frame_duration[0] > 0 and all(
        d == frame_duration[0] and s == frame_start[0] + k * frame_duration[0]
        for k, (s, d) in enumerate(zip(frame_start, frame_duration)))
    finite = np.where(np.isfinite(data), data, np.nan)

    with h5py.File(path, "r") as f:
        assert "Format" not in f.attrs and "image" not in f and "ITKImage" not in f
        image = f["minc-2.0/image/0/image"]
        names = image.attrs["dimorder"].decode().split(",")
        assert sorted(names[-3:]) == ["xspace", "yspace", "zspace"] and len(names) == image.ndim
        assert (names[0] == "time") == (frames > 1)
        in_file = image[...] if frames > 1 else image[...][np.newaxis]
        ras = np.zeros((3, 4))
        for index, name in enumerate(names[-3:]):
            dimension = f["minc-2.0/dimensions"][name]
            assert dimension.attrs["length"] == image.shape[image.ndim - 3 + index]
            assert dimension.attrs["spacing"] == b"regular__" and dimension.shape == ()
            # the dimension is the axis it mostly runs along, and its direction is the positive one
            cosines = dimension.attrs["direction_cosines"]
            assert np.argmax(np.abs(cosines)) == "xyz".index(name[0]) and cosines.max() == np.abs(cosines).max()
            np.testing.assert_allclose(np.linalg.norm(cosines), 1.0, rtol=1e-12)
            ras[:, 2 - index] = cosines * dimension.attrs["step"]
            ras[:, 3] += cosines * dimension.attrs["start"]
        file_affine = np.diag([-1.0, -1.0, 1.0]) @ ras
        assert_same_voxels(in_file, file_affine, data, affine)

        assert image.attrs["valid_range"].tolist() == [np.nanmin(finite), np.nanmax(finite)]
        if frames > 1:
            time, width = f["minc-2.0/dimensions/time"], f["minc-2.0/info/time-width"]
            assert time[...].tolist() == frame_start and width[...].tolist() == frame_duration
            assert time.attrs["spacing"] == width.attrs["spacing"] == (b"regular__" if regular else b"irregular")
            assert f["minc-2.0/image/0/image-min"][...].tolist() == np.nanmin(finite, axis=(0, 1, 2)).tolist()
            assert f["minc-2.0/image/0/image-max"][...].tolist() == np.nanmax(finite, axis=(0, 1, 2)).tolist()
            if regular:
                assert time.attrs["start"] == frame_start[0] and time.attrs["step"] == frame_duration[0]
        else:
            assert "time" not in f["minc-2.0/dimensions"] and "time-width" not in f["minc-2.0/info"]
            assert f["minc-2.0/image/0/image-min"][()] == np.nanmin(finite)
            assert f["minc-2.0/image/0/image-max"][()] == np.nanmax(finite)
        # every attribute is a number or a text of fixed length, as the MINC library writes it
        def attributes(name, item):
            for key in item.attrs:
                text = h5py.h5a.open(item.id, key.encode()).get_type()
                assert not isinstance(text, h5py.h5t.TypeStringID) or not text.is_variable_str(), (name, key)
        f.visititems(attributes)

    # nibabel (RAS, the voxel axes in the order of the file) reads frames at regular times only
    if frames == 1 or regular:
        reference = nibabel.load(str(path))
        values = np.asarray(reference.dataobj)
        lps = (np.diag([-1.0, -1.0, 1.0, 1.0]) @ reference.affine)[:3]
        assert_same_voxels(values if frames > 1 else values[np.newaxis],
                           lps[:, [-2, -3, -4, -1]] if frames > 1 else lps[:, [2, 1, 0, 3]], data, affine)
    else:
        with pytest.raises(ValueError, match="Irregular spacing"):
            nibabel.load(str(path))

    # the MINC library: the real values and the description of the dimensions
    if shutil.which("mincextract") and shutil.which("mincinfo"):
        single = data.dtype == np.float32
        extracted = subprocess.run(["mincextract", "-float" if single else "-double", "-little-endian", str(path)],
                                   check=True, capture_output=True).stdout
        tools_affine, tools_frames = minc_tools_affine(path)
        assert tools_frames == (frames if frames > 1 else 0)
        assert_same_voxels(np.frombuffer(extracted, dtype="<f4" if single else "<f8").reshape(in_file.shape),
                           tools_affine, data, affine)
        return True
    return False


@needs_data
@pytest.mark.parametrize("path, key, json_name", READABLE)
def test_other_programs_read_the_minc_files_libmedio_writes(path, key, json_name, tmp_path):
    """Every test dataset written as MINC 2 file (the extension .mnc or layout="minc") is
    read by h5py, nibabel and the MINC tools with the values and positions of the source,
    and by libmedio with all it had."""
    if not hdf5_support(tmp_path):
        pytest.skip("libmedio was built without HDF5 support")
    source = pmedio.load(DATA_DIR / path, orientation="LPI")
    target = tmp_path / "image.mnc"
    source.save(target)
    check_minc_file(target, source.data, source.affine, source.frame_start, source.frame_duration)

    # the attributes MINC has a place for, as the MINC library names them
    attributes = source.attributes
    with h5py.File(target, "r") as f:
        patient = f["minc-2.0/info/patient"].attrs if "patient" in f["minc-2.0/info"] else {}
        for name, field in (("PatientName", "full_name"), ("PatientID", "identification")):
            assert (patient[field].decode() if field in patient else None) == attributes.get(name)
        assert patient.get("weight") == attributes.get("PatientWeight")
        if "PatientBirthDate" in attributes:
            assert patient["birthdate"].decode() == attributes["PatientBirthDate"].replace("-", "")
        if "PatientSex" in attributes:
            assert patient["sex"] == {"M": b"male__", "F": b"female", "O": b"other_"}[attributes["PatientSex"]]
        stored = json.loads(f["minc-2.0/info/medio"].attrs["json"].decode())
        assert stored["FrameTimesStart"] == source.frame_start and stored["FrameDuration"] == source.frame_duration
        assert f["minc-2.0"].attrs["history"].decode().startswith("libmedio ")

    # libmedio reads the file with its frame times and attributes
    with pmedio.open(target) as f:
        assert f.format == pmedio.Format.HDF5 and f.layout == "minc"
    back = pmedio.load(target, orientation="LPI")
    np.testing.assert_array_equal(back.data, source.data.astype(back.data.dtype))
    np.testing.assert_allclose(back.affine, source.affine, rtol=1e-6, atol=1e-3)
    assert back.frame_start == source.frame_start and back.frame_duration == source.frame_duration
    for name, value in attributes.items():
        if name not in ("NIfTI", "FrameTimesStart", "FrameDuration"):
            assert back.attributes[name] == value, name


def test_writing_minc2_files(tmp_path):
    """MINC 2 files of images at any position: axes in another order, in the other
    direction and oblique ones, frames at regular and at other times."""
    if not hdf5_support(tmp_path):
        pytest.skip("libmedio was built without HDF5 support")
    rng = np.random.default_rng(5)
    c, s = np.cos(0.3), np.sin(0.3)
    plain = np.array([[2.0, 0, 0, -4], [0, 2.5, 0, -3], [0, 0, 3.0, 10]])
    turn = np.array([[1.0, 0, 0], [0, c, -s], [0, s, c]])
    affines = {
        "plain": plain,
        "mirrored": np.array([[-2.0, 0, 0, 4], [0, 2.5, 0, -3], [0, 0, -3.0, 10]]),
        "sagittal": np.array([[0, 0, 2.0, -4], [-2.5, 0, 0, 3], [0, -3.0, 0, 10]]),     # x of the voxels is y of the world
        "oblique": turn @ plain,
        "sheared": np.array([[2.0, 0.5, 0, -4], [0, 2.5, 0.25, -3], [0.1, 0, 3.0, 10]]),
        "oblique-sagittal": turn @ np.array([[0, 0, -2.0, -4], [2.5, 0, 0, 3], [0, -3.0, 0, 10]]),
    }
    attributes = {"PatientWeight": 72.5, "PatientName": "Müller^Hans", "PatientID": "4711", "PatientSex": "F",
                  "PatientBirthDate": "1926-06-03", "Units": "BQML", "SeriesNumber": 7,
                  "Radiopharmaceutical": "FDG", "RadionuclideHalfLife": 6586.2, "RadionuclideTotalDose": 3.0e8,
                  "CorrectedImage": ["DECY", "ATTN"],
                  "RadionuclideCodeSequence": {"CodeValue": "C-111A1", "CodingSchemeDesignator": "SRT"}}
    tools = False
    for name, affine in affines.items():
        for kind, dtype, start, duration in (("static", np.float32, [20.0], [600.0]),
                                             ("regular", np.float64, [10.0, 40.0, 70.0], [30.0, 30.0, 30.0]),
                                             ("irregular", np.float32, [0.0, 30.5, 90.5], [30.5, 60.0, 120.25])):
            data = (rng.normal(size=(4, 3, 2, len(start))) * 1000.0).astype(dtype)
            image = pmedio.Image(data, affine=affine, frame_start=start, frame_duration=duration, attributes=attributes)
            path = tmp_path / (name + "-" + kind + ".mnc")
            image.save(path, layout="minc")
            tools = check_minc_file(path, data, affine, start, duration) or tools

            back = pmedio.load(path, orientation=image.volume(0).orientation)
            np.testing.assert_array_equal(back.data, data)
            assert back.data.dtype == dtype
            np.testing.assert_allclose(back.affine, affine, rtol=1e-9, atol=1e-9)
            assert back.frame_start == start and back.frame_duration == duration
            read = back.attributes
            assert [frame["ActualFrameDuration"] for frame in read.pop("Frames")] == [d * 1000 for d in duration]
            assert read.pop("MINC") == {
                "patient": {"full_name": "Müller^Hans", "identification": "4711", "sex": "female", "birthdate": "19260603",
                            "weight": 72.5},
                "acquisition": {"tracer": "FDG", "radionuclide_halflife": 6586.2, "injection_dose": 3.0e8, "dose_units": "Bq"}}
            assert read == image.attributes
    if os.environ.get("MEDIO_REQUIRE_MINC_TOOLS"):
        assert tools, "the MINC tools (mincinfo, mincextract) were not found"

    # the layout is that of the file name unless it is given
    image = pmedio.Image(data, affine=plain, frame_start=start, frame_duration=duration, attributes=attributes)
    for name, layout, expected in (("a.mnc", None, "minc"), ("b.MNC", None, "minc"), ("c.mnc", "medio", "medio"),
                                   ("d.mnc", "itk", "itk"), ("e.h5", "minc", "minc"), ("f.h5", "MINC", "minc")):
        image.save(tmp_path / name, layout=layout)
        with pmedio.open(tmp_path / name) as f:
            assert f.layout == expected, name
    with pmedio.create(tmp_path / "created.mnc") as out:
        assert out.layout == "minc"
        out.write_volume(image.volume(0), 1)

    # A program that changes a field of the file changes the attribute, and the fields
    # of the file are written again: those of the attributes with their values.
    path = tmp_path / "plain-irregular.mnc"
    with h5py.File(path, "r+") as f:
        f["minc-2.0/info/patient"].attrs["weight"] = 80.25
        f["minc-2.0/info/acquisition"].attrs["injection_dose"] = 5.0
        f["minc-2.0/info/acquisition"].attrs["dose_units"] = np.bytes_(b"mCurie")
        study = f["minc-2.0/info"].create_dataset("study", (), "i4")
        study.attrs["study_id"] = np.bytes_(b"S-17")
        study.attrs["field_value"] = 3.0
        study.attrs["position"] = np.array([1.5, 2.5])
    changed = pmedio.load(path)
    assert changed.attributes["PatientWeight"] == 80.25 and changed.attributes["RadionuclideTotalDose"] == 1.85e8
    assert changed.attributes["MINC"]["study"] == {"study_id": "S-17", "field_value": 3.0, "position": [1.5, 2.5]}
    attributes = dict(changed.attributes, PatientWeight=81.5)
    again = pmedio.Image(changed.data, affine=changed.affine, frame_start=changed.frame_start,
                         frame_duration=changed.frame_duration, attributes=attributes)
    again.save(tmp_path / "again.mnc")
    with h5py.File(tmp_path / "again.mnc", "r") as f:
        info = f["minc-2.0/info"]
        assert info["patient"].attrs["weight"] == 81.5 and info["patient"].attrs["full_name"].decode() == "Müller^Hans"
        assert info["acquisition"].attrs["injection_dose"] == 1.85e8 and info["acquisition"].attrs["dose_units"] == b"Bq"
        assert info["study"].attrs["study_id"] == b"S-17" and info["study"].attrs["field_value"] == 3.0
        assert info["study"].attrs["position"].tolist() == [1.5, 2.5]
        assert "MINC" not in json.loads(info["medio"].attrs["json"].decode())

    # A MINC 2 file has one position of the voxels, frames in their order and independent
    # axes: other volumes are refused, and no file is left behind.
    with pmedio.create(tmp_path / "moved.mnc") as out:
        out.write_volume(image.volume(0), 1)
        moved = image.volume(1)
        moved.affine = plain + np.array([[0, 0, 0, 0], [0, 0, 0, 0], [0, 0, 0, 50.0]])
        with pytest.raises(RuntimeError):
            out.write_volume(moved, 2)
        with pytest.raises(RuntimeError):
            out.write_volume(image.volume(2), 3)
    flat = image.volume(0)
    flat.affine = np.array([[2.0, 4.0, 0, -4], [0, 0, 2.5, -3], [0, 0, 3.0, 10]])
    with pytest.raises(RuntimeError):
        with pmedio.create(tmp_path / "flat.mnc") as out:
            out.write_volume(flat, 1)
    assert not (tmp_path / "flat.mnc").exists()


@needs_data
def test_no_file_is_left_behind(tmp_path, medio2hdf5):
    with pytest.raises(Exception):
        medio2hdf5.convert(DATA_DIR / "datasets.json", tmp_path / "image.h5")
    assert list(tmp_path.iterdir()) == []


def valid_file(path):
    """a minimal valid file written with h5py alone"""
    text = h5py.string_dtype("utf-8")
    with h5py.File(path, "w") as f:
        f.attrs.create("Format", "MEDIO-IMAGE", dtype=text)
        f.attrs.create("FormatVersion", "1.0", dtype=text)
        f.attrs.create("Creator", "test", dtype=text)
        data = f.create_dataset("image/data", data=np.zeros((2, 3, 4, 5), dtype="<f4"), chunks=(1, 3, 4, 5),
                                shuffle=True, compression="gzip")
        data.attrs.create("Units", "BQML", dtype=text)
        data.attrs.create("units", "Bq/mL", dtype=text)
        affine = np.array([[2.0, 0, 0, -4], [0, 2.0, 0, -3], [0, 0, -3.0, 10]])
        f.create_dataset("image/affine", data=affine).attrs.create("units", "mm", dtype=text)
        f.create_dataset("image/volumes/Frame", data=np.array([1, 2], dtype="<i4"))
        for name, values in (("FrameTimesStart", [0.0, 60.0]), ("FrameDuration", [60.0, 120.0])):
            f.create_dataset("image/volumes/" + name, data=np.array(values)).attrs.create("units", "s", dtype=text)
        header = f.create_group("header")
        header.attrs["PatientWeight"] = np.float64(72.5)
        header.attrs.create("AcquisitionDateTime", "2026-06-03T17:04:56+02:00", dtype=text)


def replace(f, name, data, units=None):
    del f[name]
    dataset = f.create_dataset(name, data=data)
    if units:
        dataset.attrs.create("units", units, dtype=h5py.string_dtype("utf-8"))


def no_format(f):
    del f.attrs["Format"]


def other_major_version(f):
    f.attrs.modify("FormatVersion", "2.0")


def draft_version(f):
    f.attrs.modify("FormatVersion", "0.1")


def integer_data(f):
    del f["image/data"]
    f.create_dataset("image/data", data=np.zeros((2, 3, 4, 5), dtype="<i2"), chunks=(1, 3, 4, 5))


def three_dimensions(f):
    del f["image/data"]
    f.create_dataset("image/data", data=np.zeros((3, 4, 5), dtype="<f4"), chunks=(3, 4, 5))


def not_chunked(f):
    del f["image/data"]
    f.create_dataset("image/data", data=np.zeros((2, 3, 4, 5), dtype="<f4"))


def chunk_of_two_volumes(f):
    del f["image/data"]
    f.create_dataset("image/data", data=np.zeros((2, 3, 4, 5), dtype="<f4"), chunks=(2, 3, 4, 5))


def other_filter(f):
    del f["image/data"]
    f.create_dataset("image/data", data=np.zeros((2, 3, 4, 5), dtype="<f4"), chunks=(1, 3, 4, 5), compression="lzf")


def one_unit_only(f):
    del f["image/data"].attrs["units"]


def no_affine(f):
    del f["image/affine"]


def singular_affine(f):
    replace(f, "image/affine", np.zeros((3, 4)), "mm")


def no_frame_duration(f):
    del f["image/volumes/FrameDuration"]


def one_frame_time(f):
    replace(f, "image/volumes/FrameTimesStart", np.array([0.0]), "s")


def frame_times_in_ms(f):
    replace(f, "image/volumes/FrameTimesStart", np.array([0.0, 60000.0]), "ms")


def same_frame_twice(f):
    replace(f, "image/volumes/Frame", np.array([1, 1], dtype="<i4"))


def weight_as_text(f):
    f["header"].attrs["PatientWeight"] = "72.5"


def date_without_separators(f):
    f["header"].attrs["AcquisitionDateTime"] = "20260603170456"


def code_sequence_as_attribute(f):
    f["header"].attrs["RadionuclideCodeSequence"] = "F-18"


def json_is_no_object(f):
    f["header"].create_dataset("json", data="[1, 2", dtype=h5py.string_dtype("utf-8"))


INVALID = [no_format, other_major_version, draft_version, integer_data, three_dimensions, not_chunked, chunk_of_two_volumes,
           other_filter, one_unit_only, no_affine, singular_affine, no_frame_duration, one_frame_time,
           frame_times_in_ms, same_frame_twice, weight_as_text, date_without_separators,
           code_sequence_as_attribute, json_is_no_object]


def test_checker_accepts_a_minimal_file(tmp_path, check_hdf5):
    valid_file(tmp_path / "valid.h5")
    assert check_hdf5.check(tmp_path / "valid.h5").errors == []


@pytest.mark.parametrize("change", INVALID, ids=[c.__name__ for c in INVALID])
def test_checker_refuses_invalid_files(change, tmp_path, check_hdf5):
    if change in (weight_as_text, date_without_separators, code_sequence_as_attribute):
        pytest.importorskip("pydicom")  # the checker takes the types of the attributes from pydicom
    path = tmp_path / "invalid.h5"
    valid_file(path)
    with h5py.File(path, "r+") as f:
        change(f)
    assert check_hdf5.check(path).errors != []


def test_checker_refuses_other_files(tmp_path, check_hdf5):
    path = tmp_path / "text.h5"
    path.write_text("no HDF5 file")
    assert check_hdf5.check(path).errors != []
