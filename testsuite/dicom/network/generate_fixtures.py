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
"""Generates conversations.json, the PDUs of conversations of two DICOM application
entities, for the tests of the network protocol of libmedio
(testsuite/dicom/testDicomNetwork.cpp).

    python3 generate_fixtures.py [output directory]     # default: this directory

Needs pynetdicom with pydicom, and pylibjpeg with pylibjpeg-libjpeg, with which
pydicom decodes JPEG Lossless (the versions the CI installs, see
.github/workflows/ci.yml). Both application entities of a conversation are those of
pynetdicom, which talk to each other over the loopback interface (127.0.0.1, a free
port): what the requestor of the association sends and receives is recorded, and
decoded again with pynetdicom. Nothing leaves the machine, and no patient data is
involved: all values are made up. Regenerated with the same versions the file is
identical.

The files sent with C-STORE are those of ../data (see its generate_fixtures.py);
"stored_files" of conversations.json names the files of a conversation in the order
they were sent, "archive_files" the files of the archive of the queries and retrievals,
and "instances" gives for each of these files the UIDs pydicom reads from it: of its
SOP class and instance, its study and its series.

A conversation of conversations.json has the PDUs in the order of their exchange:
"from" (requestor or acceptor of the association), "type", "hex" (the bytes of the
PDU) and "fields", what pynetdicom reads from the PDU:

  A-ASSOCIATE-RQ, -AC   AE titles, application context, presentation contexts, and of the
                        user information the maximum length, the implementation class UID
                        and version name, the role selections and the types of the other
                        sub-items
  A-ASSOCIATE-RJ        result, source, reason
  A-ABORT               source, reason
  P-DATA-TF             the presentation data values: context ID, command or data set,
                        last fragment, number of bytes; for the last fragment of a
                        command the elements of the whole command set ("command_set"), and
                        for the last fragment of a data set its length
                        ("data_set_length") and, for the identifiers of queries and
                        retrievals, its elements ("data_set")

The conversations:
  echo             C-ECHO: association, request, response with the status success, release
  echo-refused     ... answered with the status "refused: SOP class not supported"
  echo-aborted     ... where the acceptor aborts the association instead of answering
  rejected-called  the acceptor does not know the called AE title: A-ASSOCIATE-RJ
  rejected-calling the acceptor does not know the calling AE title: A-ASSOCIATE-RJ
  no-verification  the acceptor does not support the Verification SOP class: the
                   presentation context is rejected, the requestor (pynetdicom) aborts
  negotiation      several presentation contexts, of which some are rejected, role
                   selection and other sub-items of the user information; released
  find             C-FIND with small PDUs: the command sets and data sets of the request
                   and of three responses are sent in several fragments

C-STORE; the requestor proposes for a file the presentation contexts libmedio proposes
(the transfer syntax of the file, and explicit and implicit VR little endian for files
that can be converted), with the priority medium:
  store            explicit-le.dcm to an acceptor that takes explicit VR little endian:
                   the data set as it is in the file
  store-implicit   explicit-le.dcm to an acceptor that takes implicit VR only, with PDUs
                   of 256 bytes: pynetdicom converts the data set
  store-rle        rle.dcm to an acceptor that takes RLE Lossless: as it is in the file
  store-decoded    rle.dcm to an acceptor that takes explicit VR little endian only:
                   pydicom decompresses the pixel data
  store-jpeg       series/jpeg-lossless/mr1.dcm, decompressed by pydicom (explicit VR)
  store-jpeg-8bit  series/jpeg-lossless-8bit/image.dcm, decompressed by pydicom, to an
                   acceptor that takes implicit VR only
  store-jpeg-frames  series/jpeg-lossless-frames/a.dcm, a multi-frame image, decompressed
                   by pydicom, with PDUs of 512 bytes
  store-series     files of two SOP classes and transfer syntaxes over one association:
                   the acceptor answers with the statuses success, two warnings and
                   "out of resources", after which the requestor sends no more files
                   (the last file of the list is not sent)
  store-refused    the acceptor does not support the SOP class of the file: the
                   presentation context is rejected and the association released

Queries and retrievals (Study Root Query/Retrieve Information Model); the requestor
proposes what libmedio proposes, the acceptor is a small archive with the files of
"archive_files":
  find-study       C-FIND for the studies of a patient whose name has an umlaut
                   (ISO_IR 100), with a range of dates: one match
  find-series      C-FIND for the series of a study, to an acceptor that takes implicit
                   VR only: three matches
  find-nothing     C-FIND without a match
  find-cancelled   C-FIND that the requestor cancels after the first match (C-CANCEL)
  find-failed      C-FIND that the acceptor answers with "out of resources"
  get              C-GET of a series: the acceptor sends its three images over the
                   association, for which the requestor proposes the storage SOP
                   classes with itself as their provider (SCP/SCU role selection)
  get-nothing      C-GET of a series the archive does not have: no image
  move             C-MOVE of a series to the application entity MOVE-TARGET, which the
                   acceptor sends the images to over an association of its own (not
                   recorded: the destination is another node of pynetdicom)
  move-unknown     C-MOVE to a destination the acceptor does not know
"""

