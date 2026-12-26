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


//! @file CDicomAssociation.cpp
//! @brief private: contains the implementation of the class CDicomAssociation

#include "CDicomAssociation.h"
#include "CDicomInstance.h"

#include <QElapsedTimer>
#include <QIODevice>

#ifdef MEDIO_HAVE_NETWORK
#include <QAbstractSocket>
#endif

#include <rtdebug.h>

const quint32 CDicomAssociation::DefaultMaxLength;
const quint32 CDicomAssociation::MinPeerMaxLength;
const quint32 CDicomAssociation::MaxSentLength;
const quint32 CDicomAssociation::MaxPduLength;
const int CDicomAssociation::MaxCommandLength;
const int CDicomAssociation::MaxDataSetLength;
const int CDicomAssociation::DefaultTimeout;

CDicomAssociation::CDicomAssociation()
  : m_pDevice(NULL),
    m_state(Idle),
    m_timeout(DefaultTimeout),
    m_maxLength(DefaultMaxLength),
    m_implementationClassUID(CDicomInstance::implementationClassUID()),
    m_implementationVersionName(CDicomInstance::implementationVersionName()),
    m_peerMaxLength(0),
    m_bAcceptor(false),
    m_bReleased(false),
    m_bDataSetWritten(true),
    m_dataSetLength(0),
    m_dataContext(0),
    m_readContext(0)
{
}

CDicomAssociation::~CDicomAssociation()
{
  // (a request that was read and not answered is aborted too)
  if(m_state == Indicated)
    abortBy(0, 0);
  else
    abort();
}

void CDicomAssociation::setCallingAETitle(const QByteArray& title)
{
  m_callingAETitle = title.trimmed();
}

void CDicomAssociation::setCalledAETitle(const QByteArray& title)
{
  m_calledAETitle = title.trimmed();
}

QByteArray CDicomAssociation::callingAETitle() const
{
  return m_callingAETitle;
}

QByteArray CDicomAssociation::calledAETitle() const
{
  return m_calledAETitle;
}

bool CDicomAssociation::isValidAETitle(const QString& title, QString* error)
{
  QString problem;
  int start = 0;
  int end = title.size();
  while(end > 0 && title[end - 1] == QChar(' '))
    end--;
  while(start < end && title[start] == QChar(' '))
    start++;
  const QString text = title.mid(start, end - start);

  if(text.isEmpty()) {
    problem = QString("it is empty");
  } else if(text.size() > 16) {
    problem = QString("it has %1 characters, at most 16 are possible").arg(text.size());
  } else {
    for(int i=0; i < text.size() && problem.isEmpty(); i++) {
      const ushort c = text[i].unicode();
      if(c < 0x20 || c > 0x7E || c == '\\')
        problem = QString("it has a character that is not allowed (position %1)").arg(i + 1);
    }
  }
  if(problem.isEmpty())
    return true;
  if(error != NULL)
    *error = problem;
  return false;
}

void CDicomAssociation::setMaxLength(quint32 length)
{
  m_maxLength = length;
}

quint32 CDicomAssociation::maxLength() const
{
  return m_maxLength;
}

void CDicomAssociation::setTimeout(int msecs)
{
  m_timeout = msecs > 0 ? msecs : DefaultTimeout;
}

int CDicomAssociation::timeout() const
{
  return m_timeout;
}

void CDicomAssociation::setImplementation(const QByteArray& classUID, const QByteArray& versionName)
{
  m_implementationClassUID = classUID;
  m_implementationVersionName = versionName;
}

quint8 CDicomAssociation::addContext(const QByteArray& abstractSyntax, const QList<QByteArray>& transferSyntaxes)
{
  if(m_state != Idle || m_pDevice != NULL || abstractSyntax.isEmpty() || transferSyntaxes.isEmpty() ||
     m_contexts.size() >= DicomPdu::MaxContexts)
    return 0;

  Context context;
  context.id = static_cast<quint8>(2 * m_contexts.size() + 1);
  context.abstractSyntax = abstractSyntax;
  context.transferSyntaxes = transferSyntaxes;
  m_contexts.append(context);
  return context.id;
}

void CDicomAssociation::addRole(const QByteArray& sopClassUID, bool scu, bool scp)
{
  if(m_state != Idle || m_pDevice != NULL || sopClassUID.isEmpty())
    return;
  Role role;
  role.sopClassUID = sopClassUID;
  role.scu = scu;
  role.scp = scp;
  m_roles.append(role);
}

