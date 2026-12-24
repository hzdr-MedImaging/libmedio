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


//! @file CDicomQueryUser.cpp
//! @brief private: contains the implementation of the class CDicomQueryUser

#include "CDicomQueryUser.h"
#include "CDicomAssociation.h"
#include "CDicomCodec.h"
#include "CDicomInstance.h"
#include "CDicomMessage.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QStringList>

#include <rtdebug.h>

namespace {

const quint32 TagQueryRetrieveLevel = 0x00080052;

// The storage SOP classes proposed for C-GET (PS3.6 annex A): the images of the
// modalities, and the other objects studies with PET, CT and MR images have.
const char* const StorageClasses[] = {
  "1.2.840.10008.5.1.4.1.1.1",        // Computed Radiography Image Storage
  "1.2.840.10008.5.1.4.1.1.1.1",      // Digital X-Ray Image Storage - For Presentation
  "1.2.840.10008.5.1.4.1.1.2",        // CT Image Storage
  "1.2.840.10008.5.1.4.1.1.2.1",      // Enhanced CT Image Storage
  "1.2.840.10008.5.1.4.1.1.2.2",      // Legacy Converted Enhanced CT Image Storage
  "1.2.840.10008.5.1.4.1.1.4",        // MR Image Storage
  "1.2.840.10008.5.1.4.1.1.4.1",      // Enhanced MR Image Storage
  "1.2.840.10008.5.1.4.1.1.4.2",      // MR Spectroscopy Storage
  "1.2.840.10008.5.1.4.1.1.4.4",      // Legacy Converted Enhanced MR Image Storage
  "1.2.840.10008.5.1.4.1.1.6.1",      // Ultrasound Image Storage
  "1.2.840.10008.5.1.4.1.1.3.1",      // Ultrasound Multi-frame Image Storage
  "1.2.840.10008.5.1.4.1.1.7",        // Secondary Capture Image Storage
  "1.2.840.10008.5.1.4.1.1.7.2",      // Multi-frame Grayscale Byte Secondary Capture Image Storage
  "1.2.840.10008.5.1.4.1.1.7.3",      // Multi-frame Grayscale Word Secondary Capture Image Storage
  "1.2.840.10008.5.1.4.1.1.7.4",      // Multi-frame True Color Secondary Capture Image Storage
  "1.2.840.10008.5.1.4.1.1.12.1",     // X-Ray Angiographic Image Storage
  "1.2.840.10008.5.1.4.1.1.12.2",     // X-Ray Radiofluoroscopic Image Storage
  "1.2.840.10008.5.1.4.1.1.20",       // Nuclear Medicine Image Storage
  "1.2.840.10008.5.1.4.1.1.30",       // Parametric Map Storage
  "1.2.840.10008.5.1.4.1.1.66",       // Raw Data Storage
  "1.2.840.10008.5.1.4.1.1.66.1",     // Spatial Registration Storage
  "1.2.840.10008.5.1.4.1.1.66.3",     // Deformable Spatial Registration Storage
  "1.2.840.10008.5.1.4.1.1.66.4",     // Segmentation Storage
  "1.2.840.10008.5.1.4.1.1.67",       // Real World Value Mapping Storage
  "1.2.840.10008.5.1.4.1.1.11.1",     // Grayscale Softcopy Presentation State Storage
  "1.2.840.10008.5.1.4.1.1.128",      // Positron Emission Tomography Image Storage
  "1.2.840.10008.5.1.4.1.1.130",      // Enhanced PET Image Storage
  "1.2.840.10008.5.1.4.1.1.128.1",    // Legacy Converted Enhanced PET Image Storage
  "1.2.840.10008.5.1.4.1.1.88.11",    // Basic Text SR Storage
  "1.2.840.10008.5.1.4.1.1.88.22",    // Enhanced SR Storage
  "1.2.840.10008.5.1.4.1.1.88.33",    // Comprehensive SR Storage
  "1.2.840.10008.5.1.4.1.1.88.67",    // X-Ray Radiation Dose SR Storage
  "1.2.840.10008.5.1.4.1.1.88.68",    // Radiopharmaceutical Radiation Dose SR Storage
  "1.2.840.10008.5.1.4.1.1.88.59",    // Key Object Selection Document Storage
  "1.2.840.10008.5.1.4.1.1.104.1",    // Encapsulated PDF Storage
  "1.2.840.10008.5.1.4.1.1.481.1",    // RT Image Storage
  "1.2.840.10008.5.1.4.1.1.481.2",    // RT Dose Storage
  "1.2.840.10008.5.1.4.1.1.481.3",    // RT Structure Set Storage
  "1.2.840.10008.5.1.4.1.1.481.5",    // RT Plan Storage
  "1.2.840.10008.5.1.4.1.1.481.8",    // RT Ion Plan Storage
};

QList<QByteArray> nativeSyntaxes()
{
  return QList<QByteArray>() << CDicomTransferSyntax::ExplicitVRLittleEndian << CDicomTransferSyntax::ImplicitVRLittleEndian;
}

// true if text has a character Latin-1 does not have
bool beyondLatin1(const QJsonValue& value)
{
  if(value.isString()) {
    foreach(const QChar& c, value.toString()) {
      if(c.unicode() > 0xFF)
        return true;
    }
  } else if(value.isArray()) {
    foreach(const QJsonValue& item, value.toArray()) {
      if(beyondLatin1(item))
        return true;
    }
  }
  return false;
}

} // namespace