import json
import os
import sys
import threading
import time
from io import BytesIO

import pydicom
import pynetdicom
from pydicom import dcmread
from pydicom.dataset import Dataset
from pydicom.uid import (ExplicitVRBigEndian, ExplicitVRLittleEndian, ImplicitVRLittleEndian, JPEG2000Lossless,
                         RLELossless)
from pynetdicom import AE, build_role, evt
from pynetdicom.dsutils import decode
from pynetdicom.pdu import (A_ABORT_RQ, A_ASSOCIATE_AC, A_ASSOCIATE_RJ, A_ASSOCIATE_RQ, A_RELEASE_RP, A_RELEASE_RQ,
                            P_DATA_TF)
from pynetdicom.pdu_primitives import (AsynchronousOperationsWindowNegotiation, SOPClassExtendedNegotiation,
                                       UserIdentityNegotiation)
from pynetdicom.sop_class import (CTImageStorage, MRImageStorage, PositronEmissionTomographyImageStorage,
                                  StudyRootQueryRetrieveInformationModelFind, StudyRootQueryRetrieveInformationModelGet,
                                  StudyRootQueryRetrieveInformationModelMove, Verification)

# the DICOM files of the tests of the file reader
DATA = os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir, 'data')

# made-up UIDs (below the root of pydicom) and names of the two implementations
REQUESTOR_UID = '1.2.826.0.1.3680043.8.498.77.1'
REQUESTOR_VERSION = 'REQUESTOR_1'
ACCEPTOR_UID = '1.2.826.0.1.3680043.8.498.77.2'
ACCEPTOR_VERSION = 'ACCEPTOR_1'

PDU_TYPES = {
    0x01: ('A-ASSOCIATE-RQ', A_ASSOCIATE_RQ),
    0x02: ('A-ASSOCIATE-AC', A_ASSOCIATE_AC),
    0x03: ('A-ASSOCIATE-RJ', A_ASSOCIATE_RJ),
    0x04: ('P-DATA-TF', P_DATA_TF),
    0x05: ('A-RELEASE-RQ', A_RELEASE_RQ),
    0x06: ('A-RELEASE-RP', A_RELEASE_RP),
    0x07: ('A-ABORT', A_ABORT_RQ),
}


def text(value):
    """AE titles and UIDs as text."""
    if isinstance(value, bytes):
        value = value.decode('ascii')
    return str(value).strip()


def associate_fields(pdu, request):
    contexts = []
    for item in pdu.presentation_context:
        context = {'id': item.presentation_context_id}
        if request:
            context['abstract_syntax'] = text(item.abstract_syntax)
            context['transfer_syntaxes'] = [text(uid) for uid in item.transfer_syntax]
        else:
            # (the transfer syntax of a context that is not accepted has no meaning)
            context['result'] = item.result
            context['transfer_syntaxes'] = [text(item.transfer_syntax)]
        contexts.append(context)

    user = pdu.user_information
    roles = []
    for uid in sorted(user.role_selection):
        role = user.role_selection[uid]
        roles.append({'sop_class_uid': text(uid), 'scu': bool(role.scu_role), 'scp': bool(role.scp_role)})
    known = (0x51, 0x52, 0x54, 0x55)
    return {
        'protocol_version': pdu.protocol_version,
        'called_ae_title': text(pdu.called_ae_title),
        'calling_ae_title': text(pdu.calling_ae_title),
        'application_context': text(pdu.application_context_name),
        'presentation_contexts': contexts,
        'maximum_length': user.maximum_length,
        'implementation_class_uid': text(user.implementation_class_uid),
        'implementation_version_name': text(user.implementation_version_name),
        'roles': roles,
        'other_items': [{'type': item.item_type, 'hex': item.encode()[4:].hex()}
                        for item in user.user_data if item.item_type not in known],
    }


