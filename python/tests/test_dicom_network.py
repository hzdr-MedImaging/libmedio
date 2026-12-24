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


# Tests of the DICOM network interface: pmedio.DicomNode, pmedio.DicomClient,
# pmedio.DicomServer and the locations "dicom://..." in pmedio.load(),
# pmedio.open(), pmedio.create() and Image.save().
#
# The peers are application entities of pynetdicom in threads of the test, at
# free ports of the loopback interface: nothing leaves the machine. What pmedio
# sends is what pynetdicom receives, read with pydicom; what pmedio retrieves
# and receives is compared with the files of the fixtures (testsuite/dicom/data)
# the peer has, read with pydicom. The tests are skipped without pynetdicom,
# without the fixtures and if libmedio was built without network support.

import os
import pathlib
import ssl
import threading

import numpy as np
import pytest

import pmedio

pydicom = pytest.importorskip("pydicom")
pynetdicom = pytest.importorskip("pynetdicom")

from pydicom.dataset import Dataset  # noqa: E402
from pydicom.uid import ExplicitVRLittleEndian, ImplicitVRLittleEndian  # noqa: E402
from pynetdicom import AE, evt  # noqa: E402
from pynetdicom.sop_class import (StudyRootQueryRetrieveInformationModelFind,  # noqa: E402
                                  StudyRootQueryRetrieveInformationModelGet,
                                  StudyRootQueryRetrieveInformationModelMove, Verification)

ROOT = pathlib.Path(__file__).resolve().parents[2]
FIXTURE_DIR = pathlib.Path(os.environ.get("MEDIO_DICOM_FIXTURE_DIR", ROOT / "testsuite" / "dicom" / "data"))
TLS_DIR = pathlib.Path(os.environ.get("MEDIO_DICOM_TLS_DIR", ROOT / "testsuite" / "dicom" / "network" / "tls"))

pytestmark = [
    pytest.mark.skipif(not pmedio.has_network(), reason="libmedio was built without network support"),
    pytest.mark.skipif(not (FIXTURE_DIR / "series.json").is_file(), reason="DICOM fixtures (testsuite/dicom/data) not available"),
    # (pynetdicom warns about AE titles and values it corrects)
    pytest.mark.filterwarnings("ignore"),
]
needs_tls = pytest.mark.skipif(not pmedio.has_tls() or not (TLS_DIR / "authority.crt").is_file(),
                               reason="no TLS, or the certificates of the tests are not available")

NATIVE = [ExplicitVRLittleEndian, ImplicitVRLittleEndian]
STUDY = "1.2.826.0.1.3680043.8.498.100"
SERIES = {"pet-oblique": STUDY + ".1", "ct-tilted": STUDY + ".2", "intercepts": STUDY + ".5"}
VARIABLES = ["MEDIO_DICOM_AETITLE", "MEDIO_DICOM_TIMEOUT", "MEDIO_DICOM_RETRIEVE", "MEDIO_DICOM_MOVE_PORT",
             "MEDIO_DICOM_TLS_CERT", "MEDIO_DICOM_TLS_KEY", "MEDIO_DICOM_TLS_CA", "MEDIO_DICOM_TLS_VERIFY"]


@pytest.fixture(autouse=True)
def clean_environment(monkeypatch, tmp_path):
    """The tests do not depend on the environment of the machine, and the temporary
    directories of series of nodes are those of the test."""
    for name in VARIABLES:
        monkeypatch.delenv(name, raising=False)
    temporary = tmp_path / "tmp"
    temporary.mkdir()
    for name in ("TMPDIR", "TMP", "TEMP"):
        monkeypatch.setenv(name, str(temporary))
    yield
    assert list(temporary.iterdir()) == []


def datasets_of(*names):
    """The images of series of the fixtures, read with pydicom."""
    datasets = []
    for name in names:
        for path in sorted((FIXTURE_DIR / "series" / name).iterdir()):
            datasets.append(pydicom.dcmread(path))
    return datasets


