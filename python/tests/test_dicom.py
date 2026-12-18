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


# Tests of reading DICOM series (pmedio.open(), pmedio.load()).
#
# The expected values are independent of libmedio: the values pydicom reads
# from the series of the test data (testsuite/data/dicom/<name>.json, see
# testsuite/data/tools/make_expected.py) and from the synthetic series of
# testsuite/dicom/data (series.json, made with pydicom and numpy by
# generate_fixtures.py), also the other elements of the images, which the
# section "DICOM" of the attributes holds. NIfTI files written from the series
# are read with nibabel. The tests are skipped if the data is not available (e.g. in the
# conda package test); the directories can be set with MEDIO_TEST_DATA_DIR and
# MEDIO_DICOM_FIXTURE_DIR.

import gc
import json
import os
import pathlib
import shutil
import warnings

import numpy as np
import pytest

import pmedio

ROOT = pathlib.Path(__file__).resolve().parents[2]
DATA_DIR = pathlib.Path(os.environ.get("MEDIO_TEST_DATA_DIR", ROOT / "testsuite" / "data"))
FIXTURE_DIR = pathlib.Path(os.environ.get("MEDIO_DICOM_FIXTURE_DIR", ROOT / "testsuite" / "dicom" / "data"))

needs_data = pytest.mark.skipif(not (DATA_DIR / "dicom" / "pet-dynamic.json").is_file(),
                                reason="test data (testsuite/data/dicom) not available")
needs_fixtures = pytest.mark.skipif(not (FIXTURE_DIR / "series.json").is_file(),
                                    reason="DICOM fixtures (testsuite/dicom/data) not available")

DATASETS = ["pet-static", "pet-dynamic", "pet-bladder-static", "pet-bladder-dynamic"]
# the synthetic series that are alone in their directory
SERIES = ["pet-oblique", "ct-tilted", "mr-temporal", "float-timed", "intercepts", "single-slice"]
# series of multi-frame images, whose frames are the slices: images with functional groups
# (Enhanced PET and MR, a legacy converted image), tomographic NM images and RT Dose
MULTI_FRAME = ["enhanced-pet", "enhanced-mr", "enhanced-mr-echoes", "legacy-pet", "nm-tomo", "nm-gated", "rt-dose",
               "rt-dose-z"]
# series with compressed pixel data: RLE Lossless and JPEG Lossless, images and multi-frame images
COMPRESSED = ["rle", "rle-frames", "jpeg-lossless", "jpeg-lossless-frames", "jpeg-lossless-8bit"]
# PET in counts with the private scale factors of Philips, a gated PET series and the phases
# of an MR series
SCALED_AND_GATED = ["pet-philips", "pet-philips-suv", "pet-gated", "mr-cine", "pet-bed-motion"]


def series_json():
    with open(FIXTURE_DIR / "series.json", encoding="utf-8") as f:
        return json.load(f)["directories"]


def volume_values(series, volume, key="values"):
    """The values of a volume of series.json as array (x, y, z)."""
    values = np.array(volume[key], dtype=np.float64)
    return values.reshape(series["slices"], series["rows"], series["columns"]).transpose(2, 1, 0)


def test_format_name():
    assert pmedio.Format.DICOM == "dicom"


#=============================================================================================
# the series of the test data