class Recorder:
    """Records the PDUs an association sends and receives."""

    def __init__(self, decode_data_sets):
        self.pdus = []
        self.command = b''
        self.data_set = b''
        self.decode_data_sets = decode_data_sets
        self.implicit = {}        # presentation context ID -> its transfer syntax is implicit VR
        self.identifier = False   # the data set of the command read last is an identifier

    def handlers(self):
        return [(evt.EVT_DATA_SENT, self.record, ['requestor']), (evt.EVT_DATA_RECV, self.record, ['acceptor'])]

    def record(self, event, sender):
        data = bytes(event.data)
        name, cls = PDU_TYPES[data[0]]
        pdu = cls()
        pdu.decode(data)
        fields = {}
        if name in ('A-ASSOCIATE-RQ', 'A-ASSOCIATE-AC'):
            fields = associate_fields(pdu, name == 'A-ASSOCIATE-RQ')
            if name == 'A-ASSOCIATE-AC':
                for item in pdu.presentation_context:
                    self.implicit[item.presentation_context_id] = (text(item.transfer_syntax) == ImplicitVRLittleEndian)
        elif name == 'A-ASSOCIATE-RJ':
            fields = {'result': pdu.result, 'source': pdu.source, 'reason': pdu.reason_diagnostic}
        elif name == 'A-ABORT':
            fields = {'source': pdu.source, 'reason': pdu.reason_diagnostic}
        elif name == 'P-DATA-TF':
            values = []
            for item in pdu.presentation_data_value_items:
                header = item.presentation_data_value[0]
                fragment = item.presentation_data_value[1:]
                value = {'context_id': item.presentation_context_id, 'command': bool(header & 1),
                         'last': bool(header & 2), 'length': len(fragment)}
                if value['command']:
                    self.command += fragment
                    if value['last']:
                        value['command_set'] = elements(self.command)
                        # (the data sets of C-STORE are instances, the others identifiers)
                        self.identifier = (value['command_set'].get('CommandField', 0) & 0x7FFF) != 0x0001
                        self.command = b''
                else:
                    self.data_set += fragment
                    if value['last']:
                        if self.decode_data_sets and self.identifier:
                            value['data_set'] = elements(self.data_set, self.implicit.get(item.presentation_context_id, True))
                        value['data_set_length'] = len(self.data_set)
                        self.data_set = b''
                values.append(value)
            fields = {'values': values}
        self.pdus.append({'from': sender, 'type': name, 'hex': data.hex(), 'fields': fields})


def elements(data, implicit=True):
    """The elements of a command set or data set in implicit or explicit VR little endian:
    keyword -> value (a number for US and UL, otherwise the text of the value)."""
    ds = decode(BytesIO(data), implicit, True)
    fields = {}
    for elem in ds:
        value = elem.value
        if value is None:
            fields[elem.keyword] = ''
        else:
            fields[elem.keyword] = int(value) if elem.VR in ('US', 'UL') else str(value)
    return fields


def application_entity(title, uid, version, max_pdu):
    ae = AE(ae_title=title)
    ae.implementation_class_uid = uid
    ae.implementation_version_name = version
    ae.maximum_pdu_size = max_pdu
    return ae


def converse(scp, handlers, requested, action, called='ACCEPTOR', max_pdu=16384, ext_neg=None, decode_data_sets=False,
             requestor_handlers=None):
    """A conversation: the PDUs of the association a requestor makes with the acceptor scp."""
    server = scp.start_server(('127.0.0.1', 0), block=False, evt_handlers=handlers)
    try:
        scu = application_entity('REQUESTOR', REQUESTOR_UID, REQUESTOR_VERSION, max_pdu)
        for abstract_syntax, transfer_syntaxes in requested:
            scu.add_requested_context(abstract_syntax, transfer_syntaxes)
        recorder = Recorder(decode_data_sets)
        assoc = scu.associate('127.0.0.1', server.server_address[1], ae_title=called, max_pdu=max_pdu,
                              ext_neg=ext_neg, evt_handlers=recorder.handlers() + (requestor_handlers or []))
        if assoc.is_established:
            action(assoc)
        # the thread of an association that was made ends when all PDUs are exchanged
        if assoc.ident is not None:
            assoc.join(timeout=30)
            if assoc.is_alive():
                raise RuntimeError('the association did not end')
    finally:
        server.shutdown()
    return recorder.pdus


