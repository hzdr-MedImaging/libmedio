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


//! @file CDicomStorageFile.cpp
//! @brief private: contains the implementation of the class CDicomStorageFile

#include "CDicomStorageFile.h"
#include "CDicomAssociation.h"
#include "CDicomCodec.h"

#include <QFile>
#include <QtEndian>

#include <rtdebug.h>

namespace {

const quint32 TagSOPClassUID = 0x00080016;
const quint32 TagSOPInstanceUID = 0x00080018;
const quint32 TagSamplesPerPixel = 0x00280002;
const quint32 TagNumberOfFrames = 0x00280008;
const quint32 TagRows = 0x00280010;
const quint32 TagColumns = 0x00280011;
const quint32 TagBitsAllocated = 0x00280100;
const quint32 TagExtendedOffsetTableLengths = 0x7FE00002;

// the bytes of a file that are read and sent at once
const int ChunkSize = 1 << 20;

// a UID without its padding
QByteArray uidOf(const CDicomDataSet& dataSet, quint32 tag)
{
  const CDicomDataSet::Element* element = dataSet.find(tag);
  QByteArray uid = element != NULL ? element->value : QByteArray();
  while(uid.endsWith('\0') || uid.endsWith(' '))
    uid.chop(1);
  return uid;
}

// true if encode() leaves out no element of a data set: the values of the value
// representations with a length of 16 bits fit it
bool fitsExplicitVR(const CDicomDataSet& dataSet)
{
  foreach(const CDicomDataSet::Element& element, dataSet.elements()) {
    if(element.vr == "SQ") {
      foreach(const CDicomDataSet& item, element.items) {
        if(fitsExplicitVR(item) == false)
          return false;
      }
    } else if(CDicomDataSet::hasLongLength(element.vr) == false && element.value.size() > 0xFFFE) {
      return false;
    }
  }
  return true;
}

} // namespace

const char* const CDicomStorageFile::MediaStorageDirectory = "1.2.840.10008.1.3.10";

CDicomStorageFile::CDicomStorageFile()
  : m_bDecodable(false),
    m_rows(0),
    m_columns(0),
    m_frames(0),
    m_bytesPerValue(0)
{
}

bool CDicomStorageFile::read(const QString& fileName, QString& error)
{
  ENTER();
  bool result = false;

  m_sopClassUID.clear();
  m_sopInstanceUID.clear();
  m_bDecodable = false;

  if(m_instance.read(fileName) == false) {
    error = m_instance.error();
  } else {
    // the data set tells; the file meta information repeats it
    m_sopClassUID = uidOf(m_instance.dataSet(), TagSOPClassUID);
    if(m_sopClassUID.isEmpty())
      m_sopClassUID = uidOf(m_instance.metaInformation(), DicomTag::MediaStorageSOPClassUID);
    m_sopInstanceUID = uidOf(m_instance.dataSet(), TagSOPInstanceUID);
    if(m_sopInstanceUID.isEmpty())
      m_sopInstanceUID = uidOf(m_instance.metaInformation(), DicomTag::MediaStorageSOPInstanceUID);

    if(m_sopClassUID.isEmpty() || m_sopClassUID.size() > 64) {
      error = QString("the file has no SOP Class UID");
    } else if(m_sopInstanceUID.isEmpty() || m_sopInstanceUID.size() > 64) {
      error = QString("the file has no SOP Instance UID");
    } else {
      result = true;

      // compressed pixel data that can be decoded: grey scale images of a codec of libmedio
      const CDicomDataSet& dataSet = m_instance.dataSet();
      const CDicomTransferSyntax& syntax = m_instance.transferSyntax();
      if(syntax.encapsulated && m_instance.pixelTag() == DicomTag::PixelData && DicomCodec::isSupported(syntax.uid)) {
        m_rows = static_cast<int>(dataSet.number(TagRows));
        m_columns = static_cast<int>(dataSet.number(TagColumns));
        m_frames = static_cast<int>(dataSet.number(TagNumberOfFrames, 1.0));
        const int bits = static_cast<int>(dataSet.number(TagBitsAllocated));
        m_bytesPerValue = bits / 8;
        m_bDecodable = dataSet.number(TagSamplesPerPixel, 1.0) == 1.0 && m_rows > 0 && m_columns > 0 && m_frames > 0 &&
                       (bits == 8 || bits == 16) && m_instance.hasFrames(m_frames);
      }
    }
  }

  RETURN(result);
  return result;
}

