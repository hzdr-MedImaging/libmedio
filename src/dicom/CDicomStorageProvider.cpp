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


//! @file CDicomStorageProvider.cpp
//! @brief private: contains the implementation of the class CDicomStorageProvider

#include "CDicomStorageProvider.h"
#include "CDicomAssociation.h"
#include "CDicomCodec.h"
#include "CDicomInstance.h"
#include "CDicomMessage.h"
#include "MedIOFileMode.h"

#include <QDir>
#include <QFile>

#include <rtdebug.h>

namespace {

const quint32 TagSOPClassUID = 0x00080016;
const quint32 TagSOPInstanceUID = 0x00080018;
const quint32 TagStudyInstanceUID = 0x0020000D;
const quint32 TagSeriesInstanceUID = 0x0020000E;

// a UID of a data set without its padding
QByteArray uidOf(const CDicomDataSet& dataSet, quint32 tag)
{
  const CDicomDataSet::Element* element = dataSet.find(tag);
  QByteArray uid = element != NULL ? element->value : QByteArray();
  while(uid.endsWith('\0') || uid.endsWith(' '))
    uid.chop(1);
  return uid;
}

// removes a file unless it was given its name
class TemporaryFile
{
  public:
    explicit TemporaryFile(const QString& name) : m_name(name) { }
    ~TemporaryFile() { if(m_name.isEmpty() == false) QFile::remove(m_name); }
    void keep() { m_name.clear(); }

  private:
    TemporaryFile(const TemporaryFile&);
    TemporaryFile& operator=(const TemporaryFile&);
    QString m_name;
};

} // namespace

CDicomStorageProvider::CDicomStorageProvider()
  : m_aeTitle("LIBMEDIO"),
    m_bCalledRequired(false),
    m_timeout(CDicomAssociation::DefaultTimeout),
    m_echoes(0)
{
}

void CDicomStorageProvider::setAETitle(const QByteArray& title)
{
  m_aeTitle = title.trimmed();
}

void CDicomStorageProvider::setCalledAETitleRequired(bool required)
{
  m_bCalledRequired = required;
}

void CDicomStorageProvider::setCallers(const QList<QByteArray>& titles)
{
  m_callers.clear();
  foreach(const QByteArray& title, titles)
    m_callers.append(title.trimmed());
}

void CDicomStorageProvider::setDirectory(const QString& directory)
{
  m_directory = directory;
}

void CDicomStorageProvider::setImplementation(const QByteArray& classUID, const QByteArray& versionName)
{
  m_implementationClassUID = classUID;
  m_implementationVersionName = versionName;
}

void CDicomStorageProvider::setTimeout(int msecs)
{
  m_timeout = msecs > 0 ? msecs : CDicomAssociation::DefaultTimeout;
}

QByteArray CDicomStorageProvider::callingAETitle() const
{
  return m_callingAETitle;
}

QList<CDicomStorageProvider::Stored> CDicomStorageProvider::stored() const
{
  return m_stored;
}

int CDicomStorageProvider::echoes() const
{
  return m_echoes;
}

QString CDicomStorageProvider::error() const
{
  return m_error;
}

bool CDicomStorageProvider::isStorageClass(const QByteArray& uid)
{
  static const char prefix[] = "1.2.840.10008.5.1.4.1.1.";
  return uid.startsWith(prefix) && uid.size() > static_cast<int>(sizeof(prefix) - 1) && isValidUID(uid);
}

bool CDicomStorageProvider::isAcceptedSyntax(const QByteArray& uid)
{
  if(uid == CDicomTransferSyntax::ImplicitVRLittleEndian || uid == CDicomTransferSyntax::ExplicitVRLittleEndian ||
     uid == CDicomTransferSyntax::ExplicitVRBigEndian || uid == CDicomTransferSyntax::DeflatedExplicitVRLittleEndian)
    return true;
  return DicomCodec::isSupported(uid);
}

QByteArray CDicomStorageProvider::chooseSyntax(const QList<QByteArray>& proposed)
{
  foreach(const QByteArray& uid, proposed) {
    if(isAcceptedSyntax(uid))
      return uid;
  }
  return QByteArray();
}

bool CDicomStorageProvider::isValidUID(const QByteArray& uid)
{
  if(uid.isEmpty() || uid.size() > 64 || uid.startsWith('.') || uid.endsWith('.') || uid.contains(".."))
    return false;
  for(int i=0; i < uid.size(); i++) {
    if((uid[i] < '0' || uid[i] > '9') && uid[i] != '.')
      return false;
  }
  return true;
}