CDicomQueryUser::CDicomQueryUser()
  : m_messageId(0),
    m_completed(-1),
    m_failed(-1),
    m_warnings(-1)
{
}

QByteArray CDicomQueryUser::levelName(Level level)
{
  switch(level) {
    case Study:  return QByteArray("STUDY");
    case Series: return QByteArray("SERIES");
    case Image:  return QByteArray("IMAGE");
  }
  return QByteArray();
}

QList<QByteArray> CDicomQueryUser::storageClasses()
{
  QList<QByteArray> classes;
  for(unsigned i=0; i < sizeof(StorageClasses) / sizeof(StorageClasses[0]); i++)
    classes.append(StorageClasses[i]);
  return classes;
}

QList<QByteArray> CDicomQueryUser::storageSyntaxes()
{
  return nativeSyntaxes() << CDicomTransferSyntax::JPEGLosslessSV1 << CDicomTransferSyntax::JPEGLossless
                          << CDicomTransferSyntax::RLELossless;
}

void CDicomQueryUser::addFindContext(CDicomAssociation& association)
{
  association.addContext(DicomSopClass::StudyRootFind, nativeSyntaxes());
}

void CDicomQueryUser::addRetrieveContexts(CDicomAssociation& association, bool get, bool move)
{
  if(get)
    association.addContext(DicomSopClass::StudyRootGet, nativeSyntaxes());
  if(move)
    association.addContext(DicomSopClass::StudyRootMove, nativeSyntaxes());
  if(get) {
    // the instances come over this association: the requestor is their provider
    const QList<QByteArray> syntaxes = storageSyntaxes();
    foreach(const QByteArray& sopClass, storageClasses()) {
      association.addContext(sopClass, syntaxes);
      association.addRole(sopClass, false, true);
    }
  }
}

bool CDicomQueryUser::canFind(const CDicomAssociation& association)
{
  return association.acceptedContext(DicomSopClass::StudyRootFind) != 0;
}

bool CDicomQueryUser::canGet(const CDicomAssociation& association)
{
  return association.acceptedContext(DicomSopClass::StudyRootGet) != 0;
}

bool CDicomQueryUser::canMove(const CDicomAssociation& association)
{
  return association.acceptedContext(DicomSopClass::StudyRootMove) != 0;
}

QList<CDicomStorageProvider::Stored> CDicomQueryUser::stored() const
{
  return m_storage.stored();
}

int CDicomQueryUser::completed() const
{
  return m_completed;
}

int CDicomQueryUser::failed() const
{
  return m_failed;
}

