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

# Use of the pmedio interface that is checked with a static type checker
# against the type stubs of the package (pmedio-stubs), e.g.
#
#   mypy --strict python/tests/typing/usage.py
#
# The file is not run and is no test of pytest. The lines marked with
# "type: ignore[...]" are mistakes the stubs have to detect: with
# --warn-unused-ignores (part of --strict) the check fails if they do not.

import os
import pathlib
from typing import Any

import numpy as np
import numpy.typing as npt

import pmedio


def read_write_image(source: str, target: str) -> float:
    img: pmedio.MedIOImage = pmedio.read(source, volumes=[1, 2])
    shape: tuple[int, int, int, int] = img.shape
    weight: Any = img.mhead["patient_weight"]
    frame_starts: list[Any] = [s["frame_start"] for s in img.shead]
    voxel: float = img[0, 0, 0, 0]
    img[0, 0, 0, 0] = voxel + 1.0
    values: npt.NDArray[np.float32] = img.toarray()
    view: npt.NDArray[Any] = np.asarray(img)
    name: str = pmedio.write(img, target, overwrite=True, dataType="short").filename
    written: pmedio.MedIOImage = pmedio.write(values, target, True, "frames", "float", pmedio.Format.ECAT)
    created = pmedio.MedIOImage(np.zeros((2, 3, 4, 5), dtype=np.float32), format="ecat", dimType="frames")
    empty = pmedio.MedIOImage(2, 3, 4, 5)
    copy = pmedio.MedIOImage(created)
    return float(view.sum()) + shape[3] + len(frame_starts) + len(name) + written.size + empty.nbytes + copy.ndim + float(weight)


def convert(source: pathlib.Path, target: "os.PathLike[str]") -> list[str]:
    orientations: list[str] = []
    with pmedio.open(source, oblique="always", interpolation="nearest", oblique_tolerance=0.2) as f:
        f.oblique = "resample"
        f.interpolation = "linear"
        f.oblique_tolerance = 0.1
        settings: tuple[str, str, float, bool] = (f.oblique, f.interpolation, f.oblique_tolerance, f.resampled)
        orientations.append(str(settings))
        attributes: dict[str, Any] = f.attributes()
        frames: list[int] = f.frame_numbers()
        with pmedio.create(target, like=f, format=pmedio.Format.NIFTI, overwrite=True) as out:
            for k, frame in enumerate(frames):
                volume: pmedio.Volume = f.read_volume(frame)
                stored: npt.NDArray[Any] = volume.stored()
                dims: tuple[int, int, int] = volume.shape
                position: tuple[float, float, float] = volume.position(0.0, 0.0, 0.0)
                affine: npt.NDArray[np.float64] = volume.affine
                volume.affine = np.eye(4)
                volume.scale_factor = 2.0 * volume.scale_factors[0]
                oblique: bool = volume.reorient("RAS")
                resampled: bool = volume.resample("nearest") or volume.resample() or volume.oblique
                deviation: float = volume.oblique_deviation
                orientations.append(str(deviation))
                orientations.append(str(resampled))
                orientations.append(volume.orientation + str(oblique) + str(dims) + str(position) + str(affine.shape))
                out.write_volume(pmedio.Volume(stored, affine=volume.affine, frame_start=volume.frame_start), k + 1)
        orientations.append(str(attributes.get("PatientWeight")) + f.filename + f.format + str(f.writable))
    entry: dict[str, Any] | None = pmedio.dictionary_entry("PatientWeight")
    if entry is not None:
        orientations.append(str(entry["unit"]))
    hdf5: str | None = pmedio.hdf5_version()
    if hdf5 is not None:
        orientations.append(hdf5.split(".")[0])
    return orientations


def create_without_source(target: pathlib.Path) -> dict[str, Any]:
    data: npt.NDArray[np.float32] = np.zeros((4, 4, 2), dtype=np.float32)
    attributes: dict[str, Any] = {"PatientWeight": 72.5, "PatientName": "Test^Name"}
    with pmedio.create(target, frames=2, attributes=attributes, overwrite=True) as out:
        for k in range(2):
            out.write_volume(pmedio.Volume(data, affine=np.eye(3, 4), frame_start=60.0 * k), k + 1)
        written: dict[str, Any] = out.attributes()
    # the context manager does not suppress exceptions: written is always set here
    return written


