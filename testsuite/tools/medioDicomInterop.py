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
"""Tests the command line tool medioDicom, and with it the DICOM network client and
server of libmedio, against pynetdicom: an independent implementation of the protocol
that verifies, accepts and stores what libmedio sends, and sends what libmedio
receives. Where the programs of DCMTK are installed (echoscu, storescu), they send to
libmedio as well.

    python3 medioDicomInterop.py <medioDicom> [<directory of the DICOM fixtures>]

    <medioDicom>   the program, e.g. build/bin/medioDicom-<version>
    <directory>    default: ../dicom/data

Needs pynetdicom and pydicom with numpy, and pylibjpeg with pylibjpeg-libjpeg, with
which pydicom decodes JPEG Lossless. The nodes listen at free ports of the loopback
interface (127.0.0.1): nothing leaves the machine. The files sent are the synthetic
ones of the tests of the file reader (see ../dicom/data/generate_fixtures.py).

Every file is sent to nodes that take different transfer syntaxes: the one of the
file, explicit VR little endian only, implicit VR little endian only. What a node
has stored is compared with what pydicom reads from the file: every element of the
data set, and the values of the pixels.

In the other direction "medioDicom receive" listens at a free port, and pynetdicom
sends it every file in its transfer syntax. The files libmedio stored are read with
pydicom and compared with the files that were sent in the same way, and have to be
where their UIDs say: <Study Instance UID>/<Series Instance UID>/<SOP Instance
UID>.dcm.

An archive of pynetdicom with series of the fixtures answers the queries of
"medioDicom find" (C-FIND) and the retrievals of "medioDicom get" with C-GET and with
C-MOVE: the matches have to be the series pydicom finds in the files, and what is
retrieved the files of the series.

With TLS (where the program has it) the same is done with nodes of pynetdicom that
secure their connections with the TLS of Python, and with the certificates of
testsuite/dicom/network/tls: which nodes the program accepts and which it does not, a
node that asks for a certificate, sending, queries and retrievals with C-GET and with
C-MOVE, and "medioDicom receive --tls" with a client of pynetdicom.

medioConvert, the program next to medioDicom, takes series of the archive as its input
("dicom://ARCHIVE@127.0.0.1:<port>/<study UID>/<series UID>") and a node as its output:
the files it converts from the archive have to be those it converts from the files of
the series, and the node has to receive the series it writes into a directory.

The exit code is 0 if all checks passed.
"""

import fnmatch
import json
import os
import re
import shutil
import signal
import ssl
import subprocess
import sys
import tempfile

import numpy
from pydicom import dcmread
from pydicom.filebase import DicomBytesIO
from pydicom.filewriter import write_dataset
from pydicom.uid import ExplicitVRLittleEndian, ImplicitVRLittleEndian
from pydicom.dataset import Dataset
from pynetdicom import AE, AllStoragePresentationContexts, evt
from pynetdicom.sop_class import (StudyRootQueryRetrieveInformationModelFind, StudyRootQueryRetrieveInformationModelGet,
                                  StudyRootQueryRetrieveInformationModelMove, Verification)

NATIVE = [ExplicitVRLittleEndian, ImplicitVRLittleEndian]
PIXEL_TAGS = (0x7FE00008, 0x7FE00009, 0x7FE00010)
# the offset tables of compressed frames, which decompressed pixel data does not have
OFFSET_TABLE_TAGS = (0x7FE00001, 0x7FE00002)

# file, and whether libmedio sends it to a node that takes explicit VR little endian
# only, and to one that takes implicit VR little endian only: files that can be
# converted or decompressed. A file in implicit VR, the default transfer syntax every
# node has to take, is only sent as it is.
FILES = [
    ('explicit-le.dcm', True, True),
    ('implicit-le.dcm', False, True),
    ('explicit-be.dcm', True, True),
    ('deflated.dcm', True, True),
    ('undefined-length.dcm', True, True),
    ('unknown-sequence.dcm', True, True),
    ('utf8.dcm', True, True),
    ('japanese.dcm', True, True),
    ('rle.dcm', True, True),
    ('jpeg2000.dcm', False, False),
    ('series/ct-tilted/slice1.dcm', False, True),
    ('series/intercepts/IM1.dcm', True, True),
    ('series/enhanced-pet/enhanced-pet.dcm', True, True),
    ('series/enhanced-mr-echoes/deflated.dcm', True, True),
    ('series/legacy-pet/legacy.dcm', True, True),
    ('series/float-timed/float1.dcm', True, True),
    ('series/jpeg-lossless/mr1.dcm', True, True),
    ('series/jpeg-lossless-8bit/image.dcm', True, True),
    ('series/jpeg-lossless-frames/a.dcm', True, True),
    ('series/rle-frames/dose.dcm', True, True),
]

failures = []
checks = 0


def check(condition, what):
    global checks
    checks += 1
    if not condition:
        failures.append(what)
        print('FAILED: ' + what)


class Node:
    """A node of pynetdicom at a free port of the loopback interface."""

    def __init__(self, transfer_syntaxes=None, statuses=None, storage=True, require_called=False, ssl_context=None):
        self.stored = []
        self.statuses = list(statuses) if statuses else []
        self.ae = AE(ae_title='PYNETDICOM')
        self.ae.require_called_aet = require_called
        self.ae.add_supported_context(Verification)
        if storage:
            for context in AllStoragePresentationContexts:
                self.ae.add_supported_context(context.abstract_syntax, transfer_syntaxes or NATIVE)
        self.server = self.ae.start_server(('127.0.0.1', 0), block=False, evt_handlers=[(evt.EVT_C_STORE, self.store)],
                                           ssl_context=ssl_context)
        self.port = self.server.server_address[1]

    def store(self, event):
        status = self.statuses.pop(0) if self.statuses else 0x0000
        if status in (0x0000, 0xB000, 0xB006, 0xB007):
            ds = event.dataset
            ds.file_meta = event.file_meta
            self.stored.append(ds)
        return status

    def name(self, title='PYNETDICOM'):
        return '%s@127.0.0.1:%d' % (title, self.port)

    def __enter__(self):
        return self

    def __exit__(self, *args):
        self.server.shutdown()


def run_in(environment, tool, *arguments):
    """Runs a program with these variables of the environment, and none other of libmedio."""
    variables = dict((name, value) for name, value in os.environ.items() if not name.startswith('MEDIO_DICOM_'))
    variables.update(environment)
    done = subprocess.run([tool] + list(arguments), stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=300, env=variables)
    return done.returncode, done.stdout.decode(errors='replace'), done.stderr.decode(errors='replace')


