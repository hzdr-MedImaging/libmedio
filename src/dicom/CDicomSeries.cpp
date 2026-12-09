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


//! @file CDicomSeries.cpp
//! @brief the images of a DICOM series as volumes (see CDicomSeries.h)

#include "CDicomSeries.h"
#include "CDicomInstance.h"
#include "CMedIOHeaderDictionary.h"
#include "CMedIOHeaderMapping.h"
#include "MedIOLimits.h"

#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QMap>
#include <QRegExp>
#include <QTime>

#include <algorithm>
#include <cmath>
#include <cstring>

#include <rtdebug.h>

namespace {

// images at the same position of a volume: their positions along the normal differ by
// less than this (mm); the positions of the slices of a volume are further apart
const double SamePosition = 1e-4;

// the directions of the images of a series agree within this (direction cosines)
const double SameDirection = 1e-3;

// date (DA) and time (TM) of DICOM, as old files write them too ("1993.08.22",
// "10:22:14"), in ms since 1970 (without a time zone); false if they are none
bool dateTime(const QString& da, const QString& tm, qint64& ms)
{
  const QString d = QString(da).remove(QChar('.')).remove(QChar('-')).trimmed();
  QString t = QString(tm).remove(QChar(':')).trimmed();

  QString fraction;
  const int dot = t.indexOf(QChar('.'));
  if(dot >= 0) {
    fraction = t.mid(dot + 1);
    t = t.left(dot);
  }
  if(QRegExp("^\\d{8}$").exactMatch(d) == false || QRegExp("^\\d{2}(\\d{2}(\\d{2})?)?$").exactMatch(t) == false ||
     QRegExp("^\\d*$").exactMatch(fraction) == false)
    return false;

  const QDate date(d.left(4).toInt(), d.mid(4, 2).toInt(), d.mid(6, 2).toInt());
  const int hours = t.left(2).toInt();
  const int minutes = t.mid(2, 2).toInt();
  const int seconds = t.mid(4, 2).toInt();
  if(date.isValid() == false || hours > 23 || minutes > 59 || seconds > 60)
    return false;

  ms = QDateTime(date, QTime(0, 0), Qt::UTC).toMSecsSinceEpoch() +
       ((hours * 60 + minutes) * 60 + seconds) * Q_INT64_C(1000) +
       (fraction.isEmpty() ? 0 : qRound64(QString("0." + fraction).toDouble() * 1000.0));
  return true;
}

// date and time (DT) of DICOM in ms since 1970, without its time zone
bool dateTime(const QString& dt, qint64& ms)
{
  QString s = dt.trimmed();
  s.remove(QRegExp("[+-]\\d{4}$"));
  return s.size() >= 10 && dateTime(s.left(8), s.mid(8), ms);
}

// the time an image was acquired at
bool acquisitionTime(const CDicomDataSet& d, qint64& ms)
{
  return dateTime(d.text(DicomTag::AcquisitionDateTime), ms) ||
         dateTime(d.text(DicomTag::AcquisitionDate), d.text(DicomTag::AcquisitionTime), ms);
}

// a date and a time of DICOM as DT, with the time zone of the data set if it has one;
// empty if they are none
QByteArray dateTimeValue(const CDicomDataSet& d, const QString& da, const QString& tm)
{
  qint64 ms = 0;
  if(dateTime(da, tm, ms) == false)
    return QByteArray();

  QString t = QString(tm).remove(QChar(':')).trimmed();
  QString fraction;
  const int dot = t.indexOf(QChar('.'));
  if(dot >= 0) {
    fraction = t.mid(dot + 1);
    t = t.left(dot);
  }
  while(t.size() < 6)
    t += "00";

  QString value = QString(da).remove(QChar('.')).remove(QChar('-')).trimmed() + t;
  if(fraction.isEmpty() == false)
    value += "." + fraction;
  const QString zone = d.text(DicomTag::TimezoneOffsetFromUTC);
  if(QRegExp("^[+-]\\d{4}$").exactMatch(zone))
    value += zone;
  return value.toLatin1();
}

// a time or a date and time of the attributes without the zeros at the end of the
// fraction of its seconds ("17:40:00.000000" is "17:40:00"), as the other formats give them
QString withoutFractionZeros(const QString& text)
{
  QRegExp fraction("\\.(\\d+)");
  const int pos = fraction.indexIn(text);
  if(pos < 0)
    return text;

  QString digits = fraction.cap(1);
  while(digits.endsWith(QChar('0')))
    digits.chop(1);
  return text.left(pos) + (digits.isEmpty() ? QString() : "." + digits) + text.mid(pos + fraction.matchedLength());
}

// the time within a frame that its Frame Reference Time gives if it is weighted with
// the decay: the time the activity equals its mean of the frame at (the middle of the
// frame without a half life)
double meanTime(double duration, double halfLife)
{
  if(halfLife > 0.0 && duration > 0.0) {
    const double x = std::log(2.0) * duration / halfLife;
    if(x > 1e-9)
      return duration / x * std::log(x / (1.0 - std::exp(-x)));
  }
  return duration / 2.0;
}

CMedIOVolume::DataType storedType(quint32 pixelTag, int bitsAllocated, bool isSigned)
{
  if(pixelTag == DicomTag::FloatPixelData)
    return CMedIOVolume::Float32;
  if(pixelTag == DicomTag::DoubleFloatPixelData)
    return CMedIOVolume::Float64;
  switch(bitsAllocated) {
    case 8:  return isSigned ? CMedIOVolume::Int8 : CMedIOVolume::UInt8;
    case 16: return isSigned ? CMedIOVolume::Int16 : CMedIOVolume::UInt16;
    case 32: return isSigned ? CMedIOVolume::Int32 : CMedIOVolume::UInt32;
    default: break;
  }
  return CMedIOVolume::UnknownDataType;
}

bool isFloat(CMedIOVolume::DataType type)
{
  return type == CMedIOVolume::Float32 || type == CMedIOVolume::Float64;
}

// the values of the bits stored: Bits Stored bits up to High Bit of every value
template<typename U>
void storedBits(char* data, qint64 count, int bitsStored, int highBit, bool isSigned)
{
  const int bits = static_cast<int>(sizeof(U)) * 8;
  const int shift = highBit + 1 - bitsStored;
  const quint64 mask = (bitsStored >= bits) ? ~Q_UINT64_C(0) : ((Q_UINT64_C(1) << bitsStored) - 1);
  const quint64 sign = Q_UINT64_C(1) << (bitsStored - 1);
  U* values = reinterpret_cast<U*>(data);
  for(qint64 i=0; i < count; i++) {
    quint64 v = (static_cast<quint64>(values[i]) >> shift) & mask;
    if(isSigned && (v & sign) != 0)
      v |= ~mask;
    values[i] = static_cast<U>(v);
  }
}

double storedValue(const char* data, qint64 i, CMedIOVolume::DataType type)
{
  switch(type) {
    case CMedIOVolume::UInt8:   return reinterpret_cast<const quint8*>(data)[i];
    case CMedIOVolume::Int8:    return reinterpret_cast<const qint8*>(data)[i];
    case CMedIOVolume::Int16:   return reinterpret_cast<const qint16*>(data)[i];
    case CMedIOVolume::UInt16:  return reinterpret_cast<const quint16*>(data)[i];
    case CMedIOVolume::Int32:   return reinterpret_cast<const qint32*>(data)[i];
    case CMedIOVolume::UInt32:  return reinterpret_cast<const quint32*>(data)[i];
    case CMedIOVolume::Float32: return reinterpret_cast<const float*>(data)[i];
    case CMedIOVolume::Float64: return reinterpret_cast<const double*>(data)[i];
    case CMedIOVolume::UnknownDataType: break;
  }
  return 0.0;
}

QString baseName(const QString& fileName)
{
  return QFileInfo(fileName).fileName();
}

//---------------------------------------------------------------------------------------------
// the section "DICOM" of the attributes

// longest value (bytes, with the items of a sequence) of an element of the section of the
// main attributes and of the attributes of a volume: every image has its own values of
// the latter until the volumes are known
const qint64 MaxMainValue = 1 << 20;
const qint64 MaxVolumeValue = 4096;

qint64 valueSize(const CDicomDataSet::Element& e)
{
  qint64 size = e.value.size();
  foreach(const CDicomDataSet& item, e.items) {
    foreach(const CDicomDataSet::Element& child, item.elements())
      size += valueSize(child);
  }
  return size;
}

// elements that are no part of the section: group lengths, the pixels with their overlays
// and curves, the character set the text is decoded with, and what the volumes give: the
// matrix, the stored values, their scaling and the position of an image
bool isLayoutElement(quint32 tag)
{
  const quint32 group = tag >> 16;
  if((tag & 0xFFFF) == 0 || group == 0x0002 || group == 0x7FE0 || (group & 0xFF01) == 0x5000 ||
     (group & 0xFF01) == 0x6000)
    return true;

  switch(tag) {
    case DicomTag::SpecificCharacterSet:
    case DicomTag::SOPInstanceUID:
    case DicomTag::InstanceNumber:
    case DicomTag::ImagePositionPatient:
    case DicomTag::ImageOrientationPatient:
    case 0x00201041:   // Slice Location
    case DicomTag::SpacingBetweenSlices:
    case 0x00200105:   // Number of Temporal Positions
    case DicomTag::SamplesPerPixel:
    case DicomTag::PhotometricInterpretation:
    case 0x00280006:   // Planar Configuration
    case DicomTag::NumberOfFrames:
    case DicomTag::Rows:
    case DicomTag::Columns:
    case DicomTag::PixelSpacing:
    case DicomTag::BitsAllocated:
    case DicomTag::BitsStored:
    case DicomTag::HighBit:
    case DicomTag::PixelRepresentation:
    case 0x00280106:   // Smallest Image Pixel Value
    case 0x00280107:   // Largest Image Pixel Value
    case DicomTag::RescaleIntercept:
    case DicomTag::RescaleSlope:
    case DicomTag::NumberOfSlices:
    case 0x00540101:   // Number of Time Slices
    case DicomTag::ImageIndex:
    case DicomTag::DataSetTrailingPadding:
      return true;
    default:
      break;
  }
  return false;
}

// true if the element has text that is not the same in every character set
bool dependsOnCharacterSet(const CDicomDataSet::Element& e)
{
  if(e.vr == "SH" || e.vr == "LO" || e.vr == "ST" || e.vr == "LT" || e.vr == "UT" || e.vr == "PN" || e.vr == "UC") {
    for(int i=0; i < e.value.size(); i++) {
      const uchar c = static_cast<uchar>(e.value.at(i));
      if(c > 127 || c == 0x1b)
        return true;
    }
  }
  foreach(const CDicomDataSet& item, e.items) {
    foreach(const CDicomDataSet::Element& child, item.elements()) {
      if(dependsOnCharacterSet(child))
        return true;
    }
  }
  return false;
}

// true if a code sequence has more than the code an attribute gives: other items or
// other elements
bool hasMoreThanCode(const CDicomDataSet::Element* e)
{
  if(e == NULL || e->items.size() != 1)
    return e != NULL;
  foreach(const CDicomDataSet::Element& field, e->items.first().elements()) {
    if(field.tag != DicomTag::CodeValue && field.tag != DicomTag::CodingSchemeDesignator &&
       field.tag != DicomTag::CodingSchemeVersion && field.tag != DicomTag::CodeMeaning)
      return true;
  }
  return false;
}

// the elements as section "DICOM": without those the attributes give (the frame
// attributes, and with main the main attributes), which are the elements with a value
// of the kind of their attribute
QJsonObject sectionOf(CDicomDataSet elements, bool main)
{
  foreach(const CMedIOHeaderDictionary::Entry* entry, CMedIOHeaderDictionary::entries()) {
    if((entry->scope == CMedIOHeaderDictionary::MainHeader && main == false) ||
       elements.attribute(*entry).isUndefined())
      continue;

    if(entry->sequence == 0) {
      if(entry->type != CMedIOHeaderDictionary::Code || hasMoreThanCode(elements.find(entry->tag)) == false)
        elements.remove(entry->tag);
    } else {
      // (an attribute of a sequence is the element of its first item)
      CDicomDataSet::Element sequence = *elements.find(entry->sequence);
      if(entry->type == CMedIOHeaderDictionary::Code && hasMoreThanCode(sequence.items[0].find(entry->tag)))
        continue;
      sequence.items[0].remove(entry->tag);
      if(sequence.items.size() == 1 && sequence.items[0].isEmpty())
        elements.remove(entry->sequence);
      else
        elements.insert(sequence);
    }
  }
  return elements.toJson();
}

} // namespace