bool CDicomStorageProvider::serve(QIODevice* device)
{
  ENTER();
  bool result = false;

  m_callingAETitle.clear();
  m_stored.clear();
  m_echoes = 0;
  m_error.clear();

  CDicomAssociation association;
  association.setTimeout(m_timeout);
  if(m_implementationClassUID.isEmpty() == false)
    association.setImplementation(m_implementationClassUID, m_implementationVersionName);
  if(association.indicate(device) == false) {
    m_error = association.error();
    RETURN(result);
    return result;
  }
  m_callingAETitle = association.callingAETitle();

  // who is accepted (the reasons of an A-ASSOCIATE-RJ of the service user, PS3.8 table 9-21)
  const bool storing = (m_directory.isEmpty() == false);
  if(m_bCalledRequired && association.calledAETitle() != m_aeTitle) {
    m_error = QString("the association of %1 was rejected: it calls the AE title %2, not %3")
              .arg(QString::fromLatin1(m_callingAETitle), QString::fromLatin1(association.calledAETitle()),
                   QString::fromLatin1(m_aeTitle));
    association.reject(1, 1, 7);
  } else if(m_callers.isEmpty() == false && m_callers.contains(m_callingAETitle) == false) {
    m_error = QString("the association of %1 was rejected: its AE title is none of those that are accepted")
              .arg(QString::fromLatin1(m_callingAETitle));
    association.reject(1, 1, 3);
  } else if(storing && QDir().mkpath(m_directory) == false) {
    // (transient: no reason given)
    m_error = QString("the association of %1 was rejected: the directory %2 cannot be created")
              .arg(QString::fromLatin1(m_callingAETitle), m_directory);
    association.reject(2, 1, 1);
  }
  if(m_error.isEmpty() == false) {
    RETURN(result);
    return result;
  }

  // the presentation contexts
  foreach(const CDicomAssociation::Context& context, association.contexts()) {
    if(context.abstractSyntax == DicomSopClass::Verification) {
      // (messages without data set: any transfer syntax without compression)
      QByteArray syntax;
      foreach(const QByteArray& uid, context.transferSyntaxes) {
        if(syntax.isEmpty() && CDicomTransferSyntax::ofUID(uid).encapsulated == false && isAcceptedSyntax(uid))
          syntax = uid;
      }
      if(syntax.isEmpty())
        association.rejectContext(context.id, DicomPdu::PresentationContext::TransferSyntaxesNotSupported);
      else
        association.acceptContext(context.id, syntax);
    } else if(storing && isStorageClass(context.abstractSyntax)) {
      const QByteArray syntax = chooseSyntax(context.transferSyntaxes);
      if(syntax.isEmpty())
        association.rejectContext(context.id, DicomPdu::PresentationContext::TransferSyntaxesNotSupported);
      else
        association.acceptContext(context.id, syntax);
    } else {
      association.rejectContext(context.id, DicomPdu::PresentationContext::AbstractSyntaxNotSupported);
    }
  }
  if(association.acknowledge() == false) {
    m_error = association.error();
    RETURN(result);
    return result;
  }

  // the messages, until the node releases the association
  CDicomMessage request;
  bool alive = true;
  while(alive && association.receiveCommand(request)) {
    const quint16 field = request.commandField();
    quint16 id = 0;
    request.number(DicomCommand::MessageID, id);

    if(field == DicomCommand::CEchoRQ && request.hasDataSet() == false) {
      alive = association.send(CDicomMessage::echoResponse(request.contextId, id, DicomCommand::StatusSuccess));
      if(alive)
        m_echoes++;
    } else if(field == DicomCommand::CStoreRQ && request.hasDataSet()) {
      alive = store(association, request);
    } else if((field & 0x8000) == 0) {
      // another request: its data set is read, the answer is that it is not known
      if(request.hasDataSet())
        alive = association.receiveDataSet(NULL);
      if(alive) {
        CDicomMessage response;
        response.contextId = request.contextId;
        response.command.setUnsigned(DicomCommand::CommandField, static_cast<quint16>(field | 0x8000));
        response.command.setUnsigned(DicomCommand::MessageIDBeingRespondedTo, id);
        response.command.setUnsigned(DicomCommand::CommandDataSetType, DicomCommand::NoDataSet);
        response.command.setUnsigned(DicomCommand::Status, DicomCommand::StatusUnrecognizedOperation);
        alive = association.send(response);
      }
    } else {
      // (a response to nothing that was asked)
      m_error = QString("%1 sent a response (Command Field 0x%2) to no request")
                .arg(QString::fromLatin1(m_callingAETitle)).arg(field, 4, 16, QChar('0'));
      association.abort();
      alive = false;
    }
  }

  if(association.wasReleased())
    result = true;
  else if(m_error.isEmpty())
    m_error = QString("the association of %1 ended: %2").arg(QString::fromLatin1(m_callingAETitle), association.error());

  RETURN(result);
  return result;
}