QString CDicomStorageFile::fileName() const
{
  return m_instance.fileName();
}

QByteArray CDicomStorageFile::sopClassUID() const
{
  return m_sopClassUID;
}

QByteArray CDicomStorageFile::sopInstanceUID() const
{
  return m_sopInstanceUID;
}

const CDicomTransferSyntax& CDicomStorageFile::transferSyntax() const
{
  return m_instance.transferSyntax();
}

bool CDicomStorageFile::isConvertible() const
{
  return m_instance.transferSyntax().encapsulated == false || m_bDecodable;
}

QList<QList<QByteArray> > CDicomStorageFile::proposals() const
{
  const CDicomTransferSyntax& syntax = m_instance.transferSyntax();
  QList<QByteArray> native;
  native << CDicomTransferSyntax::ExplicitVRLittleEndian << CDicomTransferSyntax::ImplicitVRLittleEndian;

  QList<QList<QByteArray> > proposals;
  if(syntax.uid == CDicomTransferSyntax::ImplicitVRLittleEndian) {
    // (the default transfer syntax, which every node takes: the file is sent as it is)
    proposals << (QList<QByteArray>() << syntax.uid);
  } else if(syntax.encapsulated == false) {
    proposals << native;
  } else {
    proposals << (QList<QByteArray>() << syntax.uid);
    if(m_bDecodable)
      proposals << native;
  }
  return proposals;
}

quint8 CDicomStorageFile::chooseContext(const CDicomAssociation& association) const
{
  return chooseContext(association, m_sopClassUID, m_instance.transferSyntax(), isConvertible());
}

quint8 CDicomStorageFile::chooseContext(const CDicomAssociation& association, const QByteArray& sopClassUID,
                                        const CDicomTransferSyntax& syntax, bool convertible)
{
  const QList<CDicomAssociation::Context> contexts = association.contexts();

  // as the file is (a deflated data set is not sent as such)
  if(syntax.deflated == false) {
    foreach(const CDicomAssociation::Context& context, contexts) {
      if(context.accepted && context.abstractSyntax == sopClassUID && context.transferSyntax == syntax.uid)
        return context.id;
    }
  }
  if(convertible) {
    const char* const native[] = { CDicomTransferSyntax::ExplicitVRLittleEndian, CDicomTransferSyntax::ImplicitVRLittleEndian };
    for(int i=0; i < 2; i++) {
      foreach(const CDicomAssociation::Context& context, contexts) {
        if(context.accepted && context.abstractSyntax == sopClassUID && context.transferSyntax == native[i])
          return context.id;
      }
    }
  }
  return 0;
}

bool CDicomStorageFile::sendDataSet(CDicomAssociation& association, const QByteArray& transferSyntaxUID, QString& error)
{
  ENTER();
  bool result = false;

  const CDicomTransferSyntax& syntax = m_instance.transferSyntax();
  const bool implicitVR = (transferSyntaxUID == CDicomTransferSyntax::ImplicitVRLittleEndian);
  const bool native = implicitVR || transferSyntaxUID == CDicomTransferSyntax::ExplicitVRLittleEndian;

  if(transferSyntaxUID == syntax.uid && syntax.deflated == false)
    result = sendFile(association, error);
  else if(native && syntax.encapsulated == false)
    result = sendConverted(association, implicitVR, error);
  else if(native && m_bDecodable)
    result = sendDecoded(association, implicitVR, error);
  else
    error = QString("the file (%1) cannot be sent in the transfer syntax %2").arg(syntax.name, QString::fromLatin1(transferSyntaxUID));

  // a message cannot be left half sent
  if(result == false && association.isEstablished())
    association.abort();

  RETURN(result);
  return result;
}