QList<CDicomAssociation::Role> CDicomAssociation::acceptedRoles() const
{
  return m_acceptedRoles;
}

bool CDicomAssociation::waitForMessage(int msecs)
{
  if(m_state != Established || m_pDevice == NULL)
    return false;
  return m_values.isEmpty() == false || m_pDevice->bytesAvailable() > 0 || m_pDevice->waitForReadyRead(msecs);
}

bool CDicomAssociation::isEstablished() const
{
  return m_state == Established;
}

bool CDicomAssociation::wasReleased() const
{
  return m_bReleased;
}

bool CDicomAssociation::dataSetWritten() const
{
  return m_bDataSetWritten;
}

qint64 CDicomAssociation::dataSetLength() const
{
  return m_dataSetLength;
}

QList<CDicomAssociation::Context> CDicomAssociation::contexts() const
{
  return m_contexts;
}

quint8 CDicomAssociation::acceptedContext(const QByteArray& abstractSyntax) const
{
  foreach(const Context& context, m_contexts) {
    if(context.accepted && context.abstractSyntax == abstractSyntax)
      return context.id;
  }
  return 0;
}

const CDicomAssociation::Context* CDicomAssociation::context(quint8 id) const
{
  for(int i=0; i < m_contexts.size(); i++) {
    if(m_contexts[i].id == id)
      return &m_contexts[i];
  }
  return NULL;
}

quint32 CDicomAssociation::peerMaxLength() const
{
  return m_peerMaxLength;
}

QByteArray CDicomAssociation::peerImplementationClassUID() const
{
  return m_peerImplementationClassUID;
}

QByteArray CDicomAssociation::peerImplementationVersionName() const
{
  return m_peerImplementationVersionName;
}

QString CDicomAssociation::error() const
{
  return m_error;
}

//---------------------------------------------------------------------------------------------
// the connection

void CDicomAssociation::closeDevice()
{
  m_state = Closed;
  m_values.clear();
  m_dataContext = 0;
  m_dataBuffer.clear();
  m_readContext = 0;
  if(m_pDevice != NULL && m_pDevice->isOpen())
    m_pDevice->close();
}

namespace {

// true for a socket whose connection has ended: it sends nothing any more (a socket with
// TLS still takes what is written to it)
bool isDisconnected(QIODevice* device)
{
#ifdef MEDIO_HAVE_NETWORK
  const QAbstractSocket* socket = qobject_cast<QAbstractSocket*>(device);
  return socket != NULL && socket->state() == QAbstractSocket::UnconnectedState;
#else
  Q_UNUSED(device);
  return false;
#endif
}

} // namespace

bool CDicomAssociation::writePdu(const QByteArray& pdu)
{
  if(isDisconnected(m_pDevice)) {
    m_error = QString("the connection to the peer was lost (%1)").arg(m_pDevice->errorString());
    return false;
  }
  qint64 written = 0;
  while(written < pdu.size()) {
    const qint64 count = m_pDevice->write(pdu.constData() + written, pdu.size() - written);
    if(count < 0) {
      m_error = QString("cannot send to the peer: %1").arg(m_pDevice->errorString());
      return false;
    }
    written += count;
    if(count == 0 && m_pDevice->waitForBytesWritten(m_timeout) == false) {
      m_error = QString("cannot send to the peer: %1").arg(m_pDevice->errorString());
      return false;
    }
  }
  // a socket sends what it has buffered while it is waited for
  while(m_pDevice->bytesToWrite() > 0) {
    if(isDisconnected(m_pDevice) || m_pDevice->waitForBytesWritten(m_timeout) == false) {
      m_error = QString("cannot send to the peer: %1").arg(m_pDevice->errorString());
      return false;
    }
  }
  return true;
}

bool CDicomAssociation::readBytes(qint64 count, QByteArray& data)
{
  data.clear();
  while(data.size() < count) {
    if(m_pDevice->bytesAvailable() <= 0) {
      QElapsedTimer timer;
      timer.start();
      if(m_pDevice->waitForReadyRead(m_timeout) == false && m_pDevice->bytesAvailable() <= 0) {
        // a wait that ends early has not timed out: the connection is gone
        if(timer.elapsed() + 50 < m_timeout)
          m_error = QString("the connection to the peer was lost (%1)").arg(m_pDevice->errorString());
        else
          m_error = QString("the peer did not answer within %1 s").arg(m_timeout / 1000.0);
        return false;
      }
      continue;
    }
    const QByteArray chunk = m_pDevice->read(count - data.size());
    if(chunk.isEmpty()) {
      m_error = QString("cannot read from the peer: %1").arg(m_pDevice->errorString());
      return false;
    }
    data.append(chunk);
  }
  return true;
}

