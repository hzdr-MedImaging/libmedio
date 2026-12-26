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


//! @file CDicomClient.cpp
//! @brief contains the implementation of the class CDicomClient

#include "CDicomClient.h"
#include "CDicomAssociation.h"
#include "CDicomInstance.h"
#include "CDicomMessage.h"
#include "CDicomQueryUser.h"
#include "CDicomStorageFile.h"
#include "CDicomStorageProvider.h"
#include "CDicomStorageUser.h"

#include <QDir>
#include <QFileInfo>

#ifdef MEDIO_HAVE_NETWORK
#include <QScopedPointer>
#include <QTcpServer>
#include <QTcpSocket>

#include "CDicomSocket.h"
#endif

#include <rtdebug.h>

const int CDicomClient::DefaultTimeout;
const quint16 CDicomClient::DefaultMovePort;

class CDicomClientPrivate
{
  public:
    CDicomClientPrivate()
      : timeout(CDicomClient::DefaultTimeout), messageId(0), method(CDicomClient::Automatic),
        movePort(CDicomClient::DefaultMovePort) { }

    // checks the client and the node; false with the error
    bool check(const CDicomNode& node);
#ifdef MEDIO_HAVE_NETWORK
    // connects to a node; false with the problem
    bool connect(QTcpSocket& socket, const CDicomNode& node, QString& problem) const;
#endif
    // sends the files; false with the error
    bool store(const CDicomNode& node, const QStringList& fileNames);

    QString aeTitle;
    int timeout;
    QString error;
    quint16 messageId;   // of the message sent last
    QStringList sent;
    QStringList warnings;
    CDicomClient::RetrieveMethod method;
    quint16 movePort;
    QStringList retrievedFiles;
    QStringList retrievedSeries;
    CDicomTls tls;

    // what was stored, as files and the directories of their series
    void addRetrieved(const QList<CDicomStorageProvider::Stored>& stored);
};

void CDicomClientPrivate::addRetrieved(const QList<CDicomStorageProvider::Stored>& stored)
{
  foreach(const CDicomStorageProvider::Stored& instance, stored) {
    retrievedFiles.append(instance.fileName);
    if(retrievedSeries.contains(instance.seriesDirectory) == false)
      retrievedSeries.append(instance.seriesDirectory);
  }
}

#ifdef MEDIO_HAVE_NETWORK
namespace {

// the next message ID: 1 to 65535
quint16 nextMessageId(quint16 id)
{
  return static_cast<quint16>(id == 0xFFFF ? 1 : id + 1);
}

// The receiver of a retrieval with C-MOVE: serves the associations the node requests
// at the port of the client, and stores what they bring.
class MoveListener : public CDicomQueryUser::Listener
{
  public:
    MoveListener(DicomSocket::Server& server, const QString& aeTitle, const QString& directory, int timeout)
      : m_server(server), m_aeTitle(aeTitle), m_directory(directory), m_timeout(timeout) { }

    bool serve(int msecs)
    {
      if(m_server.hasPendingConnections() == false && m_server.waitForNewConnection(msecs) == false)
        return false;
      QString problem;
      QScopedPointer<QTcpSocket> socket(m_server.next(m_timeout, problem));
      if(socket.isNull()) {
        // (a node that connected, but not as the server speaks: with or without TLS)
        problems.append(problem);
        return true;
      }

      CDicomStorageProvider provider;
      provider.setAETitle(m_aeTitle.toLatin1());
      provider.setDirectory(m_directory);
      provider.setTimeout(m_timeout);
      if(provider.serve(socket.data()) == false)
        problems.append(provider.error());
      stored.append(provider.stored());
      socket->abort();
      return true;
    }

    QList<CDicomStorageProvider::Stored> stored;
    QStringList problems;

  private:
    DicomSocket::Server& m_server;
    QString m_aeTitle;
    QString m_directory;
    int m_timeout;
};

} // namespace
#endif

bool CDicomClientPrivate::check(const CDicomNode& node)
{
  QString problem;
  if(CDicomNode::isValidAETitle(aeTitle, &problem) == false) {
    error = QString("'%1' cannot be the AE title of the client: %2").arg(aeTitle, problem);
    return false;
  }
  if(node.isValid(&problem) == false) {
    error = problem;
    return false;
  }
  if(CDicomClient::hasSupport() == false) {
    error = QString("this build of libmedio has no network support");
    return false;
  }
  return true;
}