int CDicomQueryUser::warnings() const
{
  return m_warnings;
}

bool CDicomQueryUser::identifier(Level level, const QJsonObject& keys, bool implicitVR, QByteArray& encoded, QString& error)
{
  encoded.clear();

  // (a key without value is returned: null, or an empty string)
  QJsonObject elements;
  bool utf8 = false;
  for(QJsonObject::const_iterator it = keys.constBegin(); it != keys.constEnd(); ++it) {
    const bool empty = it.value().isNull() || (it.value().isString() && it.value().toString().isEmpty());
    elements[it.key()] = empty ? QJsonValue() : it.value();
    utf8 = utf8 || beyondLatin1(it.value());
  }

  CDicomDataSet dataSet;
  dataSet.setUtf8(utf8);
  QStringList invalid;
  if(dataSet.fromJson(elements, &invalid) == false) {
    error = QString("%1 cannot be a key of a query").arg(invalid.join(", "));
    return false;
  }
  if(dataSet.contains(DicomTag::PixelData)) {
    error = QString("PixelData cannot be a key of a query");
    return false;
  }
  dataSet.insert(CDicomDataSet::Element(TagQueryRetrieveLevel, "CS", levelName(level)));
  if(dataSet.hasNonAscii())
    dataSet.insert(CDicomDataSet::Element(DicomTag::SpecificCharacterSet, "CS", utf8 ? "ISO_IR 192" : "ISO_IR 100"));
  else
    dataSet.remove(DicomTag::SpecificCharacterSet);

  encoded = implicitVR ? dataSet.encodeImplicit() : dataSet.encode();
  return true;
}

bool CDicomQueryUser::retrieveKeys(const QJsonObject& match, Level& level, QJsonObject& keys, QString& error)
{
  keys = QJsonObject();
  const QString study = match.value("StudyInstanceUID").toString();
  const QString series = match.value("SeriesInstanceUID").toString();
  const QString instance = match.value("SOPInstanceUID").toString();

  if(CDicomStorageProvider::isValidUID(study.toLatin1()) == false) {
    error = QString("what is retrieved needs the Study Instance UID of its study");
    return false;
  }
  keys["StudyInstanceUID"] = study;
  level = Study;
  if(series.isEmpty() == false) {
    if(CDicomStorageProvider::isValidUID(series.toLatin1()) == false) {
      error = QString("'%1' is no Series Instance UID").arg(series);
      return false;
    }
    keys["SeriesInstanceUID"] = series;
    level = Series;
  }
  if(instance.isEmpty() == false) {
    if(series.isEmpty() || CDicomStorageProvider::isValidUID(instance.toLatin1()) == false) {
      error = series.isEmpty() ? QString("an image is retrieved with the Series Instance UID of its series")
                               : QString("'%1' is no SOP Instance UID").arg(instance);
      return false;
    }
    keys["SOPInstanceUID"] = instance;
    level = Image;
  }
  return true;
}

void CDicomQueryUser::readCounts(const CDicomMessage& response)
{
  quint16 value = 0;
  m_completed = response.number(DicomCommand::NumberOfCompletedSuboperations, value) ? value : -1;
  m_failed = response.number(DicomCommand::NumberOfFailedSuboperations, value) ? value : -1;
  m_warnings = response.number(DicomCommand::NumberOfWarningSuboperations, value) ? value : -1;
}

