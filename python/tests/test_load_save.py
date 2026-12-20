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

# Tests of pmedio.load(), pmedio.save() and pmedio.Image: all frames of a file
# of any format as one 4D array.
#
# The files of the test datasets are checked against the expected values of
# testsuite/data (nibabel, or documented manual values, see test_volume.py),
# NIfTI files also against nibabel directly. Synthetic images are their own
# expected values.

import io
import os
import pathlib
import stat

import numpy as np
import pytest

import pmedio
from test_volume import DATA_DIR, READABLE, Expected, load_json, needs_data

# RAS voxel order (the nibabel convention), which is the order of none of the formats
AFFINE = np.array([[-2.0, 0.0, 0.0, 10.0], [0.0, -2.5, 0.0, -20.0], [0.0, 0.0, 3.0, -30.0]])
SHAPE = (5, 4, 3)
FRAME_START = [0.0, 60.0, 120.0]
FRAME_DURATION = [30.0, 31.0, 32.5]
FORMATS = {".v": pmedio.Format.ECAT, ".nii": pmedio.Format.NIFTI, ".nii.gz": pmedio.Format.NIFTI,
           ".hdr": pmedio.Format.NIFTI, ".img": pmedio.Format.Philips, ".syn": pmedio.Format.Philips,
           ".hv": pmedio.Format.Interfile}
ATTRIBUTES = {"PatientName": "Test^Name", "PatientID": "4711", "PatientWeight": 72.5, "Radiopharmaceutical": "FDG"}


def synthetic(dtype=np.int16, frames=3):
    """image of distinct values in every voxel and frame, in RAS voxel order"""
    data = np.arange(int(np.prod(SHAPE)) * frames).reshape((*SHAPE, frames), order="F") + 1
    return pmedio.Image(data.astype(dtype), affine=AFFINE, frame_start=FRAME_START[:frames],
                        frame_duration=FRAME_DURATION[:frames], attributes=ATTRIBUTES)


def expected_affine(suffix):
    affine = AFFINE.copy()
    if suffix in (".img", ".syn"):
        # Philips files store no position within the planes: they are centered
        affine[0, 3] = -(SHAPE[0] - 1) / 2 * AFFINE[0, 0]
        affine[1, 3] = -(SHAPE[1] - 1) / 2 * AFFINE[1, 1]
    return affine


def files_in(directory):
    return sorted(p.name for p in pathlib.Path(directory).iterdir())


#=============================================================================================
# load()

@needs_data
@pytest.mark.parametrize(("path", "key", "json_name"), READABLE, ids=[r[1] for r in READABLE])
def test_load_datasets(path, key, json_name):
    expected = Expected(key, json_name)
    image = pmedio.load(DATA_DIR / path)

    frames = len(expected.stats)
    assert isinstance(image, pmedio.Image)
    assert image.shape == (*expected.dims, frames)
    assert len(image) == frames
    assert image.data.dtype == np.float32
    # absolute, the same file (resolve() would also resolve symbolic links, which the name keeps)
    assert pathlib.Path(image.filename).is_absolute()
    assert pathlib.Path(image.filename).samefile(DATA_DIR / path)
    file_format = load_json(json_name)["format"]
    assert image.format == (pmedio.Format.ECAT if file_format == "ecat7" else
                            pmedio.Format.NIFTI if file_format.startswith("nifti") else
                            pmedio.Format.Interfile if file_format == "interfile" else pmedio.Format.Philips)

    # the physical values of every frame: stored values x scale + intercept
    for k in range(frames):
        raw_sum = expected.stats[k][2]
        size = int(np.prod(expected.dims))
        assert float(image.data[..., k].sum(dtype=np.float64)) == pytest.approx(
            raw_sum * expected.scales[k] + expected.intercept * size, rel=1e-5), k
    if expected.timing is not None:
        assert image.frame_start == pytest.approx([t[0] for t in expected.timing], abs=1e-3)
        assert image.frame_duration == pytest.approx([t[1] for t in expected.timing], abs=1e-3)

    # the same as the volumes of pmedio.open()
    with pmedio.open(DATA_DIR / path) as f:
        assert image.attributes == f.attributes()
        for k, n in enumerate(f.frame_numbers()):
            v = f.read_volume(n)
            assert np.array_equal(image.data[..., k], v.values()), k
            assert np.array_equal(image.affine, v.affine)
            assert (image.frame_start[k], image.frame_duration[k]) == (v.frame_start, v.frame_duration)
            assert v.orientation == expected.orientation


@needs_data
@pytest.mark.parametrize("path", ["nifti/pet-dynamic.nii.gz", "nifti/pet-dynamic.pair/pet-dynamic.hdr",
                                  "nifti/pet-static.nii.gz", "nifti/pet-static.pair/pet-static.hdr"])
def test_load_nifti_nibabel(path):
    nib = pytest.importorskip("nibabel")
    reference = nib.load(str(DATA_DIR / path))
    # the voxels in the order of the file
    image = pmedio.load(DATA_DIR / path)
    data = reference.get_fdata()
    if data.ndim == 3:
        data = data[..., np.newaxis]
    assert image.shape == data.shape
    assert np.allclose(image.data, data, rtol=1e-6, atol=1e-6 * np.abs(data).max())
    if reference.header["sform_code"] > 0 or reference.header["qform_code"] > 0:
        # nibabel: RAS affine -> LPS (files without qform and sform have none:
        # nibabel and libmedio assume different voxel orders for them)
        lps = np.diag([-1.0, -1.0, 1.0, 1.0]) @ reference.affine
        assert np.allclose(image.affine, lps[:3], atol=1e-3)


@needs_data
def test_load_frames_and_orientation():
    path = DATA_DIR / "ecat/pet-dynamic.v"
    image = pmedio.load(path)
    assert image.shape[3] == 3

    selected = pmedio.load(path, frames=[3, 1])
    assert selected.shape[3] == 2
    assert np.array_equal(selected.data[..., 0], image.data[..., 2])
    assert np.array_equal(selected.data[..., 1], image.data[..., 0])
    assert selected.frame_start == [image.frame_start[2], image.frame_start[0]]
    assert selected.frame_duration == [image.frame_duration[2], image.frame_duration[0]]
    assert len(pmedio.load(path, frames=(np.int64(2),))) == 1

    # the voxels reordered like Volume.reorient(): the same positions
    ras = pmedio.load(path, orientation="RAS")
    with pmedio.open(path) as f:
        v = f.read_volume(2)
    v.reorient("RAS")
    assert np.array_equal(ras.data[..., 1], v.values())
    assert np.array_equal(ras.affine, v.affine)
    # ECAT7: LPI voxel order, i.e. all three axes reversed
    assert np.array_equal(ras.data, image.data[::-1, ::-1, ::-1, :])


@needs_data
def test_load_errors(tmp_path):
    path = DATA_DIR / "ecat/pet-dynamic.v"
    with pytest.raises(ValueError, match="frame 4 does not exist"):
        pmedio.load(path, frames=[1, 4])
    with pytest.raises(ValueError, match="frame 0 does not exist"):
        pmedio.load(path, frames=[0])
    with pytest.raises(ValueError, match="frame 65537 does not exist"):
        pmedio.load(path, frames=[65537])
    with pytest.raises(TypeError, match="frame numbers"):
        pmedio.load(path, frames=[1.0])
    with pytest.raises(TypeError, match="frame numbers"):
        pmedio.load(path, frames=[True])
    with pytest.raises(ValueError, match="no frames"):
        pmedio.load(path, frames=[])
    with pytest.raises(ValueError, match="invalid orientation"):
        pmedio.load(path, orientation="XYZ")
    with pytest.raises(OSError):
        pmedio.load(tmp_path / "missing.v")


