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

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

#ifndef __MEDIO_PRIVATE__
#include <CDicomNode>
#include <CDicomTls>
#else
#include <CDicomNode.h>
#include <CDicomTls.h>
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
//! - find(): queries of the Query/Retrieve service (C-FIND) for the studies, series and
//!   images a node has, e.g. an archive.
//! - retrieve(): retrievals of that service (C-GET, C-MOVE), which get the images of a
//!   study or series from the node into a directory.
//!
//! Network support is an optional feature of the build (CMake option
//! MEDIO_WITH_NETWORK, the module Qt5Network): hasSupport() tells whether this build
//! has it. Without, the class exists and the operations fail with an error() that says so.
//!
//! The connections to a node are not encrypted, unless the node is one with TLS
//! (CDicomNode::usesTls()): then they are secured with TLS and the settings of setTls().
//! Use nodes without TLS only in networks where DICOM is exchanged that way.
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
    //! default of the port the client listens at while it retrieves with C-MOVE
    static const quint16 DefaultMovePort = 11112;

    //! the levels of a query (Study Root Query/Retrieve Information Model, PS3.4 C.6.2)
    enum Level { Study = 0,   //!< studies, with the attributes of their patient
                 Series,      //!< the series of a study
                 Image        //!< the images (SOP instances) of a series
               };

    //! how retrieve() gets the instances from a node
    enum RetrieveMethod { Automatic = 0,   //!< C-GET if the node offers it, otherwise C-MOVE
                          Get,             //!< C-GET: over the association the client requests
                          Move             //!< C-MOVE: over an association the node requests, see setMovePort()
                        };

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

    //! @brief What the client needs for nodes with TLS: its certificate and key, the
    //!        certificates it trusts and whether it verifies the node (see CDicomTls).
    //!        Without, a node is verified with the certificates the system trusts, and
    //!        the client has no certificate.
    CDicomTls tls() const;
    void setTls(const CDicomTls& tls);

    //! @brief Take the settings the environment gives, as the series of a location are
    //!        retrieved and sent with (see CDicomLocation, CDicomFile): programs that are
    //!        given a location need no options for them. The environment variables:
    //!        - MEDIO_DICOM_AETITLE: the AE title of the client
    //!        - MEDIO_DICOM_TIMEOUT: the timeout in seconds
    //!        - MEDIO_DICOM_RETRIEVE: how images are retrieved: auto, get or move
    //!        - MEDIO_DICOM_MOVE_PORT: the port to listen at during C-MOVE
    //!        - MEDIO_DICOM_TLS_CERT, MEDIO_DICOM_TLS_KEY: the certificate of the client
    //!          and its private key (PEM files)
    //!        - MEDIO_DICOM_TLS_CA: the certificates that are trusted (a PEM file)
    //!        - MEDIO_DICOM_TLS_VERIFY: auto, peer or none (see CDicomTls::PeerVerification)
    //!
    //!        A variable that is not set or empty leaves its setting as it is.
    //! @param error which variable has a value that is not valid
    //! @return false if one has: no setting is changed then
    bool setFromEnvironment(QString* error = NULL);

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

    //! @brief query a node for its studies, the series of a study or the images of a
    //!        series (C-FIND)
    //!
    //! The keys and the matches are JSON objects with the keywords of DICOM elements and
    //! values as DICOM has them, like the section "DICOM" of the header attributes
    //! (docs/dicom.md): text as strings (dates "20261201", times "143000"), numbers,
    //! several values as an array. A key with a value has to match, with the wildcards
    //! and ranges of DICOM ("DOE*", "20261201-", "20261201-20261231"); a key without
    //! value (null or "") is returned with every match. A node only returns the keys
    //! it supports. The series of a study are queried with the Study Instance UID of
    //! the study, the images of a series with that and its Series Instance UID.
    //!
    //! @code
    //! QJsonObject keys;
    //! keys["PatientID"] = "12345";            // has to match
    //! keys["StudyDate"] = "20261201-";        // from that day on
    //! keys["StudyInstanceUID"] = QJsonValue(); // returned
    //! keys["StudyDescription"] = QJsonValue();
    //! QList<QJsonObject> studies;
    //! if(client.find(pacs, CDicomClient::Study, keys, studies))
    //!   ...
    //! @endcode
    //! @param limit the most matches to take, 0: all; the query is cancelled when it is reached
    //! @return false if a key is not valid, the node cannot be reached, rejects the
    //!         association, does not offer queries or answers with a failure; error()
    //!         says what happened. A query without matches is a success.
    bool find(const CDicomNode& node, Level level, const QJsonObject& keys, QList<QJsonObject>& matches, int limit = 0);

    //! @brief retrieve the images of a study, a series or one image from a node into a
    //!        directory (C-GET or C-MOVE)
    //!
    //! They are stored as <directory>/<Study Instance UID>/<Series Instance UID>/<SOP
    //! Instance UID>.dcm, as a CDicomServer stores what it receives: the directory of
    //! a series is a series as CDicomFile reads it. retrievedSeries() gives these
    //! directories, retrievedFiles() the files, also after a failure. The directory is
    //! made if it does not exist, and removed again if nothing was stored in it.
    //!
    //! @param match what to retrieve: an object with the StudyInstanceUID (a study),
    //!        also the SeriesInstanceUID (a series) and also the SOPInstanceUID (an
    //!        image), e.g. a match of find() that has these keys; its other keys are
    //!        not used
    //! @return true if the node sent at least one instance and reported no failure, and
    //!         all of them were stored. false otherwise; error() says what happened.
    bool retrieve(const CDicomNode& node, const QJsonObject& match, const QString& directory);

    //! @brief how retrieve() gets the instances; Automatic unless set
    RetrieveMethod retrieveMethod() const;
    void setRetrieveMethod(RetrieveMethod method);

    //! @brief The port the client listens at while it retrieves with C-MOVE: the node
    //!        sends the instances to the application entity with the AE title of the
    //!        client, which has to be entered at the node with the address of this host
    //!        and this port. DefaultMovePort unless set. For a node with TLS the client
    //!        speaks TLS there as well, which needs its certificate (see setTls()).
    quint16 movePort() const;
    void setMovePort(quint16 port);

    //! @brief the files the last retrieve() stored, in the order they arrived
    QStringList retrievedFiles() const;
    //! @brief ... and the directories of their series, each once
    QStringList retrievedSeries() const;

    //! @brief why the last operation failed, with the node; empty if it did not
    QString error() const;

  private:
    CDicomClient(const CDicomClient&);
    CDicomClient& operator=(const CDicomClient&);

    CDicomClientPrivate* m_pData;
};

#endif // CDICOMCLIENT_H