@needs_data
@pytest.mark.parametrize("name", DATASETS)
def test_read_datasets(name):
    with open(DATA_DIR / "dicom" / (name + ".json")) as f:
        expected = json.load(f)
    header = expected["header"]
    shape = (header["columns"], header["rows"], header["slices"])

    with pmedio.open(DATA_DIR / "dicom" / name) as f:
        assert f.format == pmedio.Format.DICOM
        assert not f.writable
        assert pathlib.Path(f.filename).samefile(DATA_DIR / "dicom" / name)
        assert f.frame_numbers() == list(range(1, header["frames"] + 1))

        attributes = f.attributes()
        for key, value in expected["attributes"]["main"].items():
            assert attributes[key] == (pytest.approx(value) if isinstance(value, float) else value), key
        assert len(attributes["Frames"]) == header["frames"]

        # the other elements of the images: those of all images, and those of all images of a frame
        assert attributes["DICOM"] == expected["dicom_section"]["main"]
        assert attributes["DICOM"]["Modality"] == header["modality"]
        for k, section in enumerate(expected["dicom_section"]["frames"]):
            assert attributes["Frames"][k].get("DICOM", {}) == section, k

        for k, frame in enumerate(expected["frames"]):
            v = f.read_volume(k + 1)
            assert v.shape == shape
            assert v.dtype == np.int16
            # between the rows, between the columns
            assert v.voxel_size == pytest.approx((header["pixel_spacing_mm"][1], header["pixel_spacing_mm"][0],
                                                  header["slice_spacing_mm"]), rel=1e-6)
            assert not v.oblique

            stored = v.stored()
            assert stored.min() == frame["raw_min"]
            assert stored.max() == frame["raw_max"]
            assert int(stored.sum(dtype=np.int64)) == frame["raw_sum"]
            values = np.asarray(stored, dtype=np.float64) * np.asarray(v.scale_factors)[np.newaxis, np.newaxis, :] + v.intercept
            assert values.min() == pytest.approx(frame["scaled_min"], rel=1e-9)
            assert values.max() == pytest.approx(frame["scaled_max"], rel=1e-9)
            assert values.sum() == pytest.approx(frame["scaled_sum"], rel=1e-9)
            assert float(v.values().sum(dtype=np.float64)) == pytest.approx(frame["scaled_sum"], rel=1e-5)

            # the first and the last slice (sorted along the normal of the slices)
            assert v.position(0, 0, 0) == pytest.approx(frame["first_position_mm"], abs=1e-6)
            assert v.position(0, 0, shape[2] - 1) == pytest.approx(frame["last_position_mm"], abs=1e-6)

            # the frames follow each other, their Frame Reference Time is in their middle
            duration = frame["frame_duration_ms"] / 1000.0
            assert v.frame_duration == pytest.approx(duration, abs=1e-6)
            assert v.frame_start == pytest.approx(frame["frame_reference_time_ms"] / 1000.0 - duration / 2.0, abs=1e-6)

            for key, value in expected["attributes"]["frames"][k].items():
                assert attributes["Frames"][k][key] == pytest.approx(value), key
                assert v.attributes[key] == pytest.approx(value), key


@needs_data
def test_load_dataset():
    with open(DATA_DIR / "dicom" / "pet-dynamic.json") as f:
        expected = json.load(f)
    header = expected["header"]

    image = pmedio.load(DATA_DIR / "dicom" / "pet-dynamic")
    assert image.format == pmedio.Format.DICOM
    assert image.shape == (header["columns"], header["rows"], header["slices"], header["frames"])
    assert image.data.dtype == np.float32
    for k, frame in enumerate(expected["frames"]):
        assert float(image.data[..., k].sum(dtype=np.float64)) == pytest.approx(frame["scaled_sum"], rel=1e-5)
        assert image.frame_duration[k] == pytest.approx(frame["frame_duration_ms"] / 1000.0)
    assert list(image.frame_start) == pytest.approx([0.0, 30.0, 90.0])
    assert image.affine[:, 3] == pytest.approx(expected["frames"][0]["first_position_mm"], abs=1e-6)
    assert image.attributes["PatientID"] == expected["attributes"]["main"]["PatientID"]

    # a file of the series loads the series, also selected frames
    first = sorted((DATA_DIR / "dicom" / "pet-dynamic").iterdir())[0]
    part = pmedio.load(first, frames=[3])
    assert part.shape == image.shape[:3] + (1,)
    assert np.array_equal(part.data[..., 0], image.data[..., 2])


#=============================================================================================
# the synthetic series

