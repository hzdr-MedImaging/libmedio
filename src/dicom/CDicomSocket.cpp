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


//! @file CDicomSocket.cpp
//! @brief contains the implementation of the connections of the DICOM network support

#include "CDicomSocket.h"

#ifdef MEDIO_HAVE_NETWORK

#include <QCoreApplication>
#include <QFile>
#include <QAtomicPointer>
#include <QElapsedTimer>
#include <QHostAddress>
#include <QHostInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QStringList>

#ifndef QT_NO_SSL
#include <QSslCertificate>
#include <QSslError>
#include <QSslKey>
#include <QSslSocket>
#endif

#ifdef Q_OS_UNIX
#include <sys/types.h>
#include <sys/socket.h>
#include <cstring>
#endif

#include <rtdebug.h>

namespace {

// Qt looks the names of hosts up with threads it ties to the application object. In a
// program without one, as the interpreters of Python and R are, it says once that there
// is none, which does no harm: the names are looked up all the same. This keeps that
// one message away while the first socket of the program connects to a host by its
// name: Qt says it when it sets up its lookup, which it does once. Several threads can
// connect at the same time: the handler of the messages is exchanged once for all of
// them, and put back when the last one is done.
QMutex s_handlerMutex;
int s_handlerUsers = 0;
bool s_lookupDone = false;
QAtomicPointer<void> s_previousHandler;

void lookupMessages(QtMsgType type, const QMessageLogContext& context, const QString& message)
{
  if(type == QtWarningMsg && message.startsWith(QLatin1String("QObject::connect(QObject, ")) &&
     message.contains(QLatin1String("invalid nullptr parameter")))
    return;
  // (every other message goes where it went before)
  const QtMessageHandler previous = reinterpret_cast<QtMessageHandler>(s_previousHandler.loadAcquire());
  if(previous != NULL && previous != lookupMessages)
    previous(type, context, message);
}

class QuietLookup
{
  public:
    explicit QuietLookup(const QString& host)
      : m_installed(false)
    {
      if(QCoreApplication::instance() != NULL || QHostAddress(host).isNull() == false)
        return;
      const QMutexLocker locker(&s_handlerMutex);
      if(s_lookupDone)
        return;
      m_installed = true;
      if(s_handlerUsers++ == 0)
        s_previousHandler.storeRelease(reinterpret_cast<void*>(qInstallMessageHandler(lookupMessages)));
    }
    ~QuietLookup()
    {
      if(m_installed == false)
        return;
      const QMutexLocker locker(&s_handlerMutex);
      if(--s_handlerUsers == 0) {
        qInstallMessageHandler(reinterpret_cast<QtMessageHandler>(s_previousHandler.loadAcquire()));
        s_previousHandler.storeRelease(NULL);
        s_lookupDone = true;
      }
    }