bool CDicomAssociation::readPdu(quint8& type, QByteArray& pdu)
{
  QByteArray header;
  if(readBytes(DicomPdu::HeaderSize, header) == false)
    return false;

  quint32 length = 0;
  DicomPdu::decodeHeader(header, type, length);

  quint32 limit = MaxPduLength;
  if(type == DicomPdu::DataTF && m_maxLength > limit)
    limit = m_maxLength;
  if(length > limit) {
    // (what follows cannot be read as PDUs any more)
    return fail(DicomPdu::AbortInfo::InvalidPduParameter,
                QString("the peer sent a %1 of %2 bytes, at most %3 bytes are read")
                .arg(DicomPdu::typeName(type)).arg(length).arg(limit));
  }
  if(type == DicomPdu::DataTF && m_maxLength != 0 && length > m_maxLength)
    W("the peer sent a P-DATA-TF PDU of %u bytes, more than the maximum length of %u bytes it was told",
      static_cast<unsigned>(length), static_cast<unsigned>(m_maxLength));

  QByteArray body;
  if(readBytes(length, body) == false)
    return false;
  pdu = header + body;
  return true;
}

void CDicomAssociation::abortBy(quint8 source, quint8 reason)
{
  // (the error is the one that led to the abort, not the one of sending it)
  const QString error = m_error;
  DicomPdu::AbortInfo info;
  info.source = source;
  info.reason = reason;
  writePdu(DicomPdu::encodeAbort(info));
  closeDevice();
  m_error = error;
}

bool CDicomAssociation::fail(DicomPdu::AbortInfo::Reason reason, const QString& error)
{
  m_error = error;
  abortBy(2, static_cast<quint8>(reason));
  return false;
}

bool CDicomAssociation::closedBy(quint8 type, const QByteArray& pdu)
{
  if(type == DicomPdu::Abort) {
    DicomPdu::AbortInfo info;
    QString problem;
    if(DicomPdu::decodeAbort(pdu, info, problem))
      m_error = QString("the association was %1").arg(info.text());
    else
      m_error = QString("the association was aborted (%1)").arg(problem);
    closeDevice();
    return false;
  }
  if(type == DicomPdu::AssociateRQ || type == DicomPdu::AssociateAC || type == DicomPdu::AssociateRJ ||
     type == DicomPdu::DataTF || type == DicomPdu::ReleaseRQ || type == DicomPdu::ReleaseRP)
    return fail(DicomPdu::AbortInfo::UnexpectedPdu, QString("the peer sent an unexpected %1").arg(DicomPdu::typeName(type)));
  return fail(DicomPdu::AbortInfo::UnrecognizedPdu, QString("the peer sent a %1").arg(DicomPdu::typeName(type)));
}

//---------------------------------------------------------------------------------------------
// the association