def dcmtk(name):
    """The program of DCMTK with this name, None if it is not installed. pynetdicom installs
    programs with the names of some of them (echoscu, storescu, ...), which take other
    options and can be the first ones of the search path: a program of DCMTK says that it is."""
    for directory in os.environ.get('PATH', '').split(os.pathsep):
        path = os.path.join(directory, name)
        if not (os.path.isfile(path) and os.access(path, os.X_OK)):
            continue
        try:
            done = subprocess.run([path, '--version'], stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=60)
        except (OSError, subprocess.SubprocessError):
            continue
        if b'dcmtk' in (done.stdout + done.stderr).lower():
            return path
    return None


def run(tool, *arguments):
    process = subprocess.run([tool] + list(arguments), stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=300)
    return process.returncode, process.stdout.decode(errors='replace'), process.stderr.decode(errors='replace')


def defined_lengths(ds):
    """Sequences and items with their lengths, as libmedio encodes a data set it converts."""
    for elem in ds:
        if elem.VR == 'SQ':
            elem.is_undefined_length = False
            for item in elem.value:
                item.is_undefined_length_sequence_item = False
                defined_lengths(item)


def elements(ds):
    """The data set without its pixel data in implicit VR little endian, which holds the
    tags and the values of the elements and nothing of the encoding they came in."""
    copy = ds.copy()
    for tag in PIXEL_TAGS + OFFSET_TABLE_TAGS:
        if tag in copy:
            del copy[tag]
    defined_lengths(copy)
    buffer = DicomBytesIO()
    buffer.is_little_endian = True
    buffer.is_implicit_VR = True
    write_dataset(buffer, copy)
    return buffer.getvalue()


def pixels(ds):
    return ds.pixel_array if any(tag in ds for tag in PIXEL_TAGS) else None


def compare(name, original, stored, what):
    """What a node stored is the SOP instance of the file."""
    check(elements(original) == elements(stored), '%s, %s: the elements of the data set' % (name, what))
    a = pixels(original)
    if a is None:
        check(pixels(stored) is None, '%s, %s: no pixel data' % (name, what))
    elif stored.file_meta.TransferSyntaxUID.is_compressed and stored.file_meta.TransferSyntaxUID.name.startswith('JPEG 2000'):
        # (the JPEG 2000 file of the fixtures holds no image: the bytes of its pixel data)
        check(original.PixelData == stored.PixelData, '%s, %s: the bytes of the pixel data' % (name, what))
    else:
        b = pixels(stored)
        check(b is not None and a.dtype == b.dtype and a.shape == b.shape and numpy.array_equal(a, b),
              '%s, %s: the values of the pixels' % (name, what))


def read(data, name):
    ds = dcmread(os.path.join(data, *name.split('/')), force=True)
    if not hasattr(ds, 'file_meta') or 'TransferSyntaxUID' not in ds.file_meta:
        ds.file_meta.TransferSyntaxUID = ImplicitVRLittleEndian
    return ds


def test_echo(tool):
    with Node() as node:
        code, out, err = run(tool, 'echo', node.name())
        check(code == 0 and out.strip() == node.name() + ' answered' and err == '', 'echo: %r %r %r' % (code, out, err))
    with Node(require_called=True) as node:
        code, out, err = run(tool, 'echo', node.name('SOMEONE-ELSE'))
        check(code == 1 and 'called AE title not recognized' in err, 'echo with a wrong AE title: %r %r' % (code, err))
    with Node() as node:
        pass
    code, out, err = run(tool, 'echo', '-t', '5', node.name())
    check(code == 1 and 'cannot connect' in err, 'echo without a node: %r %r' % (code, err))


def test_files(tool, data):
    for name, explicit, implicit in FILES:
        path = os.path.join(data, *name.split('/'))
        original = read(data, name)
        syntax = original.file_meta.TransferSyntaxUID

        # a node that takes the transfer syntax of the file gets the file as it is
        own = [syntax] if syntax not in NATIVE else []
        with Node(own + NATIVE) as node:
            code, out, err = run(tool, 'send', node.name(), path)
            check(code == 0 and len(node.stored) == 1, '%s as it is: %r %r' % (name, code, err))
            if len(node.stored) == 1:
                stored = node.stored[0]
                if syntax.is_little_endian and not syntax.is_deflated:
                    check(stored.file_meta.TransferSyntaxUID == syntax, '%s as it is: the transfer syntax' % name)
                compare(name, original, stored, 'as it is')

        # nodes that take one transfer syntax only
        for only, convertible in ((ExplicitVRLittleEndian, explicit), (ImplicitVRLittleEndian, implicit)):
            with Node([only]) as node:
                code, out, err = run(tool, 'send', node.name(), path)
                if convertible:
                    check(code == 0 and len(node.stored) == 1, '%s in %s: %r %r' % (name, only.name, code, err))
                    if len(node.stored) == 1:
                        check(node.stored[0].file_meta.TransferSyntaxUID == only, '%s in %s: the transfer syntax' % (name, only.name))
                        compare(name, original, node.stored[0], 'in ' + only.name)
                else:
                    check(code == 1 and not node.stored and 'does not accept the SOP class' in err,
                          '%s in %s is refused: %r %r' % (name, only.name, code, err))


def test_series(tool, data):
    # the files of a directory over one association, in the order of their names
    directory = os.path.join(data, 'series', 'pet-oblique')
    names = sorted(name for name in os.listdir(directory))
    with Node() as node:
        code, out, err = run(tool, 'send', '-v', node.name(), directory)
        check(code == 0 and len(node.stored) == len(names), 'a series: %r %r, %d files' % (code, err, len(node.stored)))
        check(out.count('stored: ') == len(names) and ('has stored %d files' % len(names)) in out, 'a series: %r' % out)
        for name, stored in zip(names, node.stored):
            original = dcmread(os.path.join(directory, name))
            check(original.SOPInstanceUID == stored.SOPInstanceUID, 'a series: the order of %s' % name)
            compare('series/pet-oblique/' + name, original, stored, 'in a series')

    # a node that stores two files, the second one with a warning, and refuses the third one
    paths = [os.path.join(directory, name) for name in names[:4]]
    with Node(statuses=[0x0000, 0xB000, 0xA700]) as node:
        code, out, err = run(tool, 'send', node.name(), *paths)
        check(code == 1 and len(node.stored) == 2, 'a refused file: %r, %d files' % (code, len(node.stored)))
        check('warning: coercion of data elements (0xb000)' in err and 'refused: out of resources (0xa700)' in err and
              '2 of 4 files were stored before' in err and 'has stored 2 files' in err, 'a refused file: %r' % err)

    # a node without the Storage service: nothing is sent
    with Node(storage=False) as node:
        code, out, err = run(tool, 'send', node.name(), directory)
        check(code == 1 and not node.stored and 'does not accept the SOP class' in err, 'no storage: %r %r' % (code, err))