def test_load_frames_of_other_geometry(tmp_path):
    # frames of different dimensions cannot be one 4D array
    path = tmp_path / "geometry.v"
    with pmedio.create(path, frames=2) as f:
        f.write_volume(pmedio.Volume(np.ones(SHAPE, dtype=np.int16), affine=AFFINE), 1)
        f.write_volume(pmedio.Volume(np.ones((6, 4, 3), dtype=np.int16), affine=AFFINE), 2)
    with pytest.raises(ValueError, match="another geometry.*pmedio.open"):
        pmedio.load(path)
    # one frame at a time
    assert pmedio.load(path, frames=[2]).shape == (6, 4, 3, 1)


#=============================================================================================
# save()

@pytest.mark.parametrize("suffix", list(FORMATS))
@pytest.mark.parametrize("frames", [1, 3])
def test_save_formats(tmp_path, suffix, frames):
    image = synthetic(frames=frames)
    path = tmp_path / ("image" + suffix)
    pmedio.save(path, image)

    back = pmedio.load(path, orientation="RAS")
    assert back.format == FORMATS[suffix]
    assert back.shape == (*SHAPE, frames)
    assert np.array_equal(back.data, image.data)
    assert np.allclose(back.affine, expected_affine(suffix), atol=1e-3)
    assert back.frame_start == pytest.approx(FRAME_START[:frames], abs=1e-3)
    assert back.frame_duration == pytest.approx(FRAME_DURATION[:frames], abs=1e-3)
    for key, value in ATTRIBUTES.items():
        assert back.attributes[key] == value, key

    # the stored data type: integers as integers (NIfTI files of several frames: float32)
    with pmedio.open(path) as f:
        dtype = f.read_volume(1).dtype
    if suffix in (".nii", ".nii.gz", ".hdr") and frames > 1:
        assert dtype == np.float32
    else:
        assert dtype == np.int16


@pytest.mark.parametrize("suffix", [".nii", ".nii.gz", ".hdr"])
def test_save_nifti_nibabel(tmp_path, suffix):
    nib = pytest.importorskip("nibabel")
    image = synthetic(dtype=np.float32)
    path = tmp_path / ("image" + suffix)
    image.save(path)
    reference = nib.as_closest_canonical(nib.load(str(path)))
    assert reference.shape == (*SHAPE, 3)
    assert np.array_equal(reference.get_fdata(), image.data)
    lps_to_ras = np.diag([-1.0, -1.0, 1.0, 1.0])
    assert np.allclose(reference.affine, lps_to_ras @ np.vstack([AFFINE, [0, 0, 0, 1]]), atol=1e-4)


# An image with oblique voxel axes (LPI closest axes, rotated about z; the affine of
# testsuite/matrix/testConversions.cpp): LPS position of voxel (i, j, k)
#   x = 1.6 i - 1.5 j - 3,  y = 1.2 i + 2 j - 2.5,  z = -3 k + 10
OBLIQUE_AFFINE = np.array([[1.6, -1.5, 0.0, -3.0], [1.2, 2.0, 0.0, -2.5], [0.0, 0.0, -3.0, 10.0]])
OBLIQUE_SHAPE = (4, 3, 2)


def oblique_image(frames=2, affine=OBLIQUE_AFFINE):
    data = np.arange(int(np.prod(OBLIQUE_SHAPE)) * frames).reshape((*OBLIQUE_SHAPE, frames), order="F") + 1
    return pmedio.Image(data.astype(np.float32), affine=affine, frame_start=FRAME_START[:frames],
                        frame_duration=FRAME_DURATION[:frames])


def lps_positions(affine, shape):
    """LPS position of every voxel of an array of the shape (numpy)"""
    index = np.stack(np.meshgrid(*[np.arange(n) for n in shape], indexing="ij"), axis=-1)
    return index @ np.asarray(affine)[:, :3].T + np.asarray(affine)[:, 3]


def assert_same_voxels(back, image):
    """every value of back is at the position it has in image, whatever the voxel order"""
    expected = lps_positions(image.affine, image.shape[:3])
    actual = lps_positions(back.affine, back.shape[:3])
    for frame in range(image.shape[3]):
        order_expected = np.argsort(image.data[..., frame], axis=None)
        order_actual = np.argsort(back.data[..., frame], axis=None)
        assert np.array_equal(np.sort(back.data[..., frame], axis=None), np.sort(image.data[..., frame], axis=None))
        assert np.allclose(actual.reshape(-1, 3)[order_actual], expected.reshape(-1, 3)[order_expected], atol=1e-4)


@pytest.mark.parametrize("suffix", [".nii", ".nii.gz", ".hdr", ".h5"])
@pytest.mark.parametrize("frames", [1, 2])
def test_save_oblique(tmp_path, suffix, frames):
    if suffix == ".h5" and pmedio.hdf5_version() is None:
        pytest.skip("no HDF5 support")
    image = oblique_image(frames)
    # hand computed: the last voxel (3, 2, 1)
    assert lps_positions(OBLIQUE_AFFINE, OBLIQUE_SHAPE)[3, 2, 1] == pytest.approx([-1.2, 5.1, 7.0])

    path = tmp_path / ("oblique" + suffix)
    image.save(path)
    back = pmedio.load(path)
    assert back.shape == image.shape
    assert_same_voxels(back, image)
    assert back.frame_start == pytest.approx(FRAME_START[:frames], abs=1e-3)
    assert np.allclose(pmedio.load(path, orientation="LPI").affine, OBLIQUE_AFFINE, atol=1e-5)

    # and through a second file of each of these formats
    for other in (".nii", ".h5"):
        if other == ".h5" and pmedio.hdf5_version() is None:
            continue
        again = tmp_path / ("again" + other)
        back.save(again, overwrite=True)
        assert_same_voxels(pmedio.load(again), image)
        pmedio.save(again, image, like=pmedio.open(path), overwrite=True)
        assert_same_voxels(pmedio.load(again), image)


