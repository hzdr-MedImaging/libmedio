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

    QString aeTitle;
    int timeout;
    QString error;
    quint16 messageId;   // of the message sent last
};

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
  socket.connectToHost(node.host(), node.port());
  if(socket.waitForConnected(m_pData->timeout) == false) {
    if(socket.error() == QAbstractSocket::SocketTimeoutError)
      problem = QString("no connection within %1 s").arg(m_pData->timeout / 1000.0);
    else
      problem = QString("cannot connect: %1").arg(socket.errorString());
    socket.abort();
  } else {
    // the PDUs are sent as they are written
    socket.setSocketOption(QAbstractSocket::LowDelayOption, 1);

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
      m_pData->messageId = static_cast<quint16>(m_pData->messageId == 0xFFFF ? 1 : m_pData->messageId + 1);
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
