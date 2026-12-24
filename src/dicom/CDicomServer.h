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


//! @file CDicomServer.h
//! @brief contains the definition of the class CDicomServer

#ifndef CDICOMSERVER_H
#define CDICOMSERVER_H

#include <QString>
#include <QStringList>

#ifndef __MEDIO_PRIVATE__
#include <CDicomTls>
#else
#include <CDicomTls.h>
#endif

class CDicomServerPrivate;

//! @class CDicomServer
//! @brief a DICOM application entity that offers services to the other application
//!        entities of a network (a service class provider, SCP): it receives the images
//!        nodes send to it and stores them as DICOM files
//!
//! The server listens at a port and serves the associations nodes request, one after
//! the other: serve() returns when an association has ended. No event loop and no
//! threads are needed; an application that has to serve several nodes at the same time
//! runs servers at several ports, or in threads of its own. See docs/dicom-network.md
//! for what is accepted and how.
//!
//! The services:
//! - Verification (C-ECHO): nodes can verify the communication with the server.
//! - Storage (C-STORE): the SOP instances a node sends are stored in the directory() as
//!   <Study Instance UID>/<Series Instance UID>/<SOP Instance UID>.dcm. The directory of
//!   a series holds complete files only and is a series as CDicomFile reads it. An
//!   instance that is sent again replaces its file. Accepted are the storage SOP
//!   classes of the standard, in the transfer syntaxes libmedio reads.
//!
//! Every node that reaches the port can send images, unless setCallers() and
//! setCalledAETitleRequired() restrict that by the AE titles, which a node states
//! itself: they keep nodes apart, they are no protection. The connections are not
//! encrypted, unless the server is told to secure them with TLS (setEncrypted(),
//! setTls()): then it can also be restricted to callers with a certificate it trusts.
//! Run a server without TLS only in networks where DICOM is exchanged that way.
//!
//! Network support is an optional feature of the build (see CDicomClient): without,
//! listen() fails with an error() that says so.
//!
//! @code
//! CDicomServer server("LIBMEDIO");
//! server.setDirectory("/data/in");
//! if(server.listen(11112) == false)
//!   qFatal("%s", qPrintable(server.error()));
//! while(running) {
//!   if(server.waitForAssociation(500) && server.serve()) {
//!     foreach(const QString& directory, server.receivedSeries())
//!       process(directory);                 // e.g. CMedIODataFactory::create(directory)
//!   }
//! }
//! @endcode
class CDicomServer
{
  public:
    //! the port registered for DICOM that needs no privileges (PS3.8 9.1.2); the well
    //! known port 104 is below 1024, which only privileged programs can listen at
    static const quint16 DefaultPort = 11112;
    //! default of the timeout in milliseconds
    static const int DefaultTimeout = 30000;

    //! @param aeTitle the AE title of the server
    explicit CDicomServer(const QString& aeTitle = QString("LIBMEDIO"));
    //! closes the server
    ~CDicomServer();

    //! @brief true if this build of libmedio has network support
    static bool hasSupport();

    QString aeTitle() const;
    void setAETitle(const QString& aeTitle);

    //! @brief the directory the instances are stored in. It is created when it is
    //!        needed. Without a directory the server only answers verifications.
    QString directory() const;
    void setDirectory(const QString& directory);

    //! @brief how long the server waits for a node within an association: for its
    //!        request, for the rest of a message and for the next message; in
    //!        milliseconds, DefaultTimeout unless set (values below 1 set the default)
    int timeout() const;
    void setTimeout(int msecs);

    //! @brief true: only associations that call the server by its AE title are
    //!        accepted. Default: false, the called AE title is not looked at.
    bool isCalledAETitleRequired() const;
    void setCalledAETitleRequired(bool required);

    //! @brief the AE titles of the nodes whose associations are accepted; empty
    //!        (default): all
    QStringList callers() const;
    void setCallers(const QStringList& aeTitles);

    //! @brief Whether the server secures its connections with TLS (false unless set):
    //!        then only nodes that speak TLS can connect. It needs the certificate and
    //!        the key of setTls(). To be set before listen().
    bool isEncrypted() const;
    void setEncrypted(bool encrypted);
    //! @brief What the server needs for TLS: its certificate and key, and, to accept
    //!        only callers with a certificate it trusts (CDicomTls::VerifyPeer), the
    //!        certificates that are trusted (see CDicomTls).
    CDicomTls tls() const;
    void setTls(const CDicomTls& tls);

    //! @brief listen at a port for the connections of nodes
    //! @param port 0: a free port, which port() gives then
    //! @param address the address of this host to listen at, e.g. "127.0.0.1" for
    //!        nodes of this host only; empty: all addresses
    //! @return false if the server cannot listen (the port is taken, needs privileges,
    //!         the AE title is not valid, the directory cannot be created, the build
    //!         has no network support); error() says why
    bool listen(quint16 port = DefaultPort, const QString& address = QString());
    bool isListening() const;
    //! @brief the port the server listens at, 0 if it does not
    quint16 port() const;
    //! @brief stop listening; an association is not served any more
    void close();

    //! @brief wait until a node has connected
    //! @param msecs how long, -1: without limit
    //! @return true if a connection waits to be served
    bool waitForAssociation(int msecs = -1);

    //! @brief serve the association of the node that connected first, until it ends;
    //!        waits for a node if none has connected yet
    //! @return true if the association was established and the node released it. false
    //!         if the server does not listen, or the association was rejected, aborted
    //!         or lost; error() says why. What was received before is there in both cases.
    bool serve();

    //! @brief of the association served last: the AE title of the node
    QString callingAETitle() const;
    //! @brief ... the files that were stored, in the order they were received
    QStringList receivedFiles() const;
    //! @brief ... and the directories of the series they belong to, each once, in the
    //!        order of their first file. Other files of a series may have been received
    //!        before or may follow in another association: a node decides how it
    //!        distributes the images of a series.
    QStringList receivedSeries() const;

    //! @brief why the last listen() or serve() failed; empty if it did not
    QString error() const;

  private:
    CDicomServer(const CDicomServer&);
    CDicomServer& operator=(const CDicomServer&);

    CDicomServerPrivate* m_pData;
};

#endif // CDICOMSERVER_H