def free_port():
    import socket
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class Archive:
    """An archive of pynetdicom: it stores what it is sent, answers queries for the images
    it has and sends them (C-GET, and C-MOVE to the node it knows as LIBMEDIO)."""

    LEVEL = {"STUDY": "StudyInstanceUID", "SERIES": "SeriesInstanceUID", "IMAGE": "SOPInstanceUID"}

    def __init__(self, datasets=(), move_port=0, ssl_context=None, get=True):
        self.datasets = list(datasets)
        self.stored = []
        self.callers = []
        self.move_port = move_port
        self.ae = AE(ae_title="ARCHIVE")
        self.ae.add_supported_context(Verification)
        self.ae.add_supported_context(StudyRootQueryRetrieveInformationModelFind)
        if get:
            self.ae.add_supported_context(StudyRootQueryRetrieveInformationModelGet)
        self.ae.add_supported_context(StudyRootQueryRetrieveInformationModelMove)
        classes = sorted(set(ds.SOPClassUID for ds in self.datasets) |
                         {"1.2.840.10008.5.1.4.1.1.128", "1.2.840.10008.5.1.4.1.1.2", "1.2.840.10008.5.1.4.1.1.4"})
        for uid in classes:
            self.ae.add_supported_context(uid, NATIVE, scu_role=True, scp_role=True)
            self.ae.add_requested_context(uid, NATIVE)
        handlers = [(evt.EVT_C_STORE, self.store), (evt.EVT_C_FIND, self.find), (evt.EVT_C_GET, self.get),
                    (evt.EVT_C_MOVE, self.move), (evt.EVT_ACCEPTED, self.accepted)]
        self.server = self.ae.start_server(("127.0.0.1", 0), block=False, evt_handlers=handlers, ssl_context=ssl_context)
        self.port = self.server.server_address[1]
        self.node = "ARCHIVE@127.0.0.1:%d" % self.port

    def accepted(self, event):
        self.callers.append(event.assoc.requestor.ae_title)

    def store(self, event):
        ds = event.dataset
        ds.file_meta = event.file_meta
        self.stored.append(ds)
        return 0x0000

    def selected(self, identifier):
        found = []
        for ds in self.datasets:
            for elem in identifier:
                if elem.keyword in ("QueryRetrieveLevel", "SpecificCharacterSet") or elem.value in (None, ""):
                    continue
                if str(ds.get(elem.keyword, "")) != str(elem.value):
                    break
            else:
                found.append(ds)
        return found

    def find(self, event):
        identifier = event.identifier
        unique = self.LEVEL[identifier.QueryRetrieveLevel]
        seen = set()
        for ds in self.selected(identifier):
            if ds.get(unique) in seen:
                continue
            seen.add(ds.get(unique))
            match = Dataset()
            match.QueryRetrieveLevel = identifier.QueryRetrieveLevel
            for elem in identifier:
                if elem.keyword in ("QueryRetrieveLevel", "SpecificCharacterSet"):
                    continue
                if elem.keyword == "NumberOfSeriesRelatedInstances":
                    match.NumberOfSeriesRelatedInstances = sum(1 for other in self.datasets
                                                               if other.SeriesInstanceUID == ds.SeriesInstanceUID)
                elif elem.keyword in ds:
                    match[elem.tag] = ds[elem.tag]
                else:
                    setattr(match, elem.keyword, "")
            yield 0xFF00, match

    def get(self, event):
        instances = self.selected(event.identifier)
        yield len(instances)
        for ds in instances:
            yield 0xFF00, ds

    def move(self, event):
        if event.move_destination != "LIBMEDIO" or not self.move_port:
            yield None, None
            return
        yield "127.0.0.1", self.move_port
        instances = self.selected(event.identifier)
        yield len(instances)
        for ds in instances:
            yield 0xFF00, ds

    def __enter__(self):
        return self

    def __exit__(self, *args):
        self.server.shutdown()


def same_image(stored, original):
    """True if a data set pydicom read is the image of another one."""
    return (stored.SOPInstanceUID == original.SOPInstanceUID and stored.SOPClassUID == original.SOPClassUID and
            stored.SeriesInstanceUID == original.SeriesInstanceUID and stored.Rows == original.Rows and
            list(stored.ImagePositionPatient) == list(original.ImagePositionPatient) and
            np.array_equal(stored.pixel_array, original.pixel_array))


def check_files(directory, files, originals):
    """The files of a retrieval or of a server: the images, where their UIDs say."""
    expected = {}
    for ds in originals:
        expected[os.path.join(str(directory), ds.StudyInstanceUID, ds.SeriesInstanceUID, ds.SOPInstanceUID + ".dcm")] = ds
    assert sorted(files) == sorted(expected)
    for path, original in expected.items():
        assert same_image(pydicom.dcmread(path), original)