CDicomSeries::Image::Image()
  : seriesNumber(0), encapsulated(false), pixelLength(0), complete(true), pixelTag(0), rows(0), columns(0), samples(1),
    numberOfFrames(1),
    bitsAllocated(0), bitsStored(0), highBit(0), isSigned(false), hasPosition(false), hasOrientation(false),
    hasSpacing(false), thickness(0.0), location(0.0), slope(1.0), intercept(0.0), hasDuration(false),
    duration(0.0), halfLife(0.0)
{
  for(int i=0; i < 3; i++)
    position[i] = 0.0;
  for(int i=0; i < 6; i++)
    orientation[i] = 0.0;
  spacing[0] = spacing[1] = 1.0;
  for(int i=0; i < KeyCount; i++) {
    hasKey[i] = false;
    key[i] = 0.0;
  }
}

CDicomSeries::CDicomSeries()
{
  clear();
}

void CDicomSeries::clear()
{
  m_images.clear();
  m_common.clear();
  m_volumes.clear();
  m_attributes = QJsonObject();
  m_normal[0] = m_normal[1] = 0.0;
  m_normal[2] = 1.0;
}

bool CDicomSeries::isEmpty() const
{
  return m_volumes.isEmpty();
}

// what the data set of a file tells about its image; false if it has none
bool CDicomSeries::describe(const CDicomInstance& instance, Image& image)
{
  const CDicomDataSet& d = instance.dataSet();

  image = Image();
  if(instance.pixelTag() == 0)
    return false;

  image.fileName = instance.fileName();
  image.seriesInstanceUID = d.text(DicomTag::SeriesInstanceUID);
  image.sopClassUID = d.text(DicomTag::SOPClassUID);
  image.modality = d.text(DicomTag::Modality);
  image.description = d.text(DicomTag::SeriesDescription);
  image.seriesNumber = static_cast<int>(d.number(DicomTag::SeriesNumber, 0.0));
  image.transferSyntax = instance.transferSyntax().name;
  image.encapsulated = (instance.pixelLength() < 0);
  image.pixelLength = instance.pixelLength();
  // (the size of a deflated data set is known when it is read)
  image.complete = image.encapsulated || instance.transferSyntax().deflated ||
                   QFileInfo(instance.fileName()).size() >= instance.pixelOffset() + instance.pixelLength();

  image.pixelTag = instance.pixelTag();
  image.rows = static_cast<int>(d.number(DicomTag::Rows, 0.0));
  image.columns = static_cast<int>(d.number(DicomTag::Columns, 0.0));
  image.samples = static_cast<int>(d.number(DicomTag::SamplesPerPixel, 1.0));
  image.numberOfFrames = static_cast<int>(d.number(DicomTag::NumberOfFrames, 1.0));
  image.photometric = d.text(DicomTag::PhotometricInterpretation);
  image.bitsAllocated = static_cast<int>(d.number(DicomTag::BitsAllocated, 0.0));
  image.bitsStored = static_cast<int>(d.number(DicomTag::BitsStored, image.bitsAllocated));
  image.highBit = static_cast<int>(d.number(DicomTag::HighBit, image.bitsStored - 1));
  image.isSigned = (d.number(DicomTag::PixelRepresentation, 0.0) == 1.0);

  QList<double> values;
  if(d.numbers(DicomTag::ImagePositionPatient, values) && values.size() >= 3) {
    image.hasPosition = true;
    for(int i=0; i < 3; i++)
      image.position[i] = values[i];
  }
  if(d.numbers(DicomTag::ImageOrientationPatient, values) && values.size() >= 6) {
    image.hasOrientation = true;
    for(int i=0; i < 6; i++)
      image.orientation[i] = values[i];
  }
  if(d.numbers(DicomTag::PixelSpacing, values) && values.size() >= 2 && values[0] > 0.0 && values[1] > 0.0) {
    image.hasSpacing = true;
    image.spacing[0] = values[0];
    image.spacing[1] = values[1];
  }
  image.thickness = std::fabs(d.number(DicomTag::SpacingBetweenSlices, 0.0));
  if((image.thickness > 0.0) == false)
    image.thickness = std::fabs(d.number(DicomTag::SliceThickness, 0.0));

  image.slope = d.number(DicomTag::RescaleSlope, 1.0);
  if(image.slope == 0.0)
    image.slope = 1.0;
  image.intercept = d.number(DicomTag::RescaleIntercept, 0.0);

  // the values that tell the volumes of a series apart
  const double index = d.number(DicomTag::ImageIndex, 0.0);
  const double slices = d.number(DicomTag::NumberOfSlices, 0.0);
  if(index >= 1.0 && slices >= 1.0) {
    image.hasKey[Image::PetIndex] = true;
    image.key[Image::PetIndex] = std::floor((index - 1.0) / slices);
  }
  const struct { Image::Key key; quint32 tag; } numbers[] = {
    { Image::ReferenceTime, DicomTag::FrameReferenceTime },
    { Image::TemporalPosition, DicomTag::TemporalPositionIdentifier },
    { Image::Trigger, DicomTag::TriggerTime },
    { Image::AcquisitionNumber, DicomTag::AcquisitionNumber },
    { Image::InstanceNumber, DicomTag::InstanceNumber },
  };
  for(unsigned i=0; i < sizeof(numbers) / sizeof(numbers[0]); i++) {
    if(d.hasNumbers(numbers[i].tag)) {
      image.hasKey[numbers[i].key] = true;
      image.key[numbers[i].key] = d.number(numbers[i].tag);
    }
  }
  qint64 ms = 0;
  if(acquisitionTime(d, ms)) {
    image.hasKey[Image::AcquisitionTime] = true;
    image.key[Image::AcquisitionTime] = static_cast<double>(ms);
  }

  if(d.hasNumbers(DicomTag::ActualFrameDuration) && d.number(DicomTag::ActualFrameDuration) >= 0.0) {
    image.hasDuration = true;
    image.duration = d.number(DicomTag::ActualFrameDuration);
  }
  const CDicomDataSet::Element* radiopharmaceutical = d.find(DicomTag::RadiopharmaceuticalInformationSequence);
  if(radiopharmaceutical != NULL && radiopharmaceutical->items.isEmpty() == false)
    image.halfLife = radiopharmaceutical->items.first().number(DicomTag::RadionuclideHalfLife, 0.0);

  return true;
}