def assert_slices(slices, expected):
    """The attribute "Slices" of a frame: the objects of its slices as pydicom gives their
    elements (dicom_section.py), with the position of every slice."""
    if expected is None:
        assert slices is None
        return
    assert len(slices) == len(expected)
    for a, e in zip(slices, expected):
        assert a["ImagePositionPatient"] == pytest.approx(e["ImagePositionPatient"], abs=1e-6)
        assert a.get("DICOM", {}) == e.get("DICOM", {})
        assert sorted(a) == sorted(e)
        for key in e:
            if key not in ("ImagePositionPatient", "DICOM"):
                assert a[key] == pytest.approx(e[key], rel=1e-9), key


@needs_fixtures
@pytest.mark.parametrize("name", SERIES + MULTI_FRAME + COMPRESSED + SCALED_AND_GATED)
def test_read_series(name):
    (series,) = series_json()[name]
    directory = FIXTURE_DIR / "series" / name
    is_float = series["data_type"].startswith("float")

    with pmedio.open(directory) as f:
        assert f.format == pmedio.Format.DICOM
        assert f.frame_numbers() == list(range(1, len(series["volumes"]) + 1))
        for k, volume in enumerate(series["volumes"]):
            v = f.read_volume(k + 1)
            assert v.shape == (series["columns"], series["rows"], series["slices"])
            assert v.dtype == np.dtype(series["data_type"])
            assert np.asarray(v.affine) == pytest.approx(np.array(volume["affine"]), abs=1e-9)
            assert list(v.scale_factors) == volume["scale_factors"]
            assert v.intercept == volume["intercept"]
            if is_float:
                assert v.stored() == pytest.approx(volume_values(series, volume, "stored"), rel=1e-6)
            else:
                assert np.array_equal(v.stored(), volume_values(series, volume, "stored"))
            assert v.values() == pytest.approx(volume_values(series, volume), rel=1e-6)
            assert v.frame_start == series["frame_start_s"][k]
            assert v.frame_duration == series["frame_duration_s"][k]
            for key, value in series["frame_attributes"][k].items():
                assert v.attributes[key] == pytest.approx(value), key
            assert v.attributes.get("DICOM", {}) == series["frame_dicom_sections"][k]
            # the slices with elements of their own, which are no attributes of the frame
            assert_slices(v.attributes.get("Slices"), series["frame_slices"][k])
            for key in series["no_frame_attributes"][k]:
                assert key not in v.attributes, key

        attributes = f.attributes()
        for key, value in series["attributes"].items():
            assert attributes[key] == value, key
        assert attributes["DICOM"] == series["dicom_section"]
        # (frames without attributes are not listed)
        frames = attributes.get("Frames", [{}] * len(series["volumes"]))
        assert [frame.get("DICOM", {}) for frame in frames] == series["frame_dicom_sections"]

    # every file of the series opens it
    for volume in series["volumes"]:
        for file_name in volume["files"]:
            with pmedio.open(directory / file_name) as f:
                assert len(f.frame_numbers()) == len(series["volumes"])


@needs_fixtures
def test_oblique_series():
    with pmedio.open(FIXTURE_DIR / "series" / "pet-oblique") as f:
        v = f.read_volume(1)
        assert v.oblique
        assert not f.resampled
        assert v.voxel_size == pytest.approx((1.25, 2.5, 3.0), rel=1e-6)
    # resampled onto the patient axes if asked for
    with pmedio.open(FIXTURE_DIR / "series" / "pet-oblique", oblique="always") as f:
        v = f.read_volume(1)
        assert not v.oblique
        assert f.resampled


@needs_fixtures
def test_two_series_in_a_directory():
    directory = FIXTURE_DIR / "series" / "two-series"
    expected = series_json()["two-series"]
    assert len(expected) == 2

    with pytest.raises(ValueError, match="is a DICOM series: .* holds 2 series"):
        pmedio.open(directory)
    with pytest.raises(ValueError, match="holds 2 series"):
        pmedio.load(directory)

    # a file of a series selects it
    for series in expected:
        for file_name in series["volumes"][0]["files"]:
            with pmedio.open(directory / file_name) as f:
                v = f.read_volume(1)
                assert v.values() == pytest.approx(volume_values(series, series["volumes"][0]), rel=1e-6)
                assert f.attributes()["SeriesInstanceUID"] == series["series_instance_uid"]