class Receiver:
    """medioDicom receive in a process, at a free port of the loopback interface."""

    def __init__(self, tool, directory, *options):
        self.process = subprocess.Popen([tool, 'receive', '--port', '0', '--address', '127.0.0.1', '--aetitle', 'LIBMEDIO'] +
                                        list(options) + [directory], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        # the first line names the port ("... listens at the port <port>", with TLS: "... with TLS")
        self.first = self.process.stdout.readline().decode(errors='replace')
        found = re.search(r'at the port (\d+)', self.first)
        self.port = int(found.group(1)) if found else 0

    def stop(self):
        """Ends the program as Ctrl-C does; returns its exit code and what it wrote."""
        self.process.send_signal(signal.SIGINT)
        out, err = self.process.communicate(timeout=60)
        return self.process.returncode, self.first + out.decode(errors='replace'), err.decode(errors='replace')


def stored_path(directory, ds):
    return os.path.join(directory, str(ds.get('StudyInstanceUID', '')), str(ds.get('SeriesInstanceUID', '')),
                        str(ds.SOPInstanceUID) + '.dcm')


def files_below(directory):
    return sorted(os.path.join(root, name) for root, _dirs, names in os.walk(directory) for name in names)


def test_receive(tool, data):
    with tempfile.TemporaryDirectory() as directory:
        receiver = Receiver(tool, directory)
        expected = set()

        # a verification
        ae = AE(ae_title='PYNETDICOM')
        ae.add_requested_context(Verification)
        assoc = ae.associate('127.0.0.1', receiver.port, ae_title='LIBMEDIO')
        check(assoc.is_established, 'receive: an association for the verification')
        if assoc.is_established:
            status = assoc.send_c_echo()
            check('Status' in status and status.Status == 0x0000, 'receive: C-ECHO')
            assoc.release()

        # every file in its transfer syntax, over an association of its own
        for name, _explicit, _implicit in FILES:
            original = read(data, name)
            syntax = original.file_meta.TransferSyntaxUID
            readable = not syntax.name.startswith('JPEG 2000')
            complete = 'StudyInstanceUID' in original and 'SeriesInstanceUID' in original
            ae = AE(ae_title='PYNETDICOM')
            ae.add_requested_context(original.SOPClassUID, [syntax])
            assoc = ae.associate('127.0.0.1', receiver.port, ae_title='LIBMEDIO')
            if not readable:
                # A transfer syntax libmedio does not read is not accepted: the association
                # has no presentation context, for which pynetdicom aborts it.
                check(not assoc.accepted_contexts and not assoc.is_rejected,
                      'receive %s: the transfer syntax is not accepted' % name)
                if assoc.is_established:
                    assoc.release()
                continue
            check(assoc.is_established, 'receive %s: an association' % name)
            if not assoc.is_established:
                continue
            check(len(assoc.accepted_contexts) == 1, 'receive %s: the presentation context is accepted' % name)
            if not assoc.accepted_contexts:
                assoc.release()
                continue
            status = assoc.send_c_store(original)
            assoc.release()
            path = stored_path(directory, original)
            if not complete:
                # an instance without the UIDs of its study and series cannot be filed
                check('Status' in status and status.Status == 0xC000, 'receive %s: cannot understand' % name)
                continue
            check('Status' in status and status.Status == 0x0000, 'receive %s: stored (%r)' % (name, status))
            check(os.path.isfile(path), 'receive %s: the file %s' % (name, os.path.relpath(path, directory)))
            if os.path.isfile(path):
                expected.add(path)
                stored = dcmread(path)
                check(stored.file_meta.TransferSyntaxUID == syntax, 'receive %s: the transfer syntax' % name)
                check(stored.file_meta.MediaStorageSOPInstanceUID == original.SOPInstanceUID and
                      stored.file_meta.MediaStorageSOPClassUID == original.SOPClassUID and
                      stored.file_meta.get('SourceApplicationEntityTitle', '') == 'PYNETDICOM',
                      'receive %s: the file meta information' % name)
                compare(name, original, stored, 'received')

        # the programs of DCMTK, where they are installed
        echoscu, storescu = dcmtk('echoscu'), dcmtk('storescu')
        if echoscu and storescu:
            code = subprocess.run([echoscu, '-aec', 'LIBMEDIO', '127.0.0.1', str(receiver.port)],
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=120).returncode
            check(code == 0, 'receive: echoscu of DCMTK')
            # (-xs, -xr: propose JPEG lossless and RLE besides the transfer syntaxes without compression)
            for name, option in (('series/intercepts/IM1.dcm', None), ('series/jpeg-lossless/mr1.dcm', '-xs'),
                                 ('series/rle/pet1.dcm', '-xr'), ('series/ct-tilted/slice2.dcm', None),
                                 ('series/float-timed/float2.dcm', None)):
                path = os.path.join(data, *name.split('/'))
                if not os.path.isfile(path):
                    check(False, 'receive: the file %s of the fixtures' % name)
                    continue
                original = dcmread(path)
                target = stored_path(directory, original)
                if os.path.isfile(target):
                    os.remove(target)
                command = [storescu, '-aec', 'LIBMEDIO'] + ([option] if option else []) + ['127.0.0.1', str(receiver.port), path]
                done = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=120)
                check(done.returncode == 0, 'receive %s from storescu of DCMTK: %r' % (name, done.stderr.decode(errors='replace')))
                check(os.path.isfile(target), 'receive %s from storescu of DCMTK: the file' % name)
                if os.path.isfile(target):
                    expected.add(target)
                    compare(name, original, dcmread(target), 'received from DCMTK')
        else:
            print('the programs of DCMTK are not installed: not tested with them')

        code, out, err = receiver.stop()
        check(code == 0, 'receive: ended with the exit code %r (%r)' % (code, err))
        # nothing but the files of the instances is in the directory
        found = set(files_below(directory))
        check(found == expected, 'receive: the files of the directory (not expected: %r, missing: %r)'
              % (sorted(found - expected), sorted(expected - found)))

    # a receiver that takes one node only
    with tempfile.TemporaryDirectory() as directory:
        receiver = Receiver(tool, directory, '--from', 'SOMEONE-ELSE')
        ae = AE(ae_title='PYNETDICOM')
        ae.add_requested_context(Verification)
        assoc = ae.associate('127.0.0.1', receiver.port, ae_title='LIBMEDIO')
        check(assoc.is_rejected, 'receive: a node that is not accepted is rejected')
        code, out, err = receiver.stop()
        check(code == 0 and 'none of those that are accepted' in err, 'receive: the rejection is told (%r)' % err)


