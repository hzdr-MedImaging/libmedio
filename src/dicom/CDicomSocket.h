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


//! @file CDicomSocket.h
//! @brief the connections of the DICOM network support: TCP sockets, with TLS where Qt
//!        has it (private; only in builds with network support)

#ifndef CDICOMSOCKET_H
#define CDICOMSOCKET_H

#ifdef MEDIO_HAVE_NETWORK

#include <QString>
#include <QTcpServer>
#include <QTcpSocket>

#ifndef QT_NO_SSL
#include <QSslConfiguration>
#endif

#include "CDicomNode.h"
#include "CDicomTls.h"

namespace DicomSocket {

//! @brief true if Qt has TLS and found its TLS library
bool hasTls();

//! @brief false with the problem if the files of the settings are not what TLS needs
bool checkTls(const CDicomTls& tls, QString& problem);

//! @brief a socket for a connection to a node: one that can speak TLS where Qt has it
//!        (to be deleted by the caller)
QTcpSocket* create();

//! @brief Connects a socket of create() to a node, with TLS if the node speaks it: the
//!        certificate of the node is verified as the settings say.
//! @return false with the problem; the socket is not connected then
bool connect(QTcpSocket& socket, const CDicomNode& node, const CDicomTls& tls, int timeout, QString& problem);

//! @class Server
//! @brief listens for the connections of nodes, which it gives as sockets that speak TLS
//!        if it was told to
class Server : public QTcpServer
{
  public:
    Server();

    //! @brief speak TLS with the nodes that connect from now on, with these settings
    //! @return false with the problem if there is no TLS or the settings lack what a
    //!         server needs
    bool setEncryption(const CDicomTls& tls, QString& problem);
    //! @brief do not speak TLS (the default)
    void clearEncryption();
    bool isEncrypted() const;

    //! @brief The connection of the node that connected first, after the TLS handshake
    //!        if the server speaks TLS (to be deleted by the caller).
    //! @return NULL with the problem if there is none or the handshake failed
    QTcpSocket* next(int timeout, QString& problem);

  protected:
    void incomingConnection(qintptr handle);

  private:
    bool m_bEncrypted;
#ifndef QT_NO_SSL
    QSslConfiguration m_configuration;
#endif
};

} // namespace DicomSocket

#endif // MEDIO_HAVE_NETWORK

#endif // CDICOMSOCKET_H