@needs_fixtures
def test_medium_with_dicomdir(tmp_path):
    """A medium is opened with its DICOMDIR or with the directory that holds it: the series
    of the files the DICOMDIR refers to."""
    directory = FIXTURE_DIR / "series" / "media"
    expected = series_json()["media"]
    assert len(expected) == 2

    for path in (directory, directory / "DICOMDIR"):
        with pytest.raises(ValueError, match="holds 2 series"):
            pmedio.open(path)
    # a file of a series selects it
    for series in expected:
        with pmedio.open(directory / series["volumes"][0]["files"][0]) as f:
            assert f.attributes()["SeriesInstanceUID"] == series["series_instance_uid"]
            for k, volume in enumerate(series["volumes"]):
                assert f.read_volume(k + 1).values() == pytest.approx(volume_values(series, volume), rel=1e-6)

    # a medium with one series, as pydicom writes it of the images of a series
    pydicom = pytest.importorskip("pydicom")
    from pydicom.fileset import FileSet
    (series,) = series_json()["rle"]
    file_set = FileSet()
    for path in sorted((FIXTURE_DIR / "series" / "rle").iterdir()):
        image = pydicom.dcmread(path)
        image.StudyID = "1"
        file_set.add(image)
    file_set.write(tmp_path / "medium")
    with warnings.catch_warnings():
        # (pydicom leaves the temporary directory of a file set to the garbage collector)
        warnings.simplefilter("ignore", ResourceWarning)
        del file_set
        gc.collect()
    assert sorted(p.name for p in (tmp_path / "medium").iterdir()) == ["DICOMDIR", "PT000000"]
    for path in (tmp_path / "medium", tmp_path / "medium" / "DICOMDIR"):
        with pmedio.open(path) as f:
            assert f.attributes()["SeriesInstanceUID"] == series["series_instance_uid"]
            v = f.read_volume(1)
            assert np.asarray(v.affine) == pytest.approx(np.array(series["volumes"][0]["affine"]), abs=1e-9)
            assert v.values() == pytest.approx(volume_values(series, series["volumes"][0]), rel=1e-6)
        assert pmedio.load(path).data[..., 0] == pytest.approx(volume_values(series, series["volumes"][0]), rel=1e-6)

    # a file the DICOMDIR refers to is missing
    (tmp_path / "medium" / "PT000000" / "ST000000" / "SE000000" / "IM000001").unlink()
    with pytest.raises(ValueError, match="refers to 1 files that do not exist"):
        pmedio.open(tmp_path / "medium" / "DICOMDIR")


@needs_fixtures
def test_series_that_cannot_be_read(tmp_path):
    # a missing slice, compressed pixel data that is not decoded, a directory without DICOM images
    source = FIXTURE_DIR / "series" / "ct-tilted"
    missing = tmp_path / "missing"
    shutil.copytree(source, missing)
    (missing / "slice3.dcm").unlink()
    with pytest.raises(ValueError, match="not equidistant"):
        pmedio.open(missing)

    compressed = tmp_path / "compressed"
    compressed.mkdir()
    shutil.copy(FIXTURE_DIR / "jpeg2000.dcm", compressed)
    with pytest.raises(ValueError, match="compressed .JPEG 2000 Image Compression .Lossless Only.., which is not supported"):
        pmedio.open(compressed)
    with pytest.raises(ValueError, match="compressed .JPEG 2000"):
        pmedio.open(compressed / "jpeg2000.dcm")

    empty = tmp_path / "empty"
    empty.mkdir()
    with pytest.raises(ValueError, match="not a supported image file"):
        pmedio.open(empty)