bool CDicomAssociation::request(QIODevice* device)
{
  ENTER();
  bool result = false;

  QString problem;
  bool valid = false;
  if(m_state != Idle || m_pDevice != NULL)
    m_error = QString("the association was requested before");
  else if(device == NULL || device->isOpen() == false || device->isReadable() == false || device->isWritable() == false)
    m_error = QString("there is no connection to the peer");
  else if(isValidAETitle(QString::fromLatin1(m_callingAETitle), &problem) == false)
    m_error = QString("'%1' cannot be the AE title of the requestor: %2").arg(QString::fromLatin1(m_callingAETitle), problem);
  else if(isValidAETitle(QString::fromLatin1(m_calledAETitle), &problem) == false)
    m_error = QString("'%1' cannot be the AE title of the peer: %2").arg(QString::fromLatin1(m_calledAETitle), problem);
  else if(m_contexts.isEmpty())
    m_error = QString("no presentation context is proposed");
  else
    valid = true;
  if(valid == false) {
    RETURN(result);
    return result;
  }
  m_pDevice = device;

  DicomPdu::Associate rq;
  rq.calledAETitle = m_calledAETitle;
  rq.callingAETitle = m_callingAETitle;
  rq.applicationContext = DicomPdu::ApplicationContext;
  foreach(const Context& context, m_contexts) {
    DicomPdu::PresentationContext proposed;
    proposed.id = context.id;
    proposed.abstractSyntax = context.abstractSyntax;
    proposed.transferSyntaxes = context.transferSyntaxes;
    rq.contexts.append(proposed);
  }
  rq.hasMaxLength = true;
  rq.maxLength = m_maxLength;
  rq.implementationClassUID = m_implementationClassUID;
  rq.implementationVersionName = m_implementationVersionName;
  foreach(const Role& role, m_roles) {
    DicomPdu::RoleSelection selection;
    selection.sopClassUID = role.sopClassUID;
    selection.scu = role.scu;
    selection.scp = role.scp;
    rq.roles.append(selection);
  }

  const QByteArray encoded = DicomPdu::encodeAssociate(DicomPdu::AssociateRQ, rq);
  quint8 type = 0;
  QByteArray pdu;
  if(encoded.isEmpty()) {
    m_error = QString("the association cannot be requested: a UID of its presentation contexts or of the "
                      "implementation is not valid");
    closeDevice();
  } else if(writePdu(encoded) == false) {
    closeDevice();
  } else if(readPdu(type, pdu) == false) {
    // no answer: abort, unless the PDU itself aborted the association already
    if(m_state != Closed)
      abortBy(0, 0);
  } else if(type == DicomPdu::AssociateRJ) {
    DicomPdu::Reject reject;
    if(DicomPdu::decodeReject(pdu, reject, problem))
      m_error = QString("the association was %1").arg(reject.text());
    else
      m_error = QString("the association was rejected (%1)").arg(problem);
    closeDevice();
  } else if(type != DicomPdu::AssociateAC) {
    closedBy(type, pdu);
  } else {
    DicomPdu::Associate ac;
    if(DicomPdu::decodeAssociate(pdu, ac, problem) == false) {
      fail(DicomPdu::AbortInfo::InvalidPduParameter, QString("the answer of the peer cannot be read: %1").arg(problem));
    } else if((ac.protocolVersion & 1) == 0) {
      fail(DicomPdu::AbortInfo::InvalidPduParameter,
           QString("the peer does not use version 1 of the DICOM Upper Layer protocol (protocol version 0x%1)")
           .arg(ac.protocolVersion, 4, 16, QChar('0')));
    } else if(ac.hasMaxLength && ac.maxLength != 0 && ac.maxLength < MinPeerMaxLength) {
      fail(DicomPdu::AbortInfo::InvalidPduParameter,
           QString("the peer receives PDUs of at most %1 bytes, which is too little").arg(ac.maxLength));
    } else {
      result = true;
      foreach(const DicomPdu::PresentationContext& answer, ac.contexts) {
        Context* found = NULL;
        for(int i=0; i < m_contexts.size(); i++) {
          if(m_contexts[i].id == answer.id)
            found = &m_contexts[i];
        }
        if(found == NULL) {
          result = fail(DicomPdu::AbortInfo::InvalidPduParameter,
                        QString("the peer answered the presentation context %1, which was not proposed").arg(answer.id));
          break;
        }
        found->result = answer.result;
        found->accepted = (answer.result == DicomPdu::PresentationContext::Accepted);
        if(found->accepted) {
          found->transferSyntax = answer.transferSyntaxes.first();
          if(found->transferSyntaxes.contains(found->transferSyntax) == false) {
            result = fail(DicomPdu::AbortInfo::InvalidPduParameter,
                          QString("the peer accepted the presentation context %1 with the transfer syntax %2, "
                                  "which was not proposed").arg(answer.id).arg(QString::fromLatin1(found->transferSyntax)));
            break;
          }
        }
      }
      if(result) {
        foreach(const DicomPdu::RoleSelection& selection, ac.roles) {
          Role role;
          role.sopClassUID = selection.sopClassUID;
          role.scu = selection.scu;
          role.scp = selection.scp;
          m_acceptedRoles.append(role);
        }
        m_peerMaxLength = ac.hasMaxLength ? ac.maxLength : 0;
        m_peerImplementationClassUID = ac.implementationClassUID;
        m_peerImplementationVersionName = ac.implementationVersionName;
        m_state = Established;
        m_error = QString();
      }
    }
  }

  RETURN(result);
  return result;
}

//---------------------------------------------------------------------------------------------
// the acceptor