@pytest.mark.parametrize("suffix", [".nii", ".hdr"])
def test_save_oblique_nibabel(tmp_path, suffix):
    nib = pytest.importorskip("nibabel")
    image = oblique_image(1)
    path = tmp_path / ("oblique" + suffix)
    image.save(path)

    # nibabel: the same values at the same positions (RAS = LPS with x and y negated),
    # by the sform and by the qform (the axes are orthogonal)
    reference = nib.load(str(path))
    values = np.asarray(reference.dataobj).reshape(reference.shape[:3])
    lps_to_ras = np.diag([-1.0, -1.0, 1.0])
    expected = lps_positions(OBLIQUE_AFFINE, OBLIQUE_SHAPE) @ lps_to_ras
    order_expected = np.argsort(image.data[..., 0], axis=None)
    order = np.argsort(values, axis=None)
    assert np.array_equal(values.flatten()[order], image.data[..., 0].flatten()[order_expected])
    sform, sform_code = reference.header.get_sform(coded=True)
    qform, qform_code = reference.header.get_qform(coded=True)
    assert sform_code == 1 and qform_code == 1
    for affine in (reference.affine, sform, qform):
        positions = lps_positions(affine[:3], values.shape)
        assert np.allclose(positions.reshape(-1, 3)[order], expected.reshape(-1, 3)[order_expected], atol=1e-4)
    assert reference.header.get_zooms()[:3] == pytest.approx((2.0, 2.5, 3.0), abs=1e-5)

    # sheared axes have no qform: the sform gives the positions
    sheared = np.array([[2.0, 0.0, 0.0, -3.0], [0.5, 2.5, 0.0, -2.5], [0.0, 0.0, -3.0, 10.0]])
    image = oblique_image(1, affine=sheared)
    image.save(path, overwrite=True)
    reference = nib.load(str(path))
    assert reference.header.get_sform(coded=True)[1] == 1 and reference.header.get_qform(coded=True)[1] == 0
    values = np.asarray(reference.dataobj).reshape(reference.shape[:3])
    order = np.argsort(values, axis=None)
    expected = lps_positions(sheared, OBLIQUE_SHAPE) @ lps_to_ras
    positions = lps_positions(reference.affine[:3], values.shape)
    assert np.allclose(positions.reshape(-1, 3)[order], expected.reshape(-1, 3)[order_expected], atol=1e-4)
    assert_same_voxels(pmedio.load(path), image)


# The oblique image resampled onto the patient axes, by hand: the centers of its voxels
# lie in x = -6..1.8 (4 steps of 2 mm), y = -2.5..5.1 (4 steps of 2.5 mm) and z = 7..10,
# which gives 5 x 5 x 2 voxels around the same center (-2.1, 1.3, 8.5). Its axes are 1.05
# voxels off the patient axes (the corner 1.5 and 1 voxels from the center is moved by
# 0.4 x 1.5 + 1.5 x 1 = 2.1 mm along x); taken as the patient axes without resampling,
# the image keeps its center. The closest axes of the formats without rotation keep the
# position of voxel (0, 0, 0) instead.
RESAMPLED_AFFINE = np.array([[2.0, 0.0, 0.0, -6.1], [0.0, 2.5, 0.0, -3.7], [0.0, 0.0, -3.0, 10.0]])
CENTERED_AFFINE = np.array([[2.0, 0.0, 0.0, -5.1], [0.0, 2.5, 0.0, -1.2], [0.0, 0.0, -3.0, 10.0]])
CLOSEST_AFFINE = np.array([[2.0, 0.0, 0.0, -3.0], [0.0, 2.5, 0.0, -2.5], [0.0, 0.0, -3.0, 10.0]])


def assert_affine(affine, expected, suffix):
    # Philips files store no position within the planes
    columns = slice(0, 3) if suffix in (".img", ".syn") else slice(0, 4)
    assert np.allclose(affine[:, columns], expected[:, columns], atol=1e-4)
    assert affine[2, 3] == pytest.approx(expected[2, 3], abs=1e-4)


@pytest.mark.parametrize("suffix", [".v", ".img", ".syn", ".hv"])
def test_save_oblique_without_rotation(tmp_path, suffix):
    # ECAT7, Philips and Interfile files cannot store a rotation: the image is resampled
    image = oblique_image()
    assert image.volume(0).oblique_deviation == pytest.approx(1.05)

    path = tmp_path / ("oblique" + suffix)
    image.save(path)
    back = pmedio.load(path, orientation="LPI")
    assert not back.oblique and back.shape == (5, 5, 2, 2)
    assert_affine(back.affine, RESAMPLED_AFFINE, suffix)
    for frame in range(2):
        assert np.allclose(back.data[..., frame], reference_resample(image.data[..., frame], OBLIQUE_AFFINE, "linear")[0],
                           atol=1e-4)
    assert back.frame_start == pytest.approx(FRAME_START[:2], abs=1e-3)

    # the closest voxels instead of the linear interpolation
    image.save(path, overwrite=True, interpolation="nearest")
    back = pmedio.load(path, orientation="LPI")
    assert np.allclose(back.data[..., 1], reference_resample(image.data[..., 1], OBLIQUE_AFFINE, "nearest")[0], atol=1e-4)

    # within the tolerance: the voxels of the image on the closest axes, around its center
    image.save(path, overwrite=True, oblique_tolerance=1.1)
    back = pmedio.load(path, orientation="LPI")
    assert back.shape == image.shape and np.array_equal(back.data, image.data)
    assert_affine(back.affine, CENTERED_AFFINE, suffix)
    image.save(path, overwrite=True, oblique="error", oblique_tolerance=1.1)
    assert np.array_equal(pmedio.load(path, orientation="LPI").data, image.data)

    # the closest axes, as before libmedio resampled: the voxels at other positions
    image.save(path, overwrite=True, oblique="closest")
    back = pmedio.load(path, orientation="LPI")
    assert np.array_equal(back.data, image.data)
    assert_affine(back.affine, CLOSEST_AFFINE, suffix)

    # switched off: nothing is written
    for name in tmp_path.iterdir():
        name.unlink()
    with pytest.raises(ValueError, match="oblique"):
        image.save(path, oblique="error")
    assert list(tmp_path.iterdir()) == []
    with pytest.raises(ValueError, match="invalid handling"):
        image.save(path, oblique="never")
    with pytest.raises(ValueError, match="invalid interpolation"):
        image.save(path, interpolation="cubic")
    with pytest.raises(ValueError, match="tolerance"):
        image.save(path, oblique_tolerance=-1.0)
    assert list(tmp_path.iterdir()) == []

    # a NIfTI file with other axes does not take the image
    aligned = oblique_image(affine=CLOSEST_AFFINE)
    nifti = tmp_path / "aligned.nii"
    aligned.save(nifti)
    with pmedio.open(nifti) as like, pytest.raises(RuntimeError, match="unable to write frame"):
        image.save(tmp_path / "other.nii", like=like)
    assert not (tmp_path / "other.nii").exists()