@needs_fixtures
@pytest.mark.parametrize("name, reason", [
    ("nm-planar.dcm", "is an NM image of the type STATIC, whose frames are no slices of a volume"),
    ("groups-missing.dcm", "has the functional groups of 1 of its 2 frames"),
    ("secondary-capture.dcm", r"is a multi-frame image \(2 frames\) whose frames have no positions"),
    ("rt-dose-oblique.dcm", "it gives the z coordinates of axial planes"),
])
def test_multi_frame_images_that_are_no_volumes(name, reason):
    with pytest.raises(ValueError, match=reason):
        pmedio.open(FIXTURE_DIR / "series" / "no-volumes" / name)


@needs_fixtures
def test_compressed_pixel_data(tmp_path):
    """Compressed images are read like the others: an image in RLE Lossless alone, and the
    values pydicom decodes from the frames of JPEG Lossless images in several fragments."""
    pydicom = pytest.importorskip("pydicom")
    shutil.copy(FIXTURE_DIR / "rle.dcm", tmp_path)
    with pmedio.open(tmp_path / "rle.dcm") as f:
        assert f.format == pmedio.Format.DICOM
        v = f.read_volume(1)
        assert v.shape == (4, 3, 1)
        assert np.array_equal(np.asarray(v.stored())[:, :, 0].T, pydicom.dcmread(FIXTURE_DIR / "rle.dcm").pixel_array)

    directory = FIXTURE_DIR / "series" / "jpeg-lossless-frames"
    originals = [pydicom.dcmread(p) for p in sorted(directory.iterdir())]
    assert [str(d.file_meta.TransferSyntaxUID) for d in originals] == ["1.2.840.10008.1.2.4.57"] * 3
    assert [int(d.NumberOfFrames) for d in originals] == [3, 2, 2]
    with pmedio.open(directory) as f:
        assert f.read_volume(1).shape == (10, 6, 7)

    # a frame that cannot be decoded is found when the volume is read: the scan of the
    # JPEG image of a slice ends after a few bytes
    damaged = tmp_path / "damaged"
    shutil.copytree(FIXTURE_DIR / "series" / "jpeg-lossless", damaged)
    data = bytearray((damaged / "mr2.dcm").read_bytes())
    scan = data.index(bytes.fromhex("ffda0008"))
    data[scan + 14:scan + 16] = bytes.fromhex("ffd9")
    (damaged / "mr2.dcm").write_bytes(data)
    with pmedio.open(damaged) as f:
        with pytest.raises(RuntimeError, match="unable to read frame 1"):
            f.read_volume(1)
    with pytest.raises(RuntimeError, match="unable to read frame 1"):
        pmedio.load(damaged)


@needs_fixtures
def test_multi_frame_image():
    """One file holds all slices of the volumes; the unit of an Enhanced PET image is the
    one of its real world values."""
    directory = FIXTURE_DIR / "series" / "enhanced-pet"
    (series,) = series_json()["enhanced-pet"]
    assert series["images"] == 6 and len(list(directory.iterdir())) == 1
    image = pmedio.load(directory)
    assert image.data.shape == (series["columns"], series["rows"], series["slices"], 2)
    assert image.attributes["Units"] == "BQML"
    assert "PerFrameFunctionalGroupsSequence" not in image.attributes["DICOM"]
    assert image.frame_start == pytest.approx(series["frame_start_s"])
    assert image.frame_duration == pytest.approx(series["frame_duration_s"])


ALL_CORRECTIONS = ["DECY", "ATTN", "SCAT", "DTIM", "MOTN", "PMOT", "CLN", "RAN", "RADL", "DCAL", "NORM"]
# the corrections of the fixture (generate_fixtures.py)
FIXTURE_CORRECTIONS = ["DECY", "ATTN", "SCAT", "DTIM", "CLN", "RAN", "DCAL", "NORM"]
CORRECTION_FLAGS = ["DecayCorrected", "AttenuationCorrected", "ScatterCorrected", "DeadTimeCorrected",
                    "GantryMotionCorrected", "PatientMotionCorrected", "CountLossNormalizationCorrected",
                    "RandomsCorrected", "NonUniformRadialSamplingCorrected", "SensitivityCalibrated",
                    "DetectorNormalizationCorrection"]