#ifdef MEDIO_HAVE_NETWORK
bool CDicomClientPrivate::connect(QTcpSocket& socket, const CDicomNode& node, QString& problem) const
{
  return DicomSocket::connect(socket, node, tls, timeout, problem);
}
#endif

bool CDicomClientPrivate::store(const CDicomNode& node, const QStringList& fileNames)
{
  ENTER();
  bool result = false;

  // the files are read first: nothing is connected if one of them cannot be sent
  QString problem;
  CDicomStorageUser storage;
  if(storage.setFiles(fileNames, problem) == false) {
    error = problem;
    RETURN(result);
    return result;
  }
  if(check(node) == false) {
    RETURN(result);
    return result;
  }

#ifdef MEDIO_HAVE_NETWORK
  const QScopedPointer<QTcpSocket> connection(DicomSocket::create());
  QTcpSocket& socket = *connection;
  if(connect(socket, node, problem)) {
    CDicomAssociation association;
    association.setCallingAETitle(aeTitle.toLatin1());
    association.setCalledAETitle(node.aeTitle().toLatin1());
    association.setTimeout(timeout);
    storage.addContexts(association);
    if(association.request(&socket) == false)
      problem = association.error();
    else
      result = storage.send(association, problem);
    sent = storage.sent();
    warnings = storage.warnings();
    socket.abort();
  }
  if(result == false)
    error = QString("%1: %2").arg(node.toString(), problem);
#else
  Q_UNUSED(node);
#endif

  RETURN(result);
  return result;
}

CDicomClient::CDicomClient(const QString& aeTitle)
  : m_pData(new CDicomClientPrivate)
{
  setAETitle(aeTitle);
}

CDicomClient::~CDicomClient()
{
  delete m_pData;
}

bool CDicomClient::hasSupport()
{
#ifdef MEDIO_HAVE_NETWORK
  return true;
#else
  return false;
#endif
}

QString CDicomClient::aeTitle() const
{
  return m_pData->aeTitle;
}

void CDicomClient::setAETitle(const QString& aeTitle)
{
  // (as CDicomNode keeps an AE title)
  m_pData->aeTitle = CDicomNode(aeTitle, QString()).aeTitle();
}

int CDicomClient::timeout() const
{
  return m_pData->timeout;
}

void CDicomClient::setTimeout(int msecs)
{
  m_pData->timeout = msecs > 0 ? msecs : DefaultTimeout;
}

QString CDicomClient::error() const
{
  return m_pData->error;
}

QStringList CDicomClient::sentFiles() const
{
  return m_pData->sent;
}

QStringList CDicomClient::warnings() const
{
  return m_pData->warnings;
}

bool CDicomClient::setFromEnvironment(QString* error)
{
  ENTER();

  const QString title = QString::fromLocal8Bit(qgetenv("MEDIO_DICOM_AETITLE"));
  const QString seconds = QString::fromLocal8Bit(qgetenv("MEDIO_DICOM_TIMEOUT")).trimmed();
  const QString method = QString::fromLocal8Bit(qgetenv("MEDIO_DICOM_RETRIEVE")).trimmed().toLower();
  const QString port = QString::fromLocal8Bit(qgetenv("MEDIO_DICOM_MOVE_PORT")).trimmed();
  const QString certificate = QString::fromLocal8Bit(qgetenv("MEDIO_DICOM_TLS_CERT"));
  const QString key = QString::fromLocal8Bit(qgetenv("MEDIO_DICOM_TLS_KEY"));
  const QString authorities = QString::fromLocal8Bit(qgetenv("MEDIO_DICOM_TLS_CA"));
  const QString verify = QString::fromLocal8Bit(qgetenv("MEDIO_DICOM_TLS_VERIFY")).trimmed().toLower();

  // everything is checked before anything is set
  QString problem;
  QString why;
  bool ok = true;
  const double timeout = seconds.isEmpty() ? 0.0 : seconds.toDouble(&ok);
  bool isPort = true;
  const uint movePort = port.isEmpty() ? 0 : port.toUInt(&isPort);
  if(title.isEmpty() == false && CDicomNode::isValidAETitle(title, &why) == false)
    problem = QString("MEDIO_DICOM_AETITLE: '%1' cannot be an AE title: %2").arg(title, why);
  else if(ok == false || (seconds.isEmpty() == false && (!(timeout > 0.0) || timeout > 86400.0)))
    problem = QString("MEDIO_DICOM_TIMEOUT: '%1' is no number of seconds (more than 0, at most 86400)").arg(seconds);
  else if(method.isEmpty() == false && method != "auto" && method != "get" && method != "move")
    problem = QString("MEDIO_DICOM_RETRIEVE: '%1' is no method (auto, get or move)").arg(method);
  else if(isPort == false || (port.isEmpty() == false && (movePort == 0 || movePort > 65535)))
    problem = QString("MEDIO_DICOM_MOVE_PORT: '%1' is no port (1 to 65535)").arg(port);
  else if(verify.isEmpty() == false && verify != "auto" && verify != "peer" && verify != "none")
    problem = QString("MEDIO_DICOM_TLS_VERIFY: '%1' is none of auto, peer and none").arg(verify);
  else if(certificate.isEmpty() != key.isEmpty())
    problem = QString("MEDIO_DICOM_TLS_CERT and MEDIO_DICOM_TLS_KEY: the certificate and its private key are given together");

  if(problem.isEmpty()) {
    if(title.isEmpty() == false)
      setAETitle(title);
    if(seconds.isEmpty() == false)
      setTimeout(static_cast<int>(timeout * 1000.0 + 0.5));
    if(method.isEmpty() == false)
      setRetrieveMethod(method == "get" ? Get : method == "move" ? Move : Automatic);
    if(port.isEmpty() == false)
      setMovePort(static_cast<quint16>(movePort));
    CDicomTls settings = tls();
    if(certificate.isEmpty() == false)
      settings.setCertificate(certificate, key);
    if(authorities.isEmpty() == false)
      settings.setAuthoritiesFile(authorities);
    if(verify.isEmpty() == false)
      settings.setPeerVerification(verify == "peer" ? CDicomTls::VerifyPeer : verify == "none" ? CDicomTls::VerifyNone
                                                                                               : CDicomTls::AutoVerifyPeer);
    setTls(settings);
  } else if(error != NULL) {
    *error = problem;
  }

  RETURN(problem.isEmpty());
  return problem.isEmpty();
}