// the images of a series: of the files of a directory, or of the directory of a file. With
// series: all series found, without choosing one
// take the elements of an image into account: common has the elements that are the same in
// all images of the series so far, the images their other elements
void CDicomSeries::merge(CDicomDataSet& common, QList<Image>& images, Image& image, const CDicomDataSet& dataSet)
{
  image.characterSet = dataSet.characterSet();
  image.varying.clear();
  image.varying.inheritCharacterSet(image.characterSet);

  if(images.isEmpty()) {
    common.clear();
    foreach(const CDicomDataSet::Element& e, dataSet.elements()) {
      if(isLayoutElement(e.tag) == false && valueSize(e) <= MaxMainValue)
        common.insert(e);
    }
    common.inheritCharacterSet(image.characterSet);
    return;
  }

  // (the same bytes are another text in another character set)
  const bool sameSet = (image.characterSet == images.first().characterSet);
  foreach(const CDicomDataSet::Element& e, common.elements()) {
    const CDicomDataSet::Element* other = dataSet.find(e.tag);
    if(other != NULL && CDicomDataSet::sameElement(e, *other) && (sameSet || dependsOnCharacterSet(e) == false))
      continue;
    common.remove(e.tag);
    if(valueSize(e) <= MaxVolumeValue) {
      for(int i=0; i < images.size(); i++)
        images[i].varying.insert(e);
    }
  }
  foreach(const CDicomDataSet::Element& e, dataSet.elements()) {
    if(common.contains(e.tag) == false && isLayoutElement(e.tag) == false && valueSize(e) <= MaxVolumeValue)
      image.varying.insert(e);
  }
}