def load_save(source: str, target: pathlib.Path) -> float:
    image: pmedio.Image = pmedio.load(source, frames=[1, 2], orientation="RAS")
    data: npt.NDArray[Any] = image.data
    affine: npt.NDArray[np.float64] = image.affine
    shape: tuple[int, int, int, int] = image.shape
    timing: list[float] = image.frame_start + image.frame_duration
    attributes: dict[str, Any] = image.attributes
    loaded_from: str | None = image.filename
    file_format: str | None = image.format
    dicom_format: str = pmedio.Format.DICOM
    image.data = data * 2.0
    image.affine = np.eye(4)
    image.frame_start = [0.0, 60.0]
    image.frame_duration = (60.0, 60.0)
    image.attributes = {"PatientWeight": 72.5}
    aligned: pmedio.Image = image.resample(interpolation="linear") if image.oblique else image.resample()
    image.affine = aligned.affine
    volume: pmedio.Volume = image.volume(0)
    frame_attributes: dict[str, Any] = volume.attributes
    volume.attributes = {"DecayFactor": 1.25}
    volume.attributes = None
    image.save(target, format=pmedio.Format.NIFTI, overwrite=True)
    image.save(target, format=pmedio.Format.HDF5, overwrite=True, layout="itk")
    pmedio.save(target, image, overwrite=True, layout=None)
    image.save(target, overwrite=True, layout="minc")
    with pmedio.create(target, overwrite=True, layout="medio") as created:
        layout: str | None = created.layout
    pmedio.save(target, image, overwrite=True)
    pmedio.save(target, image, overwrite=True, oblique="error", interpolation="nearest", oblique_tolerance=0.5)
    image.save(target, overwrite=True, oblique="closest", interpolation="linear", oblique_tolerance=0.0)
    pmedio.load(source, oblique="always", interpolation="linear", oblique_tolerance=0.1)
    pmedio.save(target, image, format=pmedio.Format.DICOM, overwrite=True, compression="rle")
    image.save(target, format=pmedio.Format.DICOM, overwrite=True, compression=None)
    with pmedio.create(target, format="dicom", overwrite=True, compression="none") as series:
        series_format: str = series.format
    aborted: pmedio.File = pmedio.create(target, overwrite=True)
    aborted.abort()
    was_closed: bool = aborted.closed
    pmedio.save(target, np.zeros((4, 4, 2), dtype=np.int16), overwrite=True)
    with pmedio.open(source) as like:
        pmedio.save(target, pmedio.Image(data, affine=affine, frame_start=timing[:shape[3]]), like=like, overwrite=True)
    return float(len(image)) + len(attributes) + len(str(loaded_from)) + len(str(file_format)) + volume.shape[0]


def nibabel_images(image: pmedio.Image) -> pmedio.Image:
    converted = image.to_nibabel()
    ras = converted.affine  # optional in nibabel
    weight = float(ras[0, 0]) if ras is not None else 0.0
    return pmedio.Image.from_nibabel(converted, frame_start=image.frame_start, frame_duration=[60.0] * len(image),
                                     attributes={"PatientWeight": weight})


def network(directory: pathlib.Path, series: "os.PathLike[str]") -> list[str]:
    seen: list[str] = [str(pmedio.has_network()), str(pmedio.has_tls())]
    node: pmedio.DicomNode = pmedio.DicomNode("PACS@pacs.example.org:104")
    secure: pmedio.DicomNode = pmedio.DicomNode("PACS", "pacs.example.org", 2762, tls=True)
    described: tuple[str, str, int, bool] = (node.aetitle, node.host, node.port, secure.tls)
    seen.append(str(described) + str(node == secure))
    client: pmedio.DicomClient = pmedio.DicomClient("WORKSTATION", timeout=10.0, retrieve_method="get", move_port=11113,
                                                    certificate=directory / "me.crt", key=str(directory / "me.key"),
                                                    key_password=None, authorities=directory / "ca.pem", verify="peer")
    other: pmedio.DicomClient = pmedio.DicomClient.from_environment()
    other.aetitle = client.aetitle
    other.timeout = client.timeout + 1
    other.retrieve_method = client.retrieve_method
    other.move_port = client.move_port
    try:
        client.echo(node)
        client.echo("PACS@pacs.example.org")
        stored: list[str] = client.send(node, series) + client.send(secure, [series, "image.dcm"]) + client.warnings
        studies: list[dict[str, Any]] = client.find(node, PatientID="12345", StudyInstanceUID=None)
        matches: list[dict[str, Any]] = client.find("PACS@pacs.example.org", "series", {"StudyInstanceUID": "1.2.3"}, limit=10,
                                                    Modality="PT", SeriesInstanceUID=None)
        directories: list[str] = client.retrieve(node, matches[0], directory)
        directories += client.retrieve(node, "1.2.3", str(directory)) + client.retrieve(node, ("1.2.3", "1.2.3.4"), directory)
        seen += stored + directories + client.retrieved_files + [str(len(studies))]
        image: pmedio.Image = pmedio.load("dicom://PACS@pacs.example.org:104/1.2.3/1.2.3.4")
        image.save("dicoms://PACS@pacs.example.org")
    except pmedio.DicomError as error:
        failure: OSError = error
        seen.append(str(failure))
    with pmedio.DicomServer("LIBMEDIO", directory, timeout=20.0, callers=["SCANNER"], called_required=False, tls=False,
                            certificate=None, key=None, authorities=None, verify="auto") as server:
        port: int = server.listen(0, "127.0.0.1") + server.listen() + server.port
        received: pmedio.DicomAssociation | None = server.serve(timeout=0.5)
        if received is not None:
            files: list[str] = received.files + received.series
            problem: str | None = received.error
            seen += files + [received.aetitle, str(problem), str(port)]
        for association in server:
            seen.append(association.aetitle + str(server.directory) + server.aetitle)
            server.close()
    return seen