  private:
    bool m_installed;
};

#ifndef QT_NO_SSL
QByteArray contentOf(const QString& fileName, bool& ok)
{
  QFile file(fileName);
  ok = file.open(QIODevice::ReadOnly);
  return ok ? file.readAll() : QByteArray();
}

// the settings as Qt takes them; false with the problem
bool configuration(const CDicomTls& tls, bool server, QSslConfiguration& configuration, QString& problem)
{
  configuration = QSslConfiguration::defaultConfiguration();
  configuration.setProtocol(QSsl::TlsV1_2OrLater);

  bool ok = true;
  if(tls.authoritiesFile().isEmpty() == false) {
    const QList<QSslCertificate> authorities = QSslCertificate::fromData(contentOf(tls.authoritiesFile(), ok), QSsl::Pem);
    if(ok == false) {
      problem = QString("the file %1 cannot be read").arg(tls.authoritiesFile());
      return false;
    }
    if(authorities.isEmpty()) {
      problem = QString("the file %1 holds no certificate (PEM)").arg(tls.authoritiesFile());
      return false;
    }
    configuration.setCaCertificates(authorities);
  }

  if(tls.certificateFile().isEmpty() != tls.keyFile().isEmpty()) {
    problem = tls.keyFile().isEmpty() ? QString("the certificate %1 needs its private key").arg(tls.certificateFile())
                                      : QString("the private key %1 needs its certificate").arg(tls.keyFile());
    return false;
  }
  if(tls.certificateFile().isEmpty() == false) {
    const QList<QSslCertificate> chain = QSslCertificate::fromData(contentOf(tls.certificateFile(), ok), QSsl::Pem);
    if(ok == false) {
      problem = QString("the file %1 cannot be read").arg(tls.certificateFile());
      return false;
    }
    if(chain.isEmpty()) {
      problem = QString("the file %1 holds no certificate (PEM)").arg(tls.certificateFile());
      return false;
    }
    const QByteArray pem = contentOf(tls.keyFile(), ok);
    if(ok == false) {
      problem = QString("the file %1 cannot be read").arg(tls.keyFile());
      return false;
    }
    QSslKey key(pem, QSsl::Rsa, QSsl::Pem, QSsl::PrivateKey, tls.keyPassphrase());
    if(key.isNull())
      key = QSslKey(pem, QSsl::Ec, QSsl::Pem, QSsl::PrivateKey, tls.keyPassphrase());
    if(key.isNull()) {
      problem = QString("the file %1 holds no private key that can be read (PEM, RSA or EC; an encrypted key needs its passphrase)")
                .arg(tls.keyFile());
      return false;
    }
    configuration.setLocalCertificateChain(chain);
    configuration.setPrivateKey(key);
  } else if(server) {
    problem = QString("a server with TLS needs its certificate and the private key");
    return false;
  }

  if(tls.peerVerification() == CDicomTls::VerifyNone)
    configuration.setPeerVerifyMode(QSslSocket::VerifyNone);
  else if(server)
    configuration.setPeerVerifyMode(tls.peerVerification() == CDicomTls::VerifyPeer ? QSslSocket::VerifyPeer : QSslSocket::VerifyNone);
  else
    configuration.setPeerVerifyMode(QSslSocket::VerifyPeer);
  return true;
}

// why a handshake failed
QString handshakeProblem(const QSslSocket& socket, int timeout, const QString& peer)
{
  QStringList reasons;
  foreach(const QSslError& error, socket.sslHandshakeErrors()) {
    if(reasons.contains(error.errorString()) == false)
      reasons.append(error.errorString());
  }
  if(reasons.isEmpty() == false)
    return QString("the certificate of %1 is not accepted: %2").arg(peer, reasons.join("; "));
  if(socket.error() == QAbstractSocket::SocketTimeoutError)
    return QString("no connection with TLS within %1 s").arg(timeout / 1000.0);
  return QString("the TLS handshake failed: %1").arg(socket.errorString());
}
#endif // QT_NO_SSL

// True if a socket that says it is connected is: it has a peer, and no error is pending.
// Some systems report a connection that was refused as made (macOS, for the loopback
// interface), and the first write fails then.
bool isReallyConnected(const QTcpSocket& socket, QString& why)
{
  if(socket.state() != QAbstractSocket::ConnectedState || socket.peerAddress().isNull()) {
    why = QString("Connection refused");
    return false;
  }
#ifdef Q_OS_UNIX
  int pending = 0;
  socklen_t length = sizeof(pending);
  if(::getsockopt(static_cast<int>(socket.socketDescriptor()), SOL_SOCKET, SO_ERROR, &pending, &length) == 0 && pending != 0) {
    why = QString::fromLocal8Bit(strerror(pending));
    return false;
  }
#endif
  return true;
}

// Connects a socket to a host by TCP: to its address, or to the addresses of its name
// one after the other until one answers. False with the problem.
bool connectTcp(QTcpSocket& socket, const QString& host, quint16 port, int timeout, QString& problem)
{
  QList<QHostAddress> addresses;
  QHostAddress literal;
  if(literal.setAddress(host)) {
    addresses.append(literal);
  } else {
    const QHostInfo info = QHostInfo::fromName(host);
    addresses = info.addresses();
    if(info.error() != QHostInfo::NoError || addresses.isEmpty()) {
      problem = QString("cannot connect: %1").arg(info.error() != QHostInfo::NoError ? info.errorString() : QString("Host not found"));
      return false;
    }
  }

  QElapsedTimer timer;
  timer.start();
  problem = QString("no connection within %1 s").arg(timeout / 1000.0);
  foreach(const QHostAddress& address, addresses) {
    const qint64 remaining = timeout - timer.elapsed();
    if(remaining <= 0)
      break;
    socket.abort();
    socket.connectToHost(address, port);
    QString why;
    if(socket.waitForConnected(static_cast<int>(remaining))) {
      if(isReallyConnected(socket, why))
        return true;
      problem = QString("cannot connect: %1").arg(why);
    } else if(socket.error() == QAbstractSocket::SocketTimeoutError) {
      problem = QString("no connection within %1 s").arg(timeout / 1000.0);
    } else {
      problem = QString("cannot connect: %1").arg(socket.errorString());
    }
  }
  socket.abort();
  return false;
}

// Qt with the TLS of macOS (Secure Transport) puts the private key of an application
// entity into the login keychain of the user, where it stays, and where another
// program that uses it makes the system ask the user. Qt uses a keychain of its own
// that goes with the program if it is told to, which is what an application entity
// wants; a program that has set the variable itself keeps its choice.
#ifndef QT_NO_SSL
void useTemporaryKeychain()
{
#ifdef Q_OS_DARWIN
  if(qEnvironmentVariableIsSet("QT_SSL_USE_TEMPORARY_KEYCHAIN") == false)
    qputenv("QT_SSL_USE_TEMPORARY_KEYCHAIN", "1");
#endif
}
#endif

const char* const NoTls = "this build of libmedio has no support for TLS";
const char* const NoTlsLibrary = "TLS is not available: Qt did not find its TLS library (OpenSSL) on this machine";

} // namespace