bool CDicomSeries::collect(const QString& path, QString& seriesInstanceUID, QList<Image>& images, QList<Info>* series,
                           CDicomDataSet* common, QString& error)
{
  images.clear();
  if(series != NULL)
    series->clear();
  if(common != NULL)
    common->clear();

  const QFileInfo info(path);
  QDir directory;
  bool single = false;   // only the file given
  Image given;
  QMap<QString, CDicomDataSet> commons;   // of every series

  if(info.isDir()) {
    directory = QDir(path);
  } else if(info.isFile()) {
    CDicomInstance instance;
    if(instance.read(path) == false) {
      error = QString("%1: %2").arg(path, instance.error());
      return false;
    }
    if(describe(instance, given) == false) {
      error = QString("%1 holds no image").arg(path);
      return false;
    }
    if(seriesInstanceUID.isEmpty() == false && seriesInstanceUID != given.seriesInstanceUID) {
      error = QString("%1 does not belong to the series %2").arg(path, seriesInstanceUID);
      return false;
    }
    seriesInstanceUID = given.seriesInstanceUID;
    // (a file without Series Instance UID is a series of its own)
    single = seriesInstanceUID.isEmpty();
    if(single) {
      QList<Image> none;
      merge(commons[QString()], none, given, instance.dataSet());
    }
    directory = info.dir();
  } else {
    error = QString("%1: no such file or directory").arg(path);
    return false;
  }

  QMap<QString, QList<Image> > found;
  QStringList unreadable;
  if(single) {
    found[QString()].append(given);
  } else {
    foreach(const QFileInfo& file, directory.entryInfoList(QDir::Files, QDir::Name)) {
      bool prefix = false;
      if(CDicomInstance::isDicomFile(file.filePath(), &prefix) == false)
        continue;
      CDicomInstance instance;
      Image image;
      if(instance.read(file.filePath()) == false) {
        // a damaged DICOM file can be an image of the series, which must not be read without
        // it; a file that only starts like a data set can be something else
        if(prefix && series == NULL) {
          error = QString("%1: %2").arg(file.filePath(), instance.error());
          return false;
        }
        unreadable << file.fileName();
        continue;
      }
      if(describe(instance, image) && (info.isDir() || image.seriesInstanceUID == seriesInstanceUID)) {
        if(common != NULL && (seriesInstanceUID.isEmpty() || image.seriesInstanceUID == seriesInstanceUID))
          merge(commons[image.seriesInstanceUID], found[image.seriesInstanceUID], image, instance.dataSet());
        found[image.seriesInstanceUID].append(image);
      }
    }
  }
  if(unreadable.isEmpty() == false)
    W("%d DICOM files of %s cannot be read and are left out (%s, ...)", unreadable.size(),
      directory.path().toLocal8Bit().constData(), unreadable.first().toLocal8Bit().constData());

  if(found.isEmpty()) {
    error = QString("%1 holds no DICOM images").arg(path);
    if(unreadable.isEmpty() == false)
      error += QString(" (%1 DICOM files cannot be read)").arg(unreadable.size());
    return false;
  }

  QStringList descriptions;
  for(QMap<QString, QList<Image> >::const_iterator it = found.constBegin(); it != found.constEnd(); ++it) {
    Info i;
    i.instanceUID = it.key();
    i.modality = it.value().first().modality;
    i.description = it.value().first().description;
    i.number = it.value().first().seriesNumber;
    i.images = it.value().size();
    if(series != NULL)
      series->append(i);
    descriptions << QString("%1 with %2 images").arg(i.instanceUID.isEmpty() ? QString("without UID") : i.instanceUID)
                                                .arg(i.images);
  }
  if(series != NULL)
    return true;

  if(seriesInstanceUID.isEmpty() && single == false) {
    if(found.size() > 1) {
      error = QString("%1 holds %2 series (%3): give a file of the series to read or its Series Instance UID")
              .arg(path).arg(found.size()).arg(descriptions.join(", "));
      return false;
    }
    seriesInstanceUID = found.firstKey();
  }
  if(found.contains(seriesInstanceUID) == false) {
    error = QString("%1 holds no images of the series %2").arg(path, seriesInstanceUID);
    return false;
  }

  images = found.value(seriesInstanceUID);
  if(common != NULL)
    *common = commons.value(seriesInstanceUID);
  return true;
}

