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


# Tests of writing DICOM series (pmedio.create() and pmedio.save() with
# format=pmedio.Format.DICOM).
#
# The series written are read with pydicom, an implementation independent of
# libmedio: the values of every pixel at its position in the patient coordinate
# system, the description of the images and the times are compared with the
# arrays, affines and attributes that were written (numpy), the images of the
# test data with the values nibabel and pydicom read from their sources. The
# tests need pydicom; those of the test data and of the fixtures are skipped if
# the data is not available.

import gc
import json
import os
import pathlib
import warnings

import numpy as np
import pytest

import pmedio

pydicom = pytest.importorskip("pydicom")

ROOT = pathlib.Path(__file__).resolve().parents[2]
DATA_DIR = pathlib.Path(os.environ.get("MEDIO_TEST_DATA_DIR", ROOT / "testsuite" / "data"))
FIXTURE_DIR = pathlib.Path(os.environ.get("MEDIO_DICOM_FIXTURE_DIR", ROOT / "testsuite" / "dicom" / "data"))

needs_data = pytest.mark.skipif(not (DATA_DIR / "dicom" / "pet-dynamic.json").is_file(),
                                reason="test data (testsuite/data) not available")
needs_fixtures = pytest.mark.skipif(not (FIXTURE_DIR / "series.json").is_file(),
                                    reason="DICOM fixtures (testsuite/dicom/data) not available")

PET_IMAGE_STORAGE = "1.2.840.10008.5.1.4.1.1.128"
EXPLICIT_VR_LITTLE_ENDIAN = "1.2.840.10008.1.2.1"

# half a step of the 16 bit integers of an image, relative to the largest value of its slice
# (0.5 / 32767 = 1.53e-5), and the rounding of single precision values
ROUNDING = 1.6e-5

SHAPE = (6, 5, 4)
# voxel (i, j, k) at the LPS position (mm): axes rotated about z and x, slices 4 mm apart
ANGLE_Z, ANGLE_X = np.radians(12.0), np.radians(20.0)
ROTATION = (np.array([[1, 0, 0], [0, np.cos(ANGLE_X), -np.sin(ANGLE_X)], [0, np.sin(ANGLE_X), np.cos(ANGLE_X)]]) @
            np.array([[np.cos(ANGLE_Z), -np.sin(ANGLE_Z), 0], [np.sin(ANGLE_Z), np.cos(ANGLE_Z), 0], [0, 0, 1]]))
OBLIQUE = np.hstack([ROTATION @ np.diag([1.5, 2.5, 4.0]), [[3.0], [-4.0], [5.0]]])
ALIGNED = np.array([[2.0, 0.0, 0.0, -10.0], [0.0, 2.5, 0.0, 20.0], [0.0, 0.0, -3.0, 30.0]])


def read_series(directory):
    """The images of a series in the order of their Image Index, read with pydicom."""
    files = sorted(pathlib.Path(directory).iterdir())
    assert [f.name for f in files] == ["IM%06d.dcm" % (n + 1) for n in range(len(files))]
    images = [pydicom.dcmread(f) for f in files]
    assert [int(d.ImageIndex) for d in images] == list(range(1, len(images) + 1))
    assert [int(d.InstanceNumber) for d in images] == list(range(1, len(images) + 1))
    return images


def assert_series(images, frames, gated=False):
    """What every image of a series of PET images has. gated: the frames are the time slots
    of a gated series."""
    slices = len(images) // frames
    assert len(images) == slices * frames
    first = images[0]
    for d in images:
        assert d.file_meta.MediaStorageSOPClassUID == PET_IMAGE_STORAGE
        assert d.file_meta.TransferSyntaxUID == EXPLICIT_VR_LITTLE_ENDIAN
        assert d.file_meta.MediaStorageSOPInstanceUID == d.SOPInstanceUID
        assert d.SOPClassUID == PET_IMAGE_STORAGE
        assert d.Modality == "PT"
        assert d.SeriesInstanceUID == first.SeriesInstanceUID
        assert d.StudyInstanceUID == first.StudyInstanceUID
        assert d.FrameOfReferenceUID == first.FrameOfReferenceUID
        assert int(d.NumberOfSlices) == slices
        if gated:
            assert d.SeriesType[0] == "GATED"
        else:
            assert d.SeriesType[0] == ("DYNAMIC" if frames > 1 else "STATIC") or (frames == 1 and d.SeriesType[0] in ("WHOLE BODY", "GATED"))
        assert d.SeriesType[1] == "IMAGE"
        if d.SeriesType[0] == "DYNAMIC":
            assert int(d.NumberOfTimeSlices) == frames
        else:
            assert "NumberOfTimeSlices" not in d
        if d.SeriesType[0] == "GATED":
            assert int(d.NumberOfTimeSlots) * int(d.NumberOfRRIntervals) == frames
            assert "BeatRejectionFlag" in d
        assert (d.SamplesPerPixel, d.PhotometricInterpretation) == (1, "MONOCHROME2")
        assert (d.BitsAllocated, d.BitsStored, d.HighBit, d.PixelRepresentation) == (16, 16, 15, 1)
        assert float(d.RescaleIntercept) == 0.0 and float(d.RescaleSlope) > 0.0
        assert d.Units and d.CountsSource and d.DecayCorrection in ("NONE", "START", "ADMIN")
        assert ("DecayFactor" in d) == (d.DecayCorrection != "NONE") or "DecayFactor" not in d
        for keyword in ("SeriesDate", "SeriesTime", "AcquisitionDate", "AcquisitionTime"):
            assert d.get(keyword), keyword
        for keyword in ("PatientName", "PatientID", "StudyDate", "AccessionNumber", "CorrectedImage",
                        "RadiopharmaceuticalInformationSequence", "ActualFrameDuration", "FrameReferenceTime"):
            assert keyword in d, keyword
    assert len({d.SOPInstanceUID for d in images}) == len(images)
    for uid in (first.SeriesInstanceUID, first.SOPInstanceUID):
        assert len(uid) <= 64 and uid.startswith("2.25.")


def pixel_positions(d):
    """LPS positions (rows, columns, 3) of the pixels of an image, from its elements."""
    position = np.array([float(v) for v in d.ImagePositionPatient])
    orientation = np.array([float(v) for v in d.ImageOrientationPatient])
    row_spacing, column_spacing = (float(v) for v in d.PixelSpacing)
    rows, columns = np.meshgrid(np.arange(d.Rows), np.arange(d.Columns), indexing="ij")
    return (position + columns[..., None] * column_spacing * orientation[:3] +
            rows[..., None] * row_spacing * orientation[3:])


def assert_values(images, data, affine, frames, exact=False, float32=False):
    """Every pixel of every image has the value of the voxel of the array (x, y, z, frame)
    that lies at its position: the voxel is found by the inverse of the affine.
    float32: the affine holds the 32 bit values of a NIfTI file. The series has the sizes and
    positions of the voxels with the seven significant digits of such values (a voxel size of
    1.65 for the 32 bit value 1.64999986), so that a pixel is at the position of its voxel
    within 5e-7 of the size and of the position, i.e. within 1e-6 voxels per voxel from the
    first one, not within 1e-6 voxels."""
    data = np.asarray(data, dtype=np.float64)
    if data.ndim == 3:
        data = data[..., None]
    assert data.shape[3] == frames
    slices = len(images) // frames
    inverse = np.linalg.inv(np.vstack([np.asarray(affine, dtype=np.float64)[:3], [0.0, 0.0, 0.0, 1.0]]))
    seen = np.zeros(data.shape, dtype=bool)
    for n, d in enumerate(images):
        frame = n // slices
        positions = pixel_positions(d)
        index = positions @ inverse[:3, :3].T + inverse[:3, 3]
        voxel = np.rint(index).astype(int)
        assert np.abs(index - voxel).max() < (1e-6 * (1 + max(data.shape[:3])) if float32 else 1e-6)
        expected = data[voxel[..., 0], voxel[..., 1], voxel[..., 2], frame]
        seen[voxel[..., 0], voxel[..., 1], voxel[..., 2], frame] = True
        # (an MR image without scaling has no Rescale Slope and Intercept)
        slope, intercept = float(getattr(d, "RescaleSlope", 1)), float(getattr(d, "RescaleIntercept", 0))
        values = d.pixel_array.astype(np.float64) * slope + intercept
        largest = np.abs(expected).max()
        tolerance = 1e-9 * largest if exact else ROUNDING * largest
        assert np.abs(values - expected).max() <= tolerance
        if exact:
            assert slope == 1.0
        # the position of the slice along the normal of the images
        orientation = np.array([float(v) for v in d.ImageOrientationPatient])
        normal = np.cross(orientation[:3], orientation[3:])
        assert float(d.SliceLocation) == pytest.approx(float(np.dot(normal, positions[0, 0])), abs=1e-6)
    assert seen.all()


def seconds(date, time):
    """Seconds since 1970 of the digits of a date (DA) and time (TM)."""
    day = np.datetime64("%s-%s-%s" % (date[:4], date[4:6], date[6:8]), "s").astype(np.int64)
    return float(day) + int(time[:2]) * 3600 + int(time[2:4]) * 60 + float(time[4:])


#=============================================================================================
# images made here

@pytest.mark.parametrize("affine", [ALIGNED, OBLIQUE], ids=["aligned", "oblique"])
def test_save_image(tmp_path, affine):
    rng = np.random.default_rng(5)
    data = (rng.random(SHAPE + (3,)) * 4.0e4 - 1.0e3).astype(np.float32)
    starts, durations = [0.0, 30.0, 90.0], [30.0, 60.0, 120.0]
    image = pmedio.Image(data, affine=affine, frame_start=starts, frame_duration=durations)
    path = tmp_path / "series"
    pmedio.save(path, image, format=pmedio.Format.DICOM)

    images = read_series(path)
    assert len(images) == 3 * SHAPE[2]
    assert_series(images, 3)
    assert_values(images, data, affine, 3)
    for n, d in enumerate(images):
        frame = n // SHAPE[2]
        assert (d.Rows, d.Columns) == (SHAPE[1], SHAPE[0])
        # the spacing of the rows and of the columns: the voxel sizes along y and x
        assert [float(v) for v in d.PixelSpacing] == pytest.approx(
            [np.linalg.norm(affine[:, 1]), np.linalg.norm(affine[:, 0])], rel=1e-9)
        assert float(d.SliceThickness) == pytest.approx(np.linalg.norm(affine[:, 2]), rel=1e-9)
        # the frame times: no radionuclide is known, so the reference is the middle of the frame
        assert int(d.ActualFrameDuration) == durations[frame] * 1000
        assert float(d.FrameReferenceTime) == pytest.approx((starts[frame] + durations[frame] / 2) * 1000)
        assert (seconds(d.AcquisitionDate, d.AcquisitionTime) - seconds(d.SeriesDate, d.SeriesTime)
                == pytest.approx(starts[frame], abs=1e-6))
        assert d.TimezoneOffsetFromUTC == "+0000"
        assert (d.Units, d.CountsSource, d.DecayCorrection) == ("NONE", "EMISSION", "NONE")

    # read again with libmedio
    again = pmedio.load(path)
    assert again.format == pmedio.Format.DICOM
    assert again.data.shape == data.shape
    assert again.frame_start == pytest.approx(starts) and again.frame_duration == pytest.approx(durations)


@pytest.mark.parametrize("dtype, exact", [(np.int16, True), (np.uint8, True), (np.int32, True), (np.float32, True),
                                           (np.uint16, False), (np.float64, False)])
def test_stored_values(tmp_path, dtype, exact):
    """16 bit integers and whole numbers that fit them are stored as they are, other
    values rounded to the 16 bits of an image, slice by slice."""
    rng = np.random.default_rng(11)
    if dtype == np.uint8:
        data = rng.integers(0, 256, SHAPE).astype(dtype)
    elif dtype == np.uint16:
        data = rng.integers(0, 65536, SHAPE).astype(dtype)
        data[0, 0, :] = 65535
    elif dtype == np.float64:
        data = rng.normal(0.0, 1.0e-3, SHAPE)
    else:
        data = rng.integers(-32768, 32768, SHAPE).astype(dtype)
    path = tmp_path / "series"
    pmedio.save(path, pmedio.Image(data, affine=ALIGNED), format="dicom")

    images = read_series(path)
    assert_series(images, 1)
    assert_values(images, data, ALIGNED, 1, exact=exact)
    if not exact:
        for k, d in enumerate(images):
            # the largest value of the slice is 32767 steps
            assert float(d.RescaleSlope) == pytest.approx(np.abs(data[:, :, k].astype(np.float64)).max() / 32767, rel=1e-10)