@needs_fixtures
@pytest.mark.parametrize("changes, corrected_image, decay_correction", [
    # the fixture: corrected to the start of the acquisition (17:04:56.25)
    pytest.param({}, FIXTURE_CORRECTIONS, "START", id="start of the acquisition"),
    pytest.param({"DecayCorrectionDateTime": "20260603170456"}, FIXTURE_CORRECTIONS, "START", id="within a second"),
    pytest.param({"SeriesDate": "20260603", "SeriesTime": "170000", "DecayCorrectionDateTime": "20260603170000"},
                 FIXTURE_CORRECTIONS, "START", id="time of the series"),
    # (the start of the administration of the fixture)
    pytest.param({"DecayCorrectionDateTime": "20260603162000"}, FIXTURE_CORRECTIONS, "ADMIN", id="administration"),
    pytest.param({"SeriesDate": "20260603", "SeriesTime": "170000", "DecayCorrectionDateTime": "20260603165000"},
                 FIXTURE_CORRECTIONS, None, id="another time"),
    pytest.param({"DecayCorrectionDateTime": None}, FIXTURE_CORRECTIONS, None, id="no time"),
    pytest.param({"DecayCorrected": "NO", "DecayCorrectionDateTime": None}, FIXTURE_CORRECTIONS[1:], "NONE",
                 id="not decay corrected"),
    pytest.param({"GantryMotionCorrected": "YES", "PatientMotionCorrected": "YES", "NonUniformRadialSamplingCorrected": "YES"},
                 ALL_CORRECTIONS, "START", id="all corrections"),
    pytest.param(dict({keyword: "NO" for keyword in CORRECTION_FLAGS}, DecayCorrectionDateTime=None), None, "NONE",
                 id="no corrections"),
    pytest.param(dict({keyword: None for keyword in CORRECTION_FLAGS}, DecayCorrectionDateTime=None), None, None,
                 id="no elements"),
    # the same time in another time zone; a time with a zone is not compared with one without
    pytest.param({"TimezoneOffsetFromUTC": "+0200", "DecayCorrectionDateTime": "20260603150456.25+0000"},
                 FIXTURE_CORRECTIONS, "START", id="time zones"),
    pytest.param({"TimezoneOffsetFromUTC": "+0200", "DecayCorrectionDateTime": "20260603142000+0000"},
                 FIXTURE_CORRECTIONS, "ADMIN", id="administration, time zones"),
    pytest.param({"DecayCorrectionDateTime": "20260603170456.25+0200"}, FIXTURE_CORRECTIONS, None, id="zone and none"),
    # the elements of the single images, if the image has them
    pytest.param({"CorrectedImage": ["NORM", "ATTN"], "DecayCorrection": "ADMIN"}, ["NORM", "ATTN"], "ADMIN",
                 id="elements of single images"),
])
def test_corrections_of_enhanced_pet(tmp_path, changes, corrected_image, decay_correction):
    """An Enhanced PET image tells its corrections with an element each (PS3.3 C.8.22.3):
    they are the terms of the attribute CorrectedImage (C.8.9.1), and DecayCorrection tells
    the time of the Decay Correction DateTime. The images are the fixture, changed with pydicom."""
    pydicom = pytest.importorskip("pydicom")
    image = pydicom.dcmread(FIXTURE_DIR / "series" / "enhanced-pet" / "enhanced-pet.dcm")
    for keyword, value in changes.items():
        if value is None:
            delattr(image, keyword)
        else:
            setattr(image, keyword, value)
    image.save_as(tmp_path / "image.dcm")

    with pmedio.open(tmp_path / "image.dcm") as f:
        attributes = f.attributes()
    assert attributes.get("CorrectedImage") == corrected_image
    assert attributes.get("DecayCorrection") == decay_correction
    # the elements of the image are kept as they are
    for keyword in CORRECTION_FLAGS:
        assert attributes["DICOM"].get(keyword) == (str(image[keyword].value) if keyword in image else None)
    assert ("DecayCorrectionDateTime" in attributes) == ("DecayCorrectionDateTime" in image)

    # a series of single images written of it has the corrections (pydicom reads them)
    with pmedio.open(tmp_path / "image.dcm") as f, pmedio.create(tmp_path / "series", like=f,
                                                                 format=pmedio.Format.DICOM) as out:
        for n in f.frame_numbers():
            out.write_volume(f.read_volume(n), n)
    files = sorted((tmp_path / "series").iterdir())
    assert len(files) == 6
    for path in files:
        written = pydicom.dcmread(path)
        terms = written.get("CorrectedImage") or []
        assert ([terms] if isinstance(terms, str) else list(terms)) == (corrected_image or [])
        if decay_correction is not None:
            assert written.DecayCorrection == decay_correction
        else:
            # (a PET image needs the element: without a term of the source, START for
            # decay corrected values and NONE for others)
            assert written.DecayCorrection == ("START" if "DECY" in (corrected_image or []) else "NONE")