bool CDicomSeries::list(const QString& path, QList<Info>& series, QString& error)
{
  ENTER();

  QString uid;
  QList<Image> images;
  error.clear();
  const bool result = collect(path, uid, images, &series, NULL, error);

  RETURN(result);
  return result;
}

bool CDicomSeries::load(const QString& path, const QString& seriesInstanceUID, QString& error)
{
  ENTER();

  clear();
  error.clear();
  QString uid = seriesInstanceUID;
  bool result = collect(path, uid, m_images, NULL, &m_common, error) && check(error) && sortIntoVolumes(error) &&
                setGeometry(error) && setAttributes(error);
  if(result)
    setTiming();
  else
    clear();

  RETURN(result);
  return result;
}

// the images are slices of volumes that can be read
bool CDicomSeries::check(QString& error) const
{
  const Image& first = m_images.first();

  foreach(const Image& image, m_images) {
    const QString name = baseName(image.fileName);
    const CMedIOVolume::DataType type = storedType(image.pixelTag, image.bitsAllocated, image.isSigned);

    if(image.numberOfFrames > 1)
      error = QString("%1 is a multi-frame image (%2 frames), which is not supported").arg(name).arg(image.numberOfFrames);
    else if(image.samples != 1 || (image.photometric.isEmpty() == false && image.photometric.startsWith("MONOCHROME") == false))
      error = QString("%1 is no grey scale image (%2 samples per pixel, photometric interpretation %3)")
              .arg(name).arg(image.samples).arg(image.photometric);
    else if(image.rows < 1 || image.columns < 1)
      error = QString("%1 has no valid matrix size (%2 x %3)").arg(name).arg(image.columns).arg(image.rows);
    else if(type == CMedIOVolume::UnknownDataType)
      error = QString("%1 has pixel data of %2 bits, which is not supported").arg(name).arg(image.bitsAllocated);
    else if(isFloat(type) == false && (image.bitsStored < 1 || image.bitsStored > image.bitsAllocated ||
                                       image.highBit >= image.bitsAllocated || image.highBit + 1 < image.bitsStored))
      error = QString("%1 has invalid Bits Stored (%2) or High Bit (%3) for Bits Allocated %4")
              .arg(name).arg(image.bitsStored).arg(image.highBit).arg(image.bitsAllocated);
    else if(image.encapsulated)
      error = QString("the pixel data of %1 is compressed (%2), which is not supported").arg(name, image.transferSyntax);
    else if(image.pixelLength < static_cast<qint64>(image.rows) * image.columns * CMedIOVolume::bytesPerVoxel(type))
      error = QString("%1 has pixel data of %2 bytes instead of %3").arg(name).arg(image.pixelLength)
              .arg(static_cast<qint64>(image.rows) * image.columns * CMedIOVolume::bytesPerVoxel(type));
    else if(image.complete == false)
      error = QString("%1 ends within its pixel data").arg(name);
    else if(image.hasPosition == false || image.hasOrientation == false)
      error = QString("%1 has no Image Position (Patient) and Image Orientation (Patient)").arg(name);
    else if(image.hasSpacing == false)
      error = QString("%1 has no Pixel Spacing").arg(name);
    else if(image.rows != first.rows || image.columns != first.columns || image.pixelTag != first.pixelTag ||
            image.bitsAllocated != first.bitsAllocated || image.bitsStored != first.bitsStored ||
            image.highBit != first.highBit || image.isSigned != first.isSigned)
      error = QString("the images of the series differ in their matrix size or number format (%1 and %2)")
              .arg(baseName(first.fileName), name);
    else if(std::fabs(image.spacing[0] - first.spacing[0]) > 1e-6 * first.spacing[0] ||
            std::fabs(image.spacing[1] - first.spacing[1]) > 1e-6 * first.spacing[1])
      error = QString("the images of the series differ in their Pixel Spacing (%1 and %2)").arg(baseName(first.fileName), name);
    else {
      for(int i=0; i < 6; i++) {
        if(std::fabs(image.orientation[i] - first.orientation[i]) > SameDirection)
          error = QString("the images of the series differ in their Image Orientation (Patient) (%1 and %2)")
                  .arg(baseName(first.fileName), name);
      }
    }
    if(error.isEmpty() == false)
      return false;
  }

  // the directions of the rows and columns: perpendicular unit vectors
  const double* o = first.orientation;
  const double row = std::sqrt(o[0] * o[0] + o[1] * o[1] + o[2] * o[2]);
  const double column = std::sqrt(o[3] * o[3] + o[4] * o[4] + o[5] * o[5]);
  const double dot = o[0] * o[3] + o[1] * o[4] + o[2] * o[5];
  if(std::fabs(row - 1.0) > 0.01 || std::fabs(column - 1.0) > 0.01 || std::fabs(dot) > 0.01) {
    error = QString("%1 has an invalid Image Orientation (Patient)").arg(baseName(first.fileName));
    return false;
  }

  return true;
}

namespace {

struct ByLocation
{
  explicit ByLocation(const QVector<double>& l) : locations(l) { }
  bool operator()(int a, int b) const { return locations[a] < locations[b] || (locations[a] == locations[b] && a < b); }
  const QVector<double>& locations;
};

} // namespace