bool CDicomAssociation::indicate(QIODevice* device)
{
  ENTER();
  bool result = false;

  if(m_state != Idle || m_pDevice != NULL) {
    m_error = QString("the association was requested before");
    RETURN(result);
    return result;
  }
  if(device == NULL || device->isOpen() == false || device->isReadable() == false || device->isWritable() == false) {
    m_error = QString("there is no connection to the peer");
    RETURN(result);
    return result;
  }
  m_pDevice = device;
  m_bAcceptor = true;
  m_contexts.clear();

  quint8 type = 0;
  QByteArray pdu;
  QString problem;
  DicomPdu::Associate rq;
  if(readPdu(type, pdu) == false) {
    // (no request in time: the connection is closed without a word, AA-2)
    if(m_state != Closed)
      closeDevice();
  } else if(type != DicomPdu::AssociateRQ) {
    // (AA-1)
    m_error = QString("the peer sent %1 instead of the request of an association").arg(DicomPdu::typeName(type));
    abortBy(0, 0);
  } else if(DicomPdu::decodeAssociate(pdu, rq, problem) == false) {
    m_error = QString("the request of the peer cannot be read: %1").arg(problem);
    writePdu(DicomPdu::encodeReject(DicomPdu::Reject()));
    closeDevice();
    m_error = QString("the request of the peer cannot be read: %1").arg(problem);
  } else if((rq.protocolVersion & 1) == 0) {
    // (AE-6)
    DicomPdu::Reject reject;
    reject.source = 2;
    reject.reason = 2;
    writePdu(DicomPdu::encodeReject(reject));
    closeDevice();
    m_error = QString("the peer does not use version 1 of the DICOM Upper Layer protocol (protocol version 0x%1)")
              .arg(rq.protocolVersion, 4, 16, QChar('0'));
  } else if(rq.applicationContext != DicomPdu::ApplicationContext) {
    DicomPdu::Reject reject;
    reject.source = 1;
    reject.reason = 2;
    writePdu(DicomPdu::encodeReject(reject));
    closeDevice();
    m_error = QString("the peer requests the application context %1, which is not the one of DICOM")
              .arg(QString::fromLatin1(rq.applicationContext));
  } else if(rq.hasMaxLength && rq.maxLength != 0 && rq.maxLength < MinPeerMaxLength) {
    m_error = QString("the peer receives PDUs of at most %1 bytes, which is too little").arg(rq.maxLength);
    writePdu(DicomPdu::encodeReject(DicomPdu::Reject()));
    closeDevice();
    m_error = QString("the peer receives PDUs of at most %1 bytes, which is too little").arg(rq.maxLength);
  } else {
    m_callingAETitle = rq.callingAETitle;
    m_calledAETitle = rq.calledAETitle;
    foreach(const DicomPdu::PresentationContext& proposed, rq.contexts) {
      Context context;
      context.id = proposed.id;
      context.abstractSyntax = proposed.abstractSyntax;
      context.transferSyntaxes = proposed.transferSyntaxes;
      context.result = DicomPdu::PresentationContext::AbstractSyntaxNotSupported;
      m_contexts.append(context);
    }
    m_peerMaxLength = rq.hasMaxLength ? rq.maxLength : 0;
    m_peerImplementationClassUID = rq.implementationClassUID;
    m_peerImplementationVersionName = rq.implementationVersionName;
    m_state = Indicated;
    m_error = QString();
    result = true;
  }

  RETURN(result);
  return result;
}

bool CDicomAssociation::acceptContext(quint8 id, const QByteArray& transferSyntax)
{
  if(m_state != Indicated)
    return false;
  for(int i=0; i < m_contexts.size(); i++) {
    if(m_contexts[i].id == id && m_contexts[i].transferSyntaxes.contains(transferSyntax)) {
      m_contexts[i].accepted = true;
      m_contexts[i].result = DicomPdu::PresentationContext::Accepted;
      m_contexts[i].transferSyntax = transferSyntax;
      return true;
    }
  }
  return false;
}

bool CDicomAssociation::rejectContext(quint8 id, quint8 result)
{
  if(m_state != Indicated || result == DicomPdu::PresentationContext::Accepted)
    return false;
  for(int i=0; i < m_contexts.size(); i++) {
    if(m_contexts[i].id == id) {
      m_contexts[i].accepted = false;
      m_contexts[i].result = result;
      m_contexts[i].transferSyntax.clear();
      return true;
    }
  }
  return false;
}