# ---------------------------------------------------------------------------------------------
# nodes


def test_nodes():
    node = pmedio.DicomNode("PACS@pacs.example.org")
    assert (node.aetitle, node.host, node.port, node.tls) == ("PACS", "pacs.example.org", 104, False)
    assert str(node) == "PACS@pacs.example.org:104"
    assert repr(node) == "pmedio.DicomNode('PACS@pacs.example.org:104')"

    secure = pmedio.DicomNode("dicoms://PACS@pacs.example.org")
    assert (secure.port, secure.tls) == (2762, True)
    assert str(secure) == "dicoms://PACS@pacs.example.org:2762"
    assert pmedio.DicomNode("PACS", "pacs.example.org", tls=True) == secure
    assert pmedio.DicomNode("PACS", "pacs.example.org", 11112).port == 11112
    assert pmedio.DicomNode("PACS@pacs.example.org:104", tls=True).tls
    assert pmedio.DicomNode(str(secure)) == secure
    assert node != secure and node != "PACS@pacs.example.org:104"
    assert len({node, pmedio.DicomNode("PACS", "pacs.example.org", 104), secure}) == 2

    for arguments, error in [(("nothing",), ValueError), (("PACS@host:0",), ValueError), (("PACS", "host", 70000), ValueError),
                             (("AN AE TITLE THAT IS TOO LONG", "host"), ValueError), (("PACS@host", None, 104), TypeError),
                             (("PACS", 104), TypeError), (("PACS", "host", "104"), TypeError)]:
        with pytest.raises(error):
            pmedio.DicomNode(*arguments)


def test_client_settings(tmp_path):
    client = pmedio.DicomClient()
    assert (client.aetitle, client.timeout, client.retrieve_method, client.move_port) == ("LIBMEDIO", 30.0, "auto", 11112)
    assert repr(client) == "<pmedio.DicomClient 'LIBMEDIO'>"
    client = pmedio.DicomClient("WORKSTATION", timeout=2.5, retrieve_method="move", move_port=4000)
    assert (client.aetitle, client.timeout, client.retrieve_method, client.move_port) == ("WORKSTATION", 2.5, "move", 4000)
    client.aetitle = "OTHER"
    client.timeout = 10
    client.retrieve_method = "get"
    client.move_port = 4001
    assert (client.aetitle, client.timeout, client.retrieve_method, client.move_port) == ("OTHER", 10.0, "get", 4001)

    with pytest.raises(ValueError, match="AE title"):
        pmedio.DicomClient("AN AE TITLE THAT IS TOO LONG")
    with pytest.raises(ValueError, match="timeout"):
        pmedio.DicomClient(timeout=0)
    with pytest.raises(ValueError, match="retrieve method"):
        pmedio.DicomClient(retrieve_method="copy")
    with pytest.raises(ValueError, match="port"):
        pmedio.DicomClient(move_port=0)
    with pytest.raises(ValueError, match="verify"):
        pmedio.DicomClient(verify="sometimes")
    with pytest.raises(ValueError, match="given together"):
        pmedio.DicomClient(certificate=tmp_path / "me.crt")
    with pytest.raises(ValueError, match="cannot be read"):
        pmedio.DicomClient(authorities=tmp_path / "nobody.pem")
    with pytest.raises(ValueError):
        client.aetitle = ""
    with pytest.raises(ValueError):
        client.retrieve_method = "copy"
    with pytest.raises(TypeError):
        pmedio.DicomClient("ME", 30.0)   # the settings are keyword arguments


def test_client_from_environment(monkeypatch):
    assert pmedio.DicomClient.from_environment().aetitle == "LIBMEDIO"
    monkeypatch.setenv("MEDIO_DICOM_AETITLE", "FROM-ENV")
    monkeypatch.setenv("MEDIO_DICOM_TIMEOUT", "7.5")
    monkeypatch.setenv("MEDIO_DICOM_RETRIEVE", "get")
    monkeypatch.setenv("MEDIO_DICOM_MOVE_PORT", "4002")
    client = pmedio.DicomClient.from_environment()
    assert (client.aetitle, client.timeout, client.retrieve_method, client.move_port) == ("FROM-ENV", 7.5, "get", 4002)
    monkeypatch.setenv("MEDIO_DICOM_MOVE_PORT", "none")
    with pytest.raises(ValueError, match="MEDIO_DICOM_MOVE_PORT"):
        pmedio.DicomClient.from_environment()


