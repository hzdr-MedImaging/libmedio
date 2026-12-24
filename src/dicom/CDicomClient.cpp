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
#include "CDicomStorageFile.h"
#include "CDicomStorageUser.h"

#include <QDir>
#include <QFileInfo>

#ifdef MEDIO_HAVE_NETWORK
#include <QTcpSocket>
#endif

#include <rtdebug.h>

const int CDicomClient::DefaultTimeout;

class CDicomClientPrivate
{
  public:
    CDicomClientPrivate() : timeout(CDicomClient::DefaultTimeout), messageId(0) { }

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
};

#ifdef MEDIO_HAVE_NETWORK
namespace {

// the next message ID: 1 to 65535
quint16 nextMessageId(quint16 id)
{
  return static_cast<quint16>(id == 0xFFFF ? 1 : id + 1);
}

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
  socket.connectToHost(node.host(), node.port());
  if(socket.waitForConnected(timeout) == false) {
    if(socket.error() == QAbstractSocket::SocketTimeoutError)
      problem = QString("no connection within %1 s").arg(timeout / 1000.0);
    else
      problem = QString("cannot connect: %1").arg(socket.errorString());
    socket.abort();
    return false;
  }
  // the PDUs are sent as they are written
  socket.setSocketOption(QAbstractSocket::LowDelayOption, 1);
  return true;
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
  QTcpSocket socket;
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
  QTcpSocket socket;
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