class Archive:
    """An archive of pynetdicom at a free port of the loopback interface: it answers queries
    for the files it has and sends them, over the association (C-GET) or to the node it
    knows as LIBMEDIO (C-MOVE)."""

    LEVEL_KEYS = {'STUDY': 'StudyInstanceUID', 'SERIES': 'SeriesInstanceUID', 'IMAGE': 'SOPInstanceUID'}

    def __init__(self, datasets, services=('find', 'get', 'move'), move_port=0, ssl_context=None, move_tls=None):
        self.datasets = datasets
        self.move_port = move_port
        self.move_tls = move_tls      # how the archive connects to the destination of a C-MOVE
        self.ae = AE(ae_title='ARCHIVE')
        self.ae.add_supported_context(Verification)
        if 'find' in services:
            self.ae.add_supported_context(StudyRootQueryRetrieveInformationModelFind)
        if 'get' in services:
            self.ae.add_supported_context(StudyRootQueryRetrieveInformationModelGet)
        if 'move' in services:
            self.ae.add_supported_context(StudyRootQueryRetrieveInformationModelMove)
        classes = sorted(set(ds.SOPClassUID for ds in datasets))
        for uid in classes:
            # (C-GET: the archive sends over the association of the node; C-MOVE: over its own)
            self.ae.add_supported_context(uid, NATIVE, scu_role=True, scp_role=True)
            self.ae.add_requested_context(uid, NATIVE)
        handlers = [(evt.EVT_C_FIND, self.find), (evt.EVT_C_GET, self.get), (evt.EVT_C_MOVE, self.move)]
        self.server = self.ae.start_server(('127.0.0.1', 0), block=False, evt_handlers=handlers, ssl_context=ssl_context)
        self.port = self.server.server_address[1]

    def name(self):
        return 'ARCHIVE@127.0.0.1:%d' % self.port

    def selected(self, identifier):
        """The files the keys of an identifier match: values with the wildcards of DICOM."""
        found = []
        for ds in self.datasets:
            for elem in identifier:
                if elem.keyword in ('QueryRetrieveLevel', 'SpecificCharacterSet') or elem.value in (None, ''):
                    continue
                if not fnmatch.fnmatchcase(str(ds.get(elem.keyword, '')), str(elem.value)):
                    break
            else:
                found.append(ds)
        return found

    def find(self, event):
        identifier = event.identifier
        unique = self.LEVEL_KEYS[identifier.QueryRetrieveLevel]
        seen = set()
        for ds in self.selected(identifier):
            if ds.get(unique) in seen:
                continue
            seen.add(ds.get(unique))
            match = Dataset()
            match.QueryRetrieveLevel = identifier.QueryRetrieveLevel
            for elem in identifier:
                if elem.keyword in ('QueryRetrieveLevel', 'SpecificCharacterSet'):
                    continue
                if elem.keyword == 'NumberOfSeriesRelatedInstances':
                    match.NumberOfSeriesRelatedInstances = sum(1 for other in self.datasets
                                                               if other.SeriesInstanceUID == ds.SeriesInstanceUID)
                elif elem.keyword in ds:
                    match[elem.tag] = ds[elem.tag]
                else:
                    setattr(match, elem.keyword, '')
            yield 0xFF00, match

    def get(self, event):
        instances = self.selected(event.identifier)
        yield len(instances)
        for ds in instances:
            yield 0xFF00, ds

    def move(self, event):
        if event.move_destination != 'LIBMEDIO' or not self.move_port:
            yield None, None
            return
        if self.move_tls is not None:
            yield '127.0.0.1', self.move_port, {'tls_args': (self.move_tls, '127.0.0.1')}
        else:
            yield '127.0.0.1', self.move_port
        instances = self.selected(event.identifier)
        yield len(instances)
        for ds in instances:
            yield 0xFF00, ds

    def __enter__(self):
        return self

    def __exit__(self, *args):
        self.server.shutdown()


def free_port():
    import socket
    with socket.socket() as s:
        s.bind(('127.0.0.1', 0))
        return s.getsockname()[1]


def check_retrieved(directory, originals, what):
    """What a retrieval stored: the files of the instances, where their UIDs say."""
    expected = set()
    for original in originals:
        path = stored_path(directory, original)
        expected.add(path)
        check(os.path.isfile(path), '%s: the file %s' % (what, os.path.relpath(path, directory)))
        if os.path.isfile(path):
            stored = dcmread(path)
            check(stored.file_meta.get('SourceApplicationEntityTitle', '') == 'ARCHIVE', '%s: the source of the file' % what)
            compare(os.path.basename(path), original, stored, what)
    found = set(files_below(directory))
    check(found == expected, '%s: the files of the directory (not expected: %r, missing: %r)'
          % (what, sorted(found - expected), sorted(expected - found)))


def archive_datasets(data, series_directories=('pet-oblique', 'intercepts', 'ct-tilted', 'jpeg-lossless')):
    """The images of an archive: those of series of the fixtures."""
    datasets = []
    for name in series_directories:
        directory = os.path.join(data, 'series', name)
        # (the archive has its images without compression, as most archives send them)
        for file_name in sorted(os.listdir(directory)):
            ds = dcmread(os.path.join(directory, file_name))
            if ds.file_meta.TransferSyntaxUID.is_compressed:
                ds.decompress(generate_instance_uid=False)
            datasets.append(ds)
    return datasets