def test_file_oblique_settings(tmp_path):
    image = oblique_image()
    path = tmp_path / "oblique.nii"
    image.save(path)

    # the defaults, and the settings of a file read
    with pmedio.open(path) as f:
        assert (f.oblique, f.interpolation, f.oblique_tolerance, f.resampled) == ("resample", "linear", 0.1, False)
        volume = f.read_volume(1)
        assert volume.oblique and not f.resampled and volume.shape == OBLIQUE_SHAPE

        f.oblique = "always"
        f.interpolation = "nearest"
        volume = f.read_volume(2)
        assert f.resampled and not volume.oblique and volume.shape == (5, 5, 2)
        volume.reorient("LPI")
        assert np.allclose(volume.affine, RESAMPLED_AFFINE, atol=1e-5)
        assert np.allclose(volume.values(), reference_resample(image.data[..., 1], OBLIQUE_AFFINE, "nearest")[0], atol=1e-4)

        f.oblique_tolerance = 2.0
        assert f.oblique_tolerance == 2.0
        volume = f.read_volume(1)
        assert not f.resampled and not volume.oblique and volume.shape == OBLIQUE_SHAPE
        volume.reorient("LPI")
        assert np.allclose(volume.affine, CENTERED_AFFINE, atol=1e-5)

        with pytest.raises(ValueError, match="invalid handling"):
            f.oblique = "never"
        with pytest.raises(ValueError, match="invalid interpolation"):
            f.interpolation = "cubic"
        with pytest.raises(ValueError, match="tolerance"):
            f.oblique_tolerance = -0.5
        assert (f.oblique, f.interpolation, f.oblique_tolerance) == ("always", "nearest", 2.0)

    # as arguments of open() and load()
    with pmedio.open(path, oblique="always", interpolation="nearest", oblique_tolerance=0.0) as f:
        assert (f.oblique, f.interpolation, f.oblique_tolerance) == ("always", "nearest", 0.0)
    loaded = pmedio.load(path)
    assert loaded.oblique and loaded.shape == image.shape
    aligned = pmedio.load(path, oblique="always", orientation="LPI")
    assert not aligned.oblique and aligned.shape == (5, 5, 2, 2)
    assert np.allclose(aligned.affine, RESAMPLED_AFFINE, atol=1e-5)
    for frame in range(2):
        assert np.allclose(aligned.data[..., frame], reference_resample(image.data[..., frame], OBLIQUE_AFFINE, "linear")[0],
                           atol=1e-4)
    assert np.array_equal(pmedio.load(path, oblique="always", oblique_tolerance=1.1, orientation="LPI").data, image.data)

    # a file created: the volumes written are resampled, and the file tells it
    with pmedio.create(tmp_path / "out.v", frames=2, interpolation="nearest") as out:
        assert (out.oblique, out.interpolation) == ("resample", "nearest")
        out.write_volume(image.volume(0), 1)
        assert out.resampled
        out.write_volume(image.volume(1), 2)
    back = pmedio.load(tmp_path / "out.v", orientation="LPI")
    assert back.shape == (5, 5, 2, 2)
    assert np.allclose(back.data[..., 0], reference_resample(image.data[..., 0], OBLIQUE_AFFINE, "nearest")[0], atol=1e-4)

    # NIfTI keeps the affine, unless everything is to be resampled
    image.save(tmp_path / "always.nii", oblique="always")
    assert not pmedio.load(tmp_path / "always.nii").oblique
    with pmedio.create(tmp_path / "error.v", oblique="error") as out, pytest.raises(ValueError, match="oblique"):
        out.write_volume(image.volume(0))
    assert not (tmp_path / "error.v").exists()


#=============================================================================================
# resample(): images with oblique axes on the patient axes

def reference_resample(data, affine, interpolation):
    """numpy implementation of Volume.resample() for a 3D array: (data, affine)

    The new axes are the closest patient axes of the old ones with the same voxel sizes;
    the grid is centered on the box around the centers of the old voxels and encloses it.
    Values: linear interpolation or the closest voxel, with the outer values in the outer
    half of the outer voxels and 0 outside the old voxels.
    """
    affine = np.asarray(affine, dtype=np.float64)
    m, t = affine[:, :3], affine[:, 3]
    shape = np.array(data.shape)
    corners = np.array([[i, j, k] for i in (0, shape[0] - 1) for j in (0, shape[1] - 1) for k in (0, shape[2] - 1)])
    positions = corners @ m.T + t
    lo, hi = positions.min(axis=0), positions.max(axis=0)

    target = np.zeros((3, 4))
    dims = []
    for a in range(3):
        w = int(np.argmax(np.abs(m[:, a])))
        size = np.linalg.norm(m[:, a])
        n = int(np.ceil((hi[w] - lo[w]) / size - 1e-6)) + 1
        dims.append(n)
        target[w, a] = np.sign(m[w, a]) * size
        target[w, 3] = (lo[w] + hi[w]) / 2 - target[w, a] * (n - 1) / 2

    grid = np.stack(np.meshgrid(*[np.arange(n) for n in dims], indexing="ij"), axis=-1)
    x = (grid @ target[:, :3].T + target[:, 3] - t) @ np.linalg.inv(m).T
    inside = np.all((x >= -0.5 - 1e-6) & (x <= shape - 0.5 + 1e-6), axis=-1)
    x = np.clip(x, 0, shape - 1)

    values = np.asarray(data, dtype=np.float64)
    if interpolation == "nearest":
        index = np.floor(x + 0.5).astype(int)
        result = values[index[..., 0], index[..., 1], index[..., 2]]
    else:
        base = np.minimum(np.floor(x).astype(int), np.maximum(shape - 2, 0))
        f = x - base
        result = np.zeros(dims)
        for corner in range(8):
            offset = np.array([(corner >> a) & 1 for a in range(3)])
            weight = np.prod(np.where(offset == 1, f, 1 - f), axis=-1)
            index = np.minimum(base + offset, shape - 1)
            result += weight * values[index[..., 0], index[..., 1], index[..., 2]]
    return np.where(inside, result, 0.0), target


def rotation(axis, degrees):
    c, s = np.cos(np.radians(degrees)), np.sin(np.radians(degrees))
    matrices = {"x": [[1, 0, 0], [0, c, -s], [0, s, c]], "y": [[c, 0, s], [0, 1, 0], [-s, 0, c]],
                "z": [[c, -s, 0], [s, c, 0], [0, 0, 1]]}
    return np.array(matrices[axis])


# a rotation about all axes, with reversed and exchanged voxel axes and a shear
RESAMPLE_AFFINES = {
    "rotated": np.hstack([rotation("z", 17) @ rotation("x", -9) @ rotation("y", 12) @ np.diag([2.0, 2.5, -3.0]),
                          [[-20.0], [15.0], [40.0]]]),
    "exchanged": np.hstack([rotation("x", 21) @ np.array([[0, -2.0, 0], [0, 0, 3.0], [1.5, 0, 0]]),
                            [[5.0], [-7.0], [9.0]]]),
    # (numbers that put no new voxel exactly between two old ones, where "nearest" is a tie)
    "sheared": np.array([[2.0, 0.0, 0.0, -3.0], [0.47, 2.5, 0.31, -2.5], [0.0, 0.0, -3.0, 10.0]]),
}


@pytest.mark.parametrize("interpolation", ["linear", "nearest"])
@pytest.mark.parametrize("name", list(RESAMPLE_AFFINES))
def test_volume_resample(name, interpolation):
    affine = RESAMPLE_AFFINES[name]
    rng = np.random.default_rng(42)
    data = rng.uniform(0.0, 100.0, size=(9, 8, 7)).astype(np.float32)
    expected, grid = reference_resample(data, affine, interpolation)

    v = pmedio.Volume(data, affine=affine, frame_start=10.0, frame_duration=20.0)
    orientation = v.orientation
    assert v.oblique
    assert v.resample(interpolation) is True
    assert not v.oblique and v.orientation == orientation
    assert v.shape == expected.shape
    assert np.allclose(v.affine, grid, atol=1e-9)
    assert v.dtype == np.float32
    assert np.allclose(v.values(), expected, atol=1e-3)
    assert np.count_nonzero(expected) > expected.size // 4
    assert (v.frame_start, v.frame_duration) == (10.0, 20.0)
    assert v.voxel_size == pytest.approx(np.linalg.norm(affine[:, :3], axis=0))

    # resampled once, it is not changed anymore
    before = v.values().copy()
    assert v.resample(interpolation) is False
    assert np.array_equal(v.values(), before)

    # scipy: the same interpolation where no outer half voxel is involved
    ndimage = pytest.importorskip("scipy.ndimage")
    index = np.stack(np.meshgrid(*[np.arange(n) for n in expected.shape], indexing="ij"), axis=0)
    x = np.einsum("ab,b...->a...", np.linalg.inv(affine[:, :3]),
                  np.einsum("ab,b...->a...", grid[:, :3], index) + (grid[:, 3] - affine[:, 3]).reshape(3, 1, 1, 1))
    interior = np.all((x >= 0) & (x <= np.array(data.shape).reshape(3, 1, 1, 1) - 1), axis=0)
    reference = ndimage.map_coordinates(data.astype(np.float64), x, order=1 if interpolation == "linear" else 0,
                                        mode="nearest")
    assert np.count_nonzero(interior) > 20
    assert np.allclose(v.values()[interior], reference[interior], atol=1e-3)