# ---------------------------------------------------------------------------------------------
# the client


def test_echo():
    client = pmedio.DicomClient("WORKSTATION")
    with Archive() as archive:
        assert client.echo(archive.node) is None
        client.echo(pmedio.DicomNode("ARCHIVE", "127.0.0.1", archive.port))
        assert archive.callers == ["WORKSTATION", "WORKSTATION"]
    # nobody listens there now
    with pytest.raises(pmedio.DicomError, match="cannot connect") as error:
        client.echo(archive.node)
    assert isinstance(error.value, OSError)
    with pytest.raises(ValueError, match="is no node"):
        client.echo("nowhere")
    with pytest.raises(TypeError):
        client.echo(104)


def test_host_names_from_threads():
    """Nodes are given by the names of their hosts as well. The interpreter has no
    application object of Qt, which Qt mentions when it looks a name up for the first
    time: the message is kept away, also when several threads connect at once."""
    import subprocess
    import sys
    code = """
import threading
import pmedio

errors = []

def echo():
    try:
        pmedio.DicomClient(timeout=10).echo("PACS@localhost:%d")
    except pmedio.DicomError as error:
        errors.append(str(error))

threads = [threading.Thread(target=echo) for _ in range(8)]
for thread in threads:
    thread.start()
for thread in threads:
    thread.join()
assert len(errors) == 8 and all("cannot connect" in error for error in errors), errors
""" % free_port()
    done = subprocess.run([sys.executable, "-c", code], capture_output=True, timeout=120)
    assert done.returncode == 0, done.stderr.decode(errors="replace")
    assert done.stderr == b""


def test_send(tmp_path):
    client = pmedio.DicomClient()
    series = FIXTURE_DIR / "series" / "pet-oblique"
    originals = datasets_of("pet-oblique")
    with Archive() as archive:
        # the directory of a series
        sent = client.send(archive.node, series)
        assert sent == [str(path) for path in sorted(series.iterdir())]
        assert client.warnings == []
        assert len(archive.stored) == len(originals) == 8
        for stored, original in zip(archive.stored, originals):
            assert same_image(stored, original)
        # a file, and some files
        archive.stored.clear()
        files = sorted((FIXTURE_DIR / "series" / "intercepts").iterdir())
        assert client.send(archive.node, str(files[0])) == [str(files[0])]
        assert client.send(archive.node, files[1:]) == [str(path) for path in files[1:]]
        assert [ds.SOPInstanceUID for ds in archive.stored] == [ds.SOPInstanceUID for ds in datasets_of("intercepts")]

        # what cannot be sent
        with pytest.raises(pmedio.DicomError, match="there is no such file or directory"):
            client.send(archive.node, tmp_path / "nothing")
        with pytest.raises(pmedio.DicomError):
            client.send(archive.node, [files[0], FIXTURE_DIR / "not-dicom.bin"])
        assert len(archive.stored) == 3


def test_find():
    client = pmedio.DicomClient()
    with Archive(datasets_of("pet-oblique", "intercepts", "ct-tilted")) as archive:
        studies = client.find(archive.node, PatientID=None, PatientName=None, StudyInstanceUID=None)
        assert studies == [{"QueryRetrieveLevel": "STUDY", "PatientID": "TEST-0002", "PatientName": "Series^Test",
                            "StudyInstanceUID": STUDY}]
        # the series of the study: keys as a dict and as keyword arguments, values as they are in the attributes
        series = client.find(archive.node, "series", {"StudyInstanceUID": STUDY, "Modality": None}, SeriesInstanceUID=None,
                             SeriesNumber=None, NumberOfSeriesRelatedInstances=None)
        assert sorted(match["SeriesInstanceUID"] for match in series) == sorted(SERIES.values())
        by_uid = dict((match["SeriesInstanceUID"], match) for match in series)
        assert by_uid[SERIES["pet-oblique"]]["Modality"] == "PT"
        assert by_uid[SERIES["pet-oblique"]]["SeriesNumber"] == 1
        assert by_uid[SERIES["pet-oblique"]]["NumberOfSeriesRelatedInstances"] == 8
        assert by_uid[SERIES["intercepts"]]["NumberOfSeriesRelatedInstances"] == 3
        # a key with a value has to match
        assert [match["SeriesInstanceUID"] for match in
                client.find(archive.node, level="series", StudyInstanceUID=STUDY, Modality="PT", SeriesInstanceUID=None)] \
            == [SERIES["pet-oblique"]]
        images = client.find(archive.node, "image", StudyInstanceUID=STUDY, SeriesInstanceUID=SERIES["intercepts"],
                             SOPInstanceUID=None)
        assert sorted(match["SOPInstanceUID"] for match in images) == sorted(ds.SOPInstanceUID for ds in datasets_of("intercepts"))
        # the first matches only, and no match
        assert len(client.find(archive.node, "series", StudyInstanceUID=STUDY, SeriesInstanceUID=None, limit=1)) == 1
        assert client.find(archive.node, PatientID="NOBODY") == []

        with pytest.raises(ValueError, match="level"):
            client.find(archive.node, "patient")
        with pytest.raises(pmedio.DicomError, match="NoSuchKeyword cannot be a key of a query"):
            client.find(archive.node, NoSuchKeyword="1")
        with pytest.raises(TypeError):
            client.find(archive.node, "study", ["PatientID"])