def test_attributes(tmp_path):
    """The attributes of an image in the elements of its series."""
    half_life = 6586.2
    decay_constant = np.log(2.0) / half_life
    starts, durations = [0.0, 600.0], [600.0, 1200.0]
    attributes = {
        "PatientName": "Müller^Jörg",
        "PatientID": "ID 17",
        "PatientWeight": 72.5,
        "PatientBirthDate": "1950-12-24",
        "StudyDescription": "Test of writing",
        "StudyInstanceUID": "1.2.826.0.1.3680043.8.498.1",
        "FrameOfReferenceUID": "1.2.826.0.1.3680043.8.498.2",
        "SeriesInstanceUID": "1.2.826.0.1.3680043.8.498.3",
        "AcquisitionDateTime": "2024-03-05T23:55:00-03:30",
        "Radiopharmaceutical": "FDG",
        "RadiopharmaceuticalStartDateTime": "2024-03-05T22:40:00-03:30",
        "RadionuclideTotalDose": 2.5e8,
        "RadionuclideHalfLife": half_life,
        "Units": "BQML",
        "DecayCorrection": "START",
        "CorrectedImage": ["DECY", "ATTN", "SCAT"],
        "DICOM": {"Modality": "PT", "StationName": "PET 1", "Rows": 99,
                  "(0009,0010)": {"vr": "LO", "Value": "LIBMEDIO TEST"},
                  "(0009,1001)": {"vr": "DS", "Value": [1.5, -2.25]}},
    }
    rng = np.random.default_rng(3)
    data = (rng.random(SHAPE + (2,)) * 1000).astype(np.float32)
    image = pmedio.Image(data, affine=ALIGNED, frame_start=starts, frame_duration=durations, attributes=attributes)
    path = tmp_path / "series"
    image.save(path, format=pmedio.Format.DICOM)

    images = read_series(path)
    assert_series(images, 2)
    assert_values(images, data, ALIGNED, 2)
    for n, d in enumerate(images):
        frame = n // SHAPE[2]
        assert d.SpecificCharacterSet == "ISO_IR 192"
        assert str(d.PatientName) == "Müller^Jörg"
        assert (d.PatientID, float(d.PatientWeight), d.PatientBirthDate) == ("ID 17", 72.5, "19501224")
        assert d.StudyDescription == "Test of writing"
        assert d.StudyInstanceUID == "1.2.826.0.1.3680043.8.498.1"
        assert d.FrameOfReferenceUID == "1.2.826.0.1.3680043.8.498.2"
        assert d.SeriesInstanceUID != "1.2.826.0.1.3680043.8.498.3"
        assert d.StationName == "PET 1"
        assert d.Rows == SHAPE[1]
        assert d[0x0009, 0x0010].value == "LIBMEDIO TEST"
        assert [float(v) for v in d[0x0009, 0x1001].value] == [1.5, -2.25]
        assert (d.Units, d.DecayCorrection) == ("BQML", "START")
        assert list(d.CorrectedImage) == ["DECY", "ATTN", "SCAT"]

        # the times in the time zone of the acquisition: the second frame starts on the next day
        assert d.TimezoneOffsetFromUTC == "-0330"
        assert (d.SeriesDate, d.SeriesTime) == ("20240305", "235500")
        assert (d.AcquisitionDate, d.AcquisitionTime) == (("20240305", "235500") if frame == 0 else ("20240306", "000500"))
        (item,) = d.RadiopharmaceuticalInformationSequence
        assert item.Radiopharmaceutical == "FDG"
        assert float(item.RadionuclideTotalDose) == 2.5e8
        assert float(item.RadionuclideHalfLife) == half_life
        assert item.RadiopharmaceuticalStartTime == "224000"
        assert "RadionuclideCodeSequence" in item

        # the time the activity of the frame has its mean at, and the factor of the decay
        # correction to the start of the series
        x = decay_constant * durations[frame]
        mean = np.log(x / (1.0 - np.exp(-x))) / decay_constant
        assert float(d.FrameReferenceTime) == pytest.approx((starts[frame] + mean) * 1000, rel=1e-9)
        assert float(d.DecayFactor) == pytest.approx(np.exp(decay_constant * starts[frame]) * x / (1.0 - np.exp(-x)), rel=1e-9)

    again = pmedio.load(path)
    for key in ("PatientName", "PatientID", "PatientWeight", "PatientBirthDate", "StudyInstanceUID", "FrameOfReferenceUID",
                "Radiopharmaceutical", "RadionuclideTotalDose", "RadionuclideHalfLife", "Units", "DecayCorrection",
                "CorrectedImage"):
        assert again.attributes[key] == attributes[key], key
    assert again.attributes["SeriesInstanceUID"] == images[0].SeriesInstanceUID
    assert again.frame_start == pytest.approx(starts) and again.frame_duration == pytest.approx(durations)


#=============================================================================================
# creating a series

def test_create(tmp_path):
    path = tmp_path / "series"
    data = np.arange(np.prod(SHAPE), dtype=np.float32).reshape(SHAPE, order="F") * 0.5
    with pmedio.create(path, format=pmedio.Format.DICOM, frames=2, attributes={"PatientID": "ID 1"}) as f:
        assert f.format == pmedio.Format.DICOM and f.writable
        f.write_volume(pmedio.Volume(data, affine=ALIGNED, frame_start=0.0, frame_duration=10.0), 1)
        # the directory exists when the series is complete
        assert not path.exists()
        assert f.attributes()["PatientID"] == "ID 1"
        with pytest.raises(ValueError, match="created for 2 frame"):
            f.write_volume(pmedio.Volume(data, affine=ALIGNED), 3)
        f.write_volume(pmedio.Volume(data * 2, affine=ALIGNED, frame_start=10.0, frame_duration=10.0), 2)
    assert path.is_dir()
    assert sorted(p.name for p in tmp_path.iterdir()) == ["series"]

    images = read_series(path)
    assert_series(images, 2)
    assert_values(images, np.stack([data, data * 2], axis=3), ALIGNED, 2)
    assert {d.PatientID for d in images} == {"ID 1"}

    # an existing series is replaced only when asked to
    with pytest.raises(FileExistsError):
        pmedio.create(path, format=pmedio.Format.DICOM)
    assert len(list(path.iterdir())) == 2 * SHAPE[2]
    pmedio.save(path, pmedio.Image(data, affine=ALIGNED), format=pmedio.Format.DICOM, overwrite=True)
    replaced = read_series(path)
    assert len(replaced) == SHAPE[2]
    assert replaced[0].SeriesInstanceUID != images[0].SeriesInstanceUID
    assert sorted(p.name for p in tmp_path.iterdir()) == ["series"]


def test_format_is_not_taken_from_the_name(tmp_path):
    """The name of a directory tells no format: a series needs the format. A file with the
    extension .dcm is a DICOM file (a multi-frame image, see below)."""
    with pytest.raises(ValueError, match="format=pmedio.Format.DICOM"):
        pmedio.create(tmp_path / "series")
    with pytest.raises(ValueError, match="unknown file format"):
        pmedio.save(tmp_path / "series.dicom", np.zeros(SHAPE, dtype=np.int16))
    assert list(tmp_path.iterdir()) == []


def test_incomplete_series(tmp_path):
    """A series without all of its frames is not written."""
    path = tmp_path / "series"
    volume = pmedio.Volume(np.ones(SHAPE, dtype=np.int16), affine=ALIGNED)

    f = pmedio.create(path, format=pmedio.Format.DICOM, frames=3)
    f.write_volume(volume, 1)
    f.write_volume(volume, 3)
    with pytest.raises(ValueError, match="only 2 of the 3 frames .* the series was not completed"):
        f.close()
    assert list(tmp_path.iterdir()) == []

    # without any volume
    with pmedio.create(path, format=pmedio.Format.DICOM):
        pass
    assert list(tmp_path.iterdir()) == []

    # a volume of another size: nothing is left of the series
    with pytest.raises(RuntimeError, match="same matrix size"):
        with pmedio.create(path, format=pmedio.Format.DICOM, frames=2) as f:
            f.write_volume(volume, 1)
            f.write_volume(pmedio.Volume(np.ones((6, 5, 2), dtype=np.int16), affine=ALIGNED), 2)
    assert list(tmp_path.iterdir()) == []

    # an existing series is left as it is by a series that is not completed
    pmedio.save(path, pmedio.Image(np.ones(SHAPE, dtype=np.int16), affine=ALIGNED), format=pmedio.Format.DICOM)
    before = [d.SOPInstanceUID for d in read_series(path)]
    f = pmedio.create(path, format=pmedio.Format.DICOM, frames=2, overwrite=True)
    f.write_volume(volume, 1)
    with pytest.raises(ValueError, match="only 1 of the 2 frames"):
        f.close()
    assert [d.SOPInstanceUID for d in read_series(path)] == before
    assert sorted(p.name for p in tmp_path.iterdir()) == ["series"]


def test_directories_that_are_not_replaced(tmp_path):
    image = pmedio.Image(np.ones(SHAPE, dtype=np.int16), affine=ALIGNED)
    other = tmp_path / "other"
    other.mkdir()
    (other / "notes.txt").write_text("notes")
    with pytest.raises(OSError, match="holds other files"):
        pmedio.save(other, image, format=pmedio.Format.DICOM, overwrite=True)
    assert sorted(p.name for p in other.iterdir()) == ["notes.txt"]

    file = tmp_path / "file"
    file.write_text("text")
    with pytest.raises(OSError, match="is a file"):
        pmedio.save(file, image, format=pmedio.Format.DICOM, overwrite=True)
    assert file.read_text() == "text"

    with pytest.raises(OSError, match="does not exist"):
        pmedio.save(tmp_path / "missing" / "series", image, format=pmedio.Format.DICOM)

    # an empty directory is taken
    empty = tmp_path / "empty"
    empty.mkdir()
    with pytest.raises(FileExistsError):
        pmedio.save(empty, image, format=pmedio.Format.DICOM)
    pmedio.save(empty, image, format=pmedio.Format.DICOM, overwrite=True)
    assert len(read_series(empty)) == SHAPE[2]
    assert sorted(p.name for p in tmp_path.iterdir()) == ["empty", "file", "other"]


def test_only_pet_ct_and_mr_images_are_written(tmp_path):
    """Images of another modality than PT, CT and MR are refused, as series and as
    multi-frame image."""
    data = np.ones(SHAPE, dtype=np.int16)
    for modality in ("NM", "OT", "RTDOSE", "US"):
        image = pmedio.Image(data, affine=ALIGNED, attributes={"DICOM": {"Modality": modality}})
        with pytest.raises(ValueError, match="images of the modality %s cannot be written yet" % modality):
            pmedio.save(tmp_path / modality, image, format=pmedio.Format.DICOM)
        with pytest.raises(ValueError, match="images of the modality %s cannot be written yet" % modality):
            pmedio.save(tmp_path / (modality + ".dcm"), image)
    assert list(tmp_path.iterdir()) == []


CT_IMAGE_STORAGE = "1.2.840.10008.5.1.4.1.1.2"
MR_IMAGE_STORAGE = "1.2.840.10008.5.1.4.1.1.4"
# elements of PET images and of multi-frame images, which CT and MR images do not have
NOT_IN_CT_AND_MR_IMAGES = ("ImageIndex", "NumberOfSlices", "NumberOfTimeSlices", "SeriesType", "Units", "CountsSource",
                           "DecayCorrection", "CorrectedImage", "FrameReferenceTime", "ActualFrameDuration", "DecayFactor",
                           "RadiopharmaceuticalInformationSequence", "CollimatorType", "NumberOfFrames",
                           "SharedFunctionalGroupsSequence", "PerFrameFunctionalGroupsSequence", "DimensionIndexSequence")


def read_images(directory):
    """The images of a series in the order of their names and Instance Numbers, with pydicom."""
    files = sorted(pathlib.Path(directory).iterdir())
    assert [f.name for f in files] == ["IM%06d.dcm" % (n + 1) for n in range(len(files))]
    images = [pydicom.dcmread(f) for f in files]
    assert [int(d.InstanceNumber) for d in images] == list(range(1, len(images) + 1))
    return images


@needs_fixtures
@pytest.mark.parametrize("name", ["ct-tilted", "mr-temporal", "mr-cine", "enhanced-mr", "enhanced-mr-echoes",
                                  "jpeg-lossless", "jpeg-lossless-frames"])
def test_ct_and_mr_series_as_series(tmp_path, name):
    """A CT or MR series is written as a series of CT or MR images: the volumes of the source
    as pydicom and numpy give them (series.json), every slice at its position with its stored
    values, their sign and their scaling. The slices stay the slices of the source, also
    coronal and sagittal ones (mr-temporal, enhanced-mr); the images of a multi-frame image
    (Enhanced MR) are single MR images."""
    with open(FIXTURE_DIR / "series.json", encoding="utf-8") as f:
        (series,) = json.load(f)["directories"][name]
    source = FIXTURE_DIR / "series" / name
    with pmedio.open(source) as f, pmedio.create(tmp_path / "series", like=f, format=pmedio.Format.DICOM) as out:
        for n in f.frame_numbers():
            out.write_volume(f.read_volume(n), n)

    ct = series["modality"] == "CT"
    volumes = series["volumes"]
    slices, rows, columns = series["slices"], series["rows"], series["columns"]
    images = read_images(tmp_path / "series")
    assert len(images) == len(volumes) * slices == series["images"]
    assert len({d.SOPInstanceUID for d in images}) == len(images)
    (original, *_) = [pydicom.dcmread(p, stop_before_pixels=True) for p in sorted(source.iterdir())]

    for k, volume in enumerate(volumes):
        affine = np.array(volume["affine"])
        values = np.array(volume["values"]).reshape(slices, rows, columns)
        stored = np.array(volume["stored"]).reshape(slices, rows, columns)
        scaled = ct or volume["intercept"] != 0.0 or any(factor != 1.0 for factor in volume["scale_factors"])
        for z in range(slices):
            # the image of the slice among those of the volume
            (d,) = [image for image in images[k * slices:(k + 1) * slices]
                    if np.abs(np.array([float(v) for v in image.ImagePositionPatient]) - affine[:, 3] - z * affine[:, 2]).max() < 1e-3]
            assert d.file_meta.TransferSyntaxUID == EXPLICIT_VR_LITTLE_ENDIAN
            assert d.SOPClassUID == d.file_meta.MediaStorageSOPClassUID == (CT_IMAGE_STORAGE if ct else MR_IMAGE_STORAGE)
            assert d.Modality == series["modality"]
            for keyword in NOT_IN_CT_AND_MR_IMAGES:
                assert keyword not in d, keyword
            # the pixels at the positions the affine of the reference gives: the rows and
            # columns of the images are those of the source
            assert (d.Rows, d.Columns) == (rows, columns)
            column, row = np.meshgrid(np.arange(columns), np.arange(rows), indexing="xy")
            index = np.stack([column, row, np.full((rows, columns), z), np.ones((rows, columns))], axis=-1)
            assert pixel_positions(d) == pytest.approx(index @ affine.T, abs=1e-4)
            # the stored values with their sign and scaling; an MR image has the elements
            # of a scaling only if its values have one
            # (unsigned values with the bits they need, at least 12; signed ones with 16)
            unsigned = series["data_type"].startswith("uint")
            bits = max(12, int(stored.max()).bit_length()) if unsigned else 16
            assert (d.BitsAllocated, d.BitsStored, d.HighBit, d.SamplesPerPixel) == (16, bits, bits - 1, 1)
            assert d.PixelRepresentation == (0 if unsigned else 1)
            assert np.array_equal(d.pixel_array, stored[z])
            assert ("RescaleSlope" in d) == ("RescaleIntercept" in d) == scaled
            slope, intercept = float(d.get("RescaleSlope", 1)), float(d.get("RescaleIntercept", 0))
            assert (slope, intercept) == (volume["scale_factors"][z], volume["intercept"])
            assert d.pixel_array * slope + intercept == pytest.approx(values[z], rel=1e-12)
            # the elements a CT or MR image has: three values of Image Type, the elements
            # of its acquisition (with or without a value)
            assert len(d.ImageType) >= 3 and all(d.ImageType[:3])
            for keyword in (("KVP", "AcquisitionNumber") if ct else
                            ("ScanOptions", "MRAcquisitionType", "RepetitionTime", "EchoTime", "EchoTrainLength")):
                assert keyword in d, keyword
            if not ct:
                assert d.ScanningSequence and d.SequenceVariant
            assert "PatientPosition" in d
            # the series is a new one of the same study
            assert d.SeriesInstanceUID != original.SeriesInstanceUID
            for keyword in ("StudyInstanceUID", "FrameOfReferenceUID", "PatientID", "PatientName"):
                assert d.get(keyword) == original.get(keyword), keyword

    # read again: the volumes of the source, with their stored values
    with pmedio.open(source) as f, pmedio.open(tmp_path / "series") as g:
        assert g.frame_numbers() == f.frame_numbers()
        for n in f.frame_numbers():
            v, w = f.read_volume(n), g.read_volume(n)
            assert w.stored().dtype == v.stored().dtype and np.array_equal(w.stored(), v.stored())
            assert (w.intercept, list(w.scale_factors)) == (v.intercept, list(v.scale_factors))
            assert np.asarray(w.affine) == pytest.approx(np.asarray(v.affine), abs=1e-6)
            assert (w.frame_start, w.frame_duration) == (v.frame_start, v.frame_duration)