def test_volume_resample_integers_and_errors():
    data = (np.arange(24).reshape((4, 3, 2), order="F") + 1).astype(np.int16)
    v = pmedio.Volume(data, affine=OBLIQUE_AFFINE, scale_factor=0.5)
    assert v.resample("nearest") is True
    # the physical values of the closest voxels, as float32
    assert v.dtype == np.float32 and v.scale_factor == 1.0
    assert set(np.unique(v.values())) <= set(np.append(data * 0.5, 0.0))
    assert v.shape == (5, 5, 2)
    assert np.allclose(v.affine, [[2.0, 0.0, 0.0, -6.1], [0.0, 2.5, 0.0, -3.7], [0.0, 0.0, -3.0, 10.0]])

    # without oblique axes nothing is changed
    aligned = pmedio.Volume(data, affine=AFFINE)
    assert not aligned.oblique and aligned.resample() is False
    assert aligned.dtype == np.int16 and np.array_equal(aligned.stored(), data)

    with pytest.raises(ValueError, match="invalid interpolation"):
        v.resample("cubic")


@pytest.mark.parametrize("suffix", [".v", ".img", ".syn", ".hv"])
def test_image_resample_and_save(tmp_path, suffix):
    image = oblique_image()
    image.attributes = {"PatientWeight": 72.5}
    assert image.oblique
    resampled = image.resample()
    assert not resampled.oblique and image.oblique
    assert resampled.shape == (5, 5, 2, 2)
    assert resampled.frame_start == image.frame_start and resampled.frame_duration == image.frame_duration
    assert resampled.attributes == image.attributes and resampled.attributes is not image.attributes
    for frame in range(2):
        expected, grid = reference_resample(image.data[..., frame], OBLIQUE_AFFINE, "linear")
        assert np.allclose(resampled.data[..., frame], expected, atol=1e-4)
        assert np.allclose(resampled.affine, grid)
    nearest = image.resample("nearest")
    assert np.allclose(nearest.data[..., 1], reference_resample(image.data[..., 1], OBLIQUE_AFFINE, "nearest")[0])

    # the formats without rotation take the resampled image
    path = tmp_path / ("resampled" + suffix)
    resampled.save(path)
    back = pmedio.load(path, orientation="LPI")
    assert back.shape == resampled.shape
    assert np.allclose(back.data, resampled.data, atol=1e-4)
    assert back.attributes["PatientWeight"] == 72.5
    if suffix in (".v", ".hv"):
        assert np.allclose(back.affine, resampled.affine, atol=1e-4)

    # an image without oblique axes: a copy
    copy = resampled.resample()
    assert np.array_equal(copy.data, resampled.data) and np.array_equal(copy.affine, resampled.affine)


def test_save_ecat_nibabel(tmp_path):
    nib = pytest.importorskip("nibabel")
    image = synthetic()
    path = tmp_path / "image.v"
    image.save(path)
    holder = nib.FileHolder(fileobj=io.BytesIO(path.read_bytes()))
    reference = nib.ecat.EcatImage.from_file_map({"header": holder, "image": holder})
    assert reference.shape == (*SHAPE, 3)
    subheaders = reference.get_subheaders()
    for k in range(3):
        assert int(subheaders.subheaders[k]["frame_start_time"]) == FRAME_START[k] * 1000
        assert int(subheaders.subheaders[k]["frame_duration"]) == FRAME_DURATION[k] * 1000
    # nibabel orders the voxels by patient_orientation; the sum is independent of it
    assert reference.get_fdata().sum() == pytest.approx(float(image.data.sum()), rel=1e-6)
    assert reference.header["patient_name"].item().decode().strip("\x00") == "Test^Name"


@needs_data
@pytest.mark.parametrize("source", ["ecat/pet-dynamic.v", "nifti/pet-dynamic.nii.gz", "philips/pet-dynamic.img"])
@pytest.mark.parametrize("suffix", list(FORMATS))
def test_save_datasets(tmp_path, source, suffix):
    # every dataset in every format: the same physical values, positions and timing
    image = pmedio.load(DATA_DIR / source, orientation="RAS")
    path = tmp_path / ("image" + suffix)
    image.save(path)
    back = pmedio.load(path, orientation="RAS")
    assert back.shape == image.shape
    assert np.array_equal(back.data, image.data)
    if suffix in (".img", ".syn"):
        # Philips files store no position within the planes
        assert np.allclose(back.affine[:, :3], image.affine[:, :3], atol=1e-3)
    else:
        assert np.allclose(back.affine, image.affine, atol=1e-3)
    assert back.frame_start == image.frame_start
    assert back.frame_duration == image.frame_duration
    assert back.attributes["PatientName"] == image.attributes["PatientName"]


@needs_data
def test_save_like(tmp_path):
    source = DATA_DIR / "ecat/pet-dynamic.v"
    image = pmedio.load(source)
    image.attributes = {"PatientWeight": 99.0}
    with pmedio.open(source) as like:
        original = like.attributes()
        pmedio.save(tmp_path / "like.nii", image, like=like)
        with pytest.raises(ValueError):
            # the source has 3 frames
            pmedio.save(tmp_path / "frames.nii", pmedio.Image(image.data[..., :1]), like=like)
    assert not (tmp_path / "frames.nii").exists()
    attributes = pmedio.load(tmp_path / "like.nii").attributes
    assert attributes["PatientWeight"] == 99.0
    assert attributes["PatientName"] == original["PatientName"]


def test_save_array(tmp_path):
    # an array: identity affine, no timing
    data = np.arange(60, dtype=np.int16).reshape(SHAPE, order="F")
    pmedio.save(tmp_path / "array.nii", data)
    back = pmedio.load(tmp_path / "array.nii")
    assert back.shape == (*SHAPE, 1)
    assert np.array_equal(back.data[..., 0], data)
    assert np.allclose(back.affine, np.eye(3, 4), atol=1e-6)
    # array-like data (a list of float becomes float64)
    pmedio.save(tmp_path / "list.v", (data * 0.5).tolist(), format=pmedio.Format.ECAT)
    # ECAT7 stores the planes from superior to inferior: the identity affine is the LPS voxel order
    back = pmedio.load(tmp_path / "list.v", orientation="LPS")
    assert np.array_equal(back.data[..., 0], data * 0.5)
    assert np.allclose(back.affine, np.eye(3, 4), atol=1e-6)


def test_save_overwrite(tmp_path):
    path = tmp_path / "image.v"
    synthetic(frames=1).save(path)
    with pytest.raises(FileExistsError):
        synthetic().save(path)
    assert len(pmedio.load(path)) == 1
    synthetic().save(path, overwrite=True)
    assert len(pmedio.load(path)) == 3


@pytest.mark.parametrize(("header", "image"), [("pair.hdr", "pair.img"), ("PAIR.HDR", "PAIR.IMG"),
                                               ("pair.hdr.gz", "pair.img.gz"),
                                               # an existing image file in the other letter case is
                                               # the image file of the pair (see CNIFTIFile)
                                               ("mixed.hdr", "mixed.IMG")])