def library() -> str:
    major: int = pmedio.MedIO.majorVersion()
    return f"{pmedio.MedIO.name()} {pmedio.MedIO.version()} {major} {pmedio.__version__}"


def mistakes(img: pmedio.MedIOImage, volume: pmedio.Volume, f: pmedio.File) -> None:
    pmedio.read(5)  # type: ignore[arg-type]
    pmedio.read("image.v", volumes="1")  # type: ignore[arg-type]
    pmedio.write(img, "image.v", dataType=5)  # type: ignore[call-overload]
    pmedio.open(5)  # type: ignore[arg-type]
    pmedio.create("image.v", like="other.v")  # type: ignore[arg-type]
    pmedio.create("image.v", frames="2")  # type: ignore[arg-type]
    pmedio.create("image.v", attributes=["PatientWeight"])  # type: ignore[arg-type]
    pmedio.load("image.v", frames=1)  # type: ignore[arg-type]
    pmedio.Image.from_nibabel(np.zeros((2, 2, 2)))  # type: ignore[arg-type]
    pmedio.save("image.v", np.zeros((2, 2, 2)), like="other.v")  # type: ignore[arg-type]
    pmedio.Image(np.zeros((2, 2, 2))).filename = "image.v"  # type: ignore[misc]
    pmedio.Image(np.zeros((2, 2, 2))).frame_start = 0.0  # type: ignore[assignment]
    img.xdim = 5  # type: ignore[misc]
    img.shape = (1, 2, 3, 4)  # type: ignore[misc]
    img[0, 0, 0] = 1.0  # type: ignore[index]
    img.filename = 5  # type: ignore[assignment]
    volume.reorient(5)  # type: ignore[arg-type]
    volume.resample(1)  # type: ignore[arg-type]
    f.oblique = 1  # type: ignore[assignment]
    f.resampled = True  # type: ignore[misc]
    pmedio.open("image.v", oblique_tolerance="0.1")  # type: ignore[arg-type]
    volume.oblique = True  # type: ignore[misc]
    volume.set_scale_factor("1", 2.0)  # type: ignore[arg-type]
    f.read_volume("1")  # type: ignore[arg-type]
    f.write_volume(img)  # type: ignore[arg-type]
    name: int = f.filename  # type: ignore[assignment]
    del name
    pmedio.DicomNode(104)  # type: ignore[arg-type]
    pmedio.DicomNode("PACS", "host", "104")  # type: ignore[arg-type]
    pmedio.DicomNode("PACS@host").port = 11112  # type: ignore[misc]
    pmedio.DicomClient("ME", 30.0)  # type: ignore[call-arg]
    pmedio.DicomClient(timeout="30")  # type: ignore[arg-type]
    pmedio.DicomClient().echo(104)  # type: ignore[arg-type]
    pmedio.DicomClient().find("PACS@host", limit="1")  # type: ignore[arg-type]
    pmedio.DicomClient().retrieve("PACS@host", 5, "directory")  # type: ignore[arg-type]
    pmedio.DicomClient().warnings = []  # type: ignore[misc]
    pmedio.DicomServer(directory=5)  # type: ignore[arg-type]
    pmedio.DicomServer().listen("11112")  # type: ignore[arg-type]
    count: int = pmedio.DicomServer().serve()  # type: ignore[assignment]
    del count
    pmedio.missing_function()  # type: ignore[attr-defined]