bool DicomSocket::hasTls()
{
#ifndef QT_NO_SSL
  return QSslSocket::supportsSsl();
#else
  return false;
#endif
}

bool DicomSocket::checkTls(const CDicomTls& tls, QString& problem)
{
#ifndef QT_NO_SSL
  QSslConfiguration unused;
  return configuration(tls, false, unused, problem);
#else
  Q_UNUSED(tls);
  problem = QString(NoTls);
  return false;
#endif
}

QTcpSocket* DicomSocket::create()
{
#ifndef QT_NO_SSL
  return new QSslSocket();
#else
  return new QTcpSocket();
#endif
}

bool DicomSocket::connect(QTcpSocket& socket, const CDicomNode& node, const CDicomTls& tls, int timeout, QString& problem)
{
  ENTER();
  bool result = false;
  const QuietLookup quiet(node.host());

  if(node.usesTls() == false) {
    result = connectTcp(socket, node.host(), node.port(), timeout, problem);
  } else {
#ifndef QT_NO_SSL
    QSslSocket* encrypted = qobject_cast<QSslSocket*>(&socket);
    QSslConfiguration settings;
    if(encrypted == NULL) {
      problem = QString(NoTls);
    } else if(QSslSocket::supportsSsl() == false) {
      problem = QString(NoTlsLibrary);
    } else if(configuration(tls, false, settings, problem)) {
      // (the plain connection first, so that a node that is not there is told from one
      // whose certificate is not accepted)
      useTemporaryKeychain();
      encrypted->setSslConfiguration(settings);
      if(connectTcp(*encrypted, node.host(), node.port(), timeout, problem)) {
        encrypted->setPeerVerifyName(node.host());
        encrypted->startClientEncryption();
        if(encrypted->waitForEncrypted(timeout))
          result = true;
        else
          problem = handshakeProblem(*encrypted, timeout, "the node");
      }
    }
#else
    Q_UNUSED(tls);
    problem = QString(NoTls);
#endif
  }

  if(result) {
    // the PDUs are sent as they are written
    socket.setSocketOption(QAbstractSocket::LowDelayOption, 1);
  } else {
    socket.abort();
  }

  RETURN(result);
  return result;
}

DicomSocket::Server::Server()
  : m_bEncrypted(false)
{
}

bool DicomSocket::Server::setEncryption(const CDicomTls& tls, QString& problem)
{
#ifndef QT_NO_SSL
  if(QSslSocket::supportsSsl() == false) {
    problem = QString(NoTlsLibrary);
    return false;
  }
  QSslConfiguration settings;
  if(configuration(tls, true, settings, problem) == false)
    return false;
  useTemporaryKeychain();
  m_configuration = settings;
  m_bEncrypted = true;
  return true;
#else
  Q_UNUSED(tls);
  problem = QString(NoTls);
  return false;
#endif
}

void DicomSocket::Server::clearEncryption()
{
  m_bEncrypted = false;
}

bool DicomSocket::Server::isEncrypted() const
{
  return m_bEncrypted;
}

void DicomSocket::Server::incomingConnection(qintptr handle)
{
  QTcpSocket* socket = create();
  if(socket->setSocketDescriptor(handle))
    addPendingConnection(socket);
  else
    delete socket;
}

QTcpSocket* DicomSocket::Server::next(int timeout, QString& problem)
{
  ENTER();

  QTcpSocket* socket = nextPendingConnection();
  if(socket == NULL) {
    problem = QString("no node has connected");
  } else {
    // (the server does not own it: the caller deletes it)
    socket->setParent(NULL);
    socket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
    if(m_bEncrypted) {
      bool encryptedNow = false;
#ifndef QT_NO_SSL
      QSslSocket* encrypted = qobject_cast<QSslSocket*>(socket);
      if(encrypted != NULL) {
        encrypted->setSslConfiguration(m_configuration);
        encrypted->startServerEncryption();
        encryptedNow = encrypted->waitForEncrypted(timeout);
        if(encryptedNow == false)
          problem = QString("%1: %2").arg(socket->peerAddress().toString(), handshakeProblem(*encrypted, timeout, "the node"));
      }
#endif
      if(encryptedNow == false) {
        if(problem.isEmpty())
          problem = QString(NoTls);
        socket->abort();
        delete socket;
        socket = NULL;
      }
    }
  }

  RETURN(socket);
  return socket;
}

#endif // MEDIO_HAVE_NETWORK