CDicomTls CDicomClient::tls() const
{
  return m_pData->tls;
}

void CDicomClient::setTls(const CDicomTls& tls)
{
  m_pData->tls = tls;
}

CDicomClient::RetrieveMethod CDicomClient::retrieveMethod() const
{
  return m_pData->method;
}

void CDicomClient::setRetrieveMethod(RetrieveMethod method)
{
  m_pData->method = method;
}

quint16 CDicomClient::movePort() const
{
  return m_pData->movePort;
}

void CDicomClient::setMovePort(quint16 port)
{
  m_pData->movePort = port;
}

QStringList CDicomClient::retrievedFiles() const
{
  return m_pData->retrievedFiles;
}

QStringList CDicomClient::retrievedSeries() const
{
  return m_pData->retrievedSeries;
}

bool CDicomClient::find(const CDicomNode& node, Level level, const QJsonObject& keys, QList<QJsonObject>& matches, int limit)
{
  ENTER();
  bool result = false;

  m_pData->error = QString();
  matches.clear();

  // the keys are checked first: nothing is connected for a query that cannot be made
  const CDicomQueryUser::Level queryLevel = (level == Series) ? CDicomQueryUser::Series
                                          : (level == Image) ? CDicomQueryUser::Image : CDicomQueryUser::Study;
  QByteArray encoded;
  QString problem;
  if(CDicomQueryUser::identifier(queryLevel, keys, false, encoded, problem) == false) {
    m_pData->error = problem;
    RETURN(result);
    return result;
  }
  if(m_pData->check(node) == false) {
    RETURN(result);
    return result;
  }

#ifdef MEDIO_HAVE_NETWORK
  const QScopedPointer<QTcpSocket> connection(DicomSocket::create());
  QTcpSocket& socket = *connection;
  if(m_pData->connect(socket, node, problem)) {
    CDicomAssociation association;
    association.setCallingAETitle(m_pData->aeTitle.toLatin1());
    association.setCalledAETitle(node.aeTitle().toLatin1());
    association.setTimeout(m_pData->timeout);
    CDicomQueryUser::addFindContext(association);
    if(association.request(&socket) == false) {
      problem = association.error();
    } else {
      CDicomQueryUser query;
      result = query.find(association, queryLevel, keys, limit, matches, problem);
      if(association.isEstablished() && association.release() == false && result)
        W("%s: %s", qPrintable(node.toString()), qPrintable(association.error()));
    }
    socket.abort();
  }
  if(result == false)
    m_pData->error = QString("%1: %2").arg(node.toString(), problem);
#else
  Q_UNUSED(limit);
#endif

  RETURN(result);
  return result;
}