bool CDicomAssociation::acknowledge()
{
  ENTER();
  bool result = false;

  if(m_state != Indicated) {
    m_error = QString("there is no request of an association to answer");
    RETURN(result);
    return result;
  }

  // the AE titles are those of the request (PS3.8 table 9-17)
  DicomPdu::Associate ac;
  ac.calledAETitle = m_calledAETitle.isEmpty() ? QByteArray(" ") : m_calledAETitle;
  ac.callingAETitle = m_callingAETitle.isEmpty() ? QByteArray(" ") : m_callingAETitle;
  ac.applicationContext = DicomPdu::ApplicationContext;
  foreach(const Context& context, m_contexts) {
    DicomPdu::PresentationContext answer;
    answer.id = context.id;
    answer.result = context.result;
    // (the transfer syntax of a context that is rejected has no meaning: the first one proposed)
    answer.transferSyntaxes << (context.accepted ? context.transferSyntax : context.transferSyntaxes.first());
    ac.contexts.append(answer);
  }
  ac.hasMaxLength = true;
  ac.maxLength = m_maxLength;
  ac.implementationClassUID = m_implementationClassUID;
  ac.implementationVersionName = m_implementationVersionName;

  const QByteArray encoded = DicomPdu::encodeAssociate(DicomPdu::AssociateAC, ac);
  if(encoded.isEmpty()) {
    m_error = QString("the request of the association cannot be answered: an AE title or a UID is not valid");
    abortBy(2, DicomPdu::AbortInfo::NotSpecified);
  } else if(writePdu(encoded) == false) {
    closeDevice();
  } else {
    m_state = Established;
    m_error = QString();
    result = true;
  }

  RETURN(result);
  return result;
}

bool CDicomAssociation::reject(quint8 result, quint8 source, quint8 reason)
{
  if(m_state != Indicated) {
    m_error = QString("there is no request of an association to answer");
    return false;
  }
  DicomPdu::Reject rj;
  rj.result = result;
  rj.source = source;
  rj.reason = reason;
  const bool written = writePdu(DicomPdu::encodeReject(rj));
  const QString error = m_error;
  closeDevice();
  m_error = written ? QString() : error;
  return written;
}

int CDicomAssociation::fragmentSize() const
{
  quint32 limit = MaxSentLength;
  if(m_peerMaxLength != 0 && m_peerMaxLength < limit)
    limit = m_peerMaxLength;
  // (fragments have an even number of bytes, PS3.8 annex E)
  return static_cast<int>((limit - DicomPdu::ValueHeaderSize) & ~static_cast<quint32>(1));
}

bool CDicomAssociation::sendFragments(quint8 contextId, bool command, const QByteArray& data)
{
  const int size = fragmentSize();
  int pos = 0;
  do {
    DicomPdu::Value value;
    value.contextId = contextId;
    value.command = command;
    value.data = data.mid(pos, size);
    pos += value.data.size();
    value.last = (pos >= data.size());
    if(writePdu(DicomPdu::encodeData(QList<DicomPdu::Value>() << value)) == false)
      return false;
  } while(pos < data.size());
  return true;
}

bool CDicomAssociation::sendCommand(const CDicomMessage& message)
{
  ENTER();
  bool result = false;

  const Context* found = context(message.contextId);
  if(m_state != Established) {
    m_error = QString("the association is not established");
  } else if(m_dataContext != 0) {
    m_error = QString("the data set of the message sent before is not complete");
  } else if(found == NULL || found->accepted == false) {
    m_error = QString("the message has no accepted presentation context (ID %1)").arg(message.contextId);
  } else if(message.commandField() == 0) {
    m_error = QString("the message has no command");
  } else if(message.hasDataSet() == false) {
    m_error = QString("the Command Data Set Type of the message does not fit its data set");
  } else if(sendFragments(message.contextId, true, message.encodeCommand()) == false) {
    closeDevice();
  } else {
    m_dataContext = message.contextId;
    m_dataBuffer.clear();
    result = true;
  }

  RETURN(result);
  return result;
}

bool CDicomAssociation::sendData(const QByteArray& data)
{
  if(m_state != Established || m_dataContext == 0) {
    m_error = QString("no data set is being sent");
    return false;
  }

  // Fragments that are full are sent; the last bytes wait for endData(), which
  // sends them as the last fragment.
  m_dataBuffer.append(data);
  const int size = fragmentSize();
  int pos = 0;
  while(m_dataBuffer.size() - pos > size) {
    DicomPdu::Value value;
    value.contextId = m_dataContext;
    value.data = m_dataBuffer.mid(pos, size);
    pos += size;
    if(writePdu(DicomPdu::encodeData(QList<DicomPdu::Value>() << value)) == false) {
      closeDevice();
      return false;
    }
  }
  m_dataBuffer.remove(0, pos);
  return true;
}