// the bytes of the data set as they are in the file
bool CDicomStorageFile::sendFile(CDicomAssociation& association, QString& error)
{
  QFile file(m_instance.fileName());
  if(file.open(QIODevice::ReadOnly) == false || file.seek(m_instance.dataSetOffset()) == false) {
    error = QString("the file cannot be read: %1").arg(file.errorString());
    return false;
  }
  qint64 left = file.size() - m_instance.dataSetOffset();
  while(left > 0) {
    const QByteArray chunk = file.read(qMin<qint64>(left, ChunkSize));
    if(chunk.isEmpty()) {
      error = QString("the file cannot be read: %1").arg(file.errorString());
      return false;
    }
    left -= chunk.size();
    if(association.sendData(chunk) == false) {
      error = association.error();
      return false;
    }
  }
  if(association.endData() == false) {
    error = association.error();
    return false;
  }
  return true;
}

// the data set of a file without compression, in explicit or implicit VR little endian
bool CDicomStorageFile::sendConverted(CDicomAssociation& association, bool implicitVR, QString& error)
{
  const CDicomTransferSyntax& syntax = m_instance.transferSyntax();

  QByteArray encoded;
  if(m_instance.readEncodedDataSet(encoded) == false) {
    error = m_instance.error();
    return false;
  }

  // (the values of a big endian data set are swapped when it is decoded, also those of
  // its pixel data, as their value representation says)
  CDicomDataSet::DecodeOptions options;
  options.vr = syntax.explicitVR ? CDicomDataSet::ExplicitVR : CDicomDataSet::ImplicitVR;
  options.bigEndian = syntax.bigEndian;
  options.maxDepth = 32;
  CDicomDataSet dataSet;
  if(dataSet.decode(encoded, options) == false) {
    error = QString("the data set cannot be read");
    return false;
  }
  encoded.clear();

  if(implicitVR == false && fitsExplicitVR(dataSet) == false) {
    error = QString("the data set has a value that is too long for explicit VR");
    return false;
  }
  const QByteArray converted = implicitVR ? dataSet.encodeImplicit() : dataSet.encode();
  if(association.sendData(converted) == false || association.endData() == false) {
    error = association.error();
    return false;
  }
  return true;
}

// the data set of a file with compressed pixel data, its frames decoded
bool CDicomStorageFile::sendDecoded(CDicomAssociation& association, bool implicitVR, QString& error)
{
  CDicomDataSet dataSet = m_instance.dataSet();
  // (the offset tables are those of the compressed frames)
  dataSet.remove(DicomTag::ExtendedOffsetTable);
  dataSet.remove(TagExtendedOffsetTableLengths);

  if(implicitVR == false && fitsExplicitVR(dataSet) == false) {
    error = QString("the data set has a value that is too long for explicit VR");
    return false;
  }

  const qint64 frameSize = static_cast<qint64>(m_rows) * m_columns * m_bytesPerValue;
  const qint64 length = frameSize * m_frames;
  const qint64 padded = length + (length % 2);
  if(padded > CDicomInstance::MaxPixelLength + 0) {
    error = QString("the pixel data of the file is too large without compression");
    return false;
  }

  // the element of the pixel data: OW for values of 16 bits, OB for bytes
  QByteArray header = implicitVR ? dataSet.encodeImplicit() : dataSet.encode();
  uchar number[4];
  qToLittleEndian(static_cast<quint16>(DicomTag::PixelData >> 16), number);
  header.append(reinterpret_cast<const char*>(number), 2);
  qToLittleEndian(static_cast<quint16>(DicomTag::PixelData & 0xFFFF), number);
  header.append(reinterpret_cast<const char*>(number), 2);
  if(implicitVR == false) {
    header.append(m_bytesPerValue == 2 ? "OW" : "OB");
    header.append(QByteArray(2, '\0'));
  }
  qToLittleEndian(static_cast<quint32>(padded), number);
  header.append(reinterpret_cast<const char*>(number), 4);
  if(association.sendData(header) == false) {
    error = association.error();
    return false;
  }

  for(int frame=0; frame < m_frames; frame++) {
    QByteArray values;
    if(m_instance.readFrame(frame, m_frames, m_rows, m_columns, m_bytesPerValue, values) == false || values.size() != frameSize) {
      error = QString("frame %1 of the compressed pixel data cannot be decoded: %2").arg(frame + 1).arg(m_instance.error());
      return false;
    }
    if(association.sendData(values) == false) {
      error = association.error();
      return false;
    }
  }
  if((padded != length && association.sendData(QByteArray(1, '\0')) == false) || association.endData() == false) {
    error = association.error();
    return false;
  }
  return true;
}