def test_archive(tool, data):
    datasets = archive_datasets(data)
    study = datasets[0].StudyInstanceUID
    by_series = {}
    for ds in datasets:
        by_series.setdefault(ds.SeriesInstanceUID, []).append(ds)

    with Archive(datasets) as archive:
        # the studies: one, with the patient of the files
        code, out, err = run(tool, 'find', '--json', archive.name(), 'PatientName', 'PatientID')
        matches = json.loads(out) if code == 0 else []
        check(code == 0 and len(matches) == 1, 'find the studies: %r %r' % (code, err))
        if len(matches) == 1:
            check(matches[0].get('StudyInstanceUID') == study and matches[0].get('PatientID') == datasets[0].PatientID and
                  matches[0].get('PatientName') == str(datasets[0].PatientName), 'find the studies: %r' % matches[0])
        # a patient the archive does not have: no match, which is no failure
        code, out, err = run(tool, 'find', '--json', archive.name(), 'PatientID=NOBODY')
        check(code == 0 and json.loads(out) == [], 'find without a match: %r %r %r' % (code, out, err))

        # the series of the study, with the number of their images
        code, out, err = run(tool, 'find', '--json', '-l', 'series', archive.name(), 'StudyInstanceUID=' + study,
                             'NumberOfSeriesRelatedInstances')
        matches = json.loads(out) if code == 0 else []
        check(code == 0 and len(matches) == len(by_series), 'find the series: %r %r' % (code, err))
        for match in matches:
            instances = by_series.get(match.get('SeriesInstanceUID'), [])
            check(len(instances) > 0 and match.get('Modality') == instances[0].Modality and
                  match.get('NumberOfSeriesRelatedInstances') == len(instances) and
                  match.get('SeriesDescription') == instances[0].get('SeriesDescription', None),
                  'find the series: %r' % match)
        # those of one modality, as a table
        code, out, err = run(tool, 'find', '-l', 'series', archive.name(), 'StudyInstanceUID=' + study, 'Modality=PT')
        lines = out.splitlines()
        pet = [uid for uid, instances in by_series.items() if instances[0].Modality == 'PT']
        check(code == 0 and len(lines) == 1 + len(pet) and lines[0].split('\t')[:3] == ['StudyInstanceUID', 'Modality', 'SeriesInstanceUID'],
              'find the PET series: %r %r' % (code, out))
        # the images of a series
        uid = pet[0]
        code, out, err = run(tool, 'find', '--json', '-l', 'image', archive.name(), 'StudyInstanceUID=' + study,
                             'SeriesInstanceUID=' + uid)
        matches = json.loads(out) if code == 0 else []
        check(code == 0 and sorted(m.get('SOPInstanceUID') for m in matches) == sorted(ds.SOPInstanceUID for ds in by_series[uid]),
              'find the images of a series: %r %r' % (code, err))

        # every series with C-GET, which the archive offers
        for uid, instances in by_series.items():
            with tempfile.TemporaryDirectory() as directory:
                code, out, err = run(tool, 'get', archive.name(), study, uid, directory)
                check(code == 0 and ('has sent %d file' % len(instances)) in out, 'get the series %s: %r %r' % (uid, code, err))
                check_retrieved(directory, instances, 'get the series %s' % uid)
        # an image, and the whole study
        with tempfile.TemporaryDirectory() as directory:
            one = datasets[3]
            code, out, err = run(tool, 'get', '-m', 'get', archive.name(), study, one.SeriesInstanceUID, one.SOPInstanceUID, directory)
            check(code == 0, 'get an image: %r %r' % (code, err))
            check_retrieved(directory, [one], 'get an image')
        with tempfile.TemporaryDirectory() as directory:
            code, out, err = run(tool, 'get', archive.name(), study, directory)
            check(code == 0 and out.count('series: ') == len(by_series), 'get the study: %r %r' % (code, err))
            check_retrieved(directory, datasets, 'get the study')
        # what the archive does not have
        with tempfile.TemporaryDirectory() as directory:
            code, out, err = run(tool, 'get', archive.name(), study, '1.2.826.0.1.3680043.8.498.999', directory)
            check(code == 1 and 'it has none with these UIDs' in err and not files_below(directory), 'get nothing: %r %r' % (code, err))

    # C-MOVE: the archive sends to the port where it knows LIBMEDIO
    port = free_port()
    with Archive(datasets, move_port=port) as archive:
        for uid, instances in list(by_series.items())[:2]:
            with tempfile.TemporaryDirectory() as directory:
                code, out, err = run(tool, 'get', '--method', 'move', '--move-port', str(port), archive.name(), study, uid, directory)
                check(code == 0 and ('has sent %d file' % len(instances)) in out, 'move the series %s: %r %r' % (uid, code, err))
                check_retrieved(directory, instances, 'move the series %s' % uid)
        # under another AE title the archive does not know where to send
        with tempfile.TemporaryDirectory() as directory:
            code, out, err = run(tool, 'get', '-a', 'STRANGER', '-m', 'move', '--move-port', str(port), archive.name(), study, directory)
            check(code == 1 and 'move destination unknown' in err and not files_below(directory), 'move as a stranger: %r %r' % (code, err))

    # an archive that only offers C-MOVE: the automatic method takes it
    port = free_port()
    with Archive(datasets, services=('find', 'move'), move_port=port) as archive:
        uid, instances = list(by_series.items())[0]
        with tempfile.TemporaryDirectory() as directory:
            code, out, err = run(tool, 'get', '--move-port', str(port), archive.name(), study, uid, directory)
            check(code == 0, 'get from an archive with C-MOVE only: %r %r' % (code, err))
            check_retrieved(directory, instances, 'get from an archive with C-MOVE only')
        with tempfile.TemporaryDirectory() as directory:
            code, out, err = run(tool, 'get', '-m', 'get', archive.name(), study, uid, directory)
            check(code == 1 and 'does not offer retrievals with C-GET' in err, 'C-GET from an archive without: %r %r' % (code, err))

    # a node that is no archive
    with Node() as node:
        code, out, err = run(tool, 'find', node.name(), 'PatientID')
        check(code == 1 and 'does not offer queries' in err, 'find at a node without queries: %r %r' % (code, err))
        with tempfile.TemporaryDirectory() as directory:
            code, out, err = run(tool, 'get', node.name(), study, directory)
            check(code == 1 and 'offers no retrievals' in err, 'get at a node without retrievals: %r %r' % (code, err))