bool CDicomAssociation::endData()
{
  if(m_state != Established || m_dataContext == 0) {
    m_error = QString("no data set is being sent");
    return false;
  }

  DicomPdu::Value value;
  value.contextId = m_dataContext;
  value.last = true;
  value.data = m_dataBuffer;
  m_dataContext = 0;
  m_dataBuffer.clear();
  if(writePdu(DicomPdu::encodeData(QList<DicomPdu::Value>() << value)) == false) {
    closeDevice();
    return false;
  }
  return true;
}

bool CDicomAssociation::send(const CDicomMessage& message)
{
  ENTER();
  bool result = false;

  const Context* found = context(message.contextId);
  if(m_state != Established) {
    m_error = QString("the association is not established");
  } else if(m_dataContext != 0) {
    m_error = QString("the data set of the message sent before is not complete");
  } else if(found == NULL || found->accepted == false) {
    m_error = QString("the message has no accepted presentation context (ID %1)").arg(message.contextId);
  } else if(message.commandField() == 0) {
    m_error = QString("the message has no command");
  } else if(message.hasDataSet() != (message.dataSet.isEmpty() == false)) {
    m_error = QString("the Command Data Set Type of the message does not fit its data set");
  } else if(message.hasDataSet()) {
    result = sendCommand(message) && sendData(message.dataSet) && endData();
  } else if(sendFragments(message.contextId, true, message.encodeCommand()) == false) {
    closeDevice();
  } else {
    result = true;
  }

  RETURN(result);
  return result;
}

// The next presentation data value of the peer, of those read already or of the next
// P-DATA-TF PDU. False if there is none: the association has ended then, one way or
// the other.
bool CDicomAssociation::nextValue(DicomPdu::Value& value)
{
  while(m_values.isEmpty()) {
    quint8 type = 0;
    QByteArray pdu;
    if(readPdu(type, pdu) == false) {
      // nothing: abort, unless the PDU itself aborted the association already
      if(m_state != Closed)
        abortBy(0, 0);
      return false;
    }
    if(type == DicomPdu::DataTF) {
      QString problem;
      QList<DicomPdu::Value> values;
      if(DicomPdu::decodeData(pdu, values, problem) == false)
        return fail(DicomPdu::AbortInfo::InvalidPduParameter, QString("the peer sent data that cannot be read: %1").arg(problem));
      m_values.append(values);
    } else if(type == DicomPdu::ReleaseRQ) {
      // the peer releases the association (AR-2, AR-4)
      m_bReleased = writePdu(DicomPdu::encodeReleaseRP());
      closeDevice();
      m_error = QString("the peer released the association");
      return false;
    } else {
      return closedBy(type, pdu);
    }
  }

  value = m_values.takeFirst();
  const Context* found = context(value.contextId);
  if(found == NULL || found->accepted == false)
    return fail(DicomPdu::AbortInfo::InvalidPduParameter,
                QString("the peer sent data in the presentation context %1, which is not accepted").arg(value.contextId));
  return true;
}

bool CDicomAssociation::receiveCommand(CDicomMessage& message)
{
  ENTER();
  bool result = false;

  message = CDicomMessage();
  m_bDataSetWritten = true;
  m_dataSetLength = 0;

  if(m_state != Established) {
    m_error = QString("the association is not established");
  } else if(m_readContext != 0) {
    m_error = QString("the data set of the message read before is not read yet");
  } else {
    QByteArray command;
    quint8 contextId = 0;
    DicomPdu::Value value;
    bool done = false;
    while(done == false && nextValue(value)) {
      if(contextId != 0 && value.contextId != contextId) {
        fail(DicomPdu::AbortInfo::UnexpectedPduParameter,
             QString("the peer sent the fragments of a message in the presentation contexts %1 and %2")
             .arg(contextId).arg(value.contextId));
        done = true;
      } else if(value.command == false) {
        fail(DicomPdu::AbortInfo::UnexpectedPduParameter, QString("the peer sent a data set without a command"));
        done = true;
      } else if(command.size() > MaxCommandLength - value.data.size()) {
        fail(DicomPdu::AbortInfo::InvalidPduParameter,
             QString("the peer sent a command of more than %1 bytes").arg(MaxCommandLength + 0));
        done = true;
      } else {
        contextId = value.contextId;
        command.append(value.data);
        if(value.last) {
          QString problem;
          if(message.decodeCommand(command, problem) == false) {
            fail(DicomPdu::AbortInfo::InvalidPduParameter, problem);
          } else {
            message.contextId = contextId;
            if(message.hasDataSet())
              m_readContext = contextId;
            result = true;
          }
          done = true;
        }
      }
    }
  }

  if(result == false)
    message = CDicomMessage();

  RETURN(result);
  return result;
}