def acceptor(supported, max_pdu=16384):
    scp = application_entity('ACCEPTOR', ACCEPTOR_UID, ACCEPTOR_VERSION, max_pdu)
    for abstract_syntax, transfer_syntaxes in supported:
        scp.add_supported_context(abstract_syntax, transfer_syntaxes)
    return scp


def echo(assoc):
    assoc.send_c_echo()
    if assoc.is_established:
        assoc.release()


def find_identifier(patient, study):
    ds = Dataset()
    ds.QueryRetrieveLevel = 'STUDY'
    ds.PatientName = patient
    ds.PatientID = ''
    ds.StudyInstanceUID = study
    ds.StudyDescription = 'Made-up study ' + (study or '*')
    return ds


def find(assoc):
    responses = assoc.send_c_find(find_identifier('TEST*', ''), StudyRootQueryRetrieveInformationModelFind)
    for _status, _identifier in responses:
        pass
    assoc.release()


def on_find(event):
    for number in (1, 2):
        yield 0xFF00, find_identifier('TEST^PATIENT', '1.2.826.0.1.3680043.8.498.77.9.%d' % number)


def abort_on_echo(event):
    event.assoc.abort()
    return 0x0000


def make_conversations():
    verification = [(Verification, [ImplicitVRLittleEndian])]
    conversations = {}

    conversations['echo'] = converse(acceptor(verification), [(evt.EVT_C_ECHO, lambda event: 0x0000)],
                                     verification, echo)
    conversations['echo-refused'] = converse(acceptor(verification), [(evt.EVT_C_ECHO, lambda event: 0x0122)],
                                             verification, echo)
    conversations['echo-aborted'] = converse(acceptor(verification), [(evt.EVT_C_ECHO, abort_on_echo)],
                                             verification, echo)

    scp = acceptor(verification)
    scp.require_called_aet = True
    conversations['rejected-called'] = converse(scp, [], verification, echo, called='UNKNOWN')

    scp = acceptor(verification)
    scp.require_calling_aet = ['SOMEONE-ELSE']
    conversations['rejected-calling'] = converse(scp, [], verification, echo)

    conversations['no-verification'] = converse(acceptor([(CTImageStorage, [ImplicitVRLittleEndian])]), [],
                                                verification, echo)

    # several presentation contexts: accepted with the second transfer syntax proposed,
    # rejected for their abstract syntax and for their transfer syntaxes
    supported = [(Verification, [ImplicitVRLittleEndian]),
                 (CTImageStorage, [ExplicitVRLittleEndian]),
                 (PositronEmissionTomographyImageStorage, [ExplicitVRBigEndian])]
    requested = [(Verification, [ImplicitVRLittleEndian]),
                 (CTImageStorage, [RLELossless, ExplicitVRLittleEndian, ImplicitVRLittleEndian]),
                 (MRImageStorage, [ExplicitVRLittleEndian, ImplicitVRLittleEndian]),
                 (PositronEmissionTomographyImageStorage, [JPEG2000Lossless, ImplicitVRLittleEndian])]
    scp = acceptor(supported, max_pdu=65536)
    for context in scp.supported_contexts:
        if context.abstract_syntax == CTImageStorage:
            context.scu_role = True
            context.scp_role = True
    asynchronous = AsynchronousOperationsWindowNegotiation()
    asynchronous.maximum_number_operations_invoked = 1
    asynchronous.maximum_number_operations_performed = 1
    extended = SOPClassExtendedNegotiation()
    extended.sop_class_uid = CTImageStorage
    extended.service_class_application_information = b'\x02\x00\x03\x00\x01\x00'
    identity = UserIdentityNegotiation()
    identity.user_identity_type = 1
    identity.primary_field = b'test-user'
    ext_neg = [build_role(CTImageStorage, scu_role=True, scp_role=True), asynchronous, extended, identity]
    conversations['negotiation'] = converse(scp, [], requested, lambda assoc: assoc.release(), max_pdu=32768,
                                            ext_neg=ext_neg)

    model = [(StudyRootQueryRetrieveInformationModelFind, [ImplicitVRLittleEndian])]
    conversations['find'] = converse(acceptor(model, max_pdu=64), [(evt.EVT_C_FIND, on_find)], model, find,
                                     max_pdu=64, decode_data_sets=True)
    return conversations


