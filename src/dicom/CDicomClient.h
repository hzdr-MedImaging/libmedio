/*
  libmedio - C++ I/O Library for loading/saving medical data formats
             https://github.com/hzdr-MedImaging/libmedio

  Copyright (C) 2004-2026 hzdr.de and contributors

  Licensed under the Apache License, Version 2.0 (the "License");
  you may not use this file except in compliance with the License.
  You may obtain a copy of the License at

    http://www.apache.org/licenses/LICENSE-2.0

  Unless required by applicable law or agreed to in writing, software
  distributed under the License is distributed on an "AS IS" BASIS,
  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
  See the License for the specific language governing permissions and
  limitations under the License.
*/


//! @file CDicomClient.h
//! @brief contains the definition of the class CDicomClient

#ifndef CDICOMCLIENT_H
#define CDICOMCLIENT_H

#include <QString>
#include <QStringList>

#ifndef __MEDIO_PRIVATE__
#include <CDicomNode>
#else
#include <CDicomNode.h>
#endif

class CDicomClientPrivate;

//! @class CDicomClient
//! @brief a DICOM application entity that uses the services of other application
//!        entities of a network (a service class user, SCU), e.g. of a PACS
//!
//! The client talks the DICOM Upper Layer protocol for TCP/IP (PS3.8) and the DICOM
//! message service (PS3.7) itself. For every operation it connects to the node, requests
//! an association, exchanges the messages of the service and releases the association;
//! the methods return when that is done or has failed. No event loop and no threads are
//! needed. See docs/dicom-network.md for what is sent and what is understood.
//!
//! The services of this version:
//! - echo(): the Verification service (C-ECHO), which tells whether a node answers as a
//!   DICOM application entity and accepts the client.
//! - send(): the Storage service (C-STORE), which sends DICOM files to a node, e.g. the
//!   series CDicomFile has written.
//!
//! Network support is an optional feature of the build (CMake option
//! MEDIO_WITH_NETWORK, the module Qt5Network): hasSupport() tells whether this build
//! has it. Without, the class exists and the operations fail with an error() that says so.
//!
//! The connections are not encrypted: use the client only in networks where DICOM is
//! exchanged that way.
//!
//! @code
//! CDicomNode pacs("PACS", "pacs.example.org", 104);
//! CDicomClient client("LIBMEDIO");
//! if(client.echo(pacs) == false)
//!   qWarning() << client.error();
//! @endcode
class CDicomClient
{
  public:
    //! default of the timeout in milliseconds
    static const int DefaultTimeout = 30000;

    //! @param aeTitle the AE title of the client, which the nodes may have to know
    explicit CDicomClient(const QString& aeTitle = QString("LIBMEDIO"));
    ~CDicomClient();

    //! @brief true if this build of libmedio has network support
    static bool hasSupport();

    QString aeTitle() const;
    void setAETitle(const QString& aeTitle);

    //! @brief how long the client waits for a node: for the connection, and for every
    //!        answer; in milliseconds, DefaultTimeout unless set (values below 1 set the default)
    int timeout() const;
    void setTimeout(int msecs);

    //! @brief verify the communication with a node (C-ECHO): connect, request an
    //!        association for the Verification SOP class, send a C-ECHO request, await
    //!        the response and release the association
    //! @return true if the node answered with the status success. false if the client
    //!         or the node is not valid, the node cannot be reached, rejects the
    //!         association or the Verification SOP class, does not answer in time or
    //!         answers with another status; error() says what happened.
    bool echo(const CDicomNode& node);

    //! @brief send DICOM files to a node (C-STORE): a file, or the DICOM files of a
    //!        directory (in the order of their names; its sub directories are not
    //!        searched, a DICOMDIR and files that are no DICOM files are left out; a
    //!        DICOM file that cannot be read is an error)
    //!
    //! All files are read first: nothing is connected if one of them cannot be sent.
    //! Then one association is requested with presentation contexts for the SOP classes
    //! and transfer syntaxes of the files. If the node does not accept the SOP class of
    //! a file in a transfer syntax the file can be sent in, no file is sent. The files
    //! are sent one after the other: in their transfer syntax if the node accepts it,
    //! otherwise converted to explicit or implicit VR little endian (see
    //! docs/dicom-network.md). Sending stops at the first file the node does not store.
    //!
    //! What a node has stored cannot be taken back: sentFiles() gives the files the node
    //! confirmed, also after a failure.
    //! @return true if the node confirmed every file (warnings() gives the files it stored
    //!         with a warning). false if a file cannot be read or sent, the node cannot
    //!         be reached, rejects the association or a SOP class, or does not store a
    //!         file; error() says what happened.
    bool send(const CDicomNode& node, const QString& path);
    //! @brief send the DICOM files of a list to a node, in its order (see above; a file
    //!        of the list that is no DICOM file or a DICOMDIR is an error)
    bool send(const CDicomNode& node, const QStringList& fileNames);

    //! @brief the files the node confirmed in the last send(), in the order they were sent
    QStringList sentFiles() const;
    //! @brief the files of the last send() the node stored with a warning, each as "file
    //!        name: what the status says"
    QStringList warnings() const;

    //! @brief why the last operation failed, with the node; empty if it did not
    QString error() const;

  private:
    CDicomClient(const CDicomClient&);
    CDicomClient& operator=(const CDicomClient&);

    CDicomClientPrivate* m_pData;
};

#endif // CDICOMCLIENT_H
