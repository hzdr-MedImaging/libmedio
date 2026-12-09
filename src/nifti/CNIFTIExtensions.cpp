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

//! @file CNIFTIExtensions.cpp
//! @brief private: header extensions holding the metadata of NIfTI files (see CNIFTIExtensions.h)

#include "CNIFTIExtensions.h"
#include "CDicomDataSet.h"
#include "CMedIOHeaderDictionary.h"
#include "CMedIOHeaderMapping.h"
#include "CNIFTIFile.h"
#include "CNIFTIMainHeader.h"
#include "CNIFTI1MainHeader.h"
#include "CNIFTI2MainHeader.h"
#include "CNIFTIGeometry.h"
#include "bswap.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QStringList>

#include <cmath>

#include <rtdebug.h>

namespace NIFTIExtensions {

namespace {

// private group of PMOD holding the frame timing
const quint32 PmodGroup = 0x0055;
const char* const PmodCreator = "PMOD_1";

void setIfMissing(QJsonObject& json, const QString& key, const QJsonValue& value)
{
  if(json.contains(key) == false && value.isUndefined() == false && value.isNull() == false)
    json[key] = value;
}

bool numbers(const QJsonArray& array)
{
  for(int i=0; i < array.size(); i++) {
    if(array[i].isDouble() == false || std::isfinite(array[i].toDouble()) == false)
      return false;
  }
  return true;
}

// a header extension of esize bytes (esize, ecode, data and zero padding)
QByteArray extension(qint32 code, const QByteArray& data, qint64 esize, bool swap)
{
  qint32 size = static_cast<qint32>(esize);
  qint32 ecode = code;
  if(swap) {
    BSWAP_32(size);
    BSWAP_32(ecode);
  }

  QByteArray out;
  out.append(reinterpret_cast<const char*>(&size), sizeof(size));
  out.append(reinterpret_cast<const char*>(&ecode), sizeof(ecode));
  out.append(data);
  out.append(QByteArray(static_cast<int>(esize - out.size()), '\0'));
  return out;
}

qint64 paddedSize(qint64 dataSize)
{
  const qint64 esize = 8 + dataSize;
  return esize + (16 - esize % 16) % 16;
}

} // namespace

//=============================================================================================

QList<Extension> read(QIODevice& file, qint64 headerSize, qint64 end, bool swap, bool* present, qint64* used)
{
  ENTER();
  QList<Extension> list;
  char extender[4] = { 0, 0, 0, 0 };

  const bool any = file.seek(headerSize) && file.read(extender, 4) == 4 && extender[0] != 0;
  if(present)
    *present = any;
  if(used)
    *used = 0;
  if(any == false) {
    LEAVE();
    return list;
  }

  qint64 pos = headerSize + 4;
  while(pos + 8 <= end && file.seek(pos)) {
    qint32 esize = 0;
    qint32 ecode = 0;
    if(file.read(reinterpret_cast<char*>(&esize), 4) != 4 ||
       file.read(reinterpret_cast<char*>(&ecode), 4) != 4)
      break;
    if(swap) {
      BSWAP_32(esize);
      BSWAP_32(ecode);
    }
    if(esize < 8 || pos + esize > end) {
      W("invalid NIfTI header extension size %d at offset %lld", esize, pos);
      break;
    }

    Extension e;
    e.code = ecode;
    e.data = file.read(esize - 8);
    if(e.data.size() != esize - 8)
      break;
    list.append(e);
    pos += esize;
    if(used)
      *used = pos - headerSize - 4;
  }

  LEAVE();
  return list;
}

QByteArray dicomDataSet(const QJsonObject& json)
{
  ENTER();

  // the attributes of the metadata (e.g. Units "BQML" for the BIDS "Bq/mL")
  CDicomDataSet dataSet;
  dataSet.setAttributes(MedIOHeaderMapping::attributesOfNiftiJson(json), CMedIOHeaderDictionary::MainHeader);

  // frame timing in the private tags of PMOD (at most 8191 values fit into an FD element)
  const QJsonArray starts = json.value("FrameTimesStart").toArray();
  const QJsonArray durations = json.value("FrameDuration").toArray();
  if(starts.isEmpty() == false && starts.size() == durations.size() && starts.size() <= 0xFFFF / 8 &&
     numbers(starts) && numbers(durations)) {
    dataSet.insert(CDicomDataSet::Element((PmodGroup << 16) | 0x0010, "LO", CDicomDataSet::encodeText(PmodCreator, "LO")));
    dataSet.insert(CDicomDataSet::Element((PmodGroup << 16) | 0x1001, "FD", CDicomDataSet::encodeDoubles(starts, 1.0)));
    dataSet.insert(CDicomDataSet::Element((PmodGroup << 16) | 0x1004, "FD", CDicomDataSet::encodeDoubles(durations, 1000.0)));
  }

  if(dataSet.isEmpty()) {
    LEAVE();
    return QByteArray();
  }

  if(dataSet.hasNonAscii())
    dataSet.insert(CDicomDataSet::Element(DicomTag::SpecificCharacterSet, "CS", "ISO_IR 100"));

  QByteArray encoded = dataSet.encode();

  // readers like nibabel remove the trailing zero bytes of an extension (its
  // padding): a data set ending with a zero byte is completed by padding
  if(encoded.endsWith('\0'))
    encoded.append(CDicomDataSet::encodeElement(DicomTag::DataSetTrailingPadding, "OB", QByteArray("  ")));

  LEAVE();
  return encoded;
}

QJsonObject metadataOfDicomDataSet(const QByteArray& data, bool* pmod)
{
  ENTER();
  QJsonObject json;
  if(pmod)
    *pmod = false;

  // little endian (as written by libmedio and PMOD and read by nibabel),
  // big endian (nibabel writes it for big endian files if asked to)
  bool bigEndian = false;
  CDicomDataSet::DecodeOptions options;
  options.zeroPadded = true;
  CDicomDataSet elements;
  if(elements.decode(data, options) == false) {
    CDicomDataSet big;
    options.bigEndian = true;
    if(big.decode(data, options)) {
      elements = big;
      bigEndian = true;
    } else {
      W("unable to read the DICOM header extension of the NIfTI file");
      if(elements.isEmpty()) {
        LEAVE();
        return json;
      }
    }
  }

  elements.attributes(CMedIOHeaderDictionary::MainHeader, json);

  // frame timing of PMOD: the private block of the creator "PMOD_1"
  for(quint32 block=0x10; block <= 0xFF; block++) {
    const CDicomDataSet::Element* creator = elements.find((PmodGroup << 16) | block);
    if(creator == NULL || CDicomDataSet::decodeText(creator->value, false) != QLatin1String(PmodCreator))
      continue;
    if(pmod)
      *pmod = true;

    const CDicomDataSet::Element* starts = elements.find((PmodGroup << 16) | (block << 8) | 0x01);
    const CDicomDataSet::Element* durations = elements.find((PmodGroup << 16) | (block << 8) | 0x04);
    if(starts != NULL && durations != NULL) {
      // (the numbers of an element decoded as FD are little endian)
      const QJsonArray s = CDicomDataSet::decodeDoubles(starts->value, bigEndian && CDicomDataSet::numberSize(starts->vr) != 8, 1.0);
      const QJsonArray d = CDicomDataSet::decodeDoubles(durations->value, bigEndian && CDicomDataSet::numberSize(durations->vr) != 8, 0.001);
      if(s.isEmpty() == false && s.size() == d.size()) {
        json["FrameTimesStart"] = s;
        json["FrameDuration"] = d;
      }
    }
    break;
  }

  LEAVE();
  return json;
}


QByteArray metadataExtensions(const QJsonObject& json, bool swap, qint64 size)
{
  ENTER();
  QByteArray block;
  if(json.isEmpty()) {
    LEAVE();
    return block;
  }

  const QByteArray dicom = dicomDataSet(json);
  const QByteArray text = QJsonDocument(json).toJson(QJsonDocument::Compact);

  // the JSON extension first (as written by earlier versions), the last
  // extension fills the room
  const qint64 jsonSize = paddedSize(text.size());
  qint64 dicomSize = dicom.isEmpty() ? 0 : paddedSize(dicom.size());
  qint64 lastSize = dicom.isEmpty() ? jsonSize : dicomSize;
  if(size > jsonSize + dicomSize)
    lastSize += size - jsonSize - dicomSize;

  if(dicom.isEmpty()) {
    block.append(extension(JsonCode, text, lastSize, swap));
  } else {
    block.append(extension(JsonCode, text, jsonSize, swap));
    block.append(extension(DicomCode, dicom, lastSize, swap));
  }

  LEAVE();
  return block;
}

qint64 reservedSize(const QJsonObject& json, int volumes)
{
  // every number of the JSON timing may take up to 24 characters (17
  // significant digits, sign, point and exponent), the DICOM data set may
  // need its trailing padding (16 bytes)
  QJsonArray widest;
  for(int i=0; i < volumes; i++)
    widest.append(-1.2345678901234567e-300);
  QJsonObject timing = json;
  timing["FrameTimesStart"] = widest;
  timing["FrameDuration"] = widest;
  return metadataExtensions(timing, false).size() + 16;
}

bool prepareHeaderMetadata(QIODevice& file, bool pair, const QJsonObject& attributes, const QByteArray& descrip,
                           qint64 headerSize, qint64 voxOffset, bool swap, HeaderMetadata& metadata)
{
  ENTER();
  metadata.setDescrip = false;
  metadata.descrip.clear();
  metadata.voxOffset = voxOffset;
  metadata.block.clear();
  metadata.fileSize = -1;

  const QJsonObject json = MedIOHeaderMapping::niftiJson(attributes);

  // descrip as written by PMOD ("<patient name> [<study type>] <study
  // description>"), unless it was set to something else than libmedio's
  // default or a descrip of this form (e.g. of attributes changed since)
  const QByteArray current = descrip.trimmed();
  const QByteArray description = niftiDescription(attributes).toLatin1().left(79);  // descrip holds 79 characters
  const bool replaceable = current.isEmpty() || current == "converted by libmedio" ||
                           attributesOfNiftiDescription(QString::fromLatin1(current)).isEmpty() == false;
  if(replaceable && description != current && (description.isEmpty() == false || current.isEmpty() == false)) {
    metadata.setDescrip = true;
    metadata.descrip = description;
  }

  // extensions present (files opened for reading and writing): those of the
  // metadata are replaced as a whole, so that no removed value is left behind
  const qint64 dataStart = qMax(voxOffset, headerSize + 4);
  const qint64 fileSize = file.size();
  bool present = false;
  bool own = true;
  QList<Extension> existing;
  if(file.isReadable() && fileSize >= headerSize + 4)
    existing = read(file, headerSize, pair ? fileSize : qMin(dataStart, fileSize), swap, &present);
  foreach(const Extension& e, existing)
    own = own && (e.code == JsonCode || e.code == DicomCode);

  if(json.isEmpty()) {
    // no attributes: remove the metadata extensions of the file
    if(present && own) {
      if(pair) {
        metadata.block = QByteArray(4, '\0');
        metadata.fileSize = headerSize + 4;
      } else {
        metadata.block = QByteArray(static_cast<int>(qMin(dataStart, fileSize) - headerSize), '\0');
      }
    }
    RETURN(true);
    return true;
  }

  const QByteArray indicator("\x01\0\0\0", 4);
  const QByteArray extensions = metadataExtensions(json, swap);

  if(pair) {
    // the extensions end the header file
    metadata.block = indicator + extensions;
    metadata.fileSize = headerSize + metadata.block.size();
    RETURN(true);
    return true;
  }

  // single file: the extensions fill the room up to vox_offset
  qint64 offset = voxOffset;
  const qint64 required = headerSize + 4 + extensions.size();
  if(offset < required) {
    // the voxel data must not be moved
    if(offset > 0 && fileSize > offset) {
      E("no space for the attributes before the voxel data");
      RETURN(false);
      return false;
    }
    offset = required;
    metadata.voxOffset = offset;
  }
  const qint64 room = offset - headerSize - 4;
  metadata.block = indicator + metadataExtensions(json, swap, room - room % 16) +
                   QByteArray(static_cast<int>(room % 16), '\0');

  RETURN(true);
  return true;
}

//=============================================================================================

QString niftiDescription(const QJsonObject& attributes)
{
  const QString name = attributes.value("PatientName").toString().trimmed();
  const QString type = attributes.value("ECAT7").toObject().value("Study_Type").toString().trimmed();
  QString description = attributes.value("StudyDescription").toString().trimmed();
  if(description.isEmpty())
    description = attributes.value("SeriesDescription").toString().trimmed();
  if(name.isEmpty() && type.isEmpty() && description.isEmpty())
    return QString();

  return QString("%1 [%2] %3").arg(name, type, description).trimmed();
}

QJsonObject attributesOfNiftiDescription(const QString& descrip)
{
  QJsonObject attributes;
  const QString s = descrip.trimmed();

  // "<name> [<type>] <description>"
  const int open = s.indexOf(QChar('['));
  const int close = (open >= 0) ? s.indexOf(QChar(']'), open) : -1;
  if(open < 0 || close < 0 ||
     (open > 0 && s[open - 1] != QChar(' ')) ||
     (close + 1 < s.size() && s[close + 1] != QChar(' ')))
    return attributes;

  const QString name = s.left(open).trimmed();
  const QString type = s.mid(open + 1, close - open - 1).trimmed();
  const QString description = s.mid(close + 1).trimmed();
  if(name.isEmpty() == false)
    attributes["PatientName"] = name;
  if(description.isEmpty() == false)
    attributes["StudyDescription"] = description;
  if(type.isEmpty() == false)
    attributes["ECAT7"] = QJsonObject{{"Study_Type", type}};
  return attributes;
}

//=============================================================================================

QJsonObject fileMetadata(CNIFTIFile& file, const CNIFTIMainHeader* header, const QString& fileName)
{
  ENTER();

  const bool nifti1 = (header->mainHeaderType() == CNIFTIMainHeader::NIFTI1MainHeader);
  const CNIFTI1MainHeader* h1 = nifti1 ? static_cast<const CNIFTI1MainHeader*>(header) : NULL;
  const CNIFTI2MainHeader* h2 = nifti1 ? NULL : static_cast<const CNIFTI2MainHeader*>(header);

  // JSON metadata: header extension or sidecar file
  QJsonObject json = nifti1 ? h1->readHeaderExtension(file) : h2->readHeaderExtension(file);
  if(json.isEmpty()) {
    QFile sidecar(niftiSidecarFileName(fileName));
    if(sidecar.open(QIODevice::ReadOnly))
      json = QJsonDocument::fromJson(sidecar.readAll()).object();
  }
  const bool metadata = (json.isEmpty() == false);

  // values of a DICOM extension the JSON metadata does not have
  const QSysInfo::Endian order = nifti1 ? h1->byteOrder() : h2->byteOrder();
  const bool swap = (order != QSysInfo::ByteOrder);
  const qint64 end = file.isPair() ? file.size() : (nifti1 ? static_cast<qint64>(h1->vox_Offset()) : h2->vox_Offset());
  bool pmod = false;
  foreach(const Extension& e, read(file, header->rawDataSize(), end, swap)) {
    if(e.code != DicomCode)
      continue;
    const QJsonObject dicom = metadataOfDicomDataSet(e.data, &pmod);
    for(QJsonObject::const_iterator it = dicom.begin(); it != dicom.end(); ++it)
      setIfMissing(json, it.key(), it.value());
    break;
  }

  // frame start times of BIDS metadata without FrameTimesStart (e.g. of
  // dcm2niix before 2023: FrameDuration and FrameReferenceTime, the middle of
  // the frame for most scanners); without valid reference times the frames
  // follow each other
  if(json.contains("FrameTimesStart") == false && json.contains("FrameDuration")) {
    QJsonArray durations = json.value("FrameDuration").toArray();
    if(json.value("FrameDuration").isDouble())
      durations.append(json.value("FrameDuration"));
    const QJsonArray references = json.value("FrameReferenceTime").toArray();

    bool valid = durations.isEmpty() == false;
    foreach(const QJsonValue& d, durations)
      valid = valid && d.isDouble() && d.toDouble() >= 0.0;

    if(valid) {
      QJsonArray starts;
      bool fromReferences = (references.size() == durations.size());
      for(int i=0; i < durations.size() && fromReferences; i++) {
        const double start = references[i].toDouble() - durations[i].toDouble() / 2.0;
        const double previousEnd = (i > 0) ? starts[i - 1].toDouble() + durations[i - 1].toDouble() : 0.0;
        fromReferences = references[i].isDouble() && start >= previousEnd - 1e-3;
        starts.append(qMax(start, 0.0));
      }
      if(fromReferences == false) {
        starts = QJsonArray();
        double start = 0.0;
        foreach(const QJsonValue& d, durations) {
          starts.append(start);
          start += d.toDouble();
        }
      }
      json["FrameTimesStart"] = starts;
      json["FrameDuration"] = durations;
    }
  }

  // the descrip of files written by PMOD
  if(pmod && metadata == false) {
    const char* descrip = nifti1 ? h1->descrip() : h2->descrip();
    const QJsonObject described = attributesOfNiftiDescription(QString::fromLatin1(descrip, static_cast<int>(qstrnlen(descrip, 80))));
    for(QJsonObject::const_iterator it = described.begin(); it != described.end(); ++it)
      setIfMissing(json, it.key(), it.value());
  }

  LEAVE();
  return json;
}

} // namespace NIFTIExtensions