bool CDicomSeries::sortIntoVolumes(QString& error)
{
  // the normal of the slices
  const double* o = m_images.first().orientation;
  m_normal[0] = o[1] * o[5] - o[2] * o[4];
  m_normal[1] = o[2] * o[3] - o[0] * o[5];
  m_normal[2] = o[0] * o[4] - o[1] * o[3];

  QVector<double> locations(m_images.size());
  QVector<int> order(m_images.size());
  for(int i=0; i < m_images.size(); i++) {
    Image& image = m_images[i];
    image.location = image.position[0] * m_normal[0] + image.position[1] * m_normal[1] + image.position[2] * m_normal[2];
    locations[i] = image.location;
    order[i] = i;
  }
  std::sort(order.begin(), order.end(), ByLocation(locations));

  // the images of every position
  QList<QVector<int> > positions;
  for(int i=0; i < order.size(); i++) {
    if(i == 0 || locations[order[i]] - locations[order[i - 1]] > SamePosition)
      positions.append(QVector<int>());
    positions.last().append(order[i]);
  }

  const int volumes = positions.first().size();
  foreach(const QVector<int>& position, positions) {
    if(position.size() != volumes) {
      error = QString("the series has %1 images at the slice position %2 mm and %3 at %4 mm: images are missing, or it "
                      "holds images that are no slices of one volume")
              .arg(volumes).arg(locations[positions.first().first()]).arg(position.size()).arg(locations[position.first()]);
      return false;
    }
  }

  // several volumes: the first value that puts the images of every position in order
  if(volumes > 1) {
    int key = -1;
    for(int k=0; k < Image::KeyCount && key < 0; k++) {
      bool usable = true;
      for(int p=0; p < positions.size() && usable; p++) {
        QVector<double> values;
        foreach(int i, positions[p]) {
          usable = usable && m_images[i].hasKey[k];
          values.append(m_images[i].key[k]);
        }
        std::sort(values.begin(), values.end());
        for(int i=1; i < values.size() && usable; i++)
          usable = (values[i] != values[i - 1]);
      }
      if(usable)
        key = k;
    }
    if(key < 0) {
      error = QString("the series has %1 images at every slice position, which cannot be put in order: they have no "
                      "Image Index, Frame Reference Time, acquisition time, Temporal Position Identifier, Trigger Time, "
                      "Acquisition Number or Instance Number that differs between them").arg(volumes);
      return false;
    }

    for(int p=0; p < positions.size(); p++) {
      QVector<double> keys(m_images.size());
      foreach(int i, positions[p])
        keys[i] = m_images[i].key[key];
      std::sort(positions[p].begin(), positions[p].end(), ByLocation(keys));
    }
  }

  for(int v=0; v < volumes; v++) {
    Volume volume;
    for(int p=0; p < positions.size(); p++)
      volume.images.append(positions[p][v]);
    m_volumes.append(volume);
  }

  return true;
}

// the affine, the data type and the scaling of the volumes
bool CDicomSeries::setGeometry(QString& error)
{
  const Image& first = m_images.first();
  const CMedIOVolume::DataType stored = storedType(first.pixelTag, first.bitsAllocated, first.isSigned);
  const int slices = m_volumes.first().images.size();

  if(static_cast<qint64>(first.columns) * first.rows * slices * CMedIOVolume::bytesPerVoxel(stored) > MedIOLimits::MaxByteArraySize) {
    error = QString("the volumes of the series (%1 x %2 x %3 voxels) are too large").arg(first.columns).arg(first.rows).arg(slices);
    return false;
  }

  for(int v=0; v < m_volumes.size(); v++) {
    Volume& volume = m_volumes[v];
    const Image& bottom = m_images[volume.images.first()];
    const Image& top = m_images[volume.images.last()];

    // from slice to slice
    double step[3];
    for(int i=0; i < 3; i++) {
      if(slices > 1)
        step[i] = (top.position[i] - bottom.position[i]) / (slices - 1);
      else
        step[i] = m_normal[i] * (first.thickness > 0.0 ? first.thickness : 1.0);
    }
    if(slices == 1 && (first.thickness > 0.0) == false)
      W("%s: the only slice has no Spacing Between Slices and no Slice Thickness, 1 mm is taken",
        first.fileName.toLocal8Bit().constData());

    const double length = std::sqrt(step[0] * step[0] + step[1] * step[1] + step[2] * step[2]);
    const double tolerance = 0.05 * length + SamePosition;
    for(int k=0; k < slices; k++) {
      const Image& image = m_images[volume.images[k]];
      double d2 = 0.0;
      for(int i=0; i < 3; i++) {
        const double d = image.position[i] - (bottom.position[i] + k * step[i]);
        d2 += d * d;
      }
      if(std::sqrt(d2) > tolerance) {
        error = QString("the slices of the series are not equidistant: %1, slice %2 of %3, is %4 mm off its position "
                        "(slice distance %5 mm). Slices are missing or their distance varies")
                .arg(baseName(image.fileName)).arg(k + 1).arg(slices).arg(std::sqrt(d2)).arg(length);
        return false;
      }
    }

    for(int i=0; i < 3; i++) {
      volume.affine[i][0] = bottom.orientation[i] * bottom.spacing[1];       // along a row: to the next column
      volume.affine[i][1] = bottom.orientation[3 + i] * bottom.spacing[0];   // along a column: to the next row
      volume.affine[i][2] = step[i];
      volume.affine[i][3] = bottom.position[i];
    }

    // one intercept for the volume, or its physical values
    bool sameIntercept = true;
    foreach(int i, volume.images)
      sameIntercept = sameIntercept && (m_images[i].intercept == bottom.intercept);
    if(sameIntercept) {
      volume.dataType = stored;
      volume.intercept = bottom.intercept;
      foreach(int i, volume.images)
        volume.scaleFactors.append(m_images[i].slope);
    } else {
      volume.dataType = (CMedIOVolume::bytesPerVoxel(stored) > 2 && stored != CMedIOVolume::Float32) ? CMedIOVolume::Float64
                                                                                                 : CMedIOVolume::Float32;
      volume.intercept = 0.0;
      volume.scaleFactors.fill(1.0, slices);
    }
  }

  return true;
}