def server_context(tls, name='node', key='node', callers=False):
    """The TLS of a node of pynetdicom: its certificate, and whether it asks its callers
    for one the authority of the tests has signed."""
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(os.path.join(tls, name + '.crt'), os.path.join(tls, key + '.key'))
    if callers:
        context.verify_mode = ssl.CERT_REQUIRED
        context.load_verify_locations(cafile=os.path.join(tls, 'authority.crt'))
    return context


def client_context(tls, certificate=None, authority='authority'):
    """The TLS of a client of pynetdicom: what it trusts, and its certificate if it has one."""
    context = ssl.create_default_context(ssl.Purpose.SERVER_AUTH, cafile=os.path.join(tls, authority + '.crt'))
    if certificate:
        context.load_cert_chain(os.path.join(tls, certificate + '.crt'), os.path.join(tls, certificate + '.key'))
    return context


def test_tls(tool, data):
    code, out, err = run(tool, '--help')
    if 'with TLS)' not in out:
        print('the program has no TLS: not tested with TLS')
        return
    tls = os.path.join(os.path.dirname(os.path.abspath(data)), 'network', 'tls')
    if not os.path.isfile(os.path.join(tls, 'authority.crt')):
        check(False, 'the certificates of the tests in %s' % tls)
        return
    authority = os.path.join(tls, 'authority.crt')
    stranger = os.path.join(tls, 'stranger.crt')
    refused = 'the certificate of the node is not accepted'

    # a node with a certificate of the authority
    with Node(ssl_context=server_context(tls)) as node:
        secure = 'dicoms://' + node.name()
        code, out, err = run(tool, 'echo', '--tls', '--ca', authority, node.name())
        check(code == 0 and out.strip() == secure + ' answered', 'TLS: echo with --tls: %r %r %r' % (code, out, err))
        code, out, err = run(tool, 'echo', '--ca', authority, secure)
        check(code == 0, 'TLS: echo to a node given as dicoms://: %r %r' % (code, err))
        code, out, err = run(tool, 'echo', '--ca', authority, 'dicoms://PYNETDICOM@localhost:%d' % node.port)
        check(code == 0, 'TLS: echo to the node by its name: %r %r' % (code, err))
        # the authorities of the system do not know the one of the tests, nor does a stranger
        code, out, err = run(tool, 'echo', '--tls', node.name())
        check(code == 1 and refused in err, 'TLS: a node the system does not trust: %r %r' % (code, err))
        code, out, err = run(tool, 'echo', '--tls', '--ca', stranger, node.name())
        check(code == 1 and refused in err, 'TLS: a node of another authority: %r %r' % (code, err))
        code, out, err = run(tool, 'echo', '--tls', '--insecure', node.name())
        check(code == 0, 'TLS: echo without verification: %r %r' % (code, err))
        # without TLS the node does not answer
        code, out, err = run(tool, 'echo', '-t', '10', node.name())
        check(code == 1, 'TLS: echo without TLS to a node with: %r %r' % (code, err))

        # a series arrives as it does without TLS
        directory = os.path.join(data, 'series', 'pet-oblique')
        originals = [dcmread(os.path.join(directory, name)) for name in sorted(os.listdir(directory))]
        code, out, err = run(tool, 'send', '--tls', '--ca', authority, node.name(), directory)
        check(code == 0 and len(node.stored) == len(originals), 'TLS: send a series: %r %r' % (code, err))
        for original, stored in zip(originals, node.stored):
            compare(str(original.SOPInstanceUID), original, stored, 'sent with TLS')

    # a node with a certificate for another host, and one that has signed its own
    with Node(ssl_context=server_context(tls, name='misnamed')) as node:
        code, out, err = run(tool, 'echo', '--tls', '--ca', authority, node.name())
        check(code == 1 and refused in err, 'TLS: a certificate for another host: %r %r' % (code, err))
        code, out, err = run(tool, 'echo', '--tls', '--insecure', node.name())
        check(code == 0, 'TLS: a certificate for another host, not verified: %r %r' % (code, err))
    with Node(ssl_context=server_context(tls, name='stranger', key='stranger')) as node:
        code, out, err = run(tool, 'echo', '--tls', '--ca', authority, node.name())
        check(code == 1 and refused in err, 'TLS: a certificate nobody has signed: %r %r' % (code, err))
        code, out, err = run(tool, 'echo', '--tls', '--ca', stranger, node.name())
        check(code == 0, 'TLS: a certificate that is trusted itself: %r %r' % (code, err))

    # a node that asks its callers for a certificate
    with Node(ssl_context=server_context(tls, callers=True)) as node:
        code, out, err = run(tool, 'echo', '--tls', '--ca', authority, node.name())
        check(code == 1, 'TLS: a node that asks for a certificate, without one: %r %r' % (code, err))
        code, out, err = run(tool, 'echo', '--tls', '--ca', authority, '--cert', os.path.join(tls, 'client.crt'),
                             '--key', os.path.join(tls, 'client.key'), node.name())
        check(code == 0, 'TLS: a node that asks for a certificate: %r %r' % (code, err))
        code, out, err = run(tool, 'echo', '--tls', '--ca', authority, '--cert', stranger, '--key', os.path.join(tls, 'stranger.key'),
                             node.name())
        check(code == 1, 'TLS: a node that asks for a certificate, with one it does not trust: %r %r' % (code, err))

    # an archive with TLS: queries, C-GET, and C-MOVE, where the archive connects to the
    # program, which then needs a certificate for this host
    datasets = archive_datasets(data, ('intercepts', 'ct-tilted'))
    study = datasets[0].StudyInstanceUID
    by_series = {}
    for ds in datasets:
        by_series.setdefault(ds.SeriesInstanceUID, []).append(ds)
    port = free_port()
    with Archive(datasets, move_port=port, ssl_context=server_context(tls), move_tls=client_context(tls)) as archive:
        options = ['--tls', '--ca', authority]
        code, out, err = run(tool, 'find', '--json', '-l', 'series', *options, archive.name(), 'StudyInstanceUID=' + study)
        matches = json.loads(out) if code == 0 else []
        check(code == 0 and sorted(m.get('SeriesInstanceUID') for m in matches) == sorted(by_series),
              'TLS: find the series: %r %r' % (code, err))
        for uid, instances in by_series.items():
            with tempfile.TemporaryDirectory() as directory:
                code, out, err = run(tool, 'get', '-m', 'get', *options, archive.name(), study, uid, directory)
                check(code == 0, 'TLS: get the series %s: %r %r' % (uid, code, err))
                check_retrieved(directory, instances, 'TLS: get the series %s' % uid)
            with tempfile.TemporaryDirectory() as directory:
                code, out, err = run(tool, 'get', '-m', 'move', '--move-port', str(port), *options,
                                     '--cert', os.path.join(tls, 'node.crt'), '--key', os.path.join(tls, 'node.key'),
                                     archive.name(), study, uid, directory)
                check(code == 0, 'TLS: move the series %s: %r %r' % (uid, code, err))
                check_retrieved(directory, instances, 'TLS: move the series %s' % uid)
        with tempfile.TemporaryDirectory() as directory:
            code, out, err = run(tool, 'get', '-m', 'move', '--move-port', str(port), *options, archive.name(), study, directory)
            check(code == 1 and 'needs the certificate and the key of the client' in err and not files_below(directory),
                  'TLS: move without a certificate: %r %r' % (code, err))

    # medioDicom receive with TLS: a client of pynetdicom that trusts the authority
    node_files = ['--cert', os.path.join(tls, 'node.crt'), '--key', os.path.join(tls, 'node.key')]
    originals = archive_datasets(data, ('intercepts',))
    with tempfile.TemporaryDirectory() as directory:
        receiver = Receiver(tool, directory, '--tls', *node_files)
        check(receiver.first.strip().endswith('with TLS'), 'TLS: receive tells that it speaks TLS (%r)' % receiver.first)
        ae = AE(ae_title='PYNETDICOM')
        ae.add_requested_context(Verification)
        ae.add_requested_context(originals[0].SOPClassUID, NATIVE)
        assoc = ae.associate('127.0.0.1', receiver.port, ae_title='LIBMEDIO', tls_args=(client_context(tls), '127.0.0.1'))
        check(assoc.is_established, 'TLS: receive: an association')
        if assoc.is_established:
            status = assoc.send_c_echo()
            check('Status' in status and status.Status == 0x0000, 'TLS: receive: C-ECHO')
            for original in originals:
                status = assoc.send_c_store(original)
                check('Status' in status and status.Status == 0x0000, 'TLS: receive: C-STORE (%r)' % status)
            assoc.release()
            check_stored = [stored_path(directory, original) for original in originals]
            for original, path in zip(originals, check_stored):
                check(os.path.isfile(path), 'TLS: receive: the file %s' % os.path.relpath(path, directory))
                if os.path.isfile(path):
                    compare(os.path.basename(path), original, dcmread(path), 'received with TLS')
        # a client that trusts another authority, and one without TLS
        ae = AE(ae_title='PYNETDICOM')
        ae.add_requested_context(Verification)
        assoc = ae.associate('127.0.0.1', receiver.port, ae_title='LIBMEDIO',
                             tls_args=(client_context(tls, authority='stranger'), '127.0.0.1'))
        check(not assoc.is_established, 'TLS: receive: a client that does not trust the program')
        assoc = ae.associate('127.0.0.1', receiver.port, ae_title='LIBMEDIO')
        check(not assoc.is_established, 'TLS: receive: a client without TLS')
        code, out, err = receiver.stop()
        check(code == 0, 'TLS: receive ended with the exit code %r (%r)' % (code, err))

    # ... and one that accepts callers with a certificate of the authority only
    with tempfile.TemporaryDirectory() as directory:
        receiver = Receiver(tool, directory, '--tls', '--verify-callers', '--ca', authority, *node_files)
        ae = AE(ae_title='PYNETDICOM')
        ae.add_requested_context(Verification)
        assoc = ae.associate('127.0.0.1', receiver.port, ae_title='LIBMEDIO', tls_args=(client_context(tls), '127.0.0.1'))
        check(not assoc.is_established, 'TLS: receive: a caller without a certificate')
        if assoc.is_established:
            assoc.release()
        assoc = ae.associate('127.0.0.1', receiver.port, ae_title='LIBMEDIO',
                             tls_args=(client_context(tls, certificate='stranger'), '127.0.0.1'))
        check(not assoc.is_established, 'TLS: receive: a caller with a certificate that is not trusted')
        if assoc.is_established:
            assoc.release()
        assoc = ae.associate('127.0.0.1', receiver.port, ae_title='LIBMEDIO',
                             tls_args=(client_context(tls, certificate='client'), '127.0.0.1'))
        check(assoc.is_established, 'TLS: receive: a caller with a certificate of the authority')
        if assoc.is_established:
            status = assoc.send_c_echo()
            check('Status' in status and status.Status == 0x0000, 'TLS: receive: C-ECHO of a caller with a certificate')
            assoc.release()
        code, out, err = receiver.stop()
        check(code == 0, 'TLS: receive for callers with certificates ended with the exit code %r (%r)' % (code, err))