# the statuses of C-STORE with which a node has stored the instance
STORED = (0x0000, 0xB000, 0xB006, 0xB007)


def decompressed(ds):
    """The data set with its pixel data decompressed by pydicom, as the same SOP instance."""
    ds.decompress(generate_instance_uid=False)
    return ds


def store(files, prepare=None):
    """Sends files until the acceptor does not store one, then releases the association."""
    def action(assoc):
        for name in files:
            ds = dcmread(os.path.join(DATA, *name.split('/')))
            if prepare is not None:
                ds = prepare(ds)
            status = assoc.send_c_store(ds, msg_id=files.index(name) + 1, priority=0)
            if 'Status' not in status or status.Status not in STORED:
                break
        if assoc.is_established:
            assoc.release()
    return action


def store_handler(statuses):
    """Answers the C-STORE requests with the statuses of a list, one after the other."""
    answers = list(statuses)

    def on_store(event):
        return answers.pop(0)
    return [(evt.EVT_C_STORE, on_store)]


def make_store_conversations():
    native = [ExplicitVRLittleEndian, ImplicitVRLittleEndian]
    pet = PositronEmissionTomographyImageStorage
    conversations = {}
    files = {}

    def add(name, supported, requested, names, statuses=None, prepare=None, max_pdu=16384, sent=None):
        handlers = store_handler(statuses if statuses is not None else [0x0000] * len(names))
        conversations[name] = converse(acceptor(supported, max_pdu=max_pdu), handlers, requested,
                                       store(names if sent is None else sent, prepare), max_pdu=max_pdu)
        files[name] = names

    add('store', [(pet, native)], [(pet, native)], ['explicit-le.dcm'])
    add('store-implicit', [(pet, [ImplicitVRLittleEndian])], [(pet, native)], ['explicit-le.dcm'], max_pdu=256)
    add('store-rle', [(pet, [RLELossless] + native)], [(pet, [RLELossless]), (pet, native)], ['rle.dcm'])
    add('store-decoded', [(pet, [ExplicitVRLittleEndian])], [(pet, [RLELossless]), (pet, native)], ['rle.dcm'],
        prepare=decompressed)

    name = 'series/jpeg-lossless/mr1.dcm'
    syntax = dcmread(os.path.join(DATA, *name.split('/')), stop_before_pixels=True).file_meta.TransferSyntaxUID
    add('store-jpeg', [(MRImageStorage, [ExplicitVRLittleEndian])], [(MRImageStorage, [syntax]), (MRImageStorage, native)],
        [name], prepare=decompressed)

    name = 'series/jpeg-lossless-8bit/image.dcm'
    ds = dcmread(os.path.join(DATA, *name.split('/')), stop_before_pixels=True)
    add('store-jpeg-8bit', [(ds.SOPClassUID, [ImplicitVRLittleEndian])],
        [(ds.SOPClassUID, [ds.file_meta.TransferSyntaxUID]), (ds.SOPClassUID, native)], [name], prepare=decompressed)

    name = 'series/jpeg-lossless-frames/a.dcm'
    ds = dcmread(os.path.join(DATA, *name.split('/')), stop_before_pixels=True)
    add('store-jpeg-frames', [(ds.SOPClassUID, [ExplicitVRLittleEndian])],
        [(ds.SOPClassUID, [ds.file_meta.TransferSyntaxUID]), (ds.SOPClassUID, native)], [name], prepare=decompressed,
        max_pdu=512)

    # Two SOP classes and two transfer syntaxes each, in the order of the files. The
    # acceptor takes for every context the first transfer syntax proposed. The fourth
    # file is not stored, the fifth one not sent any more.
    names = ['series/intercepts/IM1.dcm', 'series/ct-tilted/slice1.dcm', 'explicit-le.dcm', 'utf8.dcm',
             'implicit-le.dcm']
    requested = [(CTImageStorage, native), (CTImageStorage, [ImplicitVRLittleEndian]),
                 (pet, native), (pet, [ImplicitVRLittleEndian])]
    add('store-series', [(CTImageStorage, native), (pet, native)], requested, names,
        statuses=[0x0000, 0xB000, 0xB007, 0xA700])

    # (pynetdicom would abort the association for the lack of an accepted context: the
    # file is not given to it)
    conversations['store-refused'] = converse(acceptor([(CTImageStorage, native)]), [], [(pet, native)],
                                              lambda assoc: assoc.release())
    files['store-refused'] = ['explicit-le.dcm']
    return conversations, files