bool CDicomClient::retrieve(const CDicomNode& node, const QJsonObject& match, const QString& directory)
{
  ENTER();
  bool result = false;

  m_pData->error = QString();
  m_pData->retrievedFiles.clear();
  m_pData->retrievedSeries.clear();

  // what is asked for is checked first: nothing is connected for what cannot be done
  CDicomQueryUser::Level level = CDicomQueryUser::Study;
  QJsonObject keys;
  QString problem;
  bool created = false;
  if(CDicomQueryUser::retrieveKeys(match, level, keys, problem) == false) {
    m_pData->error = problem;
  } else if(directory.isEmpty()) {
    m_pData->error = QString("a retrieval needs the directory to store the instances in");
  } else {
    created = (QFileInfo::exists(directory) == false);
    if(QDir().mkpath(directory) == false)
      m_pData->error = QString("the directory %1 cannot be created").arg(directory);
  }
  if(m_pData->error.isEmpty() == false || m_pData->check(node) == false) {
    // (a directory that was made for nothing is not left behind)
    if(created)
      QDir().rmdir(directory);
    RETURN(result);
    return result;
  }

#ifdef MEDIO_HAVE_NETWORK
  const bool tryGet = (m_pData->method != Move);
  const bool tryMove = (m_pData->method != Get);

  const QScopedPointer<QTcpSocket> connection(DicomSocket::create());
  QTcpSocket& socket = *connection;
  if(m_pData->connect(socket, node, problem)) {
    CDicomAssociation association;
    association.setCallingAETitle(m_pData->aeTitle.toLatin1());
    association.setCalledAETitle(node.aeTitle().toLatin1());
    association.setTimeout(m_pData->timeout);
    CDicomQueryUser::addRetrieveContexts(association, tryGet, tryMove);
    if(association.request(&socket) == false) {
      problem = association.error();
    } else {
      CDicomQueryUser query;
      if(tryGet && CDicomQueryUser::canGet(association)) {
        result = query.get(association, match, directory, node.aeTitle().toLatin1(), problem);
        m_pData->addRetrieved(query.stored());
      } else if(tryMove && CDicomQueryUser::canMove(association)) {
        // the node sends to this application entity: listen for it
        // (a node with TLS connects with TLS, which needs the certificate of the client)
        DicomSocket::Server server;
        if(node.usesTls() && m_pData->tls.hasCertificate() == false) {
          problem = QString("a retrieval with C-MOVE from a node with TLS needs the certificate and the key of the client: the node "
                            "connects to it");
        } else if(node.usesTls() && server.setEncryption(m_pData->tls, problem) == false) {
          // (the problem says why)
        } else if(server.listen(QHostAddress::Any, m_pData->movePort) == false) {
          problem = QString("cannot listen at the port %1 for the instances of a retrieval with C-MOVE: %2")
                    .arg(m_pData->movePort).arg(server.errorString());
        } else {
          MoveListener listener(server, m_pData->aeTitle, directory, m_pData->timeout);
          result = query.move(association, match, m_pData->aeTitle.toLatin1(), listener, m_pData->timeout, problem);
          m_pData->addRetrieved(listener.stored);
          if(result == false && listener.problems.isEmpty() == false)
            problem += QString("; %1").arg(listener.problems.join("; "));
          // What the node says it sent has to have arrived here: a node sends to the
          // address it has for the AE title, which may be another one.
          const int sent = qMax(0, query.completed()) + qMax(0, query.warnings());
          if(result && listener.stored.size() < sent) {
            result = false;
            problem = QString("the node reports %1 instances sent, of which %2 arrived here: is the AE title %3 entered at the "
                              "node with the address of this host and the port %4?")
                      .arg(sent).arg(listener.stored.size()).arg(m_pData->aeTitle).arg(m_pData->movePort);
          }
        }
      } else if(m_pData->method == Get) {
        problem = QString("the node does not offer retrievals with C-GET");
      } else if(m_pData->method == Move) {
        problem = QString("the node does not offer retrievals with C-MOVE");
      } else {
        problem = QString("the node offers no retrievals (neither C-GET nor C-MOVE of the Study Root Query/Retrieve Information Model)");
      }

      if(result && m_pData->retrievedFiles.isEmpty()) {
        result = false;
        problem = QString("the node sent no instance: it has none with these UIDs");
      }
      if(association.isEstablished() && association.release() == false && result)
        W("%s: %s", qPrintable(node.toString()), qPrintable(association.error()));
    }
    socket.abort();
  }
  if(result == false)
    m_pData->error = QString("%1: %2").arg(node.toString(), problem);
#endif

  // a directory that was made for a retrieval that brought nothing is not left behind
  if(created && m_pData->retrievedFiles.isEmpty())
    QDir().rmdir(directory);

  RETURN(result);
  return result;
}