bool CDicomAssociation::receiveDataSet(QByteArray* data, QIODevice* device)
{
  ENTER();
  bool result = false;

  if(data != NULL)
    data->clear();
  m_bDataSetWritten = true;
  m_dataSetLength = 0;

  if(m_state != Established || m_readContext == 0) {
    m_error = QString("there is no data set to read");
  } else {
    const quint8 contextId = m_readContext;
    m_readContext = 0;
    DicomPdu::Value value;
    bool done = false;
    while(done == false && nextValue(value)) {
      if(value.contextId != contextId) {
        fail(DicomPdu::AbortInfo::UnexpectedPduParameter,
             QString("the peer sent the fragments of a message in the presentation contexts %1 and %2")
             .arg(contextId).arg(value.contextId));
        done = true;
      } else if(value.command) {
        fail(DicomPdu::AbortInfo::UnexpectedPduParameter, QString("the peer sent a command in the data set of a message"));
        done = true;
      } else if(data != NULL && data->size() > MaxDataSetLength - value.data.size()) {
        fail(DicomPdu::AbortInfo::InvalidPduParameter,
             QString("the peer sent a data set of more than %1 bytes").arg(MaxDataSetLength + 0));
        done = true;
      } else {
        m_dataSetLength += value.data.size();
        if(data != NULL)
          data->append(value.data);
        // (what cannot be written is read all the same: the message is to be answered)
        if(device != NULL && m_bDataSetWritten && device->write(value.data) != value.data.size())
          m_bDataSetWritten = false;
        if(value.last) {
          result = true;
          done = true;
        }
      }
    }
  }

  if(result == false && data != NULL)
    data->clear();

  RETURN(result);
  return result;
}

bool CDicomAssociation::receive(CDicomMessage& message, QIODevice* dataSet)
{
  bool result = receiveCommand(message);
  if(result && message.hasDataSet())
    result = receiveDataSet(dataSet == NULL ? &message.dataSet : NULL, dataSet);
  if(result == false)
    message = CDicomMessage();
  return result;
}

bool CDicomAssociation::release()
{
  ENTER();
  bool result = false;

  if(m_state != Established) {
    m_error = QString("the association is not established");
    RETURN(result);
    return result;
  }

  if(writePdu(DicomPdu::encodeReleaseRQ()) == false) {
    closeDevice();
  } else {
    bool done = false;
    bool collision = false;
    while(done == false) {
      quint8 type = 0;
      QByteArray pdu;
      if(readPdu(type, pdu) == false) {
        // no confirmation: abort, unless the PDU itself aborted the association already
        if(m_state != Closed) {
          abortBy(0, 0);
          m_error = QString("the release of the association was not confirmed: %1").arg(m_error);
        }
        done = true;
      } else if(type == DicomPdu::ReleaseRP) {
        result = (collision == false) || writePdu(DicomPdu::encodeReleaseRP());
        const QString problem = m_error;
        closeDevice();
        m_error = result ? QString() : problem;
        done = true;
      } else if(type == DicomPdu::DataTF) {
        // data the peer sent before it read the request (AR-6)
      } else if(type == DicomPdu::ReleaseRQ) {
        // Both released at the same time (AR-8): the requestor of the association
        // confirms first and awaits the confirmation of the acceptor (AR-9); the
        // acceptor awaits the confirmation of the requestor and then confirms (AR-10, AR-4).
        if(m_bAcceptor) {
          collision = true;
        } else if(writePdu(DicomPdu::encodeReleaseRP()) == false) {
          closeDevice();
          done = true;
        }
      } else {
        closedBy(type, pdu);
        done = true;
      }
    }
  }

  RETURN(result);
  return result;
}

void CDicomAssociation::abort()
{
  if(m_state != Established || m_pDevice == NULL)
    return;

  ENTER();
  abortBy(0, 0);
  LEAVE();
}