@pytest.mark.parametrize("method", ["auto", "get", "move"])
def test_retrieve(tmp_path, method):
    port = free_port()
    client = pmedio.DicomClient(retrieve_method=method, move_port=port)
    with Archive(datasets_of("pet-oblique", "intercepts", "ct-tilted"), move_port=port) as archive:
        # a series, as a match of a query
        match = client.find(archive.node, "series", StudyInstanceUID=STUDY, Modality="PT", SeriesInstanceUID=None)[0]
        directories = client.retrieve(archive.node, match, tmp_path / "series")
        assert directories == [str(tmp_path / "series" / STUDY / SERIES["pet-oblique"])]
        check_files(tmp_path / "series", client.retrieved_files, datasets_of("pet-oblique"))
        # ... which is read like the directory it came from
        image = pmedio.load(directories[0])
        reference = pmedio.load(FIXTURE_DIR / "series" / "pet-oblique")
        assert np.array_equal(image.data, reference.data) and np.array_equal(image.affine, reference.affine)

        # an image by its UIDs, and the study by its UID
        one = datasets_of("intercepts")[1]
        client.retrieve(archive.node, (STUDY, one.SeriesInstanceUID, one.SOPInstanceUID), tmp_path / "image")
        check_files(tmp_path / "image", client.retrieved_files, [one])
        directories = client.retrieve(archive.node, STUDY, tmp_path / "study")
        assert sorted(directories) == sorted(str(tmp_path / "study" / STUDY / uid) for uid in SERIES.values())
        check_files(tmp_path / "study", client.retrieved_files, archive.datasets)

        # what the archive does not have: nothing is left
        with pytest.raises(pmedio.DicomError, match="it has none with these UIDs"):
            client.retrieve(archive.node, {"StudyInstanceUID": STUDY, "SeriesInstanceUID": STUDY + ".99"}, tmp_path / "nothing")
        assert client.retrieved_files == [] and not (tmp_path / "nothing").exists()
        with pytest.raises(pmedio.DicomError, match="needs the Study Instance UID"):
            client.retrieve(archive.node, {"SeriesInstanceUID": STUDY + ".1"}, tmp_path / "nothing")
        with pytest.raises(TypeError):
            client.retrieve(archive.node, 5, tmp_path / "nothing")


def test_retrieve_without_get(tmp_path):
    """An archive that offers C-MOVE only: the automatic method takes it."""
    port = free_port()
    with Archive(datasets_of("intercepts"), move_port=port, get=False) as archive:
        client = pmedio.DicomClient(move_port=port)
        directories = client.retrieve(archive.node, (STUDY, SERIES["intercepts"]), tmp_path)
        assert len(directories) == 1
        check_files(tmp_path, client.retrieved_files, datasets_of("intercepts"))
        with pytest.raises(pmedio.DicomError, match="does not offer retrievals with C-GET"):
            pmedio.DicomClient(retrieve_method="get").retrieve(archive.node, (STUDY, SERIES["intercepts"]), tmp_path / "other")
        # under another AE title the archive does not know where to send
        with pytest.raises(pmedio.DicomError, match="move destination unknown"):
            pmedio.DicomClient("STRANGER", move_port=port).retrieve(archive.node, STUDY, tmp_path / "other")
        assert not (tmp_path / "other").exists()