LEGACY_CONVERTED_ENHANCED_CT = "1.2.840.10008.5.1.4.1.1.2.2"
LEGACY_CONVERTED_ENHANCED_MR = "1.2.840.10008.5.1.4.1.1.4.4"


@needs_fixtures
@pytest.mark.parametrize("name", ["ct-tilted", "mr-temporal", "mr-cine", "enhanced-mr", "enhanced-mr-echoes",
                                  "jpeg-lossless", "jpeg-lossless-frames"])
def test_ct_and_mr_series_as_multi_frame_image(tmp_path, name):
    """A CT or MR series is written as one multi-frame image, a Legacy Converted Enhanced CT
    or MR Image (PS3.3 A.70, A.71): the frames are the slices of the volumes of the source as
    pydicom and numpy give them (series.json), each at its position with its stored values,
    their sign and their scaling, which is a functional group of the frames (of a CT image
    always, of an MR image only if the values have a scaling)."""
    with open(FIXTURE_DIR / "series.json", encoding="utf-8") as f:
        (series,) = json.load(f)["directories"][name]
    source = FIXTURE_DIR / "series" / name
    with pmedio.open(source) as f, pmedio.create(tmp_path / "image.dcm", like=f) as out:
        for n in f.frame_numbers():
            out.write_volume(f.read_volume(n), n)
    assert [p.name for p in tmp_path.iterdir()] == ["image.dcm"]

    ct = series["modality"] == "CT"
    d, frames = read_multi_frame(tmp_path / "image.dcm", LEGACY_CONVERTED_ENHANCED_CT if ct else LEGACY_CONVERTED_ENHANCED_MR,
                                 series["modality"])
    volumes = series["volumes"]
    slices, rows, columns = series["slices"], series["rows"], series["columns"]
    assert len(frames) == len(volumes) * slices == series["images"]
    unsigned = series["data_type"].startswith("uint")
    largest = max(int(np.array(volume["stored"]).max()) for volume in volumes)
    bits = max(12, largest.bit_length()) if unsigned else 16
    assert (d.BitsAllocated, d.BitsStored, d.HighBit, d.SamplesPerPixel) == (16, bits, bits - 1, 1)
    assert d.PixelRepresentation == (0 if unsigned else 1)
    assert len(d.ImageType) == 4 and d.ContentDate and d.ContentTime

    # the functional groups all frames share: the frame type of the modality
    shared = d.SharedFunctionalGroupsSequence[0]
    kind = shared.CTImageFrameTypeSequence if ct else shared.MRImageFrameTypeSequence
    assert list(kind[0].FrameType) == list(d.ImageType)
    for keyword in ("PETFrameTypeSequence", "MRImageFrameTypeSequence" if ct else "CTImageFrameTypeSequence"):
        assert keyword not in shared, keyword
    scaled = ct or any(volume["intercept"] != 0.0 or any(factor != 1.0 for factor in volume["scale_factors"])
                       for volume in volumes)

    for k, volume in enumerate(volumes):
        affine = np.array(volume["affine"])
        values = np.array(volume["values"]).reshape(slices, rows, columns)
        stored = np.array(volume["stored"]).reshape(slices, rows, columns)
        for z in range(slices):
            # the frame of the slice among those of the volume
            (frame,) = [image for image in frames[k * slices:(k + 1) * slices]
                        if np.abs(np.array([float(v) for v in image.ImagePositionPatient]) - affine[:, 3] - z * affine[:, 2]).max() < 1e-3]
            column, row = np.meshgrid(np.arange(columns), np.arange(rows), indexing="xy")
            index = np.stack([column, row, np.full((rows, columns), z), np.ones((rows, columns))], axis=-1)
            assert pixel_positions(frame) == pytest.approx(index @ affine.T, abs=1e-4)
            assert np.array_equal(frame.pixel_array, stored[z])
            assert ("RescaleSlope" in frame) == ("RescaleIntercept" in frame) == ("RescaleType" in frame) == scaled
            slope, intercept = float(getattr(frame, "RescaleSlope", 1)), float(getattr(frame, "RescaleIntercept", 0))
            assert (slope, intercept) == (volume["scale_factors"][z], volume["intercept"])
            assert frame.pixel_array * slope + intercept == pytest.approx(values[z], rel=1e-12)
            if ct:
                assert frame.RescaleType == "HU"
            # its place in the dimensions of the image: the volume and the slice
            assert int(frame.TemporalPositionIndex) == k + 1
            assert [int(v) for v in frame.DimensionIndexValues] == [k + 1, int(frame.InStackPositionNumber)]
            # the elements of the single images are those of the frames
            for keyword in (("KVP", "AcquisitionNumber") if ct else ("ScanningSequence", "SequenceVariant", "EchoTime")):
                assert keyword in frame, keyword

    # read again: the volumes of the source, with their stored values
    with pmedio.open(source) as f, pmedio.open(tmp_path / "image.dcm") as g:
        assert g.frame_numbers() == f.frame_numbers()
        for n in f.frame_numbers():
            v, w = f.read_volume(n), g.read_volume(n)
            assert w.stored().dtype == v.stored().dtype and np.array_equal(w.stored(), v.stored())
            assert (w.intercept, list(w.scale_factors)) == (v.intercept, list(v.scale_factors))
            assert np.asarray(w.affine) == pytest.approx(np.asarray(v.affine), abs=1e-6)


@needs_fixtures
@pytest.mark.parametrize("name", ["ct-tilted", "mr-temporal"])
def test_ct_and_mr_multi_frame_image_of_another_program(tmp_path, name):
    """A Legacy Converted Enhanced CT or MR Image that highdicom makes of a CT or MR series is
    read as the series is. The series is the one libmedio writes of the fixture, which has
    the elements highdicom needs of single images (the fixtures have few of them)."""
    highdicom = pytest.importorskip("highdicom")
    from highdicom import legacy

    source = FIXTURE_DIR / "series" / name
    with pmedio.open(source) as f, pmedio.create(tmp_path / "series", like=f, format=pmedio.Format.DICOM) as out:
        for n in f.frame_numbers():
            out.write_volume(f.read_volume(n), n)
    datasets = read_images(tmp_path / "series")
    convert = legacy.LegacyConvertedEnhancedCTImage if datasets[0].Modality == "CT" else legacy.LegacyConvertedEnhancedMRImage
    path = tmp_path / "legacy.dcm"
    # (highdicom keeps data bases of the frames, which it leaves to the garbage collector)
    with warnings.catch_warnings():
        warnings.simplefilter("ignore", ResourceWarning)
        converted = convert(legacy_datasets=datasets, series_instance_uid=highdicom.UID(), series_number=900,
                            sop_instance_uid=highdicom.UID(), instance_number=1)
        converted.save_as(path)
        del converted
        gc.collect()

    with pmedio.open(source) as f, pmedio.open(path) as g:
        assert g.frame_numbers() == f.frame_numbers()
        for n in f.frame_numbers():
            v, w = f.read_volume(n), g.read_volume(n)
            assert np.array_equal(w.values(), v.values())
            assert np.asarray(w.affine) == pytest.approx(np.asarray(v.affine), abs=1e-6)


@needs_fixtures
def test_ct_series_of_other_values_as_series(tmp_path):
    """A CT series whose images have different intercepts is read with its values as float32:
    they are written as signed 16 bit integers with a scale factor of every image, rounded
    like the values of PET images."""
    with open(FIXTURE_DIR / "series.json", encoding="utf-8") as f:
        (series,) = json.load(f)["directories"]["intercepts"]
    image = pmedio.load(FIXTURE_DIR / "series" / "intercepts")
    assert image.data.dtype == np.float32
    pmedio.save(tmp_path / "series", image, format=pmedio.Format.DICOM)

    (volume,) = series["volumes"]
    slices, rows, columns = series["slices"], series["rows"], series["columns"]
    affine = np.array(volume["affine"])
    values = np.array(volume["values"]).reshape(slices, rows, columns)
    images = read_images(tmp_path / "series")
    assert len(images) == slices
    for z in range(slices):
        (d,) = [image for image in images
                if np.abs(np.array([float(v) for v in image.ImagePositionPatient]) - affine[:, 3] - z * affine[:, 2]).max() < 1e-3]
        assert d.SOPClassUID == CT_IMAGE_STORAGE and d.PixelRepresentation == 1
        assert float(d.RescaleIntercept) == 0.0
        assert d.pixel_array * float(d.RescaleSlope) == pytest.approx(values[z], abs=ROUNDING * np.abs(values[z]).max())


@pytest.mark.parametrize("modality", ["CT", "MR"])
def test_ct_and_mr_images_of_volumes(tmp_path, modality):
    """Volumes that say to be a CT or MR image and have nothing else of one: the images get
    the values of the elements they need that say the least (Image Type, for MR the sequence),
    no times are made up, and unsigned values stay unsigned."""
    stored = (np.arange(np.prod(SHAPE)).reshape(SHAPE) * 500).astype(np.uint16)
    assert stored.max() > 32767
    image = pmedio.Image(stored, affine=ALIGNED, attributes={"DICOM": {"Modality": modality}})
    pmedio.save(tmp_path / "unsigned", image, format=pmedio.Format.DICOM)
    images = read_images(tmp_path / "unsigned")
    assert len(images) == SHAPE[2]
    for d in images:
        assert d.SOPClassUID == (CT_IMAGE_STORAGE if modality == "CT" else MR_IMAGE_STORAGE) and d.Modality == modality
        assert list(d.ImageType) == ["DERIVED", "SECONDARY", "AXIAL" if modality == "CT" else "OTHER"]
        assert d.PixelRepresentation == 0 and d.pixel_array.dtype == np.uint16
        assert (d.BitsStored, d.HighBit) == (16, 15)
        if modality == "MR":
            assert (d.ScanningSequence, d.SequenceVariant) == ("RM", "NONE")
            assert "RescaleSlope" not in d and "RescaleIntercept" not in d
        else:
            assert (float(d.RescaleSlope), float(d.RescaleIntercept)) == (1.0, 0.0)
        for keyword in NOT_IN_CT_AND_MR_IMAGES + ("SeriesDate", "SeriesTime", "AcquisitionDate", "AcquisitionTime",
                                                    "ContentDate", "ContentTime", "TimezoneOffsetFromUTC"):
            assert keyword not in d, keyword
        # (elements an image has also without a value)
        for keyword in ("PatientName", "PatientID", "StudyDate", "StudyTime", "PatientPosition", "SliceThickness"):
            assert keyword in d, keyword
    assert_values(images, stored.astype(np.float64)[..., None], ALIGNED, 1, exact=True)
    with pmedio.open(tmp_path / "unsigned") as f:
        volume = f.read_volume(1)
    # (the slices of a series are read in the order of their positions along their normal)
    assert volume.stored().dtype == np.uint16 and np.array_equal(volume.stored(), stored[:, :, ::-1])

    # values that are no integers: rounded to 16 bits like those of PET images
    values = np.linspace(-1000.0, 3000.5, int(np.prod(SHAPE))).reshape(SHAPE)
    image = pmedio.Image(values, affine=ALIGNED, attributes={"DICOM": {"Modality": modality}})
    pmedio.save(tmp_path / "float", image, format=pmedio.Format.DICOM)
    images = read_images(tmp_path / "float")
    for d in images:
        assert d.PixelRepresentation == 1 and float(d.RescaleIntercept) == 0.0 and float(d.RescaleSlope) > 0.0
    assert_values(images, values[..., None], ALIGNED, 1)