// start and duration of the volumes (see CDicomSeries.h)
void CDicomSeries::setTiming()
{
  const int volumes = m_volumes.size();
  const double halfLife = m_images[m_volumes.first().images.first()].halfLife;

  bool referenceTimes = true;   // every image has a Frame Reference Time and a duration
  bool acquisitionTimes = true;
  foreach(const Image& image, m_images) {
    referenceTimes = referenceTimes && image.hasKey[Image::ReferenceTime] && image.hasDuration;
    acquisitionTimes = acquisitionTimes && image.hasKey[Image::AcquisitionTime];
  }

  // the durations: of the images, or from the first to the last image of a volume whose
  // images were acquired one after the other (bed positions)
  QVector<bool> uniform(volumes);
  QVector<double> middle(volumes), mean(volumes);   // start for a Frame Reference Time in the middle, at the mean activity
  for(int v=0; v < volumes; v++) {
    Volume& volume = m_volumes[v];
    const Image& first = m_images[volume.images.first()];
    volume.duration = first.hasDuration ? first.duration / 1000.0 : 0.0;
    volume.start = 0.0;
    uniform[v] = true;
    if(referenceTimes == false)
      continue;

    double start = 0.0, end = 0.0;
    for(int k=0; k < volume.images.size(); k++) {
      const Image& image = m_images[volume.images[k]];
      const double reference = image.key[Image::ReferenceTime] / 1000.0;
      const double duration = image.duration / 1000.0;
      if(image.key[Image::ReferenceTime] != first.key[Image::ReferenceTime] || image.duration != first.duration)
        uniform[v] = false;
      if(k == 0 || reference - duration / 2.0 < start)
        start = reference - duration / 2.0;
      if(k == 0 || reference + duration / 2.0 > end)
        end = reference + duration / 2.0;
    }
    middle[v] = start;
    mean[v] = first.key[Image::ReferenceTime] / 1000.0 - meanTime(volume.duration, halfLife);
    if(uniform[v] == false) {
      volume.duration = end - start;
      mean[v] = start;
    }
  }

  if(referenceTimes) {
    // which of the two the Frame Reference Time is: the one that lets the first frame
    // start with the series, or more frames follow each other
    int middleFits = 0, meanFits = 0;
    for(int v=0; v < volumes; v++) {
      const double tolerance = 0.002 + 1e-4 * m_volumes[v].duration;
      const double middleStart = (v == 0) ? 0.0 : middle[v - 1] + m_volumes[v - 1].duration;
      const double meanStart = (v == 0) ? 0.0 : mean[v - 1] + m_volumes[v - 1].duration;
      if(std::fabs(middle[v] - middleStart) <= tolerance)
        middleFits += (v == 0) ? volumes : 1;
      if(std::fabs(mean[v] - meanStart) <= tolerance)
        meanFits += (v == 0) ? volumes : 1;
    }
    const bool useMean = (meanFits > middleFits) || (meanFits == middleFits && meanFits == 0 && halfLife > 0.0);

    for(int v=0; v < volumes; v++) {
      Volume& volume = m_volumes[v];
      const double tolerance = 0.002 + 1e-4 * volume.duration;
      const double expected = (v == 0) ? 0.0 : m_volumes[v - 1].start + m_volumes[v - 1].duration;
      volume.start = useMean ? mean[v] : middle[v];
      if(std::fabs(volume.start - expected) <= tolerance)
        volume.start = expected;
      if(volume.start < 0.0)
        volume.start = 0.0;
    }
  } else {
    // the acquisition times of the volumes, if they differ, or one volume after the other
    bool differ = acquisitionTimes && volumes > 1;
    for(int v=1; v < volumes && differ; v++)
      differ = (m_images[m_volumes[v].images.first()].key[Image::AcquisitionTime] >
                m_images[m_volumes[v - 1].images.first()].key[Image::AcquisitionTime]);
    for(int v=1; v < volumes; v++) {
      if(differ)
        m_volumes[v].start = (m_images[m_volumes[v].images.first()].key[Image::AcquisitionTime] -
                              m_images[m_volumes[0].images.first()].key[Image::AcquisitionTime]) / 1000.0;
      else
        m_volumes[v].start = m_volumes[v - 1].start + m_volumes[v - 1].duration;
    }
  }

  // the duration of the volume is the one of its attributes
  for(int v=0; v < volumes; v++) {
    if(m_volumes[v].duration > 0.0)
      m_volumes[v].attributes["ActualFrameDuration"] = static_cast<double>(qRound64(m_volumes[v].duration * 1000.0));
  }
}

namespace {

// the attributes of a scope of a data set
QJsonObject attributesOf(const CDicomDataSet& dataSet, CMedIOHeaderDictionary::Scope scope)
{
  QJsonObject attributes;
  dataSet.attributes(scope, attributes);

  foreach(const CMedIOHeaderDictionary::Entry* entry, CMedIOHeaderDictionary::entries()) {
    const QString key = QString::fromLatin1(entry->keyword);
    if((entry->type == CMedIOHeaderDictionary::DateTime || entry->type == CMedIOHeaderDictionary::Time) &&
       attributes.contains(key))
      attributes[key] = withoutFractionZeros(attributes.value(key).toString());
  }
  return attributes;
}

} // namespace

// the attributes of the series and of its volumes: those of their first slices
bool CDicomSeries::setAttributes(QString& error)
{
  for(int v=0; v < m_volumes.size(); v++) {
    const Image& image = m_images[m_volumes[v].images.first()];
    CDicomInstance instance;
    if(instance.read(image.fileName) == false) {
      error = QString("%1: %2").arg(image.fileName, instance.error());
      return false;
    }
    CDicomDataSet d = instance.dataSet();
    m_volumes[v].attributes = attributesOf(d, CMedIOHeaderDictionary::FrameHeader);
    if(v > 0)
      continue;

    // the date and time of the acquisition, which older images give as date and as time
    if(d.contains(DicomTag::AcquisitionDateTime) == false) {
      const QByteArray value = dateTimeValue(d, d.text(DicomTag::AcquisitionDate), d.text(DicomTag::AcquisitionTime));
      if(value.isEmpty() == false)
        d.insert(CDicomDataSet::Element(DicomTag::AcquisitionDateTime, "DT", value));
    }

    // the start of the administration given as time: on the day of the series, whose
    // time it refers to (PS3.3 C.8.9.2), or on the day before if it is later than the series
    const CDicomDataSet::Element* sequence = d.find(DicomTag::RadiopharmaceuticalInformationSequence);
    if(sequence != NULL && sequence->items.isEmpty() == false &&
       sequence->items.first().contains(DicomTag::RadiopharmaceuticalStartDateTime) == false) {
      const QString time = sequence->items.first().text(DicomTag::RadiopharmaceuticalStartTime);
      QString date = d.text(DicomTag::SeriesDate), reference = d.text(DicomTag::SeriesTime);
      if(date.isEmpty()) {
        date = d.text(DicomTag::AcquisitionDate);
        reference = d.text(DicomTag::AcquisitionTime);
      }
      if(date.isEmpty()) {
        date = d.text(DicomTag::StudyDate);
        reference = d.text(DicomTag::StudyTime);
      }
      qint64 start = 0, series = 0;
      if(dateTime(date, time, start)) {
        if(dateTime(date, reference, series) && start > series)
          date = QDateTime::fromMSecsSinceEpoch(start, Qt::UTC).date().addDays(-1).toString("yyyyMMdd");
        const QByteArray value = dateTimeValue(d, date, time);
        if(value.isEmpty() == false) {
          CDicomDataSet::Element changed = *sequence;
          changed.items.first().insert(CDicomDataSet::Element(DicomTag::RadiopharmaceuticalStartDateTime, "DT", value));
          d.insert(changed);
        }
      }
    }

    m_attributes = attributesOf(d, CMedIOHeaderDictionary::MainHeader);
  }

  // the other elements: those that are the same in all images of the series, and for
  // every volume those that are the same in its images
  const QString sectionKey = QString::fromLatin1(DicomSection);
  const QJsonObject common = sectionOf(m_common, true);
  if(common.isEmpty() == false)
    m_attributes[sectionKey] = common;

  for(int v=0; v < m_volumes.size(); v++) {
    const QVector<int>& images = m_volumes[v].images;
    const Image& first = m_images[images.first()];
    CDicomDataSet shared = first.varying;
    for(int i=1; i < images.size() && shared.isEmpty() == false; i++) {
      const Image& image = m_images[images[i]];
      const bool sameSet = (image.characterSet == first.characterSet);
      foreach(const CDicomDataSet::Element& e, shared.elements()) {
        const CDicomDataSet::Element* other = image.varying.find(e.tag);
        if(other == NULL || CDicomDataSet::sameElement(e, *other) == false ||
           (sameSet == false && dependsOnCharacterSet(e)))
          shared.remove(e.tag);
      }
    }
    const QJsonObject section = sectionOf(shared, false);
    if(section.isEmpty() == false)
      m_volumes[v].attributes[sectionKey] = section;
  }

  // (not needed any more)
  m_common.clear();
  for(int i=0; i < m_images.size(); i++)
    m_images[i].varying.clear();

  return true;
}