bool CDicomStorageProvider::store(CDicomAssociation& association, const CDicomMessage& request, const QByteArray& source)
{
  m_callingAETitle = source;
  return store(association, request);
}

void CDicomStorageProvider::clear()
{
  m_callingAETitle.clear();
  m_stored.clear();
  m_echoes = 0;
  m_error.clear();
}

bool CDicomStorageProvider::store(CDicomAssociation& association, const CDicomMessage& request)
{
  ENTER();

  quint16 id = 0;
  request.number(DicomCommand::MessageID, id);
  const QByteArray sopClassUID = request.uid(DicomCommand::AffectedSOPClassUID);
  const QByteArray sopInstanceUID = request.uid(DicomCommand::AffectedSOPInstanceUID);
  const CDicomAssociation::Context* context = association.context(request.contextId);
  const QByteArray syntax = context != NULL ? context->transferSyntax : QByteArray();

  quint16 status = DicomCommand::StatusSuccess;
  bool alive = true;
  Stored stored;
  stored.sopClassUID = sopClassUID;
  stored.sopInstanceUID = sopInstanceUID;
  stored.transferSyntaxUID = syntax;

  if(context == NULL || sopClassUID != context->abstractSyntax || isStorageClass(sopClassUID) == false) {
    // (not the SOP class of the presentation context)
    alive = association.receiveDataSet(NULL);
    status = DicomCommand::StatusSOPClassNotSupported;
  } else if(isValidUID(sopInstanceUID) == false) {
    alive = association.receiveDataSet(NULL);
    status = DicomCommand::StatusCannotUnderstand;
  } else {
    // the file under a temporary name: the file meta information, then the data set as it arrives
    const QString temporary = MedIOFileMode::unusedName(QDir(m_directory).filePath("receiving"), ".tmp");
    TemporaryFile guard(temporary);
    QFile file(temporary);
    const QByteArray header = CDicomInstance::fileHeader(sopClassUID, sopInstanceUID, syntax, m_callingAETitle);
    const bool opened = file.open(QIODevice::WriteOnly) && file.write(header) == header.size();
    alive = association.receiveDataSet(NULL, opened ? &file : NULL);
    const bool written = opened && alive && association.dataSetWritten() && file.flush();
    file.close();

    if(alive == false) {
      // (the association ended in the data set: nothing of it is kept)
    } else if(written == false) {
      status = DicomCommand::StatusOutOfResources;
    } else {
      // what was received: a data set of that instance, with the UIDs of its study and series
      CDicomInstance instance;
      if(instance.read(temporary) == false) {
        status = DicomCommand::StatusCannotUnderstand;
      } else {
        const CDicomDataSet& dataSet = instance.dataSet();
        const QByteArray study = uidOf(dataSet, TagStudyInstanceUID);
        const QByteArray series = uidOf(dataSet, TagSeriesInstanceUID);
        const QByteArray dataClass = uidOf(dataSet, TagSOPClassUID);
        const QByteArray dataInstance = uidOf(dataSet, TagSOPInstanceUID);
        if((dataClass.isEmpty() == false && dataClass != sopClassUID) ||
           (dataInstance.isEmpty() == false && dataInstance != sopInstanceUID)) {
          status = DicomCommand::StatusDataSetDoesNotMatch;
        } else if(isValidUID(study) == false || isValidUID(series) == false) {
          status = DicomCommand::StatusCannotUnderstand;
        } else {
          const QDir directory(m_directory);
          const QString seriesDirectory = directory.filePath(QString::fromLatin1(study) + "/" + QString::fromLatin1(series));
          const QString name = QDir(seriesDirectory).filePath(QString::fromLatin1(sopInstanceUID) + ".dcm");
          if(directory.mkpath(seriesDirectory) == false || MedIOFileMode::replace(name, temporary) == false) {
            status = DicomCommand::StatusOutOfResources;
          } else {
            guard.keep();
            stored.fileName = name;
            stored.seriesDirectory = seriesDirectory;
          }
        }
      }
    }
  }

  if(alive) {
    if(status != DicomCommand::StatusSuccess)
      W("the instance %s of %s was not stored: %s", sopInstanceUID.constData(), m_callingAETitle.constData(),
        qPrintable(CDicomMessage::storeStatusText(status)));
    // (the file is there, whether the node gets to know or not)
    if(status == DicomCommand::StatusSuccess)
      m_stored.append(stored);
    alive = association.send(CDicomMessage::storeResponse(request.contextId, id, sopClassUID, sopInstanceUID, status));
  }

  RETURN(alive);
  return alive;
}