def test_save_nifti_pair_overwrite(tmp_path, header, image):
    # the image file of a NIfTI header/image pair, e.g. a Philips file of the same name,
    # is not replaced without overwrite=True
    (tmp_path / image).write_bytes(b"other data")
    with pytest.raises(FileExistsError, match="the image file of"):
        synthetic().save(tmp_path / header)
    assert (tmp_path / image).read_bytes() == b"other data"
    assert not (tmp_path / header).exists()
    synthetic().save(tmp_path / header, overwrite=True)
    assert len(pmedio.load(tmp_path / header)) == 3


def test_save_nifti_pair_keeps_philips_image(tmp_path):
    philips = tmp_path / "image.img"
    synthetic().save(philips)
    with pytest.raises(FileExistsError):
        synthetic(frames=1).save(tmp_path / "image.hdr")
    assert pmedio.load(philips).format == pmedio.Format.Philips
    # a .hdr file of another format has no image file: the Philips file stays
    synthetic(frames=1).save(tmp_path / "image.hdr", format=pmedio.Format.ECAT)
    assert pmedio.load(philips).format == pmedio.Format.Philips
    assert pmedio.load(tmp_path / "image.hdr").format == pmedio.Format.ECAT


def test_save_errors(tmp_path):
    image = synthetic()
    with pytest.raises(ValueError):
        pmedio.save(tmp_path / "image.v", image, format="unknown")
    image.attributes = {"PatientWeight": "heavy"}
    with pytest.raises(ValueError):
        image.save(tmp_path / "attributes.nii")
    with pytest.raises(TypeError):
        pmedio.save(tmp_path / "image.v", np.zeros(SHAPE, dtype=np.complex64))
    with pytest.raises(TypeError):
        pmedio.save(tmp_path / "image.v", np.zeros(SHAPE, dtype=bool))
    with pytest.raises(ValueError):
        pmedio.save(tmp_path / "image.v", np.zeros((5, 4), dtype=np.int16))
    # nothing is left behind
    assert files_in(tmp_path) == []


#=============================================================================================
# Image

def test_image():
    image = synthetic()
    assert image.shape == (*SHAPE, 3)
    assert len(image) == 3
    assert image.data.dtype == np.int16
    assert image.affine.dtype == np.float64 and image.affine.shape == (3, 4)
    assert np.array_equal(image.affine, AFFINE)
    assert image.frame_start == FRAME_START
    assert image.frame_duration == FRAME_DURATION
    assert image.attributes == ATTRIBUTES
    assert image.format is None and image.filename is None
    assert repr(image) == "<pmedio.Image 5x4x3x3 int16>"

    # the attributes are a copy
    attributes = dict(ATTRIBUTES)
    image.attributes = attributes
    attributes["PatientID"] = "0815"
    assert image.attributes["PatientID"] == "4711"

    # one frame as volume
    v = image.volume(1)
    assert isinstance(v, pmedio.Volume)
    assert np.array_equal(v.values(), image.data[..., 1])
    assert np.array_equal(v.affine, AFFINE)
    assert (v.frame_start, v.frame_duration) == (FRAME_START[1], FRAME_DURATION[1])
    with pytest.raises(IndexError):
        image.volume(3)

    # a 4 x 4 affine, defaults
    square = np.vstack([AFFINE, [0, 0, 0, 1]])
    assert np.array_equal(pmedio.Image(image.data, affine=square).affine, AFFINE)
    default = pmedio.Image(np.zeros(SHAPE, dtype=np.float32))
    assert default.shape == (*SHAPE, 1)
    assert np.array_equal(default.affine, np.eye(3, 4))
    assert default.frame_start == [0.0] and default.frame_duration == [0.0]
    assert default.attributes == {}


@needs_data
def test_image_repr_of_loaded():
    image = pmedio.load(DATA_DIR / "ecat/pet-static.v")
    assert repr(image) == f"<pmedio.Image {'x'.join(str(n) for n in image.shape)} float32 '{image.filename}'>"


def test_image_setters():
    image = synthetic()
    # data of the same number of frames keeps the timing
    image.data = image.data * 2
    assert image.frame_start == FRAME_START
    # data of another number of frames resets it
    image.data = image.data[..., :2]
    assert image.frame_start == [0.0, 0.0] and image.frame_duration == [0.0, 0.0]
    image.data = np.zeros(SHAPE, dtype=np.uint8)
    assert image.shape == (*SHAPE, 1)

    image.frame_start = [5.0]
    image.frame_duration = np.array([10.0])
    assert (image.frame_start, image.frame_duration) == ([5.0], [10.0])
    with pytest.raises(ValueError, match="one value per frame"):
        image.frame_start = [1.0, 2.0]

    image.affine = np.vstack([AFFINE, [0, 0, 0, 1]])
    assert np.array_equal(image.affine, AFFINE)
    with pytest.raises(ValueError):
        image.affine = np.eye(2)

    image.attributes = None
    assert image.attributes == {}
    with pytest.raises(TypeError):
        image.attributes = [("PatientName", "x")]


def test_image_errors():
    with pytest.raises(ValueError, match="3D"):
        pmedio.Image(np.zeros((5, 4), dtype=np.int16))
    with pytest.raises(ValueError, match="frames"):
        pmedio.Image(np.zeros((*SHAPE, 0), dtype=np.int16))
    with pytest.raises(TypeError, match="unsupported data type"):
        pmedio.Image(np.zeros(SHAPE, dtype=bool))
    with pytest.raises(ValueError, match="one value per frame"):
        pmedio.Image(np.zeros((*SHAPE, 2), dtype=np.int16), frame_start=[0.0])
    with pytest.raises(ValueError):
        pmedio.Image(np.zeros(SHAPE, dtype=np.int16), affine=np.eye(3))



@pytest.mark.skipif(os.name != "posix", reason="access rights of the umask: on Unix")
@pytest.mark.parametrize("mask", [0o007, 0o022])
def test_access_rights_of_saved_files(tmp_path, mask):
    """Files and directories save() writes have the access rights every new file and directory
    gets, those of the umask of the process (0666 & ~umask, 0777 & ~umask): also the directory
    of a DICOM series and HDF5 and MINC 2 files, which are made under a temporary name and
    must not keep the rights of a temporary file (0600, 0700). What replaces an existing
    directory or file takes its rights, in every format and for every file of an image (the
    image file of a NIfTI pair, the data file of an Interfile header), whether the file was
    writable or not."""
    def mode(path):
        return stat.S_IMODE(os.stat(path).st_mode)

    image = pmedio.Image(np.arange(24, dtype=np.float32).reshape(4, 3, 2), affine=np.diag([2.0, 2.0, 3.0, 1.0])[:3],
                         frame_start=[0.0], frame_duration=[60.0])
    # the name given to save(), its arguments and the files written
    targets = [("series", {"format": pmedio.Format.DICOM}, ["series"]), ("image.dcm", {}, ["image.dcm"]),
               ("image.nii", {}, ["image.nii"]), ("image.nii.gz", {}, ["image.nii.gz"]),
               ("pair.hdr", {}, ["pair.hdr", "pair.img"]), ("image.v", {}, ["image.v"]),
               ("header.hv", {}, ["header.hv", "header.v"])]
    if pmedio.hdf5_version() is not None:
        targets += [("image.h5", {}, ["image.h5"]), ("itk.h5", {"layout": "itk"}, ["itk.h5"]),
                    ("image.mnc", {}, ["image.mnc"])]
    written = sorted(name for _, _, names in targets for name in names)

    previous = os.umask(mask)
    try:
        directory = tmp_path / "results"
        directory.mkdir()
        if mode(directory) != 0o777 & ~mask:
            pytest.skip("the file system has no access rights of the umask")
        for name, arguments, _ in targets:
            image.save(directory / name, **arguments)
        for path in directory.iterdir():
            assert mode(path) == (0o777 if path.is_dir() else 0o666) & ~mask, path.name
        assert {mode(path) for path in (directory / "series").iterdir()} == {0o666 & ~mask}
        assert sorted(path.name for path in directory.iterdir()) == written

        # replaced: the rights of the directory or file that was there, also of a file
        # that is not writable (0440)
        for rights in (0o640, 0o440):
            for name, arguments, names in targets:
                replaced = 0o750 if name == "series" else rights
                for file in names:
                    os.chmod(directory / file, replaced)
                image.save(directory / name, overwrite=True, **arguments)
                for file in names:
                    assert mode(directory / file) == replaced, (file, oct(rights))
                assert pmedio.load(directory / name).data.shape[:3] == (4, 3, 2)
            assert {mode(path) for path in (directory / "series").iterdir()} == {0o666 & ~mask}
            assert sorted(path.name for path in directory.iterdir()) == written
    finally:
        os.umask(previous)