bool CDicomQueryUser::find(CDicomAssociation& association, Level level, const QJsonObject& keys, int limit,
                           QList<QJsonObject>& matches, QString& error)
{
  ENTER();
  bool result = false;
  matches.clear();

  const quint8 context = association.acceptedContext(DicomSopClass::StudyRootFind);
  QByteArray encoded;
  if(association.isEstablished() == false) {
    error = QString("the association is not established");
  } else if(context == 0) {
    error = QString("the node does not offer queries (the Study Root Query/Retrieve Information Model - FIND)");
  } else {
    const bool implicitVR = (association.context(context)->transferSyntax == CDicomTransferSyntax::ImplicitVRLittleEndian);
    if(identifier(level, keys, implicitVR, encoded, error)) {
      m_messageId = static_cast<quint16>(m_messageId == 0xFFFF ? 1 : m_messageId + 1);
      CDicomMessage request = CDicomMessage::queryRequest(DicomCommand::CFindRQ, context, m_messageId, DicomSopClass::StudyRootFind);
      request.dataSet = encoded;
      if(association.send(request) == false) {
        error = association.error();
      } else {
        // the responses: a match each, until the one that is no more pending
        bool cancelled = false;
        bool done = false;
        while(done == false) {
          CDicomMessage response;
          quint16 value = 0;
          if(association.receive(response) == false) {
            error = association.error();
            done = true;
          } else if(response.commandField() != DicomCommand::CFindRSP ||
                    response.number(DicomCommand::MessageIDBeingRespondedTo, value) == false || value != m_messageId ||
                    response.number(DicomCommand::Status, value) == false) {
            error = QString("the node answered the query with another message (Command Field 0x%1)")
                    .arg(response.commandField(), 4, 16, QChar('0'));
            association.abort();
            done = true;
          } else if(CDicomMessage::isPending(value)) {
            CDicomDataSet::DecodeOptions options;
            options.vr = implicitVR ? CDicomDataSet::ImplicitVR : CDicomDataSet::ExplicitVR;
            CDicomDataSet dataSet;
            if(response.hasDataSet() == false || dataSet.decode(response.dataSet, options) == false) {
              error = QString("the node answered the query with a match that cannot be read");
              association.abort();
              done = true;
            } else if(cancelled == false) {
              // (matches that come after the query was cancelled are not taken)
              matches.append(dataSet.toJson());
              if(limit > 0 && matches.size() >= limit) {
                cancelled = true;
                if(association.send(CDicomMessage::cancelRequest(context, m_messageId)) == false) {
                  error = association.error();
                  done = true;
                }
              }
            }
          } else if(value == DicomCommand::StatusSuccess || (cancelled && value == DicomCommand::StatusCancel)) {
            result = true;
            done = true;
          } else {
            error = QString("the node did not answer the query: %1").arg(CDicomMessage::queryStatusText(value));
            done = true;
          }
        }
      }
    }
  }

  if(result == false)
    matches.clear();

  RETURN(result);
  return result;
}

quint16 CDicomQueryUser::sendRetrieve(CDicomAssociation& association, quint16 commandField, const char* sopClassUID,
                                      const QJsonObject& match, const QByteArray& destination, QString& error)
{
  const quint8 context = association.acceptedContext(sopClassUID);
  Level level = Study;
  QJsonObject keys;
  QByteArray encoded;
  if(retrieveKeys(match, level, keys, error) == false)
    return 0;
  const bool implicitVR = (association.context(context)->transferSyntax == CDicomTransferSyntax::ImplicitVRLittleEndian);
  if(identifier(level, keys, implicitVR, encoded, error) == false)
    return 0;

  m_messageId = static_cast<quint16>(m_messageId == 0xFFFF ? 1 : m_messageId + 1);
  CDicomMessage request = CDicomMessage::queryRequest(commandField, context, m_messageId, sopClassUID, destination);
  request.dataSet = encoded;
  if(association.send(request) == false) {
    error = association.error();
    return 0;
  }
  return m_messageId;
}

bool CDicomQueryUser::finished(quint16 status, const char* service, QString& error) const
{
  if(status == DicomCommand::StatusSuccess && m_failed <= 0)
    return true;
  QString counts;
  if(m_completed >= 0 || m_failed >= 0)
    counts = QString(" (%1 instances sent, %2 failed)").arg(qMax(0, m_completed) + qMax(0, m_warnings)).arg(qMax(0, m_failed));
  if(status == DicomCommand::StatusSuccess)
    error = QString("the node could not send all instances%1").arg(counts);
  else
    error = QString("the node did not complete the %1: %2%3").arg(service, CDicomMessage::queryStatusText(status), counts);
  return false;
}