# The storage SOP classes and their transfer syntaxes libmedio proposes for C-GET, in its
# order (CDicomQueryUser::storageClasses() and storageSyntaxes()).
GET_STORAGE_CLASSES = [
    '1.2.840.10008.5.1.4.1.1.1', '1.2.840.10008.5.1.4.1.1.1.1', '1.2.840.10008.5.1.4.1.1.2',
    '1.2.840.10008.5.1.4.1.1.2.1', '1.2.840.10008.5.1.4.1.1.2.2', '1.2.840.10008.5.1.4.1.1.4',
    '1.2.840.10008.5.1.4.1.1.4.1', '1.2.840.10008.5.1.4.1.1.4.2', '1.2.840.10008.5.1.4.1.1.4.4',
    '1.2.840.10008.5.1.4.1.1.6.1', '1.2.840.10008.5.1.4.1.1.3.1', '1.2.840.10008.5.1.4.1.1.7',
    '1.2.840.10008.5.1.4.1.1.7.2', '1.2.840.10008.5.1.4.1.1.7.3', '1.2.840.10008.5.1.4.1.1.7.4',
    '1.2.840.10008.5.1.4.1.1.12.1', '1.2.840.10008.5.1.4.1.1.12.2', '1.2.840.10008.5.1.4.1.1.20',
    '1.2.840.10008.5.1.4.1.1.30', '1.2.840.10008.5.1.4.1.1.66', '1.2.840.10008.5.1.4.1.1.66.1',
    '1.2.840.10008.5.1.4.1.1.66.3', '1.2.840.10008.5.1.4.1.1.66.4', '1.2.840.10008.5.1.4.1.1.67',
    '1.2.840.10008.5.1.4.1.1.11.1', '1.2.840.10008.5.1.4.1.1.128', '1.2.840.10008.5.1.4.1.1.130',
    '1.2.840.10008.5.1.4.1.1.128.1', '1.2.840.10008.5.1.4.1.1.88.11', '1.2.840.10008.5.1.4.1.1.88.22',
    '1.2.840.10008.5.1.4.1.1.88.33', '1.2.840.10008.5.1.4.1.1.88.67', '1.2.840.10008.5.1.4.1.1.88.68',
    '1.2.840.10008.5.1.4.1.1.88.59', '1.2.840.10008.5.1.4.1.1.104.1', '1.2.840.10008.5.1.4.1.1.481.1',
    '1.2.840.10008.5.1.4.1.1.481.2', '1.2.840.10008.5.1.4.1.1.481.3', '1.2.840.10008.5.1.4.1.1.481.5',
    '1.2.840.10008.5.1.4.1.1.481.8',
]
GET_STORAGE_SYNTAXES = [ExplicitVRLittleEndian, ImplicitVRLittleEndian, '1.2.840.10008.1.2.4.70', '1.2.840.10008.1.2.4.57',
                        RLELossless]

# the archive of the queries and retrievals: series of the study of the series fixtures
ARCHIVE_FILES = (['series/intercepts/IM%d.dcm' % i for i in (1, 2, 3)] +
                 ['series/ct-tilted/slice%d.dcm' % i for i in (1, 2, 3, 4, 5)] +
                 ['series/pet-oblique/IM%04d.dcm' % i for i in (1, 2, 3, 4, 5, 6, 7, 8)])


def archive():
    return [dcmread(os.path.join(DATA, *name.split('/'))) for name in ARCHIVE_FILES]


def find_matches(identifier):
    """What the archive has for the identifier of a query. It is a simple one: it selects
    by the Study Instance UID only and takes the other keys as those to return, whatever
    their values are (the queries are the subject of the conversations, not its matching)."""
    level = identifier.QueryRetrieveLevel
    unique = {'STUDY': 'StudyInstanceUID', 'SERIES': 'SeriesInstanceUID', 'IMAGE': 'SOPInstanceUID'}[level]
    seen = []
    for ds in archive():
        if ds.get(unique) in seen:
            continue
        if 'StudyInstanceUID' in identifier and identifier.StudyInstanceUID and identifier.StudyInstanceUID != ds.StudyInstanceUID:
            continue
        seen.append(ds.get(unique))
        match = Dataset()
        match.QueryRetrieveLevel = level
        for elem in identifier:
            if elem.keyword in ('QueryRetrieveLevel', 'SpecificCharacterSet'):
                continue
            if elem.keyword in ds:
                match[elem.tag] = ds[elem.tag]
            else:
                setattr(match, elem.keyword, '')
        yield match