def test_oblique_volumes(tmp_path):
    """A series stores a rotation: volumes with oblique axes are written as they are, also
    when resampling is switched off; a volume whose rows and columns are not orthogonal is
    resampled."""
    data = np.arange(np.prod(SHAPE), dtype=np.float32).reshape(SHAPE, order="F")
    with pmedio.create(tmp_path / "oblique", format=pmedio.Format.DICOM, oblique="error") as f:
        f.write_volume(pmedio.Volume(data, affine=OBLIQUE), 1)
        assert not f.resampled
    assert_values(read_series(tmp_path / "oblique"), data, OBLIQUE, 1, exact=True)

    sheared = ALIGNED.copy()
    sheared[1, 0] = 0.5
    with pytest.raises((ValueError, RuntimeError)):
        with pmedio.create(tmp_path / "sheared", format=pmedio.Format.DICOM, oblique="error") as f:
            f.write_volume(pmedio.Volume(data, affine=sheared), 1)
    assert not (tmp_path / "sheared").exists()
    with pmedio.create(tmp_path / "sheared", format=pmedio.Format.DICOM) as f:
        f.write_volume(pmedio.Volume(data, affine=sheared), 1)
        assert f.resampled
    for d in read_series(tmp_path / "sheared"):
        assert [float(v) for v in d.ImageOrientationPatient] == [1, 0, 0, 0, 1, 0]


#=============================================================================================
# the test data and the fixtures

def nifti_values(path):
    """Array (x, y, z, frame) and LPS affine of a NIfTI file, read with nibabel. A file
    without qform and sform has no position: libmedio then takes the voxel sizes of the
    header along the axes of the patient (docs/nifti.md), nibabel makes up a centre."""
    nib = pytest.importorskip("nibabel")
    image = nib.load(path)
    data = np.asarray(image.get_fdata(dtype=np.float64))
    if int(image.header["qform_code"]) or int(image.header["sform_code"]):
        affine = image.affine.copy()
        affine[:2] *= -1.0
    else:
        affine = np.diag([float(v) for v in image.header.get_zooms()[:3]] + [1.0])
    return (data if data.ndim == 4 else data[..., None]), affine


@needs_data
@pytest.mark.parametrize("name", ["pet-static", "pet-dynamic"])
def test_nifti_as_series(tmp_path, name):
    """The NIfTI files of the test data written as DICOM series: the values nibabel reads,
    at the positions of their voxels."""
    source = DATA_DIR / "nifti" / (name + ".nii.gz")
    data, affine = nifti_values(source)
    pmedio.save(tmp_path / "series", pmedio.load(source), format=pmedio.Format.DICOM)

    images = read_series(tmp_path / "series")
    assert_series(images, data.shape[3])
    assert_values(images, data, affine, data.shape[3], float32=True)
    # the voxel sizes with the seven significant digits of the 32 bit values of the file
    # (pet-static: 1.65 for 1.64999986)
    sizes = np.linalg.norm(np.asarray(affine)[:3, :3], axis=0)
    assert [str(v) for v in images[0].PixelSpacing] == ["%.7g" % sizes[1], "%.7g" % sizes[0]]
    if name == "pet-static":
        assert [str(v) for v in images[0].PixelSpacing] == ["1.65", "1.65"]


@needs_data
@pytest.mark.parametrize("name", ["pet-static", "pet-dynamic", "pet-bladder-static", "pet-bladder-dynamic"])
def test_series_as_new_series(tmp_path, name):
    """The DICOM series of the test data written as new series: the images pydicom reads
    from the source, pixel by pixel and with the same description, with new UIDs of the
    series and the images."""
    source = DATA_DIR / "dicom" / name
    with pmedio.open(source) as f, pmedio.create(tmp_path / "series", like=f, format=pmedio.Format.DICOM) as out:
        frames = f.frame_numbers()
        for n in frames:
            out.write_volume(f.read_volume(n), n)

    originals = sorted((pydicom.dcmread(p) for p in source.iterdir()), key=lambda d: int(d.ImageIndex))
    images = read_series(tmp_path / "series")
    assert_series(images, len(frames))
    assert len(images) == len(originals)

    # the image of the source at the position of every new image: the positions of the
    # sources are rounded to micrometres, those written are equidistant between the first
    # and the last slice
    def position(d):
        return np.array([float(v) for v in d.ImagePositionPatient])
    matched = set()
    for d in images:
        same = [o for o in originals if float(o.FrameReferenceTime) == pytest.approx(float(d.FrameReferenceTime), abs=1e-3)
                and np.abs(position(o) - position(d)).max() < 0.01]
        assert len(same) == 1
        (o,) = same
        matched.add(o.SOPInstanceUID)
        assert np.array_equal(d.pixel_array, o.pixel_array)
        assert float(d.RescaleSlope) == pytest.approx(float(o.RescaleSlope), rel=1e-9)
        assert [float(v) for v in d.ImageOrientationPatient] == pytest.approx([float(v) for v in o.ImageOrientationPatient], abs=1e-6)
        assert [float(v) for v in d.PixelSpacing] == pytest.approx([float(v) for v in o.PixelSpacing], rel=1e-6)
        assert d.SeriesInstanceUID != o.SeriesInstanceUID and d.SOPInstanceUID != o.SOPInstanceUID
        for keyword in ("StudyInstanceUID", "FrameOfReferenceUID", "PatientID", "Units", "DecayCorrection", "SeriesDate",
                        "SeriesTime", "AcquisitionDate", "ActualFrameDuration", "Manufacturer", "ManufacturerModelName"):
            assert d.get(keyword) == o.get(keyword), keyword
        assert float(d.AcquisitionTime) == pytest.approx(float(o.AcquisitionTime))
        if "DecayFactor" in o and o.DecayCorrection != "NONE":
            assert float(d.DecayFactor) == pytest.approx(float(o.DecayFactor), rel=1e-9)
        # every element of the source is in the new image, also the private ones; not the
        # character set, which texts of plain ASCII do not need, the smallest and largest
        # pixel value, which describe the pixels of the source, the number of time slices of
        # a series that is not dynamic, and the numbers of R-R intervals and time slots of
        # one that is not gated (PS3.3 has them for these series only)
        ignored = [0x00080005, 0x00280106, 0x00280107] + ([] if d.SeriesType[0] == "DYNAMIC" else [0x00540101])
        assert d.SeriesType[0] != "GATED"
        ignored += [0x00540061, 0x00540071]
        missing = [str(e.tag) for e in o if e.tag not in d and e.tag not in ignored]
        assert missing == []
        if "SpecificCharacterSet" in d:
            assert d.SpecificCharacterSet == "ISO_IR 192"
    assert len(matched) == len(originals)


@needs_data
@pytest.mark.parametrize("name", ["pet-bladder-static", "pet-bladder-dynamic"])
def test_siemens_interfile_as_series(tmp_path, name):
    """The Interfile images of Siemens reconstructions written as DICOM series say what the
    DICOM series IF2Dicom made of the same reconstructions say about them: the corrections,
    the decay correction and its factor, the filter, the randoms correction, the largest
    ring difference and the scatter fraction of every frame."""
    source = DATA_DIR / "interfile" / (name + ".siemens") / (name + ".mhdr")
    with pmedio.open(source) as f, pmedio.create(tmp_path / "series", like=f, format=pmedio.Format.DICOM) as out:
        frames = f.frame_numbers()
        for n in frames:
            out.write_volume(f.read_volume(n), n)

    originals = sorted((pydicom.dcmread(p, stop_before_pixels=True) for p in (DATA_DIR / "dicom" / name).iterdir()),
                       key=lambda d: int(d.ImageIndex))
    images = read_series(tmp_path / "series")
    assert_series(images, len(frames))
    assert len(images) == len(originals)
    assert list(originals[0].CorrectedImage) == ["NORM", "DTIM", "ATTN", "SCAT", "DECY", "RAN"]
    assert originals[0].DecayCorrection == "START"

    # (the images of both series are in the order of the frames)
    for d, o in zip(images, originals):
        assert list(d.CorrectedImage) == list(o.CorrectedImage)
        assert d.DecayCorrection == o.DecayCorrection
        assert float(d.DecayFactor) == pytest.approx(float(o.DecayFactor), rel=1e-9)
        assert d.ConvolutionKernel == o.ConvolutionKernel == "GAUSSIAN 2 2"
        assert d.RandomsCorrectionMethod == o.RandomsCorrectionMethod == "DLYD"
        assert float(d.AxialAcceptance) == float(o.AxialAcceptance) == 79.0
        assert float(d.ScatterFractionFactor) == pytest.approx(float(o.ScatterFractionFactor), rel=1e-9)
        assert int(d.ActualFrameDuration) == int(o.ActualFrameDuration)
        assert d.Units == o.Units == "BQML"
        # a whole body acquisition, without septa
        assert list(d.SeriesType) == list(o.SeriesType)
        assert d.CollimatorType == o.CollimatorType == "NONE"
        # the radionuclide with its code of DICOM (PS3.16 CID 4020; the series of the
        # scanner has the code of an earlier coding scheme)
        (code,) = d.RadiopharmaceuticalInformationSequence[0].RadionuclideCodeSequence
        assert (code.CodeValue, code.CodingSchemeDesignator, code.CodeMeaning) == ("77004003", "SCT", "^18^Fluorine")
        assert "Fluorine" in o.RadiopharmaceuticalInformationSequence[0].RadionuclideCodeSequence[0].CodeMeaning
        # images of a time: the start of their acquisition
        assert (d.ContentDate, d.ContentTime) == (d.AcquisitionDate, d.AcquisitionTime)
    assert len({float(d.ScatterFractionFactor) for d in images}) == len(frames)
    assert images[0].SeriesType[0] == ("WHOLE BODY" if len(frames) == 1 else "DYNAMIC")


@needs_data
def test_times_in_the_zone_of_the_scanner(tmp_path):
    """The times of the Interfile image of a Siemens reconstruction are UTC. Written with
    the time zone of the scanner (the attribute TimezoneOffsetFromUTC), the series has the
    times of the DICOM series the scanner software made of the same reconstruction, which
    are its local time (to the second: the Interfile headers have no fractions), and the
    date and time of the study given with the section DICOM."""
    name = "pet-bladder-static"
    original = pydicom.dcmread(sorted((DATA_DIR / "dicom" / name).iterdir())[0], stop_before_pixels=True)
    assert "TimezoneOffsetFromUTC" not in original

    image = pmedio.load(DATA_DIR / "interfile" / (name + ".siemens") / (name + ".mhdr"))
    assert image.attributes["AcquisitionDateTime"].endswith("Z")

    # as the image is: UTC
    pmedio.save(tmp_path / "utc", image, format=pmedio.Format.DICOM)
    (d, *_) = read_series(tmp_path / "utc")
    assert d.TimezoneOffsetFromUTC == "+0000"
    assert (d.SeriesDate, d.SeriesTime) == ("20260603", "151316")

    # in the zone of the scanner (summer time in Germany)
    attributes = dict(image.attributes)
    attributes["TimezoneOffsetFromUTC"] = "+0200"
    attributes["DICOM"] = {"StudyDate": original.StudyDate, "StudyTime": original.StudyTime}
    image.attributes = attributes
    pmedio.save(tmp_path / "local", image, format=pmedio.Format.DICOM)
    images = read_series(tmp_path / "local")
    for d in images:
        assert d.TimezoneOffsetFromUTC == "+0200"
        for keyword in ("SeriesDate", "AcquisitionDate", "StudyDate", "StudyTime"):
            assert d.get(keyword) == original.get(keyword), keyword
        for keyword in ("SeriesTime", "AcquisitionTime", "ContentTime"):
            assert d.get(keyword) == original.get(keyword)[:6], keyword
        item, source = d.RadiopharmaceuticalInformationSequence[0], original.RadiopharmaceuticalInformationSequence[0]
        assert item.RadiopharmaceuticalStartTime == source.RadiopharmaceuticalStartTime[:6] == "152000"
        # dates with times are given in the same zone
        assert item.RadiopharmaceuticalStartDateTime == "20260603152000+0200"
        assert d.DecayCorrectionDateTime == "20260603171316+0200"
        assert (d.DecayCorrection, float(d.DecayFactor)) == (original.DecayCorrection, float(original.DecayFactor))

    # read again, the times are those of the image
    again = pmedio.load(tmp_path / "local")
    assert again.attributes["TimezoneOffsetFromUTC"] == "+0200"
    assert again.attributes["AcquisitionDateTime"] == "2026-06-03T17:13:16+02:00"
    assert again.attributes["RadiopharmaceuticalStartDateTime"] == "2026-06-03T15:20:00+02:00"


@needs_fixtures
@pytest.mark.parametrize("name", ["enhanced-pet", "legacy-pet"])
def test_multi_frame_image_as_series(tmp_path, name):
    """A PET series read from a multi-frame image is written as PET images, one per slice:
    the frames of the source as pydicom and numpy give them (series.json), each at its
    position and with its scaling and times."""
    with open(FIXTURE_DIR / "series.json", encoding="utf-8") as f:
        (series,) = json.load(f)["directories"][name]
    source = FIXTURE_DIR / "series" / name
    with pmedio.open(source) as f, pmedio.create(tmp_path / "series", like=f, format=pmedio.Format.DICOM) as out:
        for n in f.frame_numbers():
            out.write_volume(f.read_volume(n), n)

    (original,) = [pydicom.dcmread(p) for p in source.iterdir()]
    volumes = series["volumes"]
    slices, rows, columns = series["slices"], series["rows"], series["columns"]
    images = read_series(tmp_path / "series")
    assert_series(images, len(volumes))
    assert len(images) == len(volumes) * slices == int(original.NumberOfFrames)

    for k, volume in enumerate(volumes):
        affine = np.array(volume["affine"])
        values = np.array(volume["values"]).reshape(slices, rows, columns)
        stored = np.array(volume["stored"]).reshape(slices, rows, columns)
        for z in range(slices):
            # the image of the slice among those of the frame (their order is the one of the writer)
            (d,) = [image for image in images[k * slices:(k + 1) * slices]
                    if np.abs(np.array([float(v) for v in image.ImagePositionPatient]) - affine[:, 3] - z * affine[:, 2]).max() < 1e-3]
            # no multi-frame image, and nothing of its functional groups and dimensions
            for keyword in ("NumberOfFrames", "SharedFunctionalGroupsSequence", "PerFrameFunctionalGroupsSequence",
                            "DimensionIndexSequence", "DimensionOrganizationSequence", "FrameAcquisitionDateTime"):
                assert keyword not in d, keyword
            assert (d.Rows, d.Columns) == (rows, columns)
            # the pixels at the positions the affine of the reference gives
            column, row = np.meshgrid(np.arange(columns), np.arange(rows), indexing="xy")
            index = np.stack([column, row, np.full((rows, columns), z), np.ones((rows, columns))], axis=-1)
            assert pixel_positions(d) == pytest.approx(index @ affine.T, abs=1e-4)
            # 16 bit integers without intercept are written as they are, with their scale factor
            assert np.array_equal(d.pixel_array, stored[z])
            assert float(d.RescaleSlope) == pytest.approx(volume["scale_factors"][z], rel=1e-9)
            assert d.pixel_array * float(d.RescaleSlope) == pytest.approx(values[z], rel=1e-9)
            assert int(d.ActualFrameDuration) == round(series["frame_duration_s"][k] * 1000)
            assert d.Units == "BQML"
            assert d.SeriesInstanceUID != original.SeriesInstanceUID
            assert d.StudyInstanceUID == original.StudyInstanceUID
            assert d.PatientID == original.PatientID
    # the acquisition of the frames of the Enhanced PET image, which gives their date and time
    if name == "enhanced-pet":
        assert [str(images[k * slices].AcquisitionTime) for k in range(2)] == ["170456.25", "170506.25"]
    # the times of the frames: the Frame Reference Time is the time of the mean activity
    # of a frame, or its middle if the source says so
    for k in range(len(volumes)):
        start, duration = series["frame_start_s"][k], series["frame_duration_s"][k]
        reference = float(images[k * slices].FrameReferenceTime) / 1000.0
        assert start < reference <= start + duration / 2 + 1e-6