def file_bytes(path):
    with open(path, 'rb') as f:
        return f.read()


def test_locations(tool, data):
    """medioConvert with series of nodes as its input and a node as its output."""
    directory, name = os.path.split(tool)
    convert = os.path.join(directory, name.replace('medioDicom', 'medioConvert'))
    if 'medioDicom' not in name or not os.path.isfile(convert):
        print('medioConvert is not next to %s: locations are not tested' % name)
        return
    tls = os.path.join(os.path.dirname(os.path.abspath(data)), 'network', 'tls')
    has_tls = 'with TLS)' in run(tool, '--help')[1]

    names = ('pet-oblique', 'intercepts', 'ct-tilted')
    datasets = archive_datasets(data, names)
    study = datasets[0].StudyInstanceUID
    series_uid = dict((name, dcmread(os.path.join(data, 'series', name, sorted(os.listdir(os.path.join(data, 'series', name)))[0]),
                                     stop_before_pixels=True).SeriesInstanceUID) for name in names)

    with tempfile.TemporaryDirectory() as work:
        # (the series of nodes are in temporary directories: the program gets a directory
        # of its own for them, so that what it leaves is seen)
        temporary = os.path.join(work, 'tmp')
        os.mkdir(temporary)

        def run_with(environment, *arguments):
            variables = {'TMPDIR': temporary, 'TMP': temporary, 'TEMP': temporary}
            variables.update(environment)
            return run_in(variables, *arguments)

        # what the series of the directories are converted into
        reference = {}
        for name in names:
            reference[name] = os.path.join(work, name + '.nii')
            code, out, err = run_with({}, convert, os.path.join(data, 'series', name), reference[name])
            check(code == 0, 'locations: convert the directory of %s: %r %r' % (name, code, err))

        # the series of the archive: with C-GET, and with C-MOVE to the port the archive knows
        port = free_port()
        with Archive(datasets, move_port=port) as archive:
            for name in names:
                location = 'dicom://%s/%s/%s' % (archive.name(), study, series_uid[name])
                target = os.path.join(work, name + '-get.nii')
                code, out, err = run_with({}, convert, location, target)
                check(code == 0 and os.path.isfile(target) and file_bytes(target) == file_bytes(reference[name]),
                      'locations: convert %s from the archive: %r %r' % (name, code, err))
                target = os.path.join(work, name + '-move.nii')
                code, out, err = run_with({'MEDIO_DICOM_RETRIEVE': 'move', 'MEDIO_DICOM_MOVE_PORT': str(port)}, convert, location, target)
                check(code == 0 and os.path.isfile(target) and file_bytes(target) == file_bytes(reference[name]),
                      'locations: convert %s from the archive with C-MOVE: %r %r' % (name, code, err))
            # under another AE title the archive does not know where to send
            target = os.path.join(work, 'stranger.nii')
            code, out, err = run_with({'MEDIO_DICOM_RETRIEVE': 'move', 'MEDIO_DICOM_MOVE_PORT': str(port),
                                       'MEDIO_DICOM_AETITLE': 'STRANGER'}, convert,
                                      'dicom://%s/%s/%s' % (archive.name(), study, series_uid['intercepts']), target)
            check(code == 1 and 'move destination unknown' in err and not os.path.exists(target),
                  'locations: C-MOVE as a stranger: %r %r' % (code, err))
            # a study with several series is none to convert: the error names them
            code, out, err = run_with({}, convert, 'dicom://%s/%s' % (archive.name(), study), target)
            check(code == 1 and 'the study has 3 series' in err and all(uid in err for uid in series_uid.values()) and
                  not os.path.exists(target), 'locations: a study with several series: %r %r' % (code, err))
            # a series the archive does not have
            code, out, err = run_with({}, convert, 'dicom://%s/%s/1.2.826.0.1.3680043.8.498.999' % (archive.name(), study), target)
            check(code == 1 and 'it has none with these UIDs' in err and not os.path.exists(target),
                  'locations: a series the archive does not have: %r %r' % (code, err))

        # an archive with one series of the study: the study is that series
        with Archive(archive_datasets(data, ('ct-tilted',))) as archive:
            target = os.path.join(work, 'study.nii')
            code, out, err = run_with({}, convert, 'dicom://%s/%s' % (archive.name(), study), target)
            check(code == 0 and os.path.isfile(target) and file_bytes(target) == file_bytes(reference['ct-tilted']),
                  'locations: convert the only series of a study: %r %r' % (code, err))

        # with TLS
        if has_tls:
            with Archive(datasets, ssl_context=server_context(tls)) as archive:
                location = 'dicoms://%s/%s/%s' % (archive.name(), study, series_uid['pet-oblique'])
                target = os.path.join(work, 'tls.nii')
                code, out, err = run_with({'MEDIO_DICOM_TLS_CA': os.path.join(tls, 'authority.crt')}, convert, location, target)
                check(code == 0 and os.path.isfile(target) and file_bytes(target) == file_bytes(reference['pet-oblique']),
                      'locations: convert a series from an archive with TLS: %r %r' % (code, err))
                target = os.path.join(work, 'untrusted.nii')
                code, out, err = run_with({}, convert, location, target)
                check(code == 1 and 'the certificate of the node is not accepted' in err and not os.path.exists(target),
                      'locations: an archive with TLS that is not trusted: %r %r' % (code, err))

        # a node as the output: it receives the series that is written into a directory
        for name in ('pet-oblique', 'ct-tilted'):
            written = os.path.join(work, name + '-written')
            code, out, err = run_with({}, convert, '-f', 'dicom', reference[name], written)
            check(code == 0, 'locations: write the series of %s: %r %r' % (name, code, err))
            expected = sorted((dcmread(os.path.join(written, f)) for f in os.listdir(written)), key=lambda ds: int(ds.InstanceNumber)) \
                if code == 0 else []
            with Node() as node:
                code, out, err = run_with({'MEDIO_DICOM_AETITLE': 'CONVERTER'}, convert, reference[name], 'dicom://' + node.name())
                check(code == 0 and len(node.stored) == len(expected) and len(expected) > 0,
                      'locations: send the series of %s to a node: %r %r (%d of %d images)'
                      % (name, code, err, len(node.stored), len(expected)))
                received = sorted(node.stored, key=lambda ds: int(ds.InstanceNumber))
                check(len(set(ds.SeriesInstanceUID for ds in received)) == 1 and len(set(ds.SOPInstanceUID for ds in received)) ==
                      len(received), 'locations: the images of %s are those of one series' % name)
                for sent, stored in zip(expected, received):
                    same = (stored.SOPClassUID == sent.SOPClassUID and stored.Modality == sent.Modality and
                            stored.StudyInstanceUID == sent.StudyInstanceUID and
                            list(stored.ImagePositionPatient) == list(sent.ImagePositionPatient) and
                            list(stored.ImageOrientationPatient) == list(sent.ImageOrientationPatient) and
                            stored.get('RescaleSlope') == sent.get('RescaleSlope') and
                            stored.get('RescaleIntercept') == sent.get('RescaleIntercept') and
                            numpy.array_equal(stored.pixel_array, sent.pixel_array))
                    check(same, 'locations: the image %s of %s at the node' % (sent.InstanceNumber, name))
        # a node that takes no PET images: nothing arrives
        with Node(storage=False) as node:
            code, out, err = run_with({}, convert, reference['pet-oblique'], 'dicom://' + node.name())
            check(code == 1 and 'unable to send the series' in err and not node.stored,
                  'locations: a node that takes no images: %r %r' % (code, err))

        left = os.listdir(temporary)
        check(not left, 'locations: no temporary directory is left (%r)' % left)


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    tool = sys.argv[1]
    data = sys.argv[2] if len(sys.argv) > 2 else os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir,
                                                               'dicom', 'data')
    test_echo(tool)
    test_files(tool, data)
    test_series(tool, data)
    test_receive(tool, data)
    test_archive(tool, data)
    test_tls(tool, data)
    test_locations(tool, data)
    print('%d checks, %d failed' % (checks, len(failures)))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