def query(keys, level, charset=None):
    ds = Dataset()
    if charset:
        ds.SpecificCharacterSet = charset
    ds.QueryRetrieveLevel = level
    for keyword, value in keys.items():
        setattr(ds, keyword, value)
    return ds


def series_of(identifier):
    return [ds for ds in archive() if ds.SeriesInstanceUID == identifier.get('SeriesInstanceUID')]


def make_query_conversations():
    native = [ExplicitVRLittleEndian, ImplicitVRLittleEndian]
    find = StudyRootQueryRetrieveInformationModelFind
    conversations = {}

    def on_find(event):
        for match in find_matches(event.identifier):
            yield 0xFF00, match

    def do_find(identifier):
        def action(assoc):
            for _status, _identifier in assoc.send_c_find(identifier, find, priority=0):
                pass
            assoc.release()
        return action

    # the studies of a patient: the keys with a value, and those that are returned
    studies = query({'PatientName': 'Müller*', 'PatientID': '', 'StudyDate': '20260101-20261231', 'StudyInstanceUID': '',
                     'StudyDescription': '', 'AccessionNumber': ''}, 'STUDY', charset='ISO_IR 100')
    conversations['find-study'] = converse(acceptor([(find, native)]), [(evt.EVT_C_FIND, on_find)], [(find, native)],
                                           do_find(studies), decode_data_sets=True)

    study = archive()[0].StudyInstanceUID
    series = query({'StudyInstanceUID': study, 'SeriesInstanceUID': '', 'Modality': '', 'SeriesNumber': '',
                    'SeriesDescription': ''}, 'SERIES')
    conversations['find-series'] = converse(acceptor([(find, [ImplicitVRLittleEndian])]), [(evt.EVT_C_FIND, on_find)],
                                            [(find, native)], do_find(series), decode_data_sets=True)

    nothing = query({'StudyInstanceUID': '1.2.826.0.1.3680043.8.498.999', 'SeriesInstanceUID': ''}, 'SERIES')
    conversations['find-nothing'] = converse(acceptor([(find, native)]), [(evt.EVT_C_FIND, on_find)], [(find, native)],
                                             do_find(nothing), decode_data_sets=True)

    # The requestor cancels after the first match; the acceptor has more, and waits for
    # the cancel before it answers that the query is cancelled.
    def on_find_cancelled(event):
        matches = list(find_matches(event.identifier))
        yield 0xFF00, matches[0]
        while not event.is_cancelled:
            time.sleep(0.01)
        yield 0xFE00, None

    def find_and_cancel(assoc):
        context = assoc.accepted_contexts[0].context_id
        cancelled = False
        for status, _identifier in assoc.send_c_find(series, find, msg_id=1, priority=0):
            if status and status.Status in (0xFF00, 0xFF01) and not cancelled:
                assoc.send_c_cancel(1, context)
                cancelled = True
        assoc.release()

    conversations['find-cancelled'] = converse(acceptor([(find, native)]), [(evt.EVT_C_FIND, on_find_cancelled)],
                                               [(find, native)], find_and_cancel, decode_data_sets=True)

    def on_find_failed(event):
        yield 0xA700, None

    conversations['find-failed'] = converse(acceptor([(find, native)]), [(evt.EVT_C_FIND, on_find_failed)], [(find, native)],
                                            do_find(series), decode_data_sets=True)

    # C-GET: the context of the service, then those of the storage SOP classes with the
    # requestor as their provider
    get = StudyRootQueryRetrieveInformationModelGet
    requested = [(get, native)] + [(uid, GET_STORAGE_SYNTAXES) for uid in GET_STORAGE_CLASSES]
    roles = [build_role(uid, scp_role=True) for uid in GET_STORAGE_CLASSES]

    def get_acceptor():
        scp = acceptor([(get, native)])
        for uid in GET_STORAGE_CLASSES:
            scp.add_supported_context(uid, native, scu_role=True, scp_role=True)
        return scp

    def on_get(event):
        instances = series_of(event.identifier)
        yield len(instances)
        for ds in instances:
            yield 0xFF00, ds

    def do_get(identifier):
        def action(assoc):
            for _status, _identifier in assoc.send_c_get(identifier, get, priority=0):
                pass
            assoc.release()
        return action

    stored = [(evt.EVT_C_STORE, lambda event: 0x0000)]
    one = dcmread(os.path.join(DATA, 'series', 'intercepts', 'IM1.dcm'), stop_before_pixels=True)
    wanted = query({'StudyInstanceUID': one.StudyInstanceUID, 'SeriesInstanceUID': one.SeriesInstanceUID}, 'SERIES')
    conversations['get'] = converse(get_acceptor(), [(evt.EVT_C_GET, on_get)], requested, do_get(wanted), ext_neg=roles,
                                    decode_data_sets=True, requestor_handlers=stored)
    unknown = query({'StudyInstanceUID': one.StudyInstanceUID, 'SeriesInstanceUID': '1.2.826.0.1.3680043.8.498.999'}, 'SERIES')
    conversations['get-nothing'] = converse(get_acceptor(), [(evt.EVT_C_GET, on_get)], requested, do_get(unknown), ext_neg=roles,
                                            decode_data_sets=True, requestor_handlers=stored)

    # C-MOVE: the acceptor sends the images to the destination, a third node
    move = StudyRootQueryRetrieveInformationModelMove
    destination = AE(ae_title='MOVE-TARGET')
    for uid in GET_STORAGE_CLASSES:
        destination.add_supported_context(uid, native)
    target = destination.start_server(('127.0.0.1', 0), block=False, evt_handlers=[(evt.EVT_C_STORE, lambda event: 0x0000)])
    try:
        def move_acceptor():
            scp = acceptor([(move, native)])
            for uid in GET_STORAGE_CLASSES:
                scp.add_requested_context(uid, native)
            return scp

        def on_move(event):
            if event.move_destination != 'MOVE-TARGET':
                yield None, None
                return
            yield '127.0.0.1', target.server_address[1]
            instances = series_of(event.identifier)
            yield len(instances)
            for ds in instances:
                yield 0xFF00, ds

        def do_move(name):
            def action(assoc):
                for _status, _identifier in assoc.send_c_move(wanted, name, move, priority=0):
                    pass
                assoc.release()
            return action

        conversations['move'] = converse(move_acceptor(), [(evt.EVT_C_MOVE, on_move)], [(move, native)], do_move('MOVE-TARGET'),
                                         decode_data_sets=True)
        conversations['move-unknown'] = converse(move_acceptor(), [(evt.EVT_C_MOVE, on_move)], [(move, native)],
                                                 do_move('NOBODY'), decode_data_sets=True)
    finally:
        target.shutdown()
    return conversations


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.abspath(__file__))
    os.makedirs(out, exist_ok=True)

    conversations = make_conversations()
    stores, stored_files = make_store_conversations()
    conversations.update(stores)
    conversations.update(make_query_conversations())
    instances = {}
    for names in list(stored_files.values()) + [ARCHIVE_FILES]:
        for name in names:
            ds = dcmread(os.path.join(DATA, *name.split('/')), stop_before_pixels=True)
            # (empty for a UID a file does not have)
            instances[name] = {'sop_class_uid': str(ds.get('SOPClassUID', '')),
                               'sop_instance_uid': str(ds.get('SOPInstanceUID', '')),
                               'study_instance_uid': str(ds.get('StudyInstanceUID', '')),
                               'series_instance_uid': str(ds.get('SeriesInstanceUID', '')),
                               'transfer_syntax_uid': str(ds.file_meta.TransferSyntaxUID)}
    expected = {'generator': 'pynetdicom %s, pydicom %s' % (pynetdicom.__version__, pydicom.__version__),
                'conversations': conversations, 'stored_files': stored_files, 'instances': instances,
                'archive_files': ARCHIVE_FILES}
    with open(os.path.join(out, 'conversations.json'), 'w', encoding='utf-8', newline='\n') as f:
        json.dump(expected, f, indent=1, ensure_ascii=False, sort_keys=True)
        f.write('\n')
    print('wrote conversations.json with %d conversations (%d PDUs) into %s'
          % (len(conversations), sum(len(pdus) for pdus in conversations.values()), out))


if __name__ == '__main__':
    main()