@needs_fixtures
def test_compressed_series_as_series(tmp_path):
    """A PET series with compressed pixel data (RLE Lossless) is written without compression:
    pydicom reads the values of the source from the images in explicit VR little endian."""
    source = FIXTURE_DIR / "series" / "rle"
    originals = {float(d.ImagePositionPatient[2]): d for d in (pydicom.dcmread(p) for p in source.iterdir())}
    assert all(d.file_meta.TransferSyntaxUID == pydicom.uid.RLELossless for d in originals.values())
    with pmedio.open(source) as f, pmedio.create(tmp_path / "series", like=f, format=pmedio.Format.DICOM) as out:
        out.write_volume(f.read_volume(1), 1)

    images = read_series(tmp_path / "series")
    assert_series(images, 1)
    assert len(images) == len(originals) == 3
    for d in images:
        original = originals[float(d.ImagePositionPatient[2])]
        assert d.file_meta.TransferSyntaxUID == pydicom.uid.ExplicitVRLittleEndian
        assert not d["PixelData"].is_undefined_length
        assert len(d.PixelData) == d.Rows * d.Columns * 2
        assert np.array_equal(d.pixel_array, original.pixel_array)
        assert float(d.RescaleSlope) == pytest.approx(float(original.RescaleSlope), rel=1e-9)
        assert d.Units == "BQML"
        assert d.SeriesInstanceUID != original.SeriesInstanceUID