def _series_image(offset=0):
    return pmedio.Image(np.arange(24, dtype=np.float32).reshape(4, 3, 2) + offset,
                        affine=np.diag([2.0, 2.0, 3.0, 1.0])[:3], frame_start=[0.0], frame_duration=[60.0])


@pytest.mark.skipif(os.name != "posix", reason="access rights: on Unix")
@pytest.mark.parametrize(("rights", "images"), [(0o550, None), (0o500, None), (0o770, 0o440)])
def test_save_replaces_series_that_is_not_writable(tmp_path, rights, images):
    """A DICOM series replaces an existing directory that is not writable as one that is
    (the rights of its parent decide, as for a file): the new directory has its rights, and
    nothing of the old one is left beside it, also not under another name. A writable
    directory of images that are not writable (0440) for comparison."""
    previous = os.umask(0o007)
    try:
        path = tmp_path / "series"
        pmedio.save(path, _series_image(), format=pmedio.Format.DICOM)
        for image in path.iterdir() if images is not None else []:
            os.chmod(image, images)
        os.chmod(path, rights)
        try:
            pmedio.save(path, _series_image(1), format=pmedio.Format.DICOM, overwrite=True)
            replaced = stat.S_IMODE(os.stat(path).st_mode)
        finally:
            # (so that the directories of the test can be removed)
            for directory in tmp_path.iterdir():
                os.chmod(directory, 0o750)
    finally:
        os.umask(previous)
    assert replaced == rights
    assert sorted(entry.name for entry in tmp_path.iterdir()) == ["series"]
    assert {stat.S_IMODE(os.stat(image).st_mode) for image in path.iterdir()} == {0o660}
    np.testing.assert_allclose(pmedio.load(path).data[..., 0], _series_image(1).data[..., 0], rtol=1e-5)


@pytest.mark.skipif(os.name != "posix" or os.geteuid() == 0,
                    reason="a directory that cannot be read: on Unix, not as super user (who can read every directory)")
def test_save_does_not_replace_series_that_cannot_be_read(tmp_path):
    """A directory whose images cannot be listed, and so cannot be checked to be one series,
    is not replaced: the series is refused before anything is written."""
    path = tmp_path / "series"
    pmedio.save(path, _series_image(), format=pmedio.Format.DICOM)
    images = sorted(entry.name for entry in path.iterdir())
    os.chmod(path, 0o300)
    try:
        with pytest.raises(OSError, match="cannot be read: it is not replaced"):
            pmedio.save(path, _series_image(1), format=pmedio.Format.DICOM, overwrite=True)
    finally:
        os.chmod(path, 0o750)
    assert sorted(entry.name for entry in tmp_path.iterdir()) == ["series"]
    assert sorted(entry.name for entry in path.iterdir()) == images
    np.testing.assert_allclose(pmedio.load(path).data[..., 0], _series_image().data[..., 0], rtol=1e-5)


@pytest.mark.skipif(os.name != "posix", reason="links: on Unix")
def test_save_does_not_replace_link_to_series(tmp_path):
    """A link to the directory of a series is not replaced: the images of the directory it
    leads to are kept."""
    target = tmp_path / "target"
    pmedio.save(target, _series_image(), format=pmedio.Format.DICOM)
    images = sorted(entry.name for entry in target.iterdir())
    (tmp_path / "series").symlink_to(target)
    with pytest.raises(OSError, match="is a link"):
        pmedio.save(tmp_path / "series", _series_image(1), format=pmedio.Format.DICOM, overwrite=True)
    assert (tmp_path / "series").is_symlink()
    assert sorted(entry.name for entry in tmp_path.iterdir()) == ["series", "target"]
    assert sorted(entry.name for entry in target.iterdir()) == images
    np.testing.assert_allclose(pmedio.load(target).data[..., 0], _series_image().data[..., 0], rtol=1e-5)


def test_save_frame_attributes(tmp_path):
    """save() stores the attributes of the frames ("Frames") with the frames: an image keeps
    the decay factors of an ECAT7 file through an HDF5 file and back."""
    source = DATA_DIR / "ecat" / "pet-dynamic.v"
    if not source.exists():
        pytest.skip("no test data")
    image = pmedio.load(source)
    factors = [frame["DecayFactor"] for frame in image.attributes["Frames"]]
    assert len(factors) == len(image) > 1 and len(set(factors)) > 1
    assert image.volume(1).attributes["DecayFactor"] == factors[1]

    paths = [tmp_path / "copy.v"]
    if pmedio.hdf5_version() is not None:
        image.save(tmp_path / "frames.h5")
        through = pmedio.load(tmp_path / "frames.h5")
        assert [frame["DecayFactor"] for frame in through.attributes["Frames"]] == factors
        through.save(tmp_path / "back.v")
        paths.append(tmp_path / "back.v")
    image.save(paths[0])
    for path in paths:
        saved = pmedio.load(path)
        assert [frame["DecayFactor"] for frame in saved.attributes["Frames"]] == factors
        np.testing.assert_array_equal(saved.data, image.data)
        assert saved.frame_duration == image.frame_duration

    # the image wins over the attributes: other values, timing and number of frames
    image.frame_duration = [10.0 * (k + 1) for k in range(len(image))]
    image.data = image.data * 2
    image.save(tmp_path / "changed.v")
    changed = pmedio.load(tmp_path / "changed.v")
    assert changed.frame_duration == image.frame_duration
    np.testing.assert_allclose(changed.data, image.data, rtol=1e-6)
    part = pmedio.Image(image.data[..., :2], affine=image.affine, attributes=image.attributes)
    part.save(tmp_path / "part.v")      # "Frames" has another length: not used
    assert len(pmedio.load(tmp_path / "part.v")) == 2


#=============================================================================================
# A file whose writing is aborted: a "with" block that ends with an exception leaves nothing
# of the new file, whatever was written of it. The formats that write under another name and
# rename a complete file (DICOM series and multi-frame images, HDF5, MINC) leave an existing
# target as it is; the formats that write into the file of their name (NIfTI, Interfile,
# ECAT, Philips) remove an existing target when the new file is opened, so that there is no
# file of that name then.