QString CDicomSeries::seriesInstanceUID() const
{
  return m_images.isEmpty() ? QString() : m_images.first().seriesInstanceUID;
}

QString CDicomSeries::modality() const
{
  return m_images.isEmpty() ? QString() : m_images.first().modality;
}

QString CDicomSeries::sopClassUID() const
{
  return m_images.isEmpty() ? QString() : m_images.first().sopClassUID;
}

QStringList CDicomSeries::fileNames() const
{
  QStringList names;
  foreach(const Volume& volume, m_volumes) {
    foreach(int i, volume.images)
      names << m_images[i].fileName;
  }
  return names;
}

int CDicomSeries::dimension(int axis) const
{
  if(m_volumes.isEmpty())
    return 0;
  switch(axis) {
    case 0: return m_images.first().columns;
    case 1: return m_images.first().rows;
    case 2: return m_volumes.first().images.size();
    default: break;
  }
  return 0;
}

int CDicomSeries::numVolumes() const
{
  return m_volumes.size();
}

const CDicomSeries::Volume& CDicomSeries::volume(int index) const
{
  return m_volumes[index];
}

QJsonObject CDicomSeries::attributes() const
{
  return m_attributes;
}

bool CDicomSeries::readVolume(int index, QByteArray& data, QString& error) const
{
  ENTER();
  bool result = true;
  data.clear();
  error.clear();

  if(index < 0 || index >= m_volumes.size()) {
    error = QString("the series has no volume %1").arg(index);
    RETURN(false);
    return false;
  }

  const Volume& volume = m_volumes[index];
  const Image& first = m_images[volume.images.first()];
  const CMedIOVolume::DataType stored = storedType(first.pixelTag, first.bitsAllocated, first.isSigned);
  const int bytes = CMedIOVolume::bytesPerVoxel(stored);
  const qint64 voxels = static_cast<qint64>(first.columns) * first.rows;   // of a slice
  const int slices = volume.images.size();

  // (the size was checked when the series was read)
  QByteArray values(static_cast<int>(voxels * bytes * slices), '\0');
  for(int k=0; k < slices && result; k++) {
    const Image& image = m_images[volume.images[k]];
    CDicomInstance instance;
    QByteArray pixels;
    if(instance.read(image.fileName) == false || instance.readPixelData(pixels, bytes) == false) {
      error = QString("%1: %2").arg(image.fileName, instance.error());
      result = false;
    } else if(pixels.size() < voxels * bytes) {
      error = QString("%1: the pixel data has %2 bytes instead of %3").arg(image.fileName).arg(pixels.size()).arg(voxels * bytes);
      result = false;
    } else {
      memcpy(values.data() + k * voxels * bytes, pixels.constData(), static_cast<size_t>(voxels * bytes));
    }
  }

  if(result) {
#if Q_BYTE_ORDER == Q_BIG_ENDIAN
    // the pixel data is little endian
    if(bytes > 1) {
      char* p = values.data();
      for(int i=0; i < values.size(); i += bytes) {
        for(int a=0, b=bytes-1; a < b; a++, b--)
          qSwap(p[i + a], p[i + b]);
      }
    }
#endif

    if(isFloat(stored) == false && first.bitsStored < first.bitsAllocated) {
      switch(bytes) {
        case 1:  storedBits<quint8>(values.data(), voxels * slices, first.bitsStored, first.highBit, first.isSigned); break;
        case 2:  storedBits<quint16>(values.data(), voxels * slices, first.bitsStored, first.highBit, first.isSigned); break;
        default: storedBits<quint32>(values.data(), voxels * slices, first.bitsStored, first.highBit, first.isSigned); break;
      }
    }

    if(volume.dataType == stored) {
      data = values;
    } else {
      // the physical values of images with different intercepts
      data = QByteArray(static_cast<int>(voxels * slices) * CMedIOVolume::bytesPerVoxel(volume.dataType), '\0');
      for(int k=0; k < slices; k++) {
        const Image& image = m_images[volume.images[k]];
        for(qint64 i=k * voxels; i < (k + 1) * voxels; i++) {
          const double value = storedValue(values.constData(), i, stored) * image.slope + image.intercept;
          if(volume.dataType == CMedIOVolume::Float64)
            reinterpret_cast<double*>(data.data())[i] = value;
          else
            reinterpret_cast<float*>(data.data())[i] = static_cast<float>(value);
        }
      }
    }
  }

  RETURN(result);
  return result;
}