bool CDicomClient::send(const CDicomNode& node, const QString& path)
{
  ENTER();
  bool result = false;

  m_pData->error = QString();
  m_pData->sent.clear();
  m_pData->warnings.clear();

  const QFileInfo info(path);
  QStringList fileNames;
  if(info.isDir()) {
    // The DICOM files of the directory, without a DICOMDIR. A DICOM file that cannot
    // be read is not left out: it would be missing at the node without a word.
    foreach(const QFileInfo& entry, QDir(path).entryInfoList(QDir::Files, QDir::Name)) {
      const QString fileName = entry.filePath();
      if(CDicomInstance::isDicomFile(fileName) == false)
        continue;
      QString problem;
      CDicomStorageFile file;
      if(file.read(fileName, problem) && file.sopClassUID() == CDicomStorageFile::MediaStorageDirectory)
        continue;
      fileNames.append(fileName);
    }
    if(fileNames.isEmpty())
      m_pData->error = QString("%1: the directory has no DICOM files to send").arg(path);
  } else if(info.exists() == false) {
    m_pData->error = QString("%1: there is no such file or directory").arg(path);
  } else {
    fileNames.append(path);
  }

  if(m_pData->error.isEmpty())
    result = m_pData->store(node, fileNames);

  RETURN(result);
  return result;
}

bool CDicomClient::send(const CDicomNode& node, const QStringList& fileNames)
{
  ENTER();
  bool result = false;

  m_pData->error = QString();
  m_pData->sent.clear();
  m_pData->warnings.clear();
  result = m_pData->store(node, fileNames);

  RETURN(result);
  return result;
}

bool CDicomClient::echo(const CDicomNode& node)
{
  ENTER();
  bool result = false;

  m_pData->error = QString();
  if(m_pData->check(node) == false) {
    RETURN(result);
    return result;
  }

#ifdef MEDIO_HAVE_NETWORK
  QString problem;
  const QScopedPointer<QTcpSocket> connection(DicomSocket::create());
  QTcpSocket& socket = *connection;
  if(m_pData->connect(socket, node, problem)) {
    CDicomAssociation association;
    association.setCallingAETitle(m_pData->aeTitle.toLatin1());
    association.setCalledAETitle(node.aeTitle().toLatin1());
    association.setTimeout(m_pData->timeout);
    const quint8 context = association.addContext(DicomSopClass::Verification,
                                                  QList<QByteArray>() << CDicomTransferSyntax::ImplicitVRLittleEndian);
    if(association.request(&socket) == false) {
      problem = association.error();
    } else if(association.acceptedContext(DicomSopClass::Verification) != context) {
      problem = QString("the node does not accept the Verification SOP class (%1)")
                .arg(DicomPdu::PresentationContext::resultText(association.context(context)->result));
      association.release();
    } else {
      m_pData->messageId = nextMessageId(m_pData->messageId);
      CDicomMessage response;
      quint16 value = 0;
      if(association.send(CDicomMessage::echoRequest(context, m_pData->messageId)) == false ||
         association.receive(response) == false) {
        problem = association.error();
      } else if(response.commandField() != DicomCommand::CEchoRSP ||
                response.number(DicomCommand::MessageIDBeingRespondedTo, value) == false || value != m_pData->messageId) {
        problem = QString("the node answered the C-ECHO request with another message (Command Field 0x%1)")
                  .arg(response.commandField(), 4, 16, QChar('0'));
        association.abort();
      } else if(response.number(DicomCommand::Status, value) == false) {
        problem = QString("the response of the node to the C-ECHO request has no status");
        association.abort();
      } else if(value != DicomCommand::StatusSuccess) {
        problem = QString("the node answered the C-ECHO request with the status %1").arg(CDicomMessage::statusText(value));
        association.release();
      } else if(association.release() == false) {
        // (the node answered: the verification succeeded, only its end did not)
        W("%s: %s", qPrintable(node.toString()), qPrintable(association.error()));
        result = true;
      } else {
        result = true;
      }
    }
    socket.abort();
  }
  if(result == false)
    m_pData->error = QString("%1: %2").arg(node.toString(), problem);
#endif

  RETURN(result);
  return result;
}