# the target, the arguments of create() and save() for it, and whether an existing target
# is kept
ABORTED = [
    ("series", {"format": "dicom"}, True),
    ("image.dcm", {}, True),
    ("image.h5", {}, True),
    ("image.mnc", {}, True),
    ("image.nii", {}, False),
    ("image.nii.gz", {}, False),
    ("pair.hdr", {}, False),
    ("image.hv", {}, False),
    ("image.v", {}, False),
    ("image.img", {}, False),
]
# (the formats that take any number of frames: a file with a part of them is complete)
ANY_NUMBER_OF_FRAMES = ("image.h5", "image.mnc", "image.v", "image.img")


def _names_of(name):
    """the files of a target next to each other: both files of a NIfTI pair, the header and
    the data file of an Interfile file"""
    if name.endswith(".hdr"):
        return [name, name[:-4] + ".img"]
    if name.endswith(".hv"):
        return [name, name[:-3] + ".v"]
    return [name]


def _content(directory, name):
    """the bytes of the files of a target (of a series: of the files of its directory)"""
    content = {}
    for entry in _names_of(name):
        path = pathlib.Path(directory) / entry
        if path.is_dir():
            content.update({entry + "/" + p.name: p.read_bytes() for p in sorted(path.iterdir())})
        elif path.exists():
            content[entry] = path.read_bytes()
    return content


def _aborted_setup(tmp_path, monkeypatch, name, kwargs, existing):
    """a directory with a source of two frames in the format of the target and, if asked for,
    an existing target of one frame; temporary files go into a directory of their own"""
    if name.endswith((".h5", ".mnc")) and pmedio.hdf5_version() is None:
        pytest.skip("no HDF5 support")
    temporary = tmp_path / "tmp"
    temporary.mkdir()
    monkeypatch.setenv("TMPDIR", str(temporary))
    work = tmp_path / "work"
    work.mkdir()
    source = "source-" + name
    pmedio.save(work / source, synthetic(frames=2), **kwargs)
    if existing:
        pmedio.save(work / name, synthetic(frames=1), **kwargs)
    return work, temporary, source


@pytest.mark.parametrize(("name", "kwargs", "kept"), ABORTED, ids=[a[0] for a in ABORTED])
@pytest.mark.parametrize("written", [1, 2], ids=["after one of two frames", "after all frames"])
@pytest.mark.parametrize("existing", [True, False], ids=["existing target", "new name"])
def test_exception_aborts_writing(tmp_path, monkeypatch, name, kwargs, kept, written, existing):
    """An exception in the block of create(): the file is not completed, also if all of its
    frames were written, and the exception goes on. An existing series, multi-frame image,
    HDF5 or MINC file is byte for byte what it was; of the other formats there is no file of
    the name. Nothing else is left, neither next to the target nor in the directory of
    temporary files."""
    work, temporary, source = _aborted_setup(tmp_path, monkeypatch, name, kwargs, existing)
    before = _content(work, name)
    assert bool(before) == existing
    others = [n for n in files_in(work) if n not in _names_of(name)]

    with pytest.raises(RuntimeError, match="stop"):
        with pmedio.open(work / source) as src, pmedio.create(work / name, like=src, overwrite=True, **kwargs) as out:
            numbers = src.frame_numbers()
            for k in range(written):
                out.write_volume(src.read_volume(numbers[k]), k + 1)
            raise RuntimeError("stop")        # e.g. an error of the program that reads the frames
    assert out.closed and src.closed

    if kept and existing:
        assert _content(work, name) == before
        assert files_in(work) == sorted(others + _names_of(name))
        # (and it is the image it was)
        assert pmedio.load(work / name).shape[3] == 1
    else:
        assert _content(work, name) == {}
        assert files_in(work) == others
    assert files_in(temporary) == []


@pytest.mark.parametrize(("name", "kwargs", "kept"), ABORTED, ids=[a[0] for a in ABORTED])
def test_close_before_exception_keeps_file(tmp_path, monkeypatch, name, kwargs, kept):
    """A file that is closed in the block is complete: an exception after that changes nothing."""
    work, temporary, source = _aborted_setup(tmp_path, monkeypatch, name, kwargs, True)
    with pytest.raises(RuntimeError, match="stop"):
        with pmedio.open(work / source) as src, pmedio.create(work / name, like=src, overwrite=True, **kwargs) as out:
            for k, number in enumerate(src.frame_numbers()):
                out.write_volume(src.read_volume(number), k + 1)
            out.close()
            raise RuntimeError("stop")
    again = pmedio.load(work / name)
    assert again.shape[3] == 2
    assert np.array_equal(again.data, pmedio.load(work / source).data)
    assert files_in(temporary) == []


@pytest.mark.parametrize(("name", "kwargs", "kept"), ABORTED, ids=[a[0] for a in ABORTED])
def test_block_without_all_frames(tmp_path, monkeypatch, name, kwargs, kept):
    """A block that ends without an exception and without all frames of the source: the
    formats whose main header fixes the number of frames (NIfTI, Interfile, DICOM) raise a
    ValueError and keep no new file; ECAT, Philips, HDF5 and MINC files take any number of
    frames and are complete with those that were written."""
    work, temporary, source = _aborted_setup(tmp_path, monkeypatch, name, kwargs, True)
    before = _content(work, name)

    def write_one():
        with pmedio.open(work / source) as src, pmedio.create(work / name, like=src, overwrite=True, **kwargs) as out:
            out.write_volume(src.read_volume(src.frame_numbers()[0]), 1)

    if name in ANY_NUMBER_OF_FRAMES:
        write_one()
        with pmedio.open(work / name) as f, pmedio.open(work / source) as src:
            assert len(f.frame_numbers()) == 1
            assert np.array_equal(f.read_volume(f.frame_numbers()[0]).values(), src.read_volume(src.frame_numbers()[0]).values())
    else:
        with pytest.raises(ValueError, match="only 1 of the 2 frames"):
            write_one()
        # (an existing series or multi-frame image stays; the other formats removed the
        # file of the name when the new one was opened)
        assert _content(work, name) == (before if kept else {})
    assert files_in(temporary) == []


@pytest.mark.parametrize(("name", "kwargs", "kept"), ABORTED, ids=[a[0] for a in ABORTED])
def test_abort(tmp_path, monkeypatch, name, kwargs, kept):
    """File.abort() without a block: the file is closed and nothing of the new file is left,
    also after all of its frames; an existing target as in a block that ends with an
    exception. Closing or aborting it again changes nothing, and a file that is open for
    reading is just closed."""
    work, temporary, source = _aborted_setup(tmp_path, monkeypatch, name, kwargs, True)
    before = _content(work, name)
    src = pmedio.open(work / source)
    out = pmedio.create(work / name, like=src, overwrite=True, **kwargs)
    for k, number in enumerate(src.frame_numbers()):
        out.write_volume(src.read_volume(number), k + 1)
    out.abort()
    assert out.closed
    assert _content(work, name) == (before if kept else {})
    out.abort()
    out.close()
    assert _content(work, name) == (before if kept else {})
    with pytest.raises(ValueError, match="closed file"):
        out.write_volume(src.read_volume(src.frame_numbers()[0]), 1)

    content = _content(work, source)
    src.abort()
    assert src.closed and _content(work, source) == content
    assert files_in(temporary) == []
