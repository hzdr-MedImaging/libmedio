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
they were sent, and "instances" gives for each of these files the UIDs pydicom reads
from it: of its SOP class and instance, its study and its series.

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
                        ("data_set_length") and, for C-FIND, its elements ("data_set")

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
"""

import json
import os
import sys
import threading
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
                                  StudyRootQueryRetrieveInformationModelFind, Verification)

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
                        self.command = b''
                else:
                    self.data_set += fragment
                    if value['last']:
                        if self.decode_data_sets:
                            value['data_set'] = elements(self.data_set)
                        value['data_set_length'] = len(self.data_set)
                        self.data_set = b''
                values.append(value)
            fields = {'values': values}
        self.pdus.append({'from': sender, 'type': name, 'hex': data.hex(), 'fields': fields})


def elements(data):
    """The elements of a command set or data set in implicit VR little endian: keyword -> value."""
    ds = decode(BytesIO(data), True, True)
    fields = {}
    for elem in ds:
        value = elem.value
        fields[elem.keyword] = int(value) if elem.VR in ('US', 'UL') else str(value)
    return fields


def application_entity(title, uid, version, max_pdu):
    ae = AE(ae_title=title)
    ae.implementation_class_uid = uid
    ae.implementation_version_name = version
    ae.maximum_pdu_size = max_pdu
    return ae


def converse(scp, handlers, requested, action, called='ACCEPTOR', max_pdu=16384, ext_neg=None, decode_data_sets=False):
    """A conversation: the PDUs of the association a requestor makes with the acceptor scp."""
    server = scp.start_server(('127.0.0.1', 0), block=False, evt_handlers=handlers)
    try:
        scu = application_entity('REQUESTOR', REQUESTOR_UID, REQUESTOR_VERSION, max_pdu)
        for abstract_syntax, transfer_syntaxes in requested:
            scu.add_requested_context(abstract_syntax, transfer_syntaxes)
        recorder = Recorder(decode_data_sets)
        assoc = scu.associate('127.0.0.1', server.server_address[1], ae_title=called, max_pdu=max_pdu,
                              ext_neg=ext_neg, evt_handlers=recorder.handlers())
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


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.abspath(__file__))
    os.makedirs(out, exist_ok=True)

    conversations = make_conversations()
    stores, stored_files = make_store_conversations()
    conversations.update(stores)
    instances = {}
    for names in stored_files.values():
        for name in names:
            ds = dcmread(os.path.join(DATA, *name.split('/')), stop_before_pixels=True)
            # (empty for a UID a file does not have)
            instances[name] = {'sop_class_uid': str(ds.get('SOPClassUID', '')),
                               'sop_instance_uid': str(ds.get('SOPInstanceUID', '')),
                               'study_instance_uid': str(ds.get('StudyInstanceUID', '')),
                               'series_instance_uid': str(ds.get('SeriesInstanceUID', '')),
                               'transfer_syntax_uid': str(ds.file_meta.TransferSyntaxUID)}
    expected = {'generator': 'pynetdicom %s, pydicom %s' % (pynetdicom.__version__, pydicom.__version__),
                'conversations': conversations, 'stored_files': stored_files, 'instances': instances}
    with open(os.path.join(out, 'conversations.json'), 'w', encoding='utf-8', newline='\n') as f:
        json.dump(expected, f, indent=1, ensure_ascii=False, sort_keys=True)
        f.write('\n')
    print('wrote conversations.json with %d conversations (%d PDUs) into %s'
          % (len(conversations), sum(len(pdus) for pdus in conversations.values()), out))


if __name__ == '__main__':
    main()
