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


//! @file CDicomNode.h
//! @brief contains the definition of the class CDicomNode

#ifndef CDICOMNODE_H
#define CDICOMNODE_H

#include <QString>

class CDicomNodePrivate;

//! @class CDicomNode
//! @brief a DICOM application entity of a network: its application entity title (AE
//!        title) and the host and the port it accepts associations at
//!
//! The AE title names the application entity for its peers: 1 to 16 characters without
//! backslash and control characters (see isValidAETitle()); spaces at its ends do not
//! count, upper and lower case do. The host is a name or an IPv4 or IPv6 address. The
//! port registered for DICOM is 104, which is the default; 11112 is the registered
//! alternative for programs that may not use ports below 1024.
//!
//! A node that secures its connections with TLS is marked with setTls(): a client
//! connects to it that way (see CDicomTls). The port registered for DICOM with TLS is
//! 2762.
//!
//! @code
//! CDicomNode pacs("PACS", "pacs.example.org", 104);
//! CDicomNode secure = CDicomNode::fromString("dicoms://PACS@pacs.example.org:2762");
//! @endcode
class CDicomNode
{
  public:
    //! the well known port of the DICOM Upper Layer protocol (PS3.8 9.1.2)
    static const quint16 DefaultPort = 104;
    //! the port registered for the DICOM Upper Layer protocol over TLS
    static const quint16 DefaultTlsPort = 2762;

    CDicomNode();
    CDicomNode(const QString& aeTitle, const QString& host, quint16 port = DefaultPort);
    CDicomNode(const CDicomNode& other);
    CDicomNode& operator=(const CDicomNode& other);
    ~CDicomNode();

    QString aeTitle() const;
    void setAETitle(const QString& aeTitle);
    QString host() const;
    void setHost(const QString& host);
    quint16 port() const;
    void setPort(quint16 port);
    //! @brief true if the node secures its connections with TLS (false unless set)
    bool usesTls() const;
    void setTls(bool tls);

    //! @brief true if the node has a valid AE title, a host and a port other than 0
    //! @param error what is missing or not valid
    bool isValid(QString* error = NULL) const;

    //! @brief true if a text can be an AE title (see above)
    //! @param error why it cannot
    static bool isValidAETitle(const QString& aeTitle, QString* error = NULL);

    //! @brief the node as text: "PACS@pacs.example.org:104" (an IPv6 address in brackets),
    //!        a node with TLS as "dicoms://PACS@pacs.example.org:2762"
    QString toString() const;

    //! @brief the node of a text "<AE title>@<host>" or "<AE title>@<host>:<port>", as
    //!        toString() gives it; without port the node has the DefaultPort. An IPv6
    //!        address with a port is given in brackets ("PACS@[2001:db8::1]:11112").
    //!        The text can start with "dicom://", or with "dicoms://" for a node with
    //!        TLS, which has the DefaultTlsPort without port.
    //! @param ok set to false if the text is no such text (the node returned is not
    //!        valid then), to true otherwise
    static CDicomNode fromString(const QString& text, bool* ok = NULL);

  private:
    CDicomNodePrivate* m_pData;
};

#endif // CDICOMNODE_H
