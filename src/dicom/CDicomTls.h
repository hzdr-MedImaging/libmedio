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


//! @file CDicomTls.h
//! @brief contains the definition of the class CDicomTls

#ifndef CDICOMTLS_H
#define CDICOMTLS_H

#include <QByteArray>
#include <QString>

class CDicomTlsPrivate;

//! @class CDicomTls
//! @brief what an application entity needs for connections that are secured with TLS
//!        (PS3.15 annex B): its certificate with the private key, the certificates it
//!        trusts, and whether it verifies the certificate of its peer
//!
//! A client (CDicomClient) connects with TLS to the nodes that speak it
//! (CDicomNode::usesTls()), a server (CDicomServer) accepts connections with TLS if it
//! is told to (CDicomServer::setEncrypted()). TLS 1.2 or later is spoken.
//!
//! - The certificate and its key identify the application entity. A server needs
//!   them. A client needs them for nodes that ask their callers for a certificate, as
//!   many DICOM nodes do, and for retrievals with C-MOVE from a node with TLS, where the
//!   node connects to the client.
//! - The authorities are the certificates that are trusted: those of certificate
//!   authorities, or the certificate of the peer itself if it has signed it itself.
//!   Without, the certificates the system trusts are used.
//! - A client verifies the certificate of the node and that it is one for the host it
//!   connected to. A server does not ask its callers for a certificate, unless
//!   VerifyPeer is set: then a caller without a certificate that is trusted is refused.
//!
//! The files are PEM files. TLS is part of the network support if Qt has it and finds
//! its TLS library (OpenSSL) when the program runs: hasSupport() tells.
//!
//! @code
//! CDicomTls tls;
//! tls.setCertificate("node.crt", "node.key");
//! tls.setAuthoritiesFile("hospital-ca.pem");
//! client.setTls(tls);
//! CDicomNode pacs = CDicomNode::fromString("dicoms://PACS@pacs.example.org:2762");
//! @endcode
class CDicomTls
{
  public:
    //! whether the certificate of the peer is verified
    enum PeerVerification { AutoVerifyPeer = 0,   //!< a client verifies the node, a server does not ask its callers (the default)
                            VerifyPeer,           //!< a server asks its callers for a certificate and verifies it as well
                            VerifyNone            //!< nothing is verified: the connection is encrypted, but the peer can be anyone
                          };

    CDicomTls();
    CDicomTls(const CDicomTls& other);
    CDicomTls& operator=(const CDicomTls& other);
    ~CDicomTls();

    //! @brief true if this build of libmedio has network support with TLS and the TLS
    //!        library was found on this machine
    static bool hasSupport();

    //! @brief the certificate of the application entity and its private key
    //! @param certificateFile a PEM file with the certificate, followed by the
    //!        certificates of the authorities between it and a trusted one, if any
    //! @param keyFile a PEM file with the private key (RSA or EC)
    //! @param passphrase of the key, if it is encrypted
    void setCertificate(const QString& certificateFile, const QString& keyFile, const QByteArray& passphrase = QByteArray());
    QString certificateFile() const;
    QString keyFile() const;
    QByteArray keyPassphrase() const;
    //! @brief true if a certificate was set
    bool hasCertificate() const;

    //! @brief a PEM file with the certificates that are trusted; empty: those of the system
    void setAuthoritiesFile(const QString& fileName);
    QString authoritiesFile() const;

    void setPeerVerification(PeerVerification verification);
    PeerVerification peerVerification() const;

    //! @brief true if the files that were set can be read as what they have to be
    //! @param error which one cannot
    bool isValid(QString* error = NULL) const;

  private:
    CDicomTlsPrivate* m_pData;
};

#endif // CDICOMTLS_H