# ---------------------------------------------------------------------------------------------
# locations


def test_load_location(monkeypatch):
    with Archive(datasets_of("pet-oblique", "intercepts", "ct-tilted")) as archive:
        for name, uid in SERIES.items():
            location = "dicom://%s/%s/%s" % (archive.node, STUDY, uid)
            image = pmedio.load(location)
            reference = pmedio.load(FIXTURE_DIR / "series" / name)
            assert image.format == pmedio.Format.DICOM and image.filename == location
            assert image.data.dtype == reference.data.dtype and np.array_equal(image.data, reference.data)
            assert np.array_equal(image.affine, reference.affine)
            assert image.frame_start == reference.frame_start and image.frame_duration == reference.frame_duration
            assert image.attributes == reference.attributes
        assert archive.callers == ["LIBMEDIO"] * 3

        # the AE title of the environment
        monkeypatch.setenv("MEDIO_DICOM_AETITLE", "FROM-ENV")
        location = "dicom://%s/%s/%s" % (archive.node, STUDY, SERIES["intercepts"])
        with pmedio.open(location) as f:
            assert f.format == pmedio.Format.DICOM and f.filename == location and not f.writable
            assert f.frame_numbers() == [1]
            assert f.read_volume(1).shape == (6, 5, 3)
            assert "'%s'" % location in repr(f)
        assert archive.callers[-1] == "FROM-ENV"

        # a study with several series, a series the archive does not have, and what is no location
        with pytest.raises(OSError, match="the study has 3 series: give one of them"):
            pmedio.load("dicom://%s/%s" % (archive.node, STUDY))
        with pytest.raises(OSError, match="it has none with these UIDs"):
            pmedio.load("dicom://%s/%s/%s.99" % (archive.node, STUDY, STUDY))
        with pytest.raises(OSError, match="is no location of a DICOM node"):
            pmedio.load("dicom://nowhere/1.2.3/1.2.3.4")
        with pytest.raises(OSError, match="the location names the node only"):
            pmedio.open("dicom://" + archive.node)
        monkeypatch.setenv("MEDIO_DICOM_TIMEOUT", "never")
        with pytest.raises(OSError, match="MEDIO_DICOM_TIMEOUT"):
            pmedio.load(location)
    # an archive with one series of the study: the study is that series
    with Archive(datasets_of("ct-tilted")) as archive:
        monkeypatch.delenv("MEDIO_DICOM_TIMEOUT")
        image = pmedio.load("dicom://%s/%s" % (archive.node, STUDY))
        assert np.array_equal(image.data, pmedio.load(FIXTURE_DIR / "series" / "ct-tilted").data)
    with pytest.raises(OSError, match="cannot connect"):
        pmedio.load("dicom://%s/%s/%s" % (archive.node, STUDY, SERIES["ct-tilted"]))