@needs_fixtures
@pytest.mark.parametrize("extension", ["nii", "h5", "v"])
def test_other_elements_in_other_formats(tmp_path, extension):
    """NIfTI and HDF5 files store the section "DICOM" of the attributes, an ECAT7 file
    has no place for it."""
    if extension == "h5" and pmedio.hdf5_version() is None:
        pytest.skip("no HDF5 support")
    (series,) = series_json()["pet-oblique"]
    out = tmp_path / ("out." + extension)

    with pmedio.open(FIXTURE_DIR / "series" / "pet-oblique") as source:
        with pmedio.create(out, like=source) as target:
            for n in source.frame_numbers():
                target.write_volume(source.read_volume(n), n)

    with pmedio.open(out) as f:
        attributes = f.attributes()
    if extension == "v":
        assert "DICOM" not in attributes
        return
    assert attributes["DICOM"] == series["dicom_section"]
    assert [frame.get("DICOM", {}) for frame in attributes["Frames"]] == series["frame_dicom_sections"]


#=============================================================================================
# series written into NIfTI files, read with nibabel

@needs_fixtures
@pytest.mark.parametrize("name", SERIES + MULTI_FRAME + COMPRESSED + SCALED_AND_GATED)
def test_series_to_nifti(tmp_path, name):
    nib = pytest.importorskip("nibabel")
    (series,) = series_json()[name]
    out = tmp_path / "out.nii"

    with pmedio.open(FIXTURE_DIR / "series" / name) as source:
        with pmedio.create(out, like=source) as target:
            for n in source.frame_numbers():
                target.write_volume(source.read_volume(n), n)

    nifti = nib.load(out)
    data = np.asarray(nifti.dataobj, dtype=np.float64)
    if data.ndim == 3:
        data = data[..., np.newaxis]
    assert data.shape[3] == len(series["volumes"])

    # the JSON header extension has the other elements of the images
    (metadata,) = [json.loads(e.get_content()) for e in nifti.header.extensions if e.get_code() == 6]
    assert metadata["DICOM"] == series["dicom_section"]
    frames = metadata.get("Frames", [{}] * len(series["volumes"]))
    assert [frame.get("DICOM", {}) for frame in frames] == series["frame_dicom_sections"]

    # the voxels of the NIfTI file can have another order: every voxel of the series has
    # its value at its position (NIfTI: RAS, DICOM: LPS)
    to_voxel = np.linalg.inv(nifti.affine)
    lps_to_ras = np.diag([-1.0, -1.0, 1.0, 1.0])
    for k, volume in enumerate(series["volumes"]):
        values = volume_values(series, volume)
        affine = np.vstack([np.array(volume["affine"]), [0.0, 0.0, 0.0, 1.0]])
        index = np.indices(values.shape).reshape(3, -1)
        position = lps_to_ras @ affine @ np.vstack([index, np.ones(index.shape[1])])
        voxel = to_voxel @ position
        nearest = np.rint(voxel[:3]).astype(int)
        assert np.abs(voxel[:3] - nearest).max() < 1e-3
        assert data[nearest[0], nearest[1], nearest[2], k] == pytest.approx(values.reshape(-1), rel=1e-6, abs=1e-6)
