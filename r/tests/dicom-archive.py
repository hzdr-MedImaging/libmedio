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
"""An archive of pynetdicom for test-dicom-network.R.

    python3 dicom-archive.py <port> <move port> <series directory>... <ready file>

It listens at the port of the loopback interface with the images of the directories,
read with pydicom (those with compressed pixel data without compression), answers
queries of the Study Root model (C-FIND) and sends images over the association (C-GET)
or to the port it knows the node LIBMEDIO at (C-MOVE). When it listens it writes the
ready file: a table of the series it has (directory, UIDs, modality, number of
images), as pydicom reads them. It ends when that file is removed, or after ten minutes.
"""

import os
import sys
import time

from pydicom import dcmread
from pydicom.dataset import Dataset
from pydicom.uid import ExplicitVRLittleEndian, ImplicitVRLittleEndian
from pynetdicom import AE, evt
from pynetdicom.sop_class import (StudyRootQueryRetrieveInformationModelFind, StudyRootQueryRetrieveInformationModelGet,
                                  StudyRootQueryRetrieveInformationModelMove, Verification)

NATIVE = [ExplicitVRLittleEndian, ImplicitVRLittleEndian]
LEVEL = {'STUDY': 'StudyInstanceUID', 'SERIES': 'SeriesInstanceUID', 'IMAGE': 'SOPInstanceUID'}


def main():
    port, move_port = int(sys.argv[1]), int(sys.argv[2])
    directories, ready = sys.argv[3:-1], sys.argv[-1]
    datasets = []
    series = []
    for directory in directories:
        images = []
        for name in sorted(os.listdir(directory)):
            ds = dcmread(os.path.join(directory, name))
            if ds.file_meta.TransferSyntaxUID.is_compressed:
                ds.decompress(generate_instance_uid=False)
            images.append(ds)
        datasets += images
        series.append((os.path.basename(directory), images[0].StudyInstanceUID, images[0].SeriesInstanceUID,
                       images[0].Modality, len(images)))

    def selected(identifier):
        found = []
        for ds in datasets:
            for elem in identifier:
                if elem.keyword in ('QueryRetrieveLevel', 'SpecificCharacterSet') or elem.value in (None, ''):
                    continue
                if str(ds.get(elem.keyword, '')) != str(elem.value):
                    break
            else:
                found.append(ds)
        return found

    def find(event):
        identifier = event.identifier
        unique = LEVEL[identifier.QueryRetrieveLevel]
        seen = set()
        for ds in selected(identifier):
            if ds.get(unique) in seen:
                continue
            seen.add(ds.get(unique))
            match = Dataset()
            match.QueryRetrieveLevel = identifier.QueryRetrieveLevel
            for elem in identifier:
                if elem.keyword in ('QueryRetrieveLevel', 'SpecificCharacterSet'):
                    continue
                if elem.keyword == 'NumberOfSeriesRelatedInstances':
                    match.NumberOfSeriesRelatedInstances = sum(1 for other in datasets
                                                               if other.SeriesInstanceUID == ds.SeriesInstanceUID)
                elif elem.keyword in ds:
                    match[elem.tag] = ds[elem.tag]
                else:
                    setattr(match, elem.keyword, '')
            yield 0xFF00, match

    def get(event):
        instances = selected(event.identifier)
        yield len(instances)
        for ds in instances:
            yield 0xFF00, ds

    def move(event):
        if event.move_destination != 'LIBMEDIO':
            yield None, None
            return
        yield '127.0.0.1', move_port
        instances = selected(event.identifier)
        yield len(instances)
        for ds in instances:
            yield 0xFF00, ds

    ae = AE(ae_title='ARCHIVE')
    ae.add_supported_context(Verification)
    for model in (StudyRootQueryRetrieveInformationModelFind, StudyRootQueryRetrieveInformationModelGet,
                  StudyRootQueryRetrieveInformationModelMove):
        ae.add_supported_context(model)
    for uid in sorted(set(ds.SOPClassUID for ds in datasets)):
        ae.add_supported_context(uid, NATIVE, scu_role=True, scp_role=True)
        ae.add_requested_context(uid, NATIVE)
    server = ae.start_server(('127.0.0.1', port), block=False,
                             evt_handlers=[(evt.EVT_C_FIND, find), (evt.EVT_C_GET, get), (evt.EVT_C_MOVE, move)])
    with open(ready + '.tmp', 'w') as f:
        f.write('Directory\tStudyInstanceUID\tSeriesInstanceUID\tModality\tImages\n')
        for line in series:
            f.write('\t'.join(str(value) for value in line) + '\n')
    os.replace(ready + '.tmp', ready)

    start = time.time()
    while os.path.exists(ready) and time.time() - start < 600:
        time.sleep(0.2)
    server.shutdown()


if __name__ == '__main__':
    main()