def test_save_location(tmp_path):
    """An image that is saved to a node arrives there as the series that is written into a
    directory: the values pydicom reads from its images are those of the image."""
    reference = pmedio.load(FIXTURE_DIR / "series" / "pet-oblique")
    assert reference.shape == (6, 5, 4, 2)
    with Archive() as archive:
        location = "dicom://" + archive.node
        reference.save(location)
        assert len(archive.stored) == 8
        assert len(set(ds.SeriesInstanceUID for ds in archive.stored)) == 1
        assert len(set(ds.SOPInstanceUID for ds in archive.stored)) == 8
        assert all(ds.Modality == "PT" and ds.StudyInstanceUID == STUDY for ds in archive.stored)
        # the slices by their positions: the values of the image
        written = tmp_path / "written"
        reference.save(written, format=pmedio.Format.DICOM)
        local = sorted((pydicom.dcmread(path) for path in written.iterdir()), key=lambda ds: int(ds.InstanceNumber))
        stored = sorted(archive.stored, key=lambda ds: int(ds.InstanceNumber))
        for sent, received in zip(local, stored):
            assert list(received.ImagePositionPatient) == list(sent.ImagePositionPatient)
            assert float(received.RescaleSlope) == float(sent.RescaleSlope)
            assert np.array_equal(received.pixel_array, sent.pixel_array)
        values = np.stack([ds.pixel_array.astype(np.float64) * float(ds.RescaleSlope) for ds in stored])
        assert values.max() == pytest.approx(float(reference.data.max()), rel=1e-4)

        # with pmedio.create(): sent when the file is closed, not if the block fails
        archive.stored.clear()
        with pmedio.open(FIXTURE_DIR / "series" / "intercepts") as source:
            with pmedio.create(location, like=source) as out:
                assert out.format == pmedio.Format.DICOM and out.filename == location and out.writable
                out.write_volume(source.read_volume(1), 1)
                assert archive.stored == []
            assert len(archive.stored) == 3 and all(ds.Modality == "CT" for ds in archive.stored)
            archive.stored.clear()
            with pytest.raises(RuntimeError, match="stop"):
                with pmedio.create(location, like=source) as out:
                    out.write_volume(source.read_volume(1), 1)
                    raise RuntimeError("stop")
            out = pmedio.create(location, like=source)
            out.write_volume(source.read_volume(1), 1)
            out.abort()
            assert archive.stored == []

        # a node takes DICOM only, and the node itself
        with pytest.raises(ValueError, match="is a DICOM node, which takes DICOM series only"):
            reference.save(location, format=pmedio.Format.NIFTI)
        with pytest.raises(OSError, match="give the location of the node, without UIDs"):
            reference.save(location + "/1.2.3")
    # nobody listens there now: the image is not sent, and that is told
    with pytest.raises(OSError, match="unable to send the series to '%s'.*cannot connect" % location):
        reference.save(location)


# ---------------------------------------------------------------------------------------------
# the server


def send_to(port, datasets, results, title="SCANNER", called="LIBMEDIO", tls=None):
    """Sends images to a node with pynetdicom (in a thread of the test)."""
    ae = AE(ae_title=title)
    ae.add_requested_context(Verification)
    for uid in sorted(set(ds.SOPClassUID for ds in datasets)):
        ae.add_requested_context(uid, NATIVE)
    assoc = ae.associate("127.0.0.1", port, ae_title=called, tls_args=tls)
    results.append(assoc.is_established)
    if assoc.is_established:
        results.append(assoc.send_c_echo().Status)
        for ds in datasets:
            results.append(assoc.send_c_store(ds).Status)
        assoc.release()


def test_server(tmp_path):
    originals = datasets_of("pet-oblique")
    with pmedio.DicomServer("LIBMEDIO", tmp_path / "in") as server:
        assert server.port == 0 and server.aetitle == "LIBMEDIO" and server.directory == str(tmp_path / "in")
        with pytest.raises(pmedio.DicomError, match="does not listen"):
            server.serve(0.1)
        port = server.listen(0, "127.0.0.1")
        assert port == server.port and port > 0
        assert repr(server) == "<pmedio.DicomServer 'LIBMEDIO' at the port %d>" % port
        # no node connects
        assert server.serve(timeout=0.2) is None

        results = []
        sender = threading.Thread(target=send_to, args=(port, originals, results))
        sender.start()
        association = server.serve(timeout=30)
        sender.join(30)
        assert results == [True] + [0] * 9
        assert association is not None and association.error is None
        assert association.aetitle == "SCANNER"
        assert association.series == [str(tmp_path / "in" / STUDY / SERIES["pet-oblique"])]
        check_files(tmp_path / "in", association.files, originals)
        assert repr(association) == "<pmedio.DicomAssociation of 'SCANNER': 8 files>"
        # the series is read like the directory it came from
        image = pmedio.load(association.series[0])
        assert np.array_equal(image.data, pmedio.load(FIXTURE_DIR / "series" / "pet-oblique").data)

        # the associations one after the other: the server is an iterator of them
        results = []
        sender = threading.Thread(target=send_to, args=(port, datasets_of("intercepts"), results))
        sender.start()
        for association in server:
            assert len(association.files) == 3 and association.error is None
            server.close()
        sender.join(30)
        assert server.port == 0
    with pytest.raises(pmedio.DicomError):
        pmedio.DicomServer("LIBMEDIO", tmp_path / "in").listen(0, "not an address")