bool CDicomQueryUser::get(CDicomAssociation& association, const QJsonObject& match, const QString& directory,
                          const QByteArray& source, QString& error)
{
  ENTER();
  bool result = false;

  m_storage.clear();
  m_storage.setDirectory(directory);
  m_completed = m_failed = m_warnings = -1;

  quint16 id = 0;
  if(association.isEstablished() == false)
    error = QString("the association is not established");
  else if(canGet(association) == false)
    error = QString("the node does not offer retrievals with C-GET (the Study Root Query/Retrieve Information Model - GET)");
  else
    id = sendRetrieve(association, DicomCommand::CGetRQ, DicomSopClass::StudyRootGet, match, QByteArray(), error);

  // the instances, each a C-STORE request of the node, between the responses
  bool done = (id == 0);
  while(done == false) {
    CDicomMessage message;
    quint16 value = 0;
    if(association.receiveCommand(message) == false) {
      error = association.error();
      done = true;
    } else if(message.commandField() == DicomCommand::CStoreRQ && message.hasDataSet()) {
      if(m_storage.store(association, message, source) == false) {
        error = association.error();
        done = true;
      }
    } else if(message.commandField() != DicomCommand::CGetRSP ||
              message.number(DicomCommand::MessageIDBeingRespondedTo, value) == false || value != id ||
              message.number(DicomCommand::Status, value) == false) {
      error = QString("the node answered the retrieval with another message (Command Field 0x%1)")
              .arg(message.commandField(), 4, 16, QChar('0'));
      association.abort();
      done = true;
    } else {
      // (a response may have a data set: the instances that failed)
      if(message.hasDataSet() && association.receiveDataSet(NULL) == false) {
        error = association.error();
        done = true;
      } else {
        readCounts(message);
        if(CDicomMessage::isPending(value) == false) {
          result = finished(value, "retrieval", error);
          done = true;
        }
      }
    }
  }

  RETURN(result);
  return result;
}

bool CDicomQueryUser::move(CDicomAssociation& association, const QJsonObject& match, const QByteArray& destination,
                           Listener& listener, int timeout, QString& error)
{
  ENTER();
  bool result = false;

  m_storage.clear();
  m_completed = m_failed = m_warnings = -1;

  quint16 id = 0;
  if(association.isEstablished() == false)
    error = QString("the association is not established");
  else if(canMove(association) == false)
    error = QString("the node does not offer retrievals with C-MOVE (the Study Root Query/Retrieve Information Model - MOVE)");
  else
    id = sendRetrieve(association, DicomCommand::CMoveRQ, DicomSopClass::StudyRootMove, match, destination, error);

  // The node sends the instances over associations of its own, which the listener
  // serves, and tells of its progress with responses here.
  QElapsedTimer quiet;
  quiet.start();
  bool done = (id == 0);
  while(done == false) {
    if(listener.serve(50)) {
      quiet.restart();
    } else if(association.waitForMessage(50)) {
      quiet.restart();
      CDicomMessage response;
      quint16 value = 0;
      if(association.receive(response) == false) {
        error = association.error();
        done = true;
      } else if(response.commandField() != DicomCommand::CMoveRSP ||
                response.number(DicomCommand::MessageIDBeingRespondedTo, value) == false || value != id ||
                response.number(DicomCommand::Status, value) == false) {
        error = QString("the node answered the retrieval with another message (Command Field 0x%1)")
                .arg(response.commandField(), 4, 16, QChar('0'));
        association.abort();
        done = true;
      } else {
        readCounts(response);
        if(CDicomMessage::isPending(value) == false) {
          // (an association the node has not ended yet)
          while(listener.serve(200)) { }
          result = finished(value, "retrieval", error);
          done = true;
        }
      }
    } else if(quiet.elapsed() > timeout) {
      error = QString("the node neither sent the instances nor answered within %1 s").arg(timeout / 1000.0);
      association.abort();
      done = true;
    }
  }

  RETURN(result);
  return result;
}