@needs_fixtures
def test_gated_series_as_series(tmp_path):
    """A gated PET series is written as a gated series: pydicom reads the images of the time
    slots of the source, with their Trigger Time, from the new series."""
    source = FIXTURE_DIR / "series" / "pet-gated"
    originals = {(float(d.TriggerTime), float(d.ImagePositionPatient[2])): d
                 for d in (pydicom.dcmread(p) for p in source.iterdir())}
    assert len(originals) == 9
    with pmedio.open(source) as f, pmedio.create(tmp_path / "series", like=f, format=pmedio.Format.DICOM) as out:
        assert f.frame_numbers() == [1, 2, 3]
        for n in f.frame_numbers():
            out.write_volume(f.read_volume(n), n)

    images = read_series(tmp_path / "series")
    assert_series(images, 3, gated=True)
    assert len(images) == 9
    for n, d in enumerate(images):
        # (the images of a time slot follow each other)
        assert float(d.TriggerTime) == 250.5 * (n // 3)
        original = originals[(float(d.TriggerTime), float(d.ImagePositionPatient[2]))]
        assert (int(d.NumberOfTimeSlots), int(d.NumberOfRRIntervals)) == (3, 1)
        assert float(d.FrameTime) == float(original.FrameTime)
        for keyword in ("BeatRejectionFlag", "LowRRValue", "HighRRValue", "IntervalsAcquired", "IntervalsRejected",
                        "FrameReferenceTime", "ActualFrameDuration", "Units"):
            assert d[keyword].value == original[keyword].value, keyword
        assert [float(x) for x in d.ImagePositionPatient] == [float(x) for x in original.ImagePositionPatient]
        assert np.array_equal(d.pixel_array, original.pixel_array)
        assert float(d.RescaleSlope) == pytest.approx(float(original.RescaleSlope), rel=1e-9)

    # read again: the time slots, all of them acquired during the same time
    with pmedio.open(tmp_path / "series") as f:
        assert f.frame_numbers() == [1, 2, 3]
        assert f.attributes()["SeriesType"] == ["GATED", "IMAGE"]
        assert [(f.read_volume(n).frame_start, f.read_volume(n).frame_duration) for n in (1, 2, 3)] == [(0.0, 300.0)] * 3


@pytest.mark.parametrize("through", [None, "image.nii", "image.v"])
@pytest.mark.parametrize("step", [2.0, -1.64557])
def test_decimal_values_of_the_geometry(tmp_path, through, step):
    """NIfTI and ECAT7 files store the sizes and positions of the voxels as 32 bit floating
    point values. A series written from such a file has them with the seven significant
    digits of these values, which are the decimal values of the series the file was made
    of (Pixel Spacing 3.3, not 3.30000019073486), and not with the digits of the 64 bit
    values they are read into. A series written from a series keeps its values as they are."""
    affine = np.array([[3.3, 0.0, 0.0, -362.142], [0.0, 3.3, 0.0, -462.255], [0.0, 0.0, step, -647.502]])
    data = np.arange(4 * 3 * 5, dtype=np.float32).reshape((4, 3, 5), order="F")
    pmedio.save(tmp_path / "source", pmedio.Image(data, affine=affine), format=pmedio.Format.DICOM)

    def by_position(directory):
        return sorted(read_series(directory), key=lambda d: float(d.ImagePositionPatient[2]))

    originals = by_position(tmp_path / "source")
    assert [str(v) for v in originals[0].PixelSpacing] == ["3.3", "3.3"]
    assert [str(v) for v in originals[0].ImagePositionPatient][:2] == ["-362.142", "-462.255"]
    assert "-647.502" in {str(d.ImagePositionPatient[2]) for d in originals}

    image = pmedio.load(tmp_path / "source")
    if through is not None:
        pmedio.save(tmp_path / through, image)
        image = pmedio.load(tmp_path / through)
        # (the 32 bit values next to the decimal ones)
        assert float(np.asarray(image.affine)[1, 3]) != -462.255
    pmedio.save(tmp_path / "series", image, format=pmedio.Format.DICOM)

    images = by_position(tmp_path / "series")
    assert len(images) == len(originals)
    for d, o in zip(images, originals):
        assert [str(v) for v in d.PixelSpacing] == [str(v) for v in o.PixelSpacing]
        assert [str(v) for v in d.ImageOrientationPatient] == [str(v) for v in o.ImageOrientationPatient]
        assert str(d.SliceThickness) == str(o.SliceThickness)
        assert [str(v) for v in d.ImagePositionPatient][:2] == [str(v) for v in o.ImagePositionPatient][:2]
        if through is None or step == 2.0:
            assert str(d.ImagePositionPatient[2]) == str(o.ImagePositionPatient[2])
            assert str(d.SliceLocation) == str(o.SliceLocation)
        else:
            # positions with more digits than a 32 bit value has: its seven digits
            assert len(str(o.ImagePositionPatient[2]).lstrip("-").replace(".", "")) in (6, 8)
            assert len(str(d.ImagePositionPatient[2]).lstrip("-").replace(".", "")) <= 7
            assert float(d.ImagePositionPatient[2]) == pytest.approx(float(o.ImagePositionPatient[2]), abs=6e-5)
            assert float(d.SliceLocation) == pytest.approx(float(o.SliceLocation), abs=6e-5)
        assert np.array_equal(d.pixel_array * float(d.RescaleSlope), o.pixel_array * float(o.RescaleSlope))


@needs_fixtures
@pytest.mark.parametrize("through", [None, "nifti"])
def test_bed_motion_series_as_series(tmp_path, through):
    """A whole body series acquired with continuous bed motion, whose slices have times and
    factors of their own, written as a new series, also from the NIfTI file made of it:
    every image has the values of the image of the source at its position."""
    source = FIXTURE_DIR / "series" / "pet-bed-motion"
    originals = [pydicom.dcmread(p) for p in sorted(source.iterdir())]
    assert len({d.AcquisitionTime for d in originals}) == 6 and len({d.DecayFactor for d in originals}) == 8

    written = source
    if through == "nifti":
        written = tmp_path / "image.nii"
        pmedio.save(written, pmedio.load(source))
    with pmedio.open(written) as f, pmedio.create(tmp_path / "series", like=f, format=pmedio.Format.DICOM) as out:
        out.write_volume(f.read_volume(1), 1)

    images = read_series(tmp_path / "series")
    assert_series(images, 1)
    assert len(images) == len(originals)
    for d in images:
        (o,) = [o for o in originals if float(o.ImagePositionPatient[2]) == pytest.approx(float(d.ImagePositionPatient[2]), abs=1e-3)]
        for keyword in ("SeriesDate", "SeriesTime", "AcquisitionDate", "AcquisitionTime", "ScatterFractionFactor", "Units",
                        "DecayCorrection"):
            assert d.get(keyword) == o.get(keyword), keyword
        assert list(d.SeriesType) == ["WHOLE BODY", "IMAGE"]
        assert int(d.ActualFrameDuration) == int(o.ActualFrameDuration)
        assert float(d.FrameReferenceTime) == pytest.approx(float(o.FrameReferenceTime), rel=1e-12)
        assert float(d.DecayFactor) == pytest.approx(float(o.DecayFactor), rel=1e-12)
        if through is None:
            assert np.array_equal(d.pixel_array, o.pixel_array)
            assert float(d.RescaleSlope) == float(o.RescaleSlope)
        else:
            assert d.pixel_array * float(d.RescaleSlope) == pytest.approx(o.pixel_array * float(o.RescaleSlope),
                                                                           abs=ROUNDING * float(o.RescaleSlope) * 30000)

    # read again, the volume lasts from the first start to the last end of its slices
    with pmedio.open(tmp_path / "series") as f:
        v = f.read_volume(1)
        assert (v.frame_start, v.frame_duration) == (0.0, 435.0)
        assert len(v.attributes["Slices"]) == len(originals)
        assert "DecayFactor" not in v.attributes


@needs_fixtures
def test_scaled_counts_as_series(tmp_path):
    """PET images of Philips in counts are written with the values they are read with: in
    Bq/ml, the Rescale Slope of the source times its private factor (pydicom)."""
    source = FIXTURE_DIR / "series" / "pet-philips"
    originals = {float(d.ImagePositionPatient[2]): d for d in (pydicom.dcmread(p) for p in source.iterdir())}
    with pmedio.open(source) as f, pmedio.create(tmp_path / "series", like=f, format=pmedio.Format.DICOM) as out:
        out.write_volume(f.read_volume(1), 1)

    images = read_series(tmp_path / "series")
    assert_series(images, 1)
    assert len(images) == 3
    for d in images:
        original = originals[float(d.ImagePositionPatient[2])]
        assert original.Units == "CNTS" and d.Units == "BQML"
        factor = float(original[0x70531009].value)
        assert factor == 1234.5
        assert np.array_equal(d.pixel_array, original.pixel_array)
        assert float(d.RescaleSlope) == pytest.approx(float(original.RescaleSlope) * factor, rel=1e-9)


@needs_fixtures
@pytest.mark.parametrize("name, modality", [("single-slice", "OT"), ("float-timed", "OT"), ("nm-tomo", "NM"),
                                            ("rt-dose", "RTDOSE"), ("rle-frames", "RTDOSE")])
def test_series_of_other_modalities(tmp_path, name, modality):
    """The series of modalities other than PT, CT and MR are not written."""
    with pmedio.open(FIXTURE_DIR / "series" / name) as source:
        with pytest.raises(ValueError, match="images of the modality %s cannot be written yet" % modality):
            pmedio.create(tmp_path / "series", like=source, format=pmedio.Format.DICOM)
    image = pmedio.load(FIXTURE_DIR / "series" / name)
    with pytest.raises(ValueError, match="only PET, CT and MR images"):
        pmedio.save(tmp_path / "series", image, format=pmedio.Format.DICOM)
    assert list(tmp_path.iterdir()) == []


#=============================================================================================
# multi-frame images: all images of a series as the frames of one file

LEGACY_CONVERTED_ENHANCED_PET = "1.2.840.10008.5.1.4.1.1.128.1"


class FrameImage:
    """A frame of a multi-frame image as the image of a series of single images: the
    elements of the image and of the functional groups all frames share, then those of the
    frame, with the functional groups of the position, the scaling and the unassigned
    converted attributes taken apart (PS3.4, conversion of enhanced multi-frame images to
    classic single frame images)."""

    def __init__(self, d, index, pixels):
        self.pixel_array = pixels
        self.Rows, self.Columns = d.Rows, d.Columns
        self.elements = {}
        groups = [d.SharedFunctionalGroupsSequence[0], d.PerFrameFunctionalGroupsSequence[index]]
        for group in groups:
            for sequence in group:
                for element in sequence.value[0]:
                    self.elements[element.keyword or str(element.tag)] = element.value

    def __getattr__(self, name):
        try:
            return self.elements[name]
        except KeyError:
            raise AttributeError(name) from None

    def __contains__(self, name):
        return name in self.elements


def write_siemens_image(directory, name, units, keys=""):
    """A small Interfile image as the Siemens e7_tools write it (main header, subheader of
    the frame and 2 x 3 x 4 values), with these "quantification units" and further keys of
    the subheader. Returns the name of its main header."""
    base = name + "_000_000.v"
    main = ("!INTERFILE:=\r\n!originating system:=1104\r\n%SMS-MI header name space:=image main header\r\n"
            "%SMS-MI version number:=3.4\r\n\r\n!GENERAL DATA:=\r\ndata description:=image\r\n"
            "%study date (yyyy:mm:dd):=2026:03:10\r\n%study time (hh:mm:ss GMT+00:00):=17:13:23\r\n\r\n"
            "%DATA MATRIX DESCRIPTION:=\r\nnumber of time frames:=1\r\n\r\n%DATA SET DESCRIPTION:=\r\n"
            "!total number of data sets:=1\r\n%data set[1]:={0," + base + ".hdr," + base + "}\r\n")
    frame = ("!INTERFILE:=\r\n!originating system:=1104\r\n%SMS-MI header name space:=image subheader\r\n"
             "%SMS-MI version number:=3.4\r\n\r\n!GENERAL DATA:=\r\n\r\n!GENERAL IMAGE DATA:=\r\n"
             "image data byte order:=LITTLEENDIAN\r\n%study date (yyyy:mm:dd):=2026:03:10\r\n"
             "%study time (hh:mm:ss GMT+00:00):=17:13:23\r\nisotope name:=F-18\r\n"
             "isotope gamma halflife (sec):=6586.2\r\n!PET data type:=image\r\nnumber format:=float\r\n"
             "!number of bytes per pixel:=4\r\nnumber of dimensions:=3\r\nmatrix size[1]:=2\r\nmatrix size[2]:=3\r\n"
             "matrix size[3]:=4\r\nscale factor (mm/pixel) [1]:=4.07283\r\nscale factor (mm/pixel) [2]:=4.07283\r\n"
             "scale factor (mm/pixel) [3]:=2.027\r\nstart horizontal bed position (mm):=-844.986\r\n"
             "end horizontal bed position (mm):=-851.067\r\nstart vertical bed position (mm):=178\r\n\r\n"
             "!IMAGE DATA DESCRIPTION:=\r\n!image relative start time (sec):=0.0\r\n!image duration (sec):=900\r\n"
             "quantification units:=" + units + "\r\n!name of data file:=" + base + "\r\n"
             "applied corrections:={normalization,deadtime,decay correction}\r\n" + keys +
             "%image orientation:={1,0,0,0,1,0}\r\n%patient orientation:=HFS\r\n")
    directory = pathlib.Path(directory)
    (directory / (name + ".mhdr")).write_bytes(main.encode("ascii"))
    (directory / (base + ".hdr")).write_bytes(frame.encode("ascii"))
    (directory / base).write_bytes(np.arange(1, 25, dtype="<f4").tobytes())
    return directory / (name + ".mhdr")


@pytest.mark.parametrize("text, units", [
    # an image without attenuation correction: values proportional to counts per second
    ("PROPCPS", "PROPCPS"), ("propcps", "PROPCPS"), ("CNTS", "CNTS"), ("Bq/ml", "BQML"),
    # no term of DICOM and none of the units libmedio knows: no units
    ("arbitrary units", None), ("", None),
])
def test_units_of_siemens_interfile(tmp_path, text, units):
    """The units of an Interfile image of the Siemens e7_tools that are a term of DICOM for
    the units of PET images (Units (0054,1001), PS3.3 C.8.9.1.1.3; PROPCPS for an image
    without attenuation correction) are the attribute Units and the Units of the series and
    of the multi-frame image written of it, also through a NIfTI file. pydicom reads them.
    An image without units is written with NONE, as every PET image has the element."""
    source = write_siemens_image(tmp_path, "image", text)
    with pmedio.open(source) as f:
        assert f.attributes().get("Units") == units
    image = pmedio.load(source)
    assert image.attributes.get("Units") == units
    assert image.attributes["CorrectedImage"] == ["NORM", "DTIM", "DECY"]

    pmedio.save(tmp_path / "direct", image, format=pmedio.Format.DICOM)
    pmedio.save(tmp_path / "image.nii", image)
    through = pmedio.load(tmp_path / "image.nii")
    assert through.attributes.get("Units") == units
    pmedio.save(tmp_path / "through-nifti", through, format=pmedio.Format.DICOM)
    for directory in ("direct", "through-nifti"):
        images = read_series(tmp_path / directory)
        assert len(images) == 4
        for d in images:
            assert d.Units == (units or "NONE")
            assert list(d.CorrectedImage) == ["NORM", "DTIM", "DECY"]

    pmedio.save(tmp_path / "image.dcm", image)
    d, frames = read_multi_frame(tmp_path / "image.dcm")
    assert len(frames) == 4
    assert d.SharedFunctionalGroupsSequence[0].UnassignedSharedConvertedAttributesSequence[0].Units == (units or "NONE")

    # Interfile: read with the units again
    pmedio.save(tmp_path / "written.hv", image)
    assert pmedio.load(tmp_path / "written.hv").attributes.get("Units") == units


def read_multi_frame(path, sop_class=None, modality="PT"):
    """A multi-frame image read with pydicom: its data set and its frames as images."""
    sop_class = sop_class or LEGACY_CONVERTED_ENHANCED_PET
    d = pydicom.dcmread(path)
    assert d.file_meta.MediaStorageSOPClassUID == sop_class
    assert d.file_meta.TransferSyntaxUID == EXPLICIT_VR_LITTLE_ENDIAN
    assert d.file_meta.MediaStorageSOPInstanceUID == d.SOPInstanceUID
    assert d.SOPClassUID == sop_class and d.Modality == modality
    frames = int(d.NumberOfFrames)
    assert len(d.PerFrameFunctionalGroupsSequence) == frames and len(d.SharedFunctionalGroupsSequence) == 1
    pixels = d.pixel_array.reshape((frames, d.Rows, d.Columns))
    return d, [FrameImage(d, n, pixels[n]) for n in range(frames)]


def test_multi_frame_image(tmp_path):
    """An image saved as a file with the extension .dcm is one multi-frame image: a Legacy
    Converted Enhanced PET Image whose frames have the value of every voxel at its position,
    the frames of the image as its temporal positions."""
    path = tmp_path / "image.dcm"
    data = (np.arange(np.prod(SHAPE) * 2, dtype=np.float32).reshape(SHAPE + (2,), order="F") - 11.0) * 0.125
    image = pmedio.Image(data, affine=OBLIQUE, frame_start=[0.0, 30.0], frame_duration=[30.0, 90.0])
    image.attributes = {"PatientID": "ID 17", "Units": "BQML", "AcquisitionDateTime": "2026-11-13T16:50:04+01:00",
                        "RadionuclideHalfLife": 6586.2, "CorrectedImage": ["DECY"],
                        "RadionuclideCodeSequence": {"CodeMeaning": "^18^Fluorine"}}
    pmedio.save(path, image)
    assert sorted(p.name for p in tmp_path.iterdir()) == ["image.dcm"]

    d, frames = read_multi_frame(path)
    assert len(frames) == 2 * SHAPE[2]
    assert_values(frames, data, OBLIQUE, 2)
    assert list(d.ImageType) == ["DERIVED", "PRIMARY", "VOLUME", "NONE"]
    assert (d.PatientID, d.SeriesDate, d.SeriesTime, d.TimezoneOffsetFromUTC) == ("ID 17", "20261113", "165004", "+0100")
    for uid in (d.SOPInstanceUID, d.SeriesInstanceUID):
        assert uid.startswith("2.25.")

    # the dimensions of the frames: the volume and the slice in it
    pointers = [(int(item.DimensionIndexPointer), int(item.FunctionalGroupPointer)) for item in d.DimensionIndexSequence]
    assert pointers == [(0x00209128, 0x00209111), (0x00209057, 0x00209111)]
    for n, frame in enumerate(frames):
        volume, k = divmod(n, SHAPE[2])
        assert list(frame.DimensionIndexValues) == [volume + 1, k + 1]
        assert (frame.TemporalPositionIndex, frame.InStackPositionNumber) == (volume + 1, k + 1)
        # the start of the acquisition of the frame, its duration (ms), and the elements of
        # the PET images: of all of them, or of the frame
        assert frame.FrameAcquisitionDateTime == ("20261113165004" if volume == 0 else "20261113165034")
        assert frame.FrameAcquisitionDuration == (30000.0 if volume == 0 else 90000.0)
        assert int(frame.ActualFrameDuration) == (30000 if volume == 0 else 90000)
        assert (frame.Units, frame.DecayCorrection, list(frame.SeriesType)) == ("BQML", "START", ["DYNAMIC", "IMAGE"])
        assert int(frame.ImageIndex) == n + 1 and int(frame.NumberOfSlices) == SHAPE[2]
        (code,) = frame.RadiopharmaceuticalInformationSequence[0].RadionuclideCodeSequence
        assert (code.CodeValue, code.CodingSchemeDesignator) == ("77004003", "SCT")
    # (what all frames share is given once)
    assert "Units" in d.SharedFunctionalGroupsSequence[0].UnassignedSharedConvertedAttributesSequence[0]
    assert "PixelSpacing" in d.SharedFunctionalGroupsSequence[0].PixelMeasuresSequence[0]

    # read again
    again = pmedio.load(path)
    assert again.data == pytest.approx(data, abs=float(ROUNDING * np.abs(data).max()))
    assert np.asarray(again.affine) == pytest.approx(OBLIQUE, abs=1e-9)
    assert again.frame_start == pytest.approx([0.0, 30.0]) and again.frame_duration == pytest.approx([30.0, 90.0])
    assert again.attributes["Units"] == "BQML" and again.attributes["PatientID"] == "ID 17"

    # an existing image is replaced only when asked to, a file that is none not at all
    with pytest.raises(FileExistsError):
        pmedio.save(path, image)
    pmedio.save(path, image, overwrite=True)
    assert pydicom.dcmread(path, stop_before_pixels=True).SOPInstanceUID != d.SOPInstanceUID
    other = tmp_path / "text.dcm"
    other.write_text("no DICOM file")
    with pytest.raises((OSError, ValueError), match="is no multi-frame DICOM image"):
        pmedio.save(other, image, overwrite=True)
    assert other.read_text() == "no DICOM file"
    assert sorted(p.name for p in tmp_path.iterdir()) == ["image.dcm", "text.dcm"]


@needs_data
@pytest.mark.parametrize("name", ["pet-static", "pet-dynamic", "pet-bladder-dynamic"])
def test_series_as_multi_frame_image(tmp_path, name):
    """The DICOM series of the test data written as multi-frame images: every frame is an
    image pydicom reads from the source, with its pixels, its position, its scale factor
    and its elements, and the image is read as the series is."""
    source = DATA_DIR / "dicom" / name
    path = tmp_path / "image.dcm"
    with pmedio.open(source) as f, pmedio.create(path, like=f) as out:
        numbers = f.frame_numbers()
        for n in numbers:
            out.write_volume(f.read_volume(n), n)

    originals = [pydicom.dcmread(p) for p in source.iterdir()]
    d, frames = read_multi_frame(path)
    assert len(frames) == len(originals)
    assert d.StudyInstanceUID == originals[0].StudyInstanceUID and d.FrameOfReferenceUID == originals[0].FrameOfReferenceUID
    assert d.SeriesInstanceUID != originals[0].SeriesInstanceUID
    slices = len(frames) // len(numbers)
    matched = set()
    for n, frame in enumerate(frames):
        same = [o for o in originals if float(o.FrameReferenceTime) == pytest.approx(float(frame.FrameReferenceTime), abs=1e-3)
                and np.abs(np.array(o.ImagePositionPatient, dtype=float) - np.array(frame.ImagePositionPatient, dtype=float)).max() < 0.01]
        assert len(same) == 1
        (o,) = same
        matched.add(o.SOPInstanceUID)
        assert np.array_equal(frame.pixel_array, o.pixel_array)
        assert float(frame.RescaleSlope) == pytest.approx(float(o.RescaleSlope), rel=1e-9)
        assert [float(v) for v in frame.PixelSpacing] == pytest.approx([float(v) for v in o.PixelSpacing], rel=1e-6)
        for keyword in ("Units", "DecayCorrection", "ActualFrameDuration", "DecayFactor", "ConvolutionKernel",
                        "AcquisitionDate"):
            assert getattr(frame, keyword) == o.get(keyword), keyword
        # (a value of the source with more digits than a decimal string has is written with 16)
        assert float(frame.ScatterFractionFactor) == pytest.approx(float(o.ScatterFractionFactor), rel=1e-12)
        assert list(frame.DimensionIndexValues) == [n // slices + 1, n % slices + 1]
    assert len(matched) == len(originals)

    # the series and the multi-frame image are the same image for libmedio
    a, b = pmedio.load(source), pmedio.load(path)
    assert np.array_equal(a.data, b.data)
    assert np.array_equal(np.asarray(a.affine), np.asarray(b.affine))
    assert (a.frame_start, a.frame_duration) == (b.frame_start, b.frame_duration)
    for key in a.attributes:
        if key not in ("SeriesInstanceUID", "DICOM", "Frames"):
            assert b.attributes[key] == a.attributes[key], key


@needs_data
@pytest.mark.parametrize("name", ["pet-static", "pet-dynamic"])
def test_multi_frame_image_of_another_program(tmp_path, name):
    """A Legacy Converted Enhanced PET Image highdicom makes of a series of the test data is
    read as the series is: the same values, positions, times and attributes."""
    highdicom = pytest.importorskip("highdicom")
    from highdicom.legacy import LegacyConvertedEnhancedPETImage

    source = DATA_DIR / "dicom" / name
    datasets = [pydicom.dcmread(p) for p in sorted(source.iterdir())]
    for ds in datasets:
        ds.AcquisitionNumber = 1          # (the number of the series does not fit the 16 bits of a frame)
    path = tmp_path / "legacy.dcm"
    # (highdicom keeps data bases of the frames, which it leaves to the garbage collector)
    with warnings.catch_warnings():
        warnings.simplefilter("ignore", ResourceWarning)
        converted = LegacyConvertedEnhancedPETImage(legacy_datasets=datasets, series_instance_uid=highdicom.UID(),
                                                    series_number=900, sop_instance_uid=highdicom.UID(), instance_number=1)
        converted.save_as(path)
        del converted
        gc.collect()

    a, b = pmedio.load(source), pmedio.load(path)
    assert np.array_equal(a.data, b.data)
    assert np.array_equal(np.asarray(a.affine), np.asarray(b.affine))
    assert (a.frame_start, a.frame_duration) == (b.frame_start, b.frame_duration)
    for key in a.attributes:
        if key not in ("SeriesInstanceUID", "SeriesDescription", "SeriesNumber", "DICOM", "Frames"):
            assert b.attributes[key] == a.attributes[key], key
    for frame_a, frame_b in zip(a.attributes["Frames"], b.attributes["Frames"]):
        for key in ("ActualFrameDuration", "FrameReferenceTime", "DecayFactor", "ScatterFractionFactor"):
            assert frame_b[key] == frame_a[key], key

    # ... and the image libmedio writes of the series is one highdicom reads
    written = tmp_path / "image.dcm"
    with pmedio.open(source) as f, pmedio.create(written, like=f) as out:
        for n in f.frame_numbers():
            out.write_volume(f.read_volume(n), n)
    if hasattr(highdicom.legacy, "lceread"):
        with warnings.catch_warnings():
            warnings.simplefilter("ignore", ResourceWarning)
            image = highdicom.legacy.lceread(written)
            assert int(image.NumberOfFrames) == len(datasets)
            del image
            gc.collect()


RLE_LOSSLESS = "1.2.840.10008.1.2.5"


def rle_fragments(d):
    """The fragments of the encapsulated pixel data of an image, which starts with a Basic
    Offset Table with the offset of every fragment (PS3.5 annex A.4): one per frame."""
    assert d.file_meta.TransferSyntaxUID == RLE_LOSSLESS
    element = d["PixelData"]
    assert element.VR == "OB" and element.is_undefined_length
    frames = int(d.get("NumberOfFrames", 1))
    fragments = list(pydicom.encaps.generate_fragments(element.value[8 + 4 * frames:]))
    assert len(fragments) == frames
    offsets = pydicom.encaps.parse_basic_offsets(element.value)
    assert offsets == [int(v) for v in np.cumsum([0] + [8 + len(f) for f in fragments[:-1]])]
    return fragments


def rle_planes(fragment, rows, columns):
    """The byte planes of an RLE frame (PS3.5 annex G): a header of 16 unsigned 32 bit values,
    the number of segments and their offsets, and a segment per byte of the values, the most
    significant one first. A segment has an even length and is a sequence of runs: a count n
    followed by n + 1 literal bytes (0 to 127) or by one byte to repeat 1 - n times (-1 to
    -127). Every row is encoded on its own: no run crosses the end of a row."""
    header = np.frombuffer(fragment[:64], dtype="<u4")
    count = int(header[0])
    offsets = [int(v) for v in header[1:1 + count]] + [len(fragment)]
    assert offsets[0] == 64 and not header[1 + count:].any() and len(fragment) % 2 == 0
    planes = []
    for start, end in zip(offsets[:-1], offsets[1:]):
        assert (end - start) % 2 == 0
        segment, plane, at = fragment[start:end], bytearray(), 0
        while len(plane) < rows * columns:
            n = segment[at] - 256 if segment[at] > 127 else segment[at]
            assert n != -128
            length = n + 1 if n >= 0 else 1 - n
            assert len(plane) // columns == (len(plane) + length - 1) // columns
            plane += segment[at + 1:at + 1 + length] if n >= 0 else segment[at + 1:at + 2] * length
            at += 1 + (length if n >= 0 else 1)
        # (a segment of an odd number of bytes is followed by one byte of padding)
        assert len(plane) == rows * columns and len(segment) - at == at % 2
        planes.append(np.frombuffer(bytes(plane), dtype=np.uint8).reshape((rows, columns)))
    return planes


def assert_rle(d, pixels):
    """The pixel data of an image is the RLE Lossless compression of the frames `pixels`
    (frames, rows, columns): as pydicom decodes it, and by the rules of the standard."""
    fragments = rle_fragments(d)
    pixels = np.asarray(pixels).reshape((len(fragments), d.Rows, d.Columns))
    assert np.array_equal(d.pixel_array.reshape(pixels.shape), pixels)
    assert d.pixel_array.dtype == pixels.dtype
    for fragment, frame in zip(fragments, pixels):
        high, low = rle_planes(fragment, d.Rows, d.Columns)
        assert np.array_equal(high, (frame.astype(np.int64) >> 8) & 255)
        assert np.array_equal(low, frame.astype(np.int64) & 255)


def same_elements(a, b, but=()):
    """The elements of two data sets but the pixel data and the unique identifiers, which
    every written image has of its own, as JSON."""
    def model(d):
        skip = {"PixelData", "ContentDate", "ContentTime", "InstanceCreationDate", "InstanceCreationTime"} | set(but)
        return {e.keyword or str(e.tag): (e.value if e.VR != "SQ" else [model(item) for item in e.value])
                for e in d if e.VR != "UI" and e.keyword not in skip}
    return model(a) == model(b)


def test_compressed_images(tmp_path):
    """compression="rle" writes the pixel data of the images of a series and of the frames of
    a multi-frame image with RLE Lossless: everything else is the image without compression,
    and the values are read again without a difference."""
    rng = np.random.default_rng(5)
    shape = (200, 7, 3, 2)
    data = rng.integers(-32768, 32768, size=shape).astype(np.int16)
    # (rows of one value, runs of more than 128 values, pairs, and values that only differ in one byte)
    data[:, 0] = 0
    data[20:170, 1] = -3
    data[:, 2] = np.repeat(rng.integers(-300, 300, size=(100, 3, 2)), 2, axis=0)
    data[:, 3] = 256 * 7 + rng.integers(0, 256, size=(200, 3, 2))
    data[:, 4] = 256 * rng.integers(-128, 128, size=(200, 3, 2)) + 9
    image = pmedio.Image(data, affine=ALIGNED, frame_start=[0.0, 60.0], frame_duration=[60.0, 60.0])
    image.attributes = {"Units": "CNTS", "PatientID": "ID 21", "AcquisitionDateTime": "2026-11-13T16:50:04+01:00"}

    pmedio.save(tmp_path / "plain", image, format="dicom")
    pmedio.save(tmp_path / "none", image, format="dicom", compression="none")
    image.save(tmp_path / "rle", format="dicom", compression="RLE")
    plain, none, rle = (read_images(tmp_path / name) for name in ("plain", "none", "rle"))
    assert len(plain) == len(none) == len(rle) == 6
    for a, b, c in zip(plain, none, rle):
        assert a.file_meta.TransferSyntaxUID == b.file_meta.TransferSyntaxUID == EXPLICIT_VR_LITTLE_ENDIAN
        assert c.file_meta.MediaStorageSOPClassUID == PET_IMAGE_STORAGE == c.SOPClassUID
        assert c.file_meta.MediaStorageSOPInstanceUID == c.SOPInstanceUID
        assert_rle(c, a.pixel_array)
        assert np.array_equal(a.pixel_array, b.pixel_array)
        assert same_elements(a, c) and same_elements(a, b)
        assert "LossyImageCompression" not in c or c.LossyImageCompression == "00"
    assert_values(rle, data, ALIGNED, 2, exact=True)
    size = lambda name: sum(p.stat().st_size for p in (tmp_path / name).iterdir())
    assert size("rle") < size("plain")

    pmedio.save(tmp_path / "plain.dcm", image)
    with pmedio.create(tmp_path / "rle.dcm", frames=2, attributes=image.attributes, compression="rle") as out:
        for n in range(2):
            out.write_volume(pmedio.Volume(data[..., n], affine=ALIGNED, frame_start=60.0 * n, frame_duration=60.0), n + 1)
    a, b = pydicom.dcmread(tmp_path / "plain.dcm"), pydicom.dcmread(tmp_path / "rle.dcm")
    assert a.file_meta.TransferSyntaxUID == EXPLICIT_VR_LITTLE_ENDIAN
    assert b.file_meta.MediaStorageSOPClassUID == LEGACY_CONVERTED_ENHANCED_PET
    assert int(b.NumberOfFrames) == 6
    assert_rle(b, a.pixel_array)
    assert same_elements(a, b)
    assert (tmp_path / "rle.dcm").stat().st_size < (tmp_path / "plain.dcm").stat().st_size
    assert sorted(p.name for p in tmp_path.iterdir()) == ["none", "plain", "plain.dcm", "rle", "rle.dcm"]

    # read as the image without compression is
    plain = pmedio.load(tmp_path / "plain")
    assert np.abs(plain.data).max() == np.abs(data.astype(np.float64)).max()
    for name in ("rle", "rle.dcm"):
        again = pmedio.load(tmp_path / name)
        assert np.array_equal(again.data, plain.data) and again.data.dtype == plain.data.dtype
        assert np.array_equal(np.asarray(again.affine), np.asarray(plain.affine))
        assert again.frame_start == pytest.approx([0.0, 60.0])


@needs_fixtures
@pytest.mark.parametrize("name", ["pet-oblique", "pet-bed-motion", "enhanced-pet", "ct-tilted", "mr-temporal", "mr-cine", "rle"])
@pytest.mark.parametrize("multi_frame", [False, True])
def test_compressed_series(tmp_path, name, multi_frame):
    """The series of the fixtures written with RLE Lossless, as series and as multi-frame
    images: the pixels and elements of the files written without compression, signed and
    unsigned values alike."""
    source = FIXTURE_DIR / "series" / name
    suffix = ".dcm" if multi_frame else ""
    for target, compression in (("plain" + suffix, None), ("rle" + suffix, "rle")):
        with pmedio.open(source) as f, pmedio.create(tmp_path / target, like=f, format="dicom", compression=compression) as out:
            for n in f.frame_numbers():
                out.write_volume(f.read_volume(n), n)
    if multi_frame:
        plain, rle = [pydicom.dcmread(tmp_path / "plain.dcm")], [pydicom.dcmread(tmp_path / "rle.dcm")]
    else:
        plain, rle = read_images(tmp_path / "plain"), read_images(tmp_path / "rle")
    assert len(plain) == len(rle) > 0
    for a, b in zip(plain, rle):
        assert a.file_meta.TransferSyntaxUID == EXPLICIT_VR_LITTLE_ENDIAN
        assert b.file_meta.MediaStorageSOPClassUID == a.file_meta.MediaStorageSOPClassUID
        assert_rle(b, a.pixel_array)
        assert same_elements(a, b)
    a, b = pmedio.load(tmp_path / ("plain" + suffix)), pmedio.load(tmp_path / ("rle" + suffix))
    assert np.array_equal(a.data, b.data) and a.data.dtype == b.data.dtype
    assert np.array_equal(np.asarray(a.affine), np.asarray(b.affine))
    assert (a.frame_start, a.frame_duration) == (b.frame_start, b.frame_duration)


def test_compression_of_other_files(tmp_path):
    """The compression is one of DICOM files: "rle" or "none". Nothing is written for another
    one, and files of the other formats are not written with one."""
    image = pmedio.Image(np.zeros(SHAPE, dtype=np.int16), affine=ALIGNED)
    for compression in ("jpeg", "", "rle lossless"):
        with pytest.raises(ValueError, match=r'unknown compression .* \("rle" or "none"\)'):
            pmedio.save(tmp_path / "series", image, format="dicom", compression=compression)
        with pytest.raises(ValueError, match="unknown compression"):
            pmedio.create(tmp_path / "image.dcm", compression=compression)
    for compression in (1, True, b"rle"):
        with pytest.raises(TypeError, match="the compression has to be a str"):
            image.save(tmp_path / "series", format="dicom", compression=compression)
    for name in ("image.nii", "image.nii.gz", "image.v", "image.hv"):
        for compression in ("rle", "none"):
            with pytest.raises(ValueError, match="only DICOM series and multi-frame images are written with a compression"):
                pmedio.save(tmp_path / name, image, compression=compression)
    assert list(tmp_path.iterdir()) == []
    # (no compression is the default of every format)
    pmedio.save(tmp_path / "image.nii", image, compression=None)
    assert [p.name for p in tmp_path.iterdir()] == ["image.nii"]


# The elements single MR and CT images tell their acquisition with, and where an Enhanced MR
# or CT image has their values (PS3.3 C.8.3.1 and C.8.13.5, C.8.2.1 and C.8.15.3): the
# functional group of the frame and its element, or an element of the image (no group).
ENHANCED_MR_ELEMENTS = [
    ("RepetitionTime", "MRTimingAndRelatedParametersSequence", "RepetitionTime"),
    ("FlipAngle", "MRTimingAndRelatedParametersSequence", "FlipAngle"),
    ("EchoTrainLength", "MRTimingAndRelatedParametersSequence", "EchoTrainLength"),
    ("EchoTime", "MREchoSequence", "EffectiveEchoTime"),
    ("InversionTime", "MRModifierSequence", "InversionTimes"),
    ("ImagingFrequency", "MRImagingModifierSequence", "TransmitterFrequency"),
    ("PixelBandwidth", "MRImagingModifierSequence", "PixelBandwidth"),
    ("NumberOfAverages", "MRAveragesSequence", "NumberOfAverages"),
    ("NumberOfPhaseEncodingSteps", "MRFOVGeometrySequence", "MRAcquisitionPhaseEncodingStepsInPlane"),
    ("PercentSampling", "MRFOVGeometrySequence", "PercentSampling"),
    ("PercentPhaseFieldOfView", "MRFOVGeometrySequence", "PercentPhaseFieldOfView"),
    ("ReceiveCoilName", "MRReceiveCoilSequence", "ReceiveCoilName"),
    ("TransmitCoilName", "MRTransmitCoilSequence", "TransmitCoilName"),
    ("TriggerTime", "CardiacSynchronizationSequence", "NominalCardiacTriggerDelayTime"),
    ("HeartRate", "CardiacSynchronizationSequence", "HeartRate"),
    ("LowRRValue", "CardiacSynchronizationSequence", "LowRRValue"),
    ("HighRRValue", "CardiacSynchronizationSequence", "HighRRValue"),
    ("IntervalsAcquired", "CardiacSynchronizationSequence", "IntervalsAcquired"),
    ("IntervalsRejected", "CardiacSynchronizationSequence", "IntervalsRejected"),
    ("SequenceName", None, "PulseSequenceName"),
    ("ImagedNucleus", None, "ResonantNucleus"),
    ("MRAcquisitionType", None, "MRAcquisitionType"),
    ("MagneticFieldStrength", None, "MagneticFieldStrength"),
]
ENHANCED_CT_ELEMENTS = [
    ("KVP", "CTXRayDetailsSequence", "KVP"),
    ("FocalSpots", "CTXRayDetailsSequence", "FocalSpots"),
    ("FilterType", "CTXRayDetailsSequence", "FilterType"),
    ("ConvolutionKernel", "CTReconstructionSequence", "ConvolutionKernel"),
    ("ReconstructionDiameter", "CTReconstructionSequence", "ReconstructionDiameter"),
    ("DataCollectionDiameter", "CTAcquisitionDetailsSequence", "DataCollectionDiameter"),
    ("GantryDetectorTilt", "CTAcquisitionDetailsSequence", "GantryDetectorTilt"),
    ("TableHeight", "CTAcquisitionDetailsSequence", "TableHeight"),
    ("RotationDirection", "CTAcquisitionDetailsSequence", "RotationDirection"),
    ("RevolutionTime", "CTAcquisitionDetailsSequence", "RevolutionTime"),
    ("SingleCollimationWidth", "CTAcquisitionDetailsSequence", "SingleCollimationWidth"),
    ("TotalCollimationWidth", "CTAcquisitionDetailsSequence", "TotalCollimationWidth"),
    ("TableSpeed", "CTTableDynamicsSequence", "TableSpeed"),
    ("TableFeedPerRotation", "CTTableDynamicsSequence", "TableFeedPerRotation"),
    ("SpiralPitchFactor", "CTTableDynamicsSequence", "SpiralPitchFactor"),
    ("DistanceSourceToDetector", "CTGeometrySequence", "DistanceSourceToDetector"),
    ("DistanceSourceToPatient", "CTGeometrySequence", "DistanceSourceToDataCollectionCenter"),
    ("DataCollectionCenterPatient", "CTPositionSequence", "DataCollectionCenterPatient"),
    ("ReconstructionTargetCenterPatient", "CTPositionSequence", "ReconstructionTargetCenterPatient"),
    ("ExposureModulationType", "CTExposureSequence", "ExposureModulationType"),
    ("CTDIvol", "CTExposureSequence", "CTDIvol"),
]
# (whole numbers in single images: the element and what its value is multiplied with)
ENHANCED_CT_WHOLE_NUMBERS = [
    ("ExposureTime", "ExposureTimeInms", 1), ("XRayTubeCurrent", "XRayTubeCurrentInmA", 1),
    ("Exposure", "ExposureInmAs", 1), ("ExposureInuAs", "ExposureInmAs", 1000),
]
# the functional groups of the acquisition of the Enhanced objects, which single images do not have
ENHANCED_GROUPS = ["MREchoSequence", "MRModifierSequence", "MRImagingModifierSequence", "MRAveragesSequence",
                   "MRFOVGeometrySequence", "MRReceiveCoilSequence", "MRTransmitCoilSequence", "MRDiffusionSequence",
                   "CardiacSynchronizationSequence", "CTAcquisitionTypeSequence", "CTAcquisitionDetailsSequence",
                   "CTTableDynamicsSequence", "CTPositionSequence", "CTGeometrySequence", "CTReconstructionSequence",
                   "CTExposureSequence", "CTXRayDetailsSequence"]


def same_value(a, b):
    """The value of an element of a single image is the one of the Enhanced image: numbers
    within the 16 characters of a decimal string, text as it is; one value or several."""
    a = list(a) if isinstance(a, (list, pydicom.multival.MultiValue)) else [a]
    b = list(b) if isinstance(b, (list, pydicom.multival.MultiValue)) else [b]
    if len(a) != len(b):
        return False
    for x, y in zip(a, b):
        try:
            if float(x) != pytest.approx(float(y), rel=1e-12, abs=1e-12):
                return False
        except (TypeError, ValueError):
            if str(x) != str(y):
                return False
    return True


@needs_fixtures
@pytest.mark.parametrize("name", ["enhanced-mr-cine", "enhanced-ct", "enhanced-mr", "enhanced-mr-echoes"])
@pytest.mark.parametrize("multi_frame", [False, True])
def test_enhanced_ct_and_mr_as_single_images(tmp_path, name, multi_frame):
    """Series read from Enhanced MR and Enhanced CT images are written as single images (and
    as legacy converted images, whose frames have the elements of single images) with the
    elements such images tell their acquisition with: every image has the values pydicom
    reads from the functional groups of its frame of the source."""
    source = FIXTURE_DIR / "series" / name
    target = tmp_path / ("image.dcm" if multi_frame else "series")
    with pmedio.open(source) as f, pmedio.create(target, like=f, format="dicom") as out:
        for n in f.frame_numbers():
            out.write_volume(f.read_volume(n), n)

    # the frames of the source: the elements of the image, and the items of the functional
    # groups all frames share or the frame has
    frames = []
    for path in sorted(source.iterdir()):
        d = pydicom.dcmread(path)
        pixels = d.pixel_array.reshape((int(d.NumberOfFrames), d.Rows, d.Columns))
        for n in range(int(d.NumberOfFrames)):
            groups = {}
            for group in (d.SharedFunctionalGroupsSequence[0], d.PerFrameFunctionalGroupsSequence[n]):
                groups.update({e.keyword: e.value[0] for e in group if e.VR == "SQ" and len(e.value) == 1})
            frames.append((d, groups, pixels[n]))
    mr = frames[0][0].Modality == "MR"

    # the images: of the files, or of the frames of the legacy converted image
    if multi_frame:
        d, converted = read_multi_frame(target, LEGACY_CONVERTED_ENHANCED_MR if mr else LEGACY_CONVERTED_ENHANCED_CT,
                                        "MR" if mr else "CT")
        images = [dict(image.elements, ImageType=image.elements["FrameType"], pixel_array=image.pixel_array)
                  for image in converted]
    else:
        files = read_images(target)
        assert all(d.SOPClassUID == (MR_IMAGE_STORAGE if mr else CT_IMAGE_STORAGE) for d in files)
        images = [dict({e.keyword or str(e.tag): e.value for e in d}, pixel_array=d.pixel_array) for d in files]
    assert len(images) == len(frames)

    matched = []
    for image in images:
        same = [n for n, (_, _, pixels) in enumerate(frames) if np.array_equal(pixels, image["pixel_array"])]
        assert len(same) == 1
        matched += same
        d, groups, _ = frames[same[0]]

        def of_source(group, keyword):
            item = d if group is None else groups.get(group)
            return item[keyword].value if item is not None and keyword in item else None

        for keyword, group, enhanced in (ENHANCED_MR_ELEMENTS if mr else ENHANCED_CT_ELEMENTS):
            value = of_source(group, enhanced)
            if value is None:
                # (an element single images need is there without a value)
                assert image.get(keyword) in (None, ""), keyword
            else:
                assert same_value(image[keyword], value), keyword
        if not mr:
            for keyword, enhanced, factor in ENHANCED_CT_WHOLE_NUMBERS:
                value = of_source("CTExposureSequence", enhanced)
                assert int(image[keyword]) == int(np.floor(float(value) * factor + 0.5)), keyword
                assert float(image[enhanced]) == float(value)
        for keyword in ENHANCED_GROUPS:
            assert keyword not in image, keyword
        for keyword in ("EffectiveEchoTime", "InversionTimes", "TransmitterFrequency", "ResonantNucleus", "PulseSequenceName",
                        "NominalCardiacTriggerDelayTime", "DistanceSourceToDataCollectionCenter"):
            assert keyword not in image, keyword
        # the kind of the frame is the kind of the image
        kind = of_source("MRImageFrameTypeSequence" if mr else "CTImageFrameTypeSequence", "FrameType")
        assert list(image["ImageType"]) == list(kind if kind is not None else d.ImageType)
        if not multi_frame:
            assert "FrameType" not in image and "MRImageFrameTypeSequence" not in image and "CTImageFrameTypeSequence" not in image
    assert sorted(matched) == list(range(len(frames)))

    # the terms of the sequence of the cardiac series, as the elements of its Enhanced image
    # say them: a segmented, spoiled gradient echo with inversion pulse and oversampled
    # phase; reordered phase encoding, cardiac gating, flow compensation, partial Fourier
    # in the phase direction, a saturation slab and fat suppression. The whole body SAR of
    # its two rates, and a gradient output in T/s.
    if name == "enhanced-mr-cine":
        for image in images:
            assert list(image["ScanningSequence"]) == ["GR", "IR"]
            assert list(image["SequenceVariant"]) == ["SK", "SP", "OSP"]
            assert list(image["ScanOptions"]) == ["PER", "CG", "FC", "PFP", "SP", "FS"]
            assert image["InPlanePhaseEncodingDirection"] == "COL"
            assert (float(image["SAR"]), float(image["dBdt"]), int(image["NominalInterval"])) == (0.45, 21.5, 857)
        assert sorted(float(image["TriggerTime"]) for image in images) == [50.0, 50.0, 350.25, 350.25]
    # (images that say nothing about their sequence get the values that say the least)
    if name in ("enhanced-mr", "enhanced-mr-echoes"):
        assert all((image["ScanningSequence"], image["SequenceVariant"]) == ("RM", "NONE") for image in images)

    # the volumes are those of the source
    a, b = pmedio.load(source), pmedio.load(target)
    assert np.array_equal(a.data, b.data) and a.data.dtype == b.data.dtype
    assert np.array_equal(np.asarray(a.affine), np.asarray(b.affine))


@pytest.mark.parametrize("reference, seconds", [("17:00:00", 803), ("17:20:03", -400)])
def test_decay_correction_to_the_start_of_the_series(tmp_path, reference, seconds):
    """An image whose values are decay corrected to a reference time of its own (a Siemens
    Interfile image; here 803 s before and 400 s after the start of the study at 17:13:23)
    has no Decay Correction of DICOM, which knows the start of the series (START) and of
    the administration only. Its series and its multi-frame image are written decay
    corrected to the start of the series: pydicom reads the values of the image times
    2^(-t / T) for the time t from the reference time until that start and the half life T
    of 6586.2 s, with Decay Correction START, also when the image went through a NIfTI file."""
    keys = ("%decay correction:=reftime\r\n%decay correction reference time (hh:mm:ss GMT+00:00):=" + reference + "\r\n"
            "%decay correction reference date (yyyy:mm:dd):=2026:03:10\r\n")
    source = write_siemens_image(tmp_path, "image", "Bq/ml", keys)
    image = pmedio.load(source)
    assert "DecayCorrection" not in image.attributes
    assert image.attributes["DecayCorrectionDateTime"] == "2026-03-10T%sZ" % reference
    assert image.attributes["CorrectedImage"] == ["NORM", "DTIM", "DECY"]
    assert image.attributes["RadionuclideHalfLife"] == 6586.2

    factor = 2.0 ** (-seconds / 6586.2)
    assert factor == pytest.approx(0.918962825 if seconds > 0 else 1.042995583, rel=1e-9)
    expected = np.arange(1, 25, dtype=np.float64) * factor       # the values of the data file
    # the factor of a correction to the start of the series, at which the frame of 900 s starts
    x = np.log(2.0) / 6586.2 * 900.0
    decay_factor = x / (1.0 - np.exp(-x))

    pmedio.save(tmp_path / "image.nii", image)
    through = pmedio.load(tmp_path / "image.nii")
    assert through.attributes["DecayCorrectionDateTime"] == image.attributes["DecayCorrectionDateTime"]
    for name, written in (("direct", image), ("through-nifti", through)):
        pmedio.save(tmp_path / name, written, format=pmedio.Format.DICOM)
        pmedio.save(tmp_path / (name + ".dcm"), written)
        series = read_series(tmp_path / name)
        d, frames = read_multi_frame(tmp_path / (name + ".dcm"))
        assert len(series) == len(frames) == 4
        for images, top in ((series, None), (frames, d)):
            values = []
            for item in images:
                assert item.DecayCorrection == "START" and item.Units == "BQML"
                assert float(item.DecayFactor) == pytest.approx(decay_factor, rel=1e-9)
                assert float(item.RescaleIntercept) == 0.0
                values += list((item.pixel_array.astype(np.float64) * float(item.RescaleSlope)).ravel())
                # the time the values are corrected to is the start of the series
                first = top if top is not None else item
                assert (first.SeriesDate, first.SeriesTime) == ("20260310", "171323")
                time = first.DecayCorrectionDateTime if "DecayCorrectionDateTime" in first else item.DecayCorrectionDateTime
                assert time == "20260310171323+0000"
            assert sorted(values) == pytest.approx(sorted(expected), abs=ROUNDING * expected.max())
        for target in (name, name + ".dcm"):
            again = pmedio.load(tmp_path / target)
            assert again.attributes["DecayCorrection"] == "START"
            assert again.attributes["DecayCorrectionDateTime"] == "2026-03-10T17:13:23Z"
            assert sorted(again.data.ravel()) == pytest.approx(sorted(expected), abs=ROUNDING * expected.max())

    # the image itself is not changed, and the other formats keep its values and their time
    assert sorted(image.data.ravel()) == pytest.approx(sorted(np.arange(1, 25, dtype=np.float64)))
    pmedio.save(tmp_path / "written.hv", image)
    written = pmedio.load(tmp_path / "written.hv")
    assert written.attributes["DecayCorrectionDateTime"] == "2026-03-10T%sZ" % reference
    assert sorted(written.data.ravel()) == pytest.approx(sorted(np.arange(1, 25, dtype=np.float64)))