def test_server_restrictions(tmp_path):
    with pmedio.DicomServer("STORE", tmp_path, callers=["SCANNER"], called_required=True, timeout=10) as server:
        port = server.listen(0, "127.0.0.1")
        for title, called, accepted in (("SCANNER", "STORE", True), ("SOMEONE", "STORE", False), ("SCANNER", "OTHER", False)):
            results = []
            sender = threading.Thread(target=send_to, args=(port, [], results, title, called))
            sender.start()
            association = server.serve(timeout=30)
            sender.join(30)
            assert association is not None
            assert results[0] is accepted
            assert (association.error is None) is accepted
            assert association.files == []
    with pytest.raises(TypeError):
        pmedio.DicomServer("STORE", tmp_path, callers="SCANNER")
    with pytest.raises(ValueError):
        pmedio.DicomServer("AN AE TITLE THAT IS TOO LONG")
    with pytest.raises(ValueError, match="needs its certificate"):
        pmedio.DicomServer("STORE", tmp_path, tls=True)


# ---------------------------------------------------------------------------------------------
# TLS


def server_context(callers=False):
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(TLS_DIR / "node.crt", TLS_DIR / "node.key")
    if callers:
        context.verify_mode = ssl.CERT_REQUIRED
        context.load_verify_locations(cafile=TLS_DIR / "authority.crt")
    return context


@needs_tls
def test_tls_client(tmp_path, monkeypatch):
    originals = datasets_of("intercepts")
    with Archive(originals, ssl_context=server_context()) as archive:
        node = pmedio.DicomNode("dicoms://" + archive.node)
        assert node.tls and node.port == archive.port
        trusting = pmedio.DicomClient(authorities=TLS_DIR / "authority.crt")
        trusting.echo(node)
        trusting.echo(pmedio.DicomNode("ARCHIVE", "127.0.0.1", archive.port, tls=True))
        assert len(trusting.send(node, FIXTURE_DIR / "series" / "intercepts")) == 3
        assert len(trusting.find(node, "series", StudyInstanceUID=STUDY, SeriesInstanceUID=None)) == 1
        trusting.retrieve(node, (STUDY, SERIES["intercepts"]), tmp_path)
        check_files(tmp_path, trusting.retrieved_files, originals)

        # the authorities of the system do not know the one of the tests
        with pytest.raises(pmedio.DicomError, match="the certificate of the node is not accepted"):
            pmedio.DicomClient().echo(node)
        pmedio.DicomClient(verify="none").echo(node)
        # without TLS the node does not answer
        with pytest.raises(pmedio.DicomError):
            pmedio.DicomClient(timeout=10).echo(archive.node)

        # a location with TLS, with the settings of the environment
        location = "dicoms://%s/%s/%s" % (archive.node, STUDY, SERIES["intercepts"])
        with pytest.raises(OSError, match="the certificate of the node is not accepted"):
            pmedio.load(location)
        monkeypatch.setenv("MEDIO_DICOM_TLS_CA", str(TLS_DIR / "authority.crt"))
        assert np.array_equal(pmedio.load(location).data, pmedio.load(FIXTURE_DIR / "series" / "intercepts").data)

    # a node that asks its callers for a certificate
    with Archive(ssl_context=server_context(callers=True)) as archive:
        node = "dicoms://" + archive.node
        with pytest.raises(pmedio.DicomError):
            trusting.echo(node)
        pmedio.DicomClient(authorities=TLS_DIR / "authority.crt", certificate=TLS_DIR / "client.crt",
                           key=TLS_DIR / "client.key").echo(node)


@needs_tls
def test_tls_server(tmp_path):
    originals = datasets_of("intercepts")
    trusting = ssl.create_default_context(ssl.Purpose.SERVER_AUTH, cafile=str(TLS_DIR / "authority.crt"))
    with pmedio.DicomServer("LIBMEDIO", tmp_path, tls=True, certificate=TLS_DIR / "node.crt", key=TLS_DIR / "node.key") as server:
        port = server.listen(0, "127.0.0.1")
        results = []
        sender = threading.Thread(target=send_to, args=(port, originals, results), kwargs={"tls": (trusting, "127.0.0.1")})
        sender.start()
        association = server.serve(timeout=30)
        sender.join(30)
        assert results == [True] + [0] * 4
        assert association is not None and association.error is None
        check_files(tmp_path, association.files, originals)

        # a node without TLS gets no association
        results = []
        sender = threading.Thread(target=send_to, args=(port, [], results))
        sender.start()
        association = server.serve(timeout=30)
        sender.join(30)
        assert results == [False]
        assert association is not None and association.error is not None and association.files == []
