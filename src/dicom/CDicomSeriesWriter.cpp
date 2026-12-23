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

//! @file CDicomSeriesWriter.cpp
//! @brief private helper: writes volumes as the images of a DICOM series

#include "CDicomSeriesWriter.h"
#include "CDicomClassic.h"
#include "CDicomCodec.h"
#include "CDicomInstance.h"
#include "CDicomSeries.h"
#include "CMedIOHeaderDictionary.h"
#include "CMedIOHeaderMapping.h"
#include "MedIOFileMode.h"
#include "MedIOLimits.h"

#include <QBuffer>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QMap>
#include <QRegExp>
#include <QUuid>
#include <QtEndian>

#include <cmath>
#include <cstring>

#include <rtdebug.h>

const char* const CDicomSeriesWriter::PETImageStorage = "1.2.840.10008.5.1.4.1.1.128";
const char* const CDicomSeriesWriter::CTImageStorage = "1.2.840.10008.5.1.4.1.1.2";
const char* const CDicomSeriesWriter::MRImageStorage = "1.2.840.10008.5.1.4.1.1.4";
const char* const CDicomSeriesWriter::LegacyConvertedEnhancedPETImageStorage = "1.2.840.10008.5.1.4.1.1.128.1";
const char* const CDicomSeriesWriter::LegacyConvertedEnhancedCTImageStorage = "1.2.840.10008.5.1.4.1.1.2.2";
const char* const CDicomSeriesWriter::LegacyConvertedEnhancedMRImageStorage = "1.2.840.10008.5.1.4.1.1.4.4";

namespace {

// DICOM tags of the images written, besides those of CDicomDataSet.h and CDicomSeries.h
namespace Tag {
  const quint32 ImageType = 0x00080008;                               // CS
  const quint32 InstanceCreationDate = 0x00080012;                    // DA
  const quint32 InstanceCreationTime = 0x00080013;                    // TM
  const quint32 InstanceCreatorUID = 0x00080014;                      // UI
  const quint32 ContentDate = 0x00080023;                             // DA
  const quint32 ContentTime = 0x00080033;                             // TM
  const quint32 AccessionNumber = 0x00080050;                         // SH
  const quint32 Manufacturer = 0x00080070;                            // LO
  const quint32 ReferringPhysicianName = 0x00080090;                  // PN
  const quint32 PatientName = 0x00100010;                             // PN
  const quint32 PatientID = 0x00100020;                               // LO
  const quint32 PatientBirthDate = 0x00100030;                        // DA
  const quint32 PatientSex = 0x00100040;                              // CS
  const quint32 ScanningSequence = 0x00180020;                        // CS
  const quint32 SequenceVariant = 0x00180021;                         // CS
  const quint32 ScanOptions = 0x00180022;                             // CS
  const quint32 MRAcquisitionType = 0x00180023;                       // CS
  const quint32 KVP = 0x00180060;                                     // DS
  const quint32 RepetitionTime = 0x00180080;                          // DS
  const quint32 EchoTime = 0x00180081;                                // DS
  const quint32 EchoTrainLength = 0x00180091;                         // IS
  const quint32 FrameTime = 0x00181063;                               // DS
  const quint32 BeatRejectionFlag = 0x00181080;                       // CS
  const quint32 CollimatorType = 0x00181181;                          // CS
  const quint32 PatientPosition = 0x00185100;                         // CS
  const quint32 StudyInstanceUID = 0x0020000D;                        // UI
  const quint32 StudyID = 0x00200010;                                 // SH
  const quint32 FrameOfReferenceUID = 0x00200052;                     // UI
  const quint32 PositionReferenceIndicator = 0x00201040;              // LO
  const quint32 SliceLocation = 0x00201041;                           // DS
  const quint32 CorrectedImage = 0x00280051;                          // CS
  const quint32 PixelPaddingValue = 0x00280120;                       // US or SS
  const quint32 PixelPaddingRangeLimit = 0x00280121;                  // US or SS
  const quint32 RescaleType = 0x00281054;                             // LO
  const quint32 NumberOfRRIntervals = 0x00540061;                     // US
  const quint32 NumberOfTimeSlots = 0x00540071;                       // US
  const quint32 NumberOfTimeSlices = 0x00540101;                      // US
  const quint32 RadionuclideCodeSequence = 0x00540300;                // SQ
  const quint32 PatientOrientationCodeSequence = 0x00540410;          // SQ
  const quint32 PatientGantryRelationshipCodeSequence = 0x00540414;   // SQ
  const quint32 SeriesType = 0x00541000;                              // CS
  const quint32 Units = 0x00541001;                                   // CS
  const quint32 CountsSource = 0x00541002;                            // CS
  const quint32 ReprojectionMethod = 0x00541004;                      // CS
  const quint32 DecayCorrection = 0x00541102;                         // CS
  const quint32 DecayFactor = 0x00541321;                             // DS
}

//---------------------------------------------------------------------------------------------
// dates and times: the local time of the digits in microseconds since 1970

const qint64 Second = Q_INT64_C(1000000);

// a date (DA) and a time (TM) of DICOM
bool parseDateTime(const QString& da, const QString& tm, qint64& us)
{
  QRegExp date("^(\\d{4})(\\d{2})(\\d{2})$");
  QRegExp time("^(\\d{2})(?:(\\d{2})(?:(\\d{2})(?:\\.(\\d{1,6}))?)?)?$");
  if(date.exactMatch(da.trimmed()) == false || time.exactMatch(tm.trimmed()) == false)
    return false;

  const QDate day(date.cap(1).toInt(), date.cap(2).toInt(), date.cap(3).toInt());
  const int hours = time.cap(1).toInt();
  const int minutes = time.cap(2).toInt();
  const int seconds = time.cap(3).toInt();
  if(day.isValid() == false || hours > 23 || minutes > 59 || seconds > 60)
    return false;

  us = QDateTime(day, QTime(0, 0), Qt::UTC).toMSecsSinceEpoch() * 1000 +
       ((hours * 60 + minutes) * 60 + seconds) * Second + time.cap(4).leftJustified(6, QChar('0')).toLongLong();
  return true;
}

// a date and time of the attributes ("2026-06-03T17:04:56.5+02:00"), with its time zone
// in minutes if it has one
bool parseAttribute(const QString& text, qint64& us, bool& hasZone, int& zone)
{
  QRegExp iso("^(\\d{4})-(\\d{2})-(\\d{2})T(\\d{2}):(\\d{2})(?::(\\d{2})(\\.\\d{1,6})?)?(Z|[+-]\\d{2}:\\d{2})?$");
  if(iso.exactMatch(text) == false ||
     parseDateTime(iso.cap(1) + iso.cap(2) + iso.cap(3), iso.cap(4) + iso.cap(5) + iso.cap(6) + iso.cap(7), us) == false)
    return false;

  const QString z = iso.cap(8);
  hasZone = (z.isEmpty() == false);
  zone = 0;
  if(z.size() == 6)
    zone = (z.at(0) == QChar('-') ? -1 : 1) * (z.mid(1, 2).toInt() * 60 + z.mid(4, 2).toInt());
  return true;
}

// Timezone Offset From UTC ("+0200") in minutes
bool parseZone(const QString& text, int& zone)
{
  QRegExp offset("^([+-])(\\d{2})(\\d{2})$");
  if(offset.exactMatch(text.trimmed()) == false)
    return false;
  zone = (offset.cap(1) == "-" ? -1 : 1) * (offset.cap(2).toInt() * 60 + offset.cap(3).toInt());
  return true;
}

QByteArray zoneValue(int zone)
{
  const int minutes = qAbs(zone);
  return QString("%1%2%3").arg(zone < 0 ? "-" : "+").arg(minutes / 60, 2, 10, QChar('0')).arg(minutes % 60, 2, 10, QChar('0'))
         .toLatin1();
}

QByteArray dateValue(qint64 us);
QByteArray timeValue(qint64 us);

// a date and time (DT) with an offset from UTC as the same time in a time zone (minutes);
// values without offset, which are local times, and other values are returned as they are
QByteArray dateTimeInZone(const QByteArray& value, int zone)
{
  QRegExp dt("^(\\d{8})(\\d{6}(?:\\.\\d{1,6})?)([+-]\\d{4})$");
  qint64 us = 0;
  int offset = 0;
  if(dt.exactMatch(QString::fromLatin1(value).trimmed()) == false || parseDateTime(dt.cap(1), dt.cap(2), us) == false ||
     parseZone(dt.cap(3), offset) == false)
    return value;

  us += (zone - offset) * 60 * Second;
  return dateValue(us) + timeValue(us) + zoneValue(zone);
}

// the fraction of the second of a time (0..999999 microseconds)
qint64 fractionOf(qint64 us)
{
  return ((us % Second) + Second) % Second;
}

QByteArray dateValue(qint64 us)
{
  return QDateTime::fromMSecsSinceEpoch((us - fractionOf(us)) / 1000, Qt::UTC).date().toString("yyyyMMdd").toLatin1();
}

// the time as TM, with the fraction of the second if it is not zero
QByteArray timeValue(qint64 us)
{
  const qint64 fraction = fractionOf(us);
  QByteArray value = QDateTime::fromMSecsSinceEpoch((us - fraction) / 1000, Qt::UTC).time().toString("HHmmss").toLatin1();
  if(fraction != 0) {
    QByteArray digits = QByteArray::number(fraction).rightJustified(6, '0');
    while(digits.endsWith('0'))
      digits.chop(1);
    value += "." + digits;
  }
  return value;
}

//---------------------------------------------------------------------------------------------
// elements

bool isUID(const QString& text)
{
  return text.size() <= 64 && QRegExp("^[0-9]+(\\.[0-9]+)*$").exactMatch(text);
}

// an element an image has to have, without value if it has none
void require(CDicomDataSet& d, quint32 tag, const char* vr)
{
  if(d.contains(tag) == false)
    d.insert(CDicomDataSet::Element(tag, vr, QByteArray()));
}

// without the elements that are made for every image: those describing its layout, its
// creation, and values that belong to the stored values of the source
void removeImageElements(CDicomDataSet& d)
{
  foreach(const CDicomDataSet::Element& e, d.elements()) {
    if(CDicomSeries::isLayoutElement(e.tag))
      d.remove(e.tag);
  }
  d.remove(Tag::InstanceCreationDate);
  d.remove(Tag::InstanceCreationTime);
  d.remove(Tag::InstanceCreatorUID);
  d.remove(Tag::PixelPaddingValue);
  d.remove(Tag::PixelPaddingRangeLimit);
}

// Multiplies what an image of a source says in the unit of its values with a factor, as
// its values are: the window that shows them, and the real world values of a frame of a
// multi-frame image
void scaleValues(CDicomDataSet& image, double factor)
{
  const quint32 WindowCenter = 0x00281050, WindowWidth = 0x00281051;
  const quint32 RealWorldValueIntercept = 0x00409224, RealWorldValueSlope = 0x00409225;
  const quint32 window[] = { WindowCenter, WindowWidth };
  for(int i=0; i < 2; i++) {
    QList<double> values;
    if(image.numbers(window[i], values)) {
      for(int n=0; n < values.size(); n++)
        values[n] *= factor;
      image.setDecimals(window[i], values);
    }
  }
  const CDicomDataSet::Element* given = image.find(DicomTag::RealWorldValueMappingSequence);
  if(given != NULL && given->vr == "SQ") {
    CDicomDataSet::Element mapping = *given;
    const quint32 scaled[] = { RealWorldValueIntercept, RealWorldValueSlope };
    for(int n=0; n < mapping.items.size(); n++) {
      for(int i=0; i < 2; i++) {
        const CDicomDataSet::Element* e = mapping.items[n].find(scaled[i]);
        if(e != NULL && e->vr == "FD" && e->value.isEmpty() == false)
          mapping.items[n].insert(CDicomDataSet::Element(e->tag, "FD",
                                                         CDicomDataSet::encodeDoubles(CDicomDataSet::decodeDoubles(e->value, false, 1.0),
                                                                                      factor)));
      }
    }
    image.insert(mapping);
  }
}

// the elements that describe the series: they are the same in all of its images
const quint32 seriesElements[] = {
  DicomTag::SOPClassUID, DicomTag::Modality, Tag::StudyInstanceUID, DicomTag::SeriesInstanceUID, Tag::FrameOfReferenceUID,
  DicomTag::SeriesDate, DicomTag::SeriesTime, DicomTag::TimezoneOffsetFromUTC, Tag::SeriesType, Tag::Units,
  Tag::CountsSource, Tag::DecayCorrection
};

// The times of a frame of a multi-frame image, which the images of a PET series give with
// other elements: the start of its acquisition is their Acquisition Date and Time, if
// they have none
void setAcquisitionOfFrame(CDicomDataSet& d)
{
  QRegExp frameAcquisition("^(\\d{8})(\\d{6}(\\.\\d{1,6})?)([+-]\\d{4})?$");
  if((d.text(DicomTag::AcquisitionDate).isEmpty() || d.text(DicomTag::AcquisitionTime).isEmpty()) &&
     frameAcquisition.exactMatch(d.text(DicomTag::FrameAcquisitionDateTime))) {
    d.insert(CDicomDataSet::Element(DicomTag::AcquisitionDate, "DA", frameAcquisition.cap(1).toLatin1()));
    d.insert(CDicomDataSet::Element(DicomTag::AcquisitionTime, "TM", frameAcquisition.cap(2).toLatin1()));
  }
  d.remove(DicomTag::FrameAcquisitionDateTime);
  d.remove(DicomTag::FrameReferenceDateTime);
  d.remove(DicomTag::FrameAcquisitionDuration);
}

// The slices of the attributes of a frame (see SlicesKey) that are the slices of a
// volume: for every slice of the volume the index of the object with its position, which
// are those of the affine within a twentieth of the distance of the slices (of the
// pixels, if there is one slice). Empty if the objects are not the slices of the volume,
// e.g. of a volume that was resampled or cut.
QVector<int> slicesOfVolume(const QJsonArray& slices, const double m[3][4], int nz)
{
  QVector<int> indices;
  if(slices.size() != nz)
    return indices;

  double length[3] = { 0.0, 0.0, 0.0 };
  for(int axis=0; axis < 3; axis++) {
    for(int i=0; i < 3; i++)
      length[axis] += m[i][axis] * m[i][axis];
    length[axis] = std::sqrt(length[axis]);
  }
  const double tolerance = 0.05 * (nz > 1 ? length[2] : qMin(length[0], length[1]));

  QVector<bool> used(nz, false);
  for(int k=0; k < nz; k++) {
    int found = -1;
    for(int n=0; n < nz && found < 0; n++) {
      const QJsonArray position = slices.at(n).toObject().value(QLatin1String(SlicePositionKey)).toArray();
      double distance = 0.0;
      for(int i=0; i < 3; i++) {
        const double difference = position.at(i).toDouble() - (m[i][3] + k * m[i][2]);
        distance += difference * difference;
      }
      if(used[n] == false && position.size() == 3 && std::sqrt(distance) <= tolerance)
        found = n;
    }
    if(found < 0)
      return QVector<int>();
    used[found] = true;
    indices.append(found);
  }
  return indices;
}

// A length or position (mm) that comes from 32 bit floating point values, with the 7
// significant digits these have: of the value itself, or of the largest value it
// belongs to (scale, e.g. the positions of all slices of a volume, so that a position
// near 0 has no more decimals than the other ones). The decimal value of the source is
// the result: 3.30000019073486, the 32 bit value next to 3.3, is 3.3 again.
double floatPrecision(double value, double scale = 0.0)
{
  const double magnitude = std::fabs(scale > 0.0 ? scale : value);
  if(std::isfinite(value) == false || (magnitude > 0.0) == false || std::isfinite(magnitude) == false)
    return value;

  const double decimals = qBound(0.0, 6.0 - std::floor(std::log10(magnitude)), 15.0);
  const double factor = std::pow(10.0, decimals);
  return std::floor(value * factor + 0.5) / factor;
}

//---------------------------------------------------------------------------------------------
// the stored values

bool isInteger(CMedIOVolume::DataType type)
{
  return type != CMedIOVolume::Float32 && type != CMedIOVolume::Float64 && type != CMedIOVolume::UnknownDataType;
}

// true if the stored values of the volume are those of the images: 16 bit integers
// without intercept, with a scale factor of every slice that DICOM can give
bool keepsStoredValues(const CMedIOVolume& v)
{
  if(isInteger(v.dataType()) == false || v.intercept() != 0.0)
    return false;
  for(int k=0; k < v.dimension(2); k++) {
    const double factor = v.scaleFactor(k);
    if(std::isfinite(factor) == false || (CDicomDataSet::encodeDecimal(factor).toDouble() > 0.0) == false)
      return false;
  }

  if(v.dataType() == CMedIOVolume::Int16 || v.dataType() == CMedIOVolume::UInt8 || v.dataType() == CMedIOVolume::Int8)
    return true;
  const qint64 voxels = v.voxelCount();
  for(qint64 i=0; i < voxels; i++) {
    const double stored = v.storedValue(i);
    if(stored < -32768.0 || stored > 32767.0)
      return false;
  }
  return true;
}

// How the values of a volume of a CT or MR series are written. Their images have a Rescale
// Intercept and signed or unsigned values, so that the stored values of the volume are
// those of the images more often than for PET images (e.g. the unsigned values of a CT
// series with the intercept -1024).
enum Representation {
  Rescaled = 0,     //!< the values of the volume, rounded to signed 16 bit integers with a scale factor of every slice
  SignedValues,     //!< the stored values of the volume: signed 16 bit integers
  UnsignedValues    //!< the stored values of the volume: unsigned 16 bit integers
};

Representation representationOf(const CMedIOVolume& v)
{
  if(isInteger(v.dataType()) == false || std::isfinite(v.intercept()) == false)
    return Rescaled;
  for(int k=0; k < v.dimension(2); k++) {
    const double factor = v.scaleFactor(k);
    if(std::isfinite(factor) == false || (CDicomDataSet::encodeDecimal(factor).toDouble() > 0.0) == false)
      return Rescaled;
  }

  if(v.dataType() == CMedIOVolume::Int16 || v.dataType() == CMedIOVolume::UInt8 || v.dataType() == CMedIOVolume::Int8)
    return SignedValues;
  if(v.dataType() == CMedIOVolume::UInt16)
    return UnsignedValues;
  // wider integers: if their values fit
  double smallest = 0.0, largest = 0.0;
  const qint64 voxels = v.voxelCount();
  for(qint64 i=0; i < voxels; i++) {
    const double stored = v.storedValue(i);
    smallest = qMin(smallest, stored);
    largest = qMax(largest, stored);
  }
  if(smallest >= -32768.0 && largest <= 32767.0)
    return SignedValues;
  return (smallest >= 0.0 && largest <= 65535.0) ? UnsignedValues : Rescaled;
}

// the stored values of a slice as they are, in 16 bits
void keptSlice(const CMedIOVolume& v, int slice, bool unsignedValues, QByteArray& pixels)
{
  const qint64 voxels = static_cast<qint64>(v.dimension(0)) * v.dimension(1);
  const qint64 first = slice * voxels;
  pixels.resize(static_cast<int>(voxels * 2));
  qint16* out = reinterpret_cast<qint16*>(pixels.data());
  for(qint64 i=0; i < voxels; i++) {
    const double stored = v.storedValue(first + i);
    out[i] = unsignedValues ? static_cast<qint16>(static_cast<quint16>(stored)) : static_cast<qint16>(stored);
  }
}

// the stored values of a slice as 16 bit integers and their scale factor (Rescale Slope)
void storedSlice(const CMedIOVolume& v, int slice, bool keep, QByteArray& pixels, double& slope)
{
  const qint64 voxels = static_cast<qint64>(v.dimension(0)) * v.dimension(1);
  const qint64 first = slice * voxels;
  pixels.resize(static_cast<int>(voxels * 2));
  qint16* out = reinterpret_cast<qint16*>(pixels.data());

  if(keep) {
    for(qint64 i=0; i < voxels; i++)
      out[i] = static_cast<qint16>(v.storedValue(first + i));
    slope = v.scaleFactor(slice);
    return;
  }

  // the values in the 16 bits of the image: the largest one is 32767 times the scale
  // factor, as it is written. Whole numbers that fit are stored as they are.
  double largest = 0.0;
  bool whole = true;
  for(qint64 i=0; i < voxels; i++) {
    const double value = v.value(first + i);
    if(std::isfinite(value) == false) {
      whole = false;
      continue;
    }
    if(std::fabs(value) > largest)
      largest = std::fabs(value);
    whole = whole && (value == std::floor(value));
  }
  slope = (whole && largest <= 32767.0) ? 1.0 : CDicomDataSet::encodeDecimal(largest / 32767.0).toDouble();
  if((slope > 0.0) == false)
    slope = 1.0;

  for(qint64 i=0; i < voxels; i++) {
    const double value = v.value(first + i);
    out[i] = (value != value) ? qint16(0)
                              : static_cast<qint16>(qBound(-32768.0, std::floor(value / slope + 0.5), 32767.0));
  }
}

//---------------------------------------------------------------------------------------------
// the directory

// all entries of a directory
QFileInfoList entriesOf(const QString& directory)
{
  return QDir(directory).entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
}

} // namespace

//=============================================================================================

CDicomSeriesWriter::CDicomSeriesWriter()
  : m_bMultiFrame(false), m_bCompressed(false), m_spacing(0.0), m_bSeries(false), m_modality(PET), m_bDefaultsWarned(false), m_representation(-1), m_frames(0), m_reference(0), m_bReferenceKnown(false), m_halfLife(0.0), m_bDecayCorrected(false), m_bDecayNone(false), m_decayScale(1.0),
    m_bFloatGeometry(false)
{
  m_dimensions[0] = m_dimensions[1] = m_dimensions[2] = 0;
}

CDicomSeriesWriter::~CDicomSeriesWriter()
{
  abort();
}

QByteArray CDicomSeriesWriter::createUID()
{
  // the 128 bits of a UUID as decimal number
  const QByteArray bytes = QUuid::createUuid().toRfc4122();
  quint32 words[4];
  for(int i=0; i < 4; i++)
    words[i] = qFromBigEndian<quint32>(reinterpret_cast<const uchar*>(bytes.constData()) + 4 * i);

  QByteArray digits;
  while(words[0] != 0 || words[1] != 0 || words[2] != 0 || words[3] != 0) {
    quint64 remainder = 0;
    for(int i=0; i < 4; i++) {
      const quint64 value = (remainder << 32) | words[i];
      words[i] = static_cast<quint32>(value / 10);
      remainder = value % 10;
    }
    digits.prepend(static_cast<char>('0' + remainder));
  }
  if(digits.isEmpty())
    digits = "0";

  return "2.25." + digits;
}

bool CDicomSeriesWriter::canWriteInto(const QString& directory, QString& error)
{
  ENTER();
  error.clear();

  const QFileInfo info(directory);
  if(directory.isEmpty()) {
    error = QString("no directory is given");
  } else if(info.exists() == false) {
    if(info.absoluteDir().exists() == false)
      error = QString("the directory %1 does not exist").arg(info.absoluteDir().path());
  } else if(info.isSymLink()) {
    // (replacing it would remove the images of the directory it leads to, not the link)
    error = QString("%1 is a link: it is not replaced by a DICOM series").arg(directory);
  } else if(info.isDir() == false) {
    error = QString("%1 is a file: a DICOM series is written into a directory of its own").arg(directory);
  } else if(MedIOFileMode::canList(directory) == false) {
    error = QString("the directory %1 cannot be read: it is not replaced").arg(directory);
  } else {
    // an existing directory is replaced: only the images of one series
    const QFileInfoList entries = entriesOf(directory);
    foreach(const QFileInfo& entry, entries) {
      if(entry.isFile() == false || entry.isSymLink() || CDicomInstance::isDicomFile(entry.filePath()) == false) {
        error = QString("the directory %1 holds other files than the images of a DICOM series (%2): it is not replaced")
                .arg(directory, entry.fileName());
        break;
      }
    }
    if(error.isEmpty() && entries.isEmpty() == false) {
      QList<CDicomSeries::Info> series;
      QString reason;
      if(CDicomSeries::list(directory, series, reason) == false || series.size() != 1 ||
         series.first().images != entries.size())
        error = QString("the directory %1 holds other files than the images of one DICOM series: it is not replaced")
                .arg(directory);
    }
    // it is removed with all of its images when the new series takes its place: nothing of
    // it may be left. (One that is not writable can be emptied if it belongs to the
    // process, see MedIOFileMode::removeDirectory(); an empty one can always be removed.)
    if(error.isEmpty() && entries.isEmpty() == false && MedIOFileMode::canEmpty(directory) == false)
      error = QString("cannot replace the directory %1: its images cannot be removed").arg(directory);
  }

  RETURN(error.isEmpty());
  return error.isEmpty();
}

bool CDicomSeriesWriter::hasImageAxes(const CMedIOVolume& volume, QString* error)
{
  double m[3][4];
  volume.affine(m);

  QString reason;
  double length[3] = { 0.0, 0.0, 0.0 };
  bool finite = true;
  for(int axis=0; axis < 3; axis++) {
    for(int i=0; i < 3; i++) {
      finite = finite && std::isfinite(m[i][axis]) && std::isfinite(m[i][3]);
      length[axis] += m[i][axis] * m[i][axis];
    }
    length[axis] = std::sqrt(length[axis]);
  }

  if(finite == false || (length[0] > 0.0) == false || (length[1] > 0.0) == false) {
    reason = QString("the affine of the volume gives no directions of its rows and columns");
  } else {
    double cosine = 0.0;
    for(int i=0; i < 3; i++)
      cosine += m[i][0] * m[i][1];
    cosine /= length[0] * length[1];

    // the distance of the slices along the normal of their plane
    const double normal[3] = { (m[1][0] * m[2][1] - m[2][0] * m[1][1]) / (length[0] * length[1]),
                               (m[2][0] * m[0][1] - m[0][0] * m[2][1]) / (length[0] * length[1]),
                               (m[0][0] * m[1][1] - m[1][0] * m[0][1]) / (length[0] * length[1]) };
    const double distance = m[0][2] * normal[0] + m[1][2] * normal[1] + m[2][2] * normal[2];

    if(std::fabs(cosine) > 1e-4)
      reason = QString("the rows and columns of the volume are not orthogonal");
    else if(volume.dimension(2) > 1 && (std::fabs(distance) > 1e-6 * length[2]) == false)
      reason = QString("the slices of the volume lie in one plane");
  }

  if(error != NULL)
    *error = reason;
  return reason.isEmpty();
}

bool CDicomSeriesWriter::begin(const QString& directory, QString& error)
{
  ENTER();

  abort();
  m_fileNames.clear();
  m_finishedUID.clear();

  // (without separators at its end)
  const QString path = directory.isEmpty() ? QString() : QDir::cleanPath(directory);
  const bool multiFrame = isMultiFramePath(path);
  bool result = multiFrame ? canWriteFile(path, error) : canWriteInto(path, error);
  if(result) {
    // the directory the images are written into, which gets the name of the series when
    // it is complete (for a multi-frame image: the directory of its pixels, which is
    // removed). It is created like every new directory, with the access rights the umask
    // gives, not for the user alone as a QTemporaryDir is.
    const QString temporary = MedIOFileMode::createDirectory(path);
    if(temporary.isEmpty() == false) {
      m_directory = path;
      m_temporary = temporary;
      m_bMultiFrame = multiFrame;
    } else {
      error = QString("cannot create a directory next to %1").arg(path);
      result = false;
    }
  }

  RETURN(result);
  return result;
}

void CDicomSeriesWriter::setCompressed(bool rle)
{
  m_bCompressed = rle;
}

bool CDicomSeriesWriter::isCompressed() const
{
  return m_bCompressed;
}

double CDicomSeriesWriter::decayScale() const
{
  return m_decayScale;
}

bool CDicomSeriesWriter::isMultiFrame() const
{
  return m_bMultiFrame;
}

bool CDicomSeriesWriter::isMultiFramePath(const QString& path)
{
  return path.endsWith(".dcm", Qt::CaseInsensitive) && QFileInfo(path).isDir() == false;
}

bool CDicomSeriesWriter::canWriteFile(const QString& fileName, QString& error)
{
  ENTER();
  error.clear();

  const QFileInfo info(fileName);
  if(fileName.isEmpty())
    error = QString("no file is given");
  else if(info.absoluteDir().exists() == false)
    error = QString("the directory %1 does not exist").arg(info.absoluteDir().path());
  else if(info.exists()) {
    // an existing file is replaced: only a multi-frame image, not e.g. an image of a
    // series of single images
    CDicomInstance instance;
    if(info.isFile() == false || info.isSymLink() || CDicomInstance::isDicomFile(fileName) == false ||
       instance.read(fileName) == false || instance.dataSet().contains(DicomTag::NumberOfFrames) == false)
      error = QString("%1 exists and is no multi-frame DICOM image: it is not replaced").arg(fileName);
  }

  RETURN(error.isEmpty());
  return error.isEmpty();
}

bool CDicomSeriesWriter::isActive() const
{
  return m_temporary.isEmpty() == false;
}

bool CDicomSeriesWriter::hasSeries() const
{
  return m_bSeries;
}

int CDicomSeriesWriter::numFrames() const
{
  return m_frames;
}

QString CDicomSeriesWriter::seriesInstanceUID() const
{
  return QString::fromLatin1(isActive() ? m_seriesUID : m_finishedUID);
}

QStringList CDicomSeriesWriter::fileNames() const
{
  return m_fileNames;
}

QString CDicomSeriesWriter::imageName(int index) const
{
  return QString("IM%1.dcm").arg(index, 6, 10, QChar('0'));
}

bool CDicomSeriesWriter::setSeries(int numFrames, const QJsonObject& attributes, QString& error)
{
  ENTER();
  error.clear();

  const QJsonObject section = attributes.value(QLatin1String(DicomSection)).toObject();
  const QString modality = section.value("Modality").toString().trimmed();

  if(isActive() == false)
    error = QString("no series was started");
  else if(m_written.isEmpty() == false)
    error = QString("the main header of a series cannot be changed after its first volume");
  else if(numFrames < 1 || numFrames > MaxImages)
    error = QString("a series cannot have %1 frames").arg(numFrames);
  else if(modality.isEmpty() == false && modality != "PT" && modality != "CT" && modality != "MR")
    error = QString("images of the modality %1 cannot be written yet: only PET, CT and MR images (modalities PT, CT and MR)")
            .arg(modality);

  if(error.isEmpty() == false) {
    RETURN(false);
    return false;
  }
  // (images without a modality are PET images, which is what the other formats hold)
  m_modality = (modality == "CT") ? CT : (modality == "MR") ? MR : PET;
  m_bDefaultsWarned = false;
  m_representation = -1;
  const bool pet = (m_modality == PET);

  // the elements of the source and the attributes
  CDicomDataSet d;
  d.setUtf8(true);
  QStringList invalid;
  if(d.fromJson(section, &invalid) == false)
    W("elements of the section DICOM that cannot be written are left out: %s", qPrintable(invalid.join(", ")));
  removeImageElements(d);
  d.setAttributes(attributes, CMedIOHeaderDictionary::MainHeader);
  // (the acquisition of the images of a frame of a PET series is given by Acquisition
  // Date and Time. CT and MR images keep the date and time of the attributes, unless they
  // have a date or time of their own: see writeVolume())
  if(modality.isEmpty() || modality == "PT")
    d.remove(DicomTag::AcquisitionDateTime);

  // a new series of PET, CT or MR images
  m_seriesUID = createUID();
  d.insert(CDicomDataSet::Element(DicomTag::SOPClassUID, "UI", pet ? PETImageStorage : (m_modality == CT ? CTImageStorage
                                                                                                         : MRImageStorage)));
  d.insert(CDicomDataSet::Element(DicomTag::Modality, "CS", pet ? "PT" : (m_modality == CT ? "CT" : "MR")));
  d.insert(CDicomDataSet::Element(DicomTag::SeriesInstanceUID, "UI", m_seriesUID));
  if(isUID(d.text(Tag::StudyInstanceUID)) == false)
    d.insert(CDicomDataSet::Element(Tag::StudyInstanceUID, "UI", createUID()));
  if(isUID(d.text(Tag::FrameOfReferenceUID)) == false)
    d.insert(CDicomDataSet::Element(Tag::FrameOfReferenceUID, "UI", createUID()));
  if(pet && d.text(Tag::ImageType).isEmpty())
    d.insert(CDicomDataSet::Element(Tag::ImageType, "CS", "DERIVED\\PRIMARY"));

  // Series Date and Time, the reference of the frame times, in the time zone of the
  // data set: of the source, the start of the acquisition, or now
  int zone = 0;
  bool zoneKnown = parseZone(d.text(DicomTag::TimezoneOffsetFromUTC), zone);
  // (a time zone the attributes give is the one of all times of the series)
  const bool zoneGiven = zoneKnown;
  if(zoneGiven) {
    foreach(const CDicomDataSet::Element& e, d.elements()) {
      if(e.vr == "DT")
        d.insert(CDicomDataSet::Element(e.tag, "DT", dateTimeInZone(e.value, zone)));
    }
  }
  qint64 reference = 0;
  bool attributeZone = false;
  int attributeOffset = 0;
  m_bReferenceKnown = true;
  if(parseDateTime(d.text(DicomTag::SeriesDate), d.text(DicomTag::SeriesTime), reference) == false) {
    if(parseAttribute(attributes.value("AcquisitionDateTime").toString(), reference, attributeZone, attributeOffset)) {
      if(attributeZone && zoneKnown) {
        reference += (zone - attributeOffset) * 60 * Second;
      } else if(attributeZone) {
        zone = attributeOffset;
        zoneKnown = true;
        d.insert(CDicomDataSet::Element(DicomTag::TimezoneOffsetFromUTC, "SH", zoneValue(zone)));
      }
    } else if(pet) {
      // (whole seconds of UTC, so that the result does not depend on the time zone of this machine)
      m_bReferenceKnown = false;
      reference = (QDateTime::currentMSecsSinceEpoch() / 1000) * Second;
      if(zoneKnown) {
        reference += zone * 60 * Second;
      } else {
        zoneKnown = true;
        d.insert(CDicomDataSet::Element(DicomTag::TimezoneOffsetFromUTC, "SH", zoneValue(0)));
      }
    } else {
      // (CT and MR images need no date and time of their series: none is made up)
      m_bReferenceKnown = false;
    }
    if(pet || m_bReferenceKnown) {
      d.insert(CDicomDataSet::Element(DicomTag::SeriesDate, "DA", dateValue(reference)));
      d.insert(CDicomDataSet::Element(DicomTag::SeriesTime, "TM", timeValue(reference)));
    }
  }
  m_reference = reference;

  // the study: at the time of the series, if the source gives no date
  if(d.text(DicomTag::StudyDate).isEmpty() && m_bReferenceKnown) {
    d.insert(CDicomDataSet::Element(DicomTag::StudyDate, "DA", dateValue(reference)));
    if(d.text(DicomTag::StudyTime).isEmpty())
      d.insert(CDicomDataSet::Element(DicomTag::StudyTime, "TM", timeValue(reference)));
  }

  // the radiopharmaceutical: the start of its administration also as time of the day,
  // which many programs read instead of the date and time
  m_halfLife = 0.0;
  if(pet)
    require(d, DicomTag::RadiopharmaceuticalInformationSequence, "SQ");
  const CDicomDataSet::Element* given = d.find(DicomTag::RadiopharmaceuticalInformationSequence);
  CDicomDataSet::Element radiopharmaceutical = (pet && given != NULL) ? *given : CDicomDataSet::Element();
  if(radiopharmaceutical.vr == "SQ" && radiopharmaceutical.items.isEmpty() == false) {
    CDicomDataSet& item = radiopharmaceutical.items[0];
    m_halfLife = item.number(DicomTag::RadionuclideHalfLife, 0.0);
    if((m_halfLife > 0.0) == false)
      m_halfLife = 0.0;

    qint64 start = 0;
    if(item.contains(DicomTag::RadiopharmaceuticalStartTime) == false &&
       parseAttribute(attributes.value("RadiopharmaceuticalStartDateTime").toString(), start, attributeZone, attributeOffset) &&
       (attributeZone == false || zoneKnown)) {
      if(attributeZone)
        start += (zone - attributeOffset) * 60 * Second;
      item.insert(CDicomDataSet::Element(DicomTag::RadiopharmaceuticalStartTime, "TM", timeValue(start)));
    }
    if(zoneGiven) {
      foreach(const CDicomDataSet::Element& e, item.elements()) {
        if(e.vr == "DT")
          item.insert(CDicomDataSet::Element(e.tag, "DT", dateTimeInZone(e.value, zone)));
      }
    }
    // (the code of the radionuclide is an element every item has, with or without value)
    require(item, Tag::RadionuclideCodeSequence, "SQ");
    // A radionuclide that is only given by its name (the code meaning made of the name of
    // the isotope of an ECAT7 or Interfile file) gets its code of the PET radionuclides
    // of DICOM, if it has one
    CDicomDataSet::Element nuclide = *item.find(Tag::RadionuclideCodeSequence);
    if(nuclide.vr == "SQ" && nuclide.items.size() == 1 && nuclide.items[0].text(DicomTag::CodeValue).isEmpty() &&
       nuclide.items[0].text(DicomTag::CodingSchemeDesignator).isEmpty()) {
      const QJsonObject code = MedIOHeaderMapping::petRadionuclideCode(nuclide.items[0].text(DicomTag::CodeMeaning)).toObject();
      if(code.isEmpty() == false) {
        nuclide.items[0].insert(CDicomDataSet::Element(DicomTag::CodeValue, "SH", code.value("CodeValue").toString().toLatin1()));
        nuclide.items[0].insert(CDicomDataSet::Element(DicomTag::CodingSchemeDesignator, "SH",
                                                       code.value("CodingSchemeDesignator").toString().toLatin1()));
        item.insert(nuclide);
      }
    }
    d.insert(radiopharmaceutical);
  }

  // what only a PET series has
  m_bDecayCorrected = false;
  m_bDecayNone = false;
  m_decayScale = 1.0;
  if(pet) {
    // the kind of the series: several frames are the time slices of a dynamic series, or,
    // if the source is a gated series, the time slots of its R-R intervals
    QStringList type = d.texts(Tag::SeriesType);
    while(type.size() < 2)
      type << QString();
    if(numFrames > 1 && type[0] != "GATED")
      type[0] = "DYNAMIC";
    else if(type[0] != "STATIC" && type[0] != "DYNAMIC" && type[0] != "GATED" && type[0] != "WHOLE BODY")
      type[0] = "STATIC";
    if(type[1] != "IMAGE" && type[1] != "REPROJECTION")
      type[1] = "IMAGE";
    d.insert(CDicomDataSet::Element(Tag::SeriesType, "CS", (type[0] + "\\" + type[1]).toLatin1()));
    if(type[0] == "DYNAMIC")
      d.setUnsigned(Tag::NumberOfTimeSlices, static_cast<quint16>(numFrames));
    if(type[0] == "GATED") {
      // the numbers of the source, if its frames are all of them; otherwise the frames are
      // the time slots of one R-R interval
      double intervals = d.number(Tag::NumberOfRRIntervals, 0.0);
      double timeSlots = d.number(Tag::NumberOfTimeSlots, 0.0);
      if(intervals < 1.0 || timeSlots < 1.0 || intervals != std::floor(intervals) || timeSlots != std::floor(timeSlots) ||
         intervals * timeSlots != numFrames) {
        intervals = 1.0;
        timeSlots = numFrames;
      }
      d.setUnsigned(Tag::NumberOfRRIntervals, static_cast<quint16>(intervals));
      d.setUnsigned(Tag::NumberOfTimeSlots, static_cast<quint16>(timeSlots));
      require(d, Tag::BeatRejectionFlag, "CS");
    } else {
      // elements of gated series only (PS3.3 C.8.9.1), which some scanners write for others
      d.remove(Tag::NumberOfRRIntervals);
      d.remove(Tag::NumberOfTimeSlots);
    }
    if(type[1] == "REPROJECTION")
      require(d, Tag::ReprojectionMethod, "CS");

    if(d.text(Tag::Units).isEmpty())
      d.insert(CDicomDataSet::Element(Tag::Units, "CS", "NONE"));
    if(d.text(Tag::CountsSource).isEmpty())
      d.insert(CDicomDataSet::Element(Tag::CountsSource, "CS", "EMISSION"));
    const QString correction = d.text(Tag::DecayCorrection);
    if(correction != "NONE" && correction != "START" && correction != "ADMIN") {
      // decay corrected values without a term of their correction: to the start of the
      // series, or to the start of the administration if that is the time they are
      // corrected to. DICOM has no term for another time: values of an activity or of
      // counts that are corrected to one are written corrected to the start of the series,
      // which is a factor of all of them (see decayScale()).
      QByteArray term = d.texts(Tag::CorrectedImage).contains("DECY") ? "START" : "NONE";
      qint64 corrected = 0, administration = 0;
      bool correctedZone = false, administrationZone = false;
      int correctedOffset = 0, administrationOffset = 0;
      if(term == "START" &&
         parseAttribute(attributes.value("DecayCorrectionDateTime").toString(), corrected, correctedZone, correctedOffset)) {
        const QString time = attributes.value("DecayCorrectionDateTime").toString();
        if(parseAttribute(attributes.value("RadiopharmaceuticalStartDateTime").toString(), administration, administrationZone,
                          administrationOffset) &&
           correctedZone == administrationZone &&
           qAbs((corrected - correctedOffset * 60 * Second) - (administration - administrationOffset * 60 * Second)) < Second) {
          term = "ADMIN";
        } else if(m_bReferenceKnown && (correctedZone == false || zoneKnown) &&
                  qAbs(corrected + (correctedZone ? (zone - correctedOffset) * 60 * Second : 0) - reference) >= Second) {
          // the decay from the time the values are corrected to until the start of the series
          const qint64 inZone = corrected + (correctedZone ? (zone - correctedOffset) * 60 * Second : 0);
          const double seconds = static_cast<double>(reference - inZone) / static_cast<double>(Second);
          const double factor = (m_halfLife > 0.0) ? std::exp(-std::log(2.0) * seconds / m_halfLife) : 0.0;
          const QString units = d.text(Tag::Units);
          const bool decaying = (units == "BQML" || units == "CNTS" || units == "CPS" || units == "PROPCNTS" ||
                                 units == "PROPCPS");
          if(decaying && std::isfinite(factor) && factor > 0.0) {
            m_decayScale = factor;
            d.insert(CDicomDataSet::Element(DicomTag::DecayCorrectionDateTime, "DT",
                                            dateValue(reference) + timeValue(reference) +
                                            (zoneKnown ? zoneValue(zone) : QByteArray())));
            W("the values are decay corrected to %s, which is neither the start of the series nor of the administration: "
              "they are written decay corrected to the start of the series, multiplied by %.9g", qPrintable(time), factor);
          } else {
            W("the values are decay corrected to %s, which is neither the start of the series nor of the administration: "
              "Decay Correction START is written with the values as they are (%s)", qPrintable(time),
              decaying ? "the half life of the radionuclide is not known" : qPrintable(QString("units %1").arg(units)));
          }
        }
      }
      d.insert(CDicomDataSet::Element(Tag::DecayCorrection, "CS", term));
    }
    m_bDecayCorrected = (d.text(Tag::DecayCorrection) == "START");
    m_bDecayNone = (d.text(Tag::DecayCorrection) == "NONE");
  }

  // NIfTI and ECAT7 files store the positions and sizes of their voxels as 32 bit
  // floating point values: an image read from one (its attributes have the section of
  // the native fields of the format) has them with that precision
  m_bFloatGeometry = attributes.value("NIfTI").isObject() || attributes.value("ECAT7").isObject();

  // the elements an image has, with or without value: those of the patient, the study,
  // the series and the frame of reference ...
  require(d, DicomTag::StudyDate, "DA");
  require(d, DicomTag::StudyTime, "TM");
  require(d, Tag::AccessionNumber, "SH");
  require(d, Tag::Manufacturer, "LO");
  require(d, Tag::ReferringPhysicianName, "PN");
  require(d, Tag::PatientName, "PN");
  require(d, Tag::PatientID, "LO");
  require(d, Tag::PatientBirthDate, "DA");
  require(d, Tag::PatientSex, "CS");
  require(d, Tag::StudyID, "SH");
  require(d, DicomTag::SeriesNumber, "IS");
  require(d, Tag::PositionReferenceIndicator, "LO");
  if(pet) {
    // ... of a PET series (the images of PET scanners without septa, which is what is
    // known of an image without this element)
    if(d.text(Tag::CollimatorType).isEmpty())
      d.insert(CDicomDataSet::Element(Tag::CollimatorType, "CS", "NONE"));
    require(d, Tag::CorrectedImage, "CS");
    require(d, Tag::PatientOrientationCodeSequence, "SQ");
    require(d, Tag::PatientGantryRelationshipCodeSequence, "SQ");
  } else {
    // ... of CT and MR images: the position of the patient, and the elements of their
    // acquisition that an image has also without a value (PS3.3 C.8.2.1, C.8.3.1). Those
    // that need a value are given with every image, see completeImage().
    require(d, Tag::PatientPosition, "CS");
    if(m_modality == CT) {
      require(d, Tag::KVP, "DS");
      require(d, DicomTag::AcquisitionNumber, "IS");
    } else {
      require(d, Tag::ScanOptions, "CS");
      require(d, Tag::MRAcquisitionType, "CS");
      require(d, Tag::RepetitionTime, "DS");
      require(d, Tag::EchoTime, "DS");
      require(d, Tag::EchoTrainLength, "IS");
    }
  }

  // the stored values: 16 bit integers. PET images have signed values with the scale
  // factor of the image and no intercept; CT and MR images get the representation and
  // scaling of their volume with every image.
  d.setUnsigned(DicomTag::SamplesPerPixel, 1);
  d.insert(CDicomDataSet::Element(DicomTag::PhotometricInterpretation, "CS", "MONOCHROME2"));
  d.setUnsigned(DicomTag::BitsAllocated, 16);
  d.setUnsigned(DicomTag::BitsStored, 16);
  d.setUnsigned(DicomTag::HighBit, 15);
  d.setUnsigned(DicomTag::PixelRepresentation, 1);
  if(pet)
    d.insert(CDicomDataSet::Element(DicomTag::RescaleIntercept, "DS", "0"));

  m_series = d;
  m_frames = numFrames;
  m_bSeries = true;

  RETURN(true);
  return true;
}

bool CDicomSeriesWriter::writeVolume(int frame, const CMedIOVolume& volume, const QJsonObject& attributes, QString& error)
{
  ENTER();
  error.clear();

  const int nx = volume.dimension(0), ny = volume.dimension(1), nz = volume.dimension(2);
  const double start = volume.frameStart(), duration = volume.frameDuration();

  if(isActive() == false || m_bSeries == false)
    error = QString("the main header of the series was not written");
  else if(frame < 1 || frame > m_frames)
    error = QString("the series has the frames 1 to %1: there is no frame %2").arg(m_frames).arg(frame);
  else if(volume.isEmpty())
    error = QString("the volume has no data");
  else if(nx > 65535 || ny > 65535 || static_cast<qint64>(m_frames) * nz > MaxImages)
    error = QString("a series has at most %1 images of 65535 x 65535 pixels (%2 frames of %3 x %4 x %5 voxels)")
            .arg(MaxImages).arg(m_frames).arg(nx).arg(ny).arg(nz);
  else if(m_bMultiFrame && m_bCompressed == false &&
          static_cast<qint64>(m_frames) * nz * nx * ny * 2 > CDicomInstance::MaxPixelLength)
    error = QString("the pixels of %1 frames of %2 x %3 x %4 voxels are more than the 4 GiB a DICOM file can hold without "
                    "compression: write the image with compression, or a series of single images into a directory")
            .arg(m_frames).arg(nx).arg(ny).arg(nz);
  else if(m_dimensions[0] != 0 && (nx != m_dimensions[0] || ny != m_dimensions[1] || nz != m_dimensions[2]))
    error = QString("all volumes of a series have the same matrix size (%1 x %2 x %3 instead of %4 x %5 x %6)")
            .arg(nx).arg(ny).arg(nz).arg(m_dimensions[0]).arg(m_dimensions[1]).arg(m_dimensions[2]);
  else if(std::isfinite(start) == false || std::isfinite(duration) == false || duration < 0.0)
    error = QString("invalid frame timing of the volume");
  else
    hasImageAxes(volume, &error);

  if(error.isEmpty() == false) {
    RETURN(false);
    return false;
  }

  // the elements of the images of the frame: those of the series, of the source and the
  // attributes of the frame
  CDicomDataSet d = m_series;
  CDicomDataSet own;
  own.setUtf8(true);
  QStringList invalid;
  if(own.fromJson(attributes.value(QLatin1String(DicomSection)).toObject(), &invalid) == false)
    W("elements of the section DICOM that cannot be written are left out: %s", qPrintable(invalid.join(", ")));
  removeImageElements(own);
  for(unsigned i=0; i < sizeof(seriesElements) / sizeof(seriesElements[0]); i++)
    own.remove(seriesElements[i]);
  foreach(const CDicomDataSet::Element& e, own.elements())
    d.insert(e);
  d.setAttributes(attributes, CMedIOHeaderDictionary::FrameHeader);
  const bool nonAscii = d.hasNonAscii() || own.hasNonAscii();

  // the images of a gated series tell their time slot with these elements, which only
  // the source can give
  const bool pet = (m_modality == PET);
  if(pet && m_series.texts(Tag::SeriesType).value(0) == "GATED" &&
     (d.hasNumbers(DicomTag::TriggerTime) == false || d.hasNumbers(Tag::FrameTime) == false))
    W("frame %d of the gated series has no Trigger Time or no Frame Time: its images are written without", frame);

  // the times of a frame of a multi-frame image, which the images of a PET series give
  // with other elements: the start of its acquisition is their Acquisition Date and Time
  setAcquisitionOfFrame(d);

  // the frame times: the duration, and the time the activity has its mean of the frame
  // at. The Frame Reference Time of the attributes is kept if it is that time or the
  // middle of the frame, which is what images give as well: the start of a frame is
  // read from one of the two (see CDicomSeries), so another time would move the frame.
  // (CT and MR images have no elements for the times of a frame: their volumes are told
  // apart by the elements of their source, e.g. their acquisition or echo times, and by
  // the numbers of their images)
  if(pet)
    d.insert(CDicomDataSet::Element(DicomTag::ActualFrameDuration, "IS", QByteArray::number(qRound64(duration * 1000.0))));
  const double reference = (start + CDicomSeries::meanTime(duration, m_halfLife)) * 1000.0;
  const double middle = (start + duration / 2.0) * 1000.0;
  const double given = d.hasNumbers(DicomTag::FrameReferenceTime) ? d.number(DicomTag::FrameReferenceTime) : -1.0;
  if(pet && (d.hasNumbers(DicomTag::FrameReferenceTime) == false ||
             (std::fabs(given - reference) > 0.5 && std::fabs(given - middle) > 0.5)))
    d.setDecimals(DicomTag::FrameReferenceTime, QList<double>() << reference);

  // the factor of a decay correction to the start of the series; images without decay
  // correction have none
  if(m_bDecayNone) {
    d.remove(Tag::DecayFactor);
  } else if(m_decayScale != 1.0 && d.hasNumbers(Tag::DecayFactor)) {
    // (the factor of the source is the one of a correction to another time)
    d.setDecimals(Tag::DecayFactor, QList<double>() << d.number(Tag::DecayFactor) * m_decayScale);
  } else if(m_bDecayCorrected && d.hasNumbers(Tag::DecayFactor) == false && m_halfLife > 0.0) {
    const double lambda = std::log(2.0) / m_halfLife;
    const double x = lambda * duration;
    const double factor = std::exp(lambda * start) * (x > 1e-9 ? x / (1.0 - std::exp(-x)) : 1.0);
    if(std::isfinite(factor) && factor > 0.0)
      d.setDecimals(Tag::DecayFactor, QList<double>() << factor);
  }

  // the start of the acquisition of the frame: the one of the source, or the start of
  // the frame after the date and time of the series (which is the time the series was
  // written at, if the source has no date: the images of a PET series need these values)
  if(pet && (d.text(DicomTag::AcquisitionDate).isEmpty() || d.text(DicomTag::AcquisitionTime).isEmpty())) {
    const qint64 acquisition = m_reference + qRound64(start * 1e6);
    d.insert(CDicomDataSet::Element(DicomTag::AcquisitionDate, "DA", dateValue(acquisition)));
    d.insert(CDicomDataSet::Element(DicomTag::AcquisitionTime, "TM", timeValue(acquisition)));
  }

  // the matrix and the position of the slices: the directions of the rows (along the
  // columns of the matrix) and of the columns, the distances of the rows and of the columns
  double m[3][4];
  volume.affine(m);
  double length[2] = { 0.0, 0.0 };
  for(int axis=0; axis < 2; axis++) {
    for(int i=0; i < 3; i++)
      length[axis] += m[i][axis] * m[i][axis];
    length[axis] = std::sqrt(length[axis]);
  }
  QList<double> orientation;
  for(int axis=0; axis < 2; axis++) {
    for(int i=0; i < 3; i++)
      orientation << m[i][axis] / length[axis];
  }
  const double normal[3] = { orientation[1] * orientation[5] - orientation[2] * orientation[4],
                             orientation[2] * orientation[3] - orientation[0] * orientation[5],
                             orientation[0] * orientation[4] - orientation[1] * orientation[3] };

  d.setUnsigned(DicomTag::Rows, static_cast<quint16>(ny));
  d.setUnsigned(DicomTag::Columns, static_cast<quint16>(nx));
  // (values of 32 bit floating point numbers are written with their precision, see
  // floatPrecision(): not with the digits of the double they are held in)
  double spacing[2] = { length[1], length[0] };
  double positionScale[3] = { 0.0, 0.0, 0.0 };
  double locationScale = 0.0;
  if(m_bFloatGeometry) {
    for(int i=0; i < 2; i++)
      spacing[i] = floatPrecision(spacing[i]);
    for(int i=0; i < 6; i++)
      orientation[i] = floatPrecision(orientation[i], 0.1);   // (7 decimals)
    const double first = m[0][3] * normal[0] + m[1][3] * normal[1] + m[2][3] * normal[2];
    const double step = m[0][2] * normal[0] + m[1][2] * normal[1] + m[2][2] * normal[2];
    locationScale = qMax(std::fabs(first), std::fabs(first + (nz - 1) * step));
    for(int i=0; i < 3; i++)
      positionScale[i] = qMax(std::fabs(m[i][3]), std::fabs(m[i][3] + (nz - 1) * m[i][2]));
  }
  d.setDecimals(DicomTag::PixelSpacing, QList<double>() << spacing[0] << spacing[1]);
  d.setDecimals(DicomTag::ImageOrientationPatient, orientation);
  if(pet)
    d.setUnsigned(DicomTag::NumberOfSlices, static_cast<quint16>(nz));
  const double distance = std::fabs(m[0][2] * normal[0] + m[1][2] * normal[1] + m[2][2] * normal[2]);
  m_spacing = (nz > 1) ? (m_bFloatGeometry ? floatPrecision(distance) : distance) : 0.0;
  if(d.hasNumbers(DicomTag::SliceThickness) == false) {
    if(nz > 1 || distance > 0.0)
      d.setDecimals(DicomTag::SliceThickness, QList<double>() << (m_bFloatGeometry ? floatPrecision(distance) : distance));
    else
      require(d, DicomTag::SliceThickness, "DS");
  }
  // The slices of a source whose slices have elements of their own (times and factors of
  // an acquisition with continuous bed motion): every image gets those of the slice at
  // its position. They are left out if the slices of the volume are not those of the
  // source any more.
  const QJsonArray slices = attributes.value(QLatin1String(SlicesKey)).toArray();
  const QVector<int> sliceOf = slicesOfVolume(slices, m, nz);
  if(slices.isEmpty() == false && sliceOf.isEmpty())
    W("the slices of the attributes of frame %d are not the slices of its volume: their elements are not written", frame);

  // an image per slice. The images of a CT or MR series have the stored values of the
  // volume with its intercept, signed or unsigned, if these are 16 bit integers. MR images
  // have no elements for a scaling in their definition: they are written with Rescale
  // Slope and Intercept, as many scanners do it, only if their values have one.
  const bool keep = pet && keepsStoredValues(volume);
  const Representation representation = pet ? Rescaled : representationOf(volume);
  // (the frames of a multi-frame image have one Pixel Representation)
  const int sign = (representation == UnsignedValues) ? 0 : 1;
  if(m_bMultiFrame && m_representation != -1 && m_representation != sign) {
    error = QString("the frames of a multi-frame image have either signed or unsigned values: frame %1 has %2 values, "
                    "the frames before it have %3 ones (write a series of single images, into a directory)")
            .arg(frame).arg(sign == 0 ? "unsigned" : "signed", sign == 0 ? "signed" : "unsigned");
    RETURN(false);
    return false;
  }
  m_representation = sign;
  bool scaled = (m_modality != MR) || representation == Rescaled || volume.intercept() != 0.0;
  for(int k=0; k < nz && scaled == false; k++)
    scaled = (volume.scaleFactor(k) != 1.0);
  // The bits of unsigned values: as many as the values of the volume need, and at least
  // the 12 bits the values of CT and MR scanners usually have, so that a series keeps
  // them (the reader gives the values, not the number of their bits). Signed values
  // have their sign in the highest of the 16 bits.
  int bitsStored = 16;
  if(representation == UnsignedValues) {
    double largest = 0.0;
    const qint64 voxels = volume.voxelCount();
    for(qint64 i=0; i < voxels; i++)
      largest = qMax(largest, volume.storedValue(i));
    bitsStored = 12;
    while(bitsStored < 16 && largest >= static_cast<double>(1 << bitsStored))
      bitsStored++;
  }
  const QDir directory(m_temporary);
  bool result = MedIOLimits::fitsByteArray(static_cast<qint64>(nx) * ny * 2);
  if(result == false)
    error = QString("the slices of the volume are too large");
  for(int k=0; k < nz && result; k++) {
    const int index = (frame - 1) * nz + k + 1;
    QByteArray pixels;
    double slope = 1.0;
    if(representation == Rescaled) {
      storedSlice(volume, k, keep, pixels, slope);
    } else {
      keptSlice(volume, k, representation == UnsignedValues, pixels);
      slope = volume.scaleFactor(k);
    }

    QList<double> position;
    double location = 0.0;
    for(int i=0; i < 3; i++) {
      position << m[i][3] + k * m[i][2];
      location += position[i] * normal[i];
    }

    // the elements of the image: those of the frame and of its slice
    CDicomDataSet image = d;
    bool sliceNonAscii = false;
    if(sliceOf.isEmpty() == false) {
      const QJsonObject slice = slices.at(sliceOf[k]).toObject();
      CDicomDataSet elements;
      elements.setUtf8(true);
      QStringList ignored;
      elements.fromJson(slice.value(QLatin1String(DicomSection)).toObject(), &ignored);
      removeImageElements(elements);
      for(unsigned i=0; i < sizeof(seriesElements) / sizeof(seriesElements[0]); i++)
        elements.remove(seriesElements[i]);
      setAcquisitionOfFrame(elements);
      sliceNonAscii = elements.hasNonAscii();
      foreach(const CDicomDataSet::Element& e, elements.elements())
        image.insert(e);
      image.setAttributes(slice, CMedIOHeaderDictionary::FrameHeader);
      if(m_bDecayNone)
        image.remove(Tag::DecayFactor);
      else if(m_decayScale != 1.0 && (elements.hasNumbers(Tag::DecayFactor) || slice.value("DecayFactor").isDouble()))
        image.setDecimals(Tag::DecayFactor, QList<double>() << image.number(Tag::DecayFactor) * m_decayScale);
      // a slice with times of its own and without the start of its acquisition (the
      // slices of a format other than DICOM): the Frame Reference Time is its middle
      if(pet && elements.contains(DicomTag::AcquisitionTime) == false && slice.value("FrameReferenceTime").isDouble() &&
         slice.value("ActualFrameDuration").isDouble()) {
        const qint64 acquisition = m_reference + qRound64((slice.value("FrameReferenceTime").toDouble() -
                                                           slice.value("ActualFrameDuration").toDouble() / 2.0) * 1000.0);
        image.insert(CDicomDataSet::Element(DicomTag::AcquisitionDate, "DA", dateValue(acquisition)));
        image.insert(CDicomDataSet::Element(DicomTag::AcquisitionTime, "TM", timeValue(acquisition)));
      }
    }
    if(nonAscii || sliceNonAscii)
      image.insert(CDicomDataSet::Element(DicomTag::SpecificCharacterSet, "CS", "ISO_IR 192"));
    // Content Date and Time, which images that belong together in time have: those of
    // the source, otherwise the start of the acquisition of the image, as scanners give it
    // (the start of the acquisition of the series is not the one of an image that has
    // its own)
    if(pet == false && (image.text(DicomTag::AcquisitionDate).isEmpty() == false ||
                        image.text(DicomTag::AcquisitionTime).isEmpty() == false))
      image.remove(DicomTag::AcquisitionDateTime);
    // (CT and MR images need none if they have no time)
    if(image.text(Tag::ContentDate).isEmpty() && (pet || image.text(DicomTag::AcquisitionDate).isEmpty() == false))
      image.insert(CDicomDataSet::Element(Tag::ContentDate, "DA", image.text(DicomTag::AcquisitionDate).toLatin1()));
    if(image.text(Tag::ContentTime).isEmpty() && (pet || image.text(DicomTag::AcquisitionTime).isEmpty() == false))
      image.insert(CDicomDataSet::Element(Tag::ContentTime, "TM", image.text(DicomTag::AcquisitionTime).toLatin1()));

    image.insert(CDicomDataSet::Element(DicomTag::SOPInstanceUID, "UI", createUID()));
    image.insert(CDicomDataSet::Element(DicomTag::InstanceNumber, "IS", QByteArray::number(index)));
    if(pet)
      image.setUnsigned(DicomTag::ImageIndex, static_cast<quint16>(index));
    if(m_bFloatGeometry) {
      for(int i=0; i < 3; i++)
        position[i] = floatPrecision(position[i], positionScale[i]);
      location = floatPrecision(location, locationScale);
    }
    image.setDecimals(DicomTag::ImagePositionPatient, position);
    image.setDecimals(Tag::SliceLocation, QList<double>() << location);
    if(pet) {
      // (values that are decay corrected to another time than the start of the series
      // are written corrected to that start: with the factor of the decay in between)
      image.setDecimals(DicomTag::RescaleSlope, QList<double>() << slope * m_decayScale);
      if(m_decayScale != 1.0)
        scaleValues(image, m_decayScale);
    } else {
      image.setUnsigned(DicomTag::PixelRepresentation, representation == UnsignedValues ? 0 : 1);
      image.setUnsigned(DicomTag::BitsStored, static_cast<quint16>(bitsStored));
      image.setUnsigned(DicomTag::HighBit, static_cast<quint16>(bitsStored - 1));
      if(scaled) {
        image.setDecimals(DicomTag::RescaleIntercept, QList<double>() << (representation == Rescaled ? 0.0 : volume.intercept()));
        image.setDecimals(DicomTag::RescaleSlope, QList<double>() << slope);
      } else {
        // (the type of a scaling the images do not have)
        image.remove(Tag::RescaleType);
      }
      // (a frame of an Enhanced CT or MR image: its functional groups and elements as
      // those of a single image)
      DicomClassic::fromEnhanced(image, m_modality == CT ? DicomClassic::CT : DicomClassic::MR);
      completeImage(image);
    }

    if(m_bMultiFrame) {
      // the image is a frame of the file, which is written when the series is complete:
      // its elements and its pixels (little endian) are kept until then
      const qint16* stored = reinterpret_cast<const qint16*>(pixels.constData());
      const int values = pixels.size() / 2;
      const bool unsignedValues = (representation == UnsignedValues);
      double smallest = 0.0, largest = 0.0;
      QByteArray bytes(pixels.size(), '\0');
      for(int i=0; i < values; i++) {
        const double value = unsignedValues ? static_cast<double>(static_cast<quint16>(stored[i]))
                                            : static_cast<double>(stored[i]);
        smallest = (i == 0) ? value : qMin(smallest, value);
        largest = (i == 0) ? value : qMax(largest, value);
        qToLittleEndian<qint16>(stored[i], reinterpret_cast<uchar*>(bytes.data()) + 2 * i);
      }
      if(m_images.size() != m_frames * nz) {
        m_images.resize(m_frames * nz);
        m_smallest.resize(m_frames * nz);
        m_largest.resize(m_frames * nz);
      }
      m_images[index - 1] = image;
      m_smallest[index - 1] = smallest;
      m_largest[index - 1] = largest;
      if(m_pixels.isOpen() == false) {
        m_pixels.setFileName(directory.filePath("pixels"));
        m_pixels.open(QIODevice::ReadWrite);
      }
      if(m_pixels.isOpen() == false || m_pixels.seek(static_cast<qint64>(index - 1) * bytes.size()) == false ||
         m_pixels.write(bytes) != bytes.size()) {
        error = QString("%1: %2").arg(m_pixels.fileName(), m_pixels.errorString());
        result = false;
      }
      continue;
    }

    const QString name = directory.filePath(imageName(index));
    QString reason;
    bool written = false;
    if(m_bCompressed) {
      // the frame of the image as RLE Lossless: of its values in little endian byte order
      const qint16* stored = reinterpret_cast<const qint16*>(pixels.constData());
      QByteArray bytes(pixels.size(), '\0'), fragment;
      for(int i=0; i < pixels.size() / 2; i++)
        qToLittleEndian<qint16>(stored[i], reinterpret_cast<uchar*>(bytes.data()) + 2 * i);
      QBuffer buffer(&fragment);
      if(DicomCodec::encodeRLE(bytes, ny, nx, 2, fragment) == false || buffer.open(QIODevice::ReadOnly) == false)
        reason = QString("the pixel data cannot be compressed");
      else
        written = CDicomInstance::writeEncapsulated(name, image, CDicomTransferSyntax::RLELossless, buffer,
                                                    QVector<qint64>() << fragment.size(), reason);
    } else {
      written = CDicomInstance::write(name, image, pixels, reason);
    }
    if(written == false) {
      error = QString("%1: %2").arg(name, reason);
      result = false;
    }
  }

  if(result) {
    m_dimensions[0] = nx;
    m_dimensions[1] = ny;
    m_dimensions[2] = nz;
    m_written.insert(frame);
  }

  RETURN(result);
  return result;
}

// The elements of a CT or MR image that need a value (PS3.3 C.8.2.1, C.8.3.1) and that only
// the source can give: an image without them gets the value that says the least. Image
// Type has three values (the third tells the kind of the image: AXIAL for the slices of a
// CT volume, OTHER for an MR image); an MR image tells its sequence (RM, a sequence of
// none of the kinds DICOM names, and no variant).
void CDicomSeriesWriter::completeImage(CDicomDataSet& image)
{
  QStringList defaults;

  QStringList type = image.texts(Tag::ImageType);
  if(type.size() < 3 || type.at(0).isEmpty() || type.at(1).isEmpty() || type.at(2).isEmpty()) {
    const QString values[] = { QString("DERIVED"), QString("SECONDARY"), QString(m_modality == CT ? "AXIAL" : "OTHER") };
    for(int i=0; i < 3; i++) {
      if(type.size() <= i)
        type << values[i];
      else if(type.at(i).isEmpty())
        type[i] = values[i];
    }
    image.insert(CDicomDataSet::Element(Tag::ImageType, "CS", type.join("\\").toLatin1()));
    defaults << QString("Image Type %1").arg(type.join("\\"));
  }
  if(m_modality == MR && image.text(Tag::ScanningSequence).isEmpty()) {
    image.insert(CDicomDataSet::Element(Tag::ScanningSequence, "CS", "RM"));
    defaults << "Scanning Sequence RM";
  }
  if(m_modality == MR && image.text(Tag::SequenceVariant).isEmpty()) {
    image.insert(CDicomDataSet::Element(Tag::SequenceVariant, "CS", "NONE"));
    defaults << "Sequence Variant NONE";
  }

  if(defaults.isEmpty() == false && m_bDefaultsWarned == false) {
    W("the images have no value of elements a %s image needs, they are written with %s",
      m_modality == CT ? "CT" : "MR", qPrintable(defaults.join(", ")));
    m_bDefaultsWarned = true;
  }
}

namespace {

// DICOM tags of a multi-frame image with functional groups
namespace MultiFrameTag {
  const quint32 FrameType = 0x00089007;                               // CS
  const quint32 PixelPresentation = 0x00089205;                       // CS
  const quint32 VolumetricProperties = 0x00089206;                    // CS
  const quint32 VolumeBasedCalculationTechnique = 0x00089207;         // CS
  const quint32 ContentQualification = 0x00189004;                    // CS
  const quint32 MRImageFrameTypeSequence = 0x00189226;                // SQ
  const quint32 CTImageFrameTypeSequence = 0x00189329;                // SQ
  const quint32 PETFrameTypeSequence = 0x00189751;                    // SQ
  const quint32 ContributingEquipmentSequence = 0x0018A001;           // SQ
  const quint32 ContributionDescription = 0x0018A003;                 // ST
  const quint32 SoftwareVersions = 0x00181020;                        // LO
  const quint32 StackID = 0x00209056;                                 // SH
  const quint32 FrameContentSequence = 0x00209111;                    // SQ
  const quint32 PlanePositionSequence = 0x00209113;                   // SQ
  const quint32 PlaneOrientationSequence = 0x00209116;                // SQ
  const quint32 DimensionOrganizationUID = 0x00209164;                // UI
  const quint32 FunctionalGroupPointer = 0x00209167;                  // AT
  const quint32 UnassignedSharedConvertedAttributesSequence = 0x00209170;     // SQ
  const quint32 UnassignedPerFrameConvertedAttributesSequence = 0x00209171;   // SQ
  const quint32 DimensionOrganizationSequence = 0x00209221;           // SQ
  const quint32 DimensionOrganizationType = 0x00209311;               // CS
  const quint32 WindowCenter = 0x00281050;                            // DS
  const quint32 WindowWidth = 0x00281051;                             // DS
  const quint32 RescaleType = 0x00281054;                             // LO
  const quint32 VOILUTFunction = 0x00281056;                          // CS
  const quint32 BurnedInAnnotation = 0x00280301;                      // CS
  const quint32 LossyImageCompression = 0x00282110;                   // CS
  const quint32 PixelMeasuresSequence = 0x00289110;                   // SQ
  const quint32 FrameVOILUTSequence = 0x00289132;                     // SQ
  const quint32 PixelValueTransformationSequence = 0x00289145;        // SQ
  const quint32 AcquisitionContextSequence = 0x00400555;              // SQ
  const quint32 PurposeOfReferenceCodeSequence = 0x0040A170;          // SQ
  const quint32 PresentationLUTShape = 0x20500020;                    // CS
}

QByteArray unsignedLongs(const QList<quint32>& values)
{
  QByteArray bytes(4 * values.size(), '\0');
  for(int i=0; i < values.size(); i++)
    qToLittleEndian<quint32>(values.at(i), reinterpret_cast<uchar*>(bytes.data()) + 4 * i);
  return bytes;
}

// the value of an element that is a tag (AT)
QByteArray tagValue(quint32 tag)
{
  QByteArray bytes(4, '\0');
  qToLittleEndian<quint16>(static_cast<quint16>(tag >> 16), reinterpret_cast<uchar*>(bytes.data()));
  qToLittleEndian<quint16>(static_cast<quint16>(tag & 0xFFFF), reinterpret_cast<uchar*>(bytes.data()) + 2);
  return bytes;
}

QByteArray doubleValue(double value)
{
  quint64 bits = 0;
  memcpy(&bits, &value, sizeof(bits));
  QByteArray bytes(8, '\0');
  qToLittleEndian<quint64>(bits, reinterpret_cast<uchar*>(bytes.data()));
  return bytes;
}

// a sequence with one item
CDicomDataSet::Element sequenceOf(quint32 tag, const CDicomDataSet& item)
{
  CDicomDataSet::Element e(tag, "SQ", QByteArray());
  e.items << item;
  return e;
}

// Elements of the images of a series that are elements of the multi-frame image itself:
// those of the patient, the study, the series, the frame of reference and the equipment,
// and those of the image that describe all of its frames (PS3.3 A.72: the modules of
// the Legacy Converted Enhanced PET Image IOD).
bool isImageLevelElement(quint32 tag)
{
  if((tag >> 16) == 0x0010)   // the patient
    return true;

  switch(tag) {
    case DicomTag::SpecificCharacterSet:
    case 0x00080008:   // Image Type
    case 0x00080012:   // Instance Creation Date
    case 0x00080013:   // Instance Creation Time
    case 0x00080014:   // Instance Creator UID
    case DicomTag::StudyDate:
    case DicomTag::SeriesDate:
    case 0x00080023:   // Content Date
    case DicomTag::StudyTime:
    case DicomTag::SeriesTime:
    case 0x00080033:   // Content Time
    case 0x00080050:   // Accession Number
    case DicomTag::Modality:
    case 0x00080070:   // Manufacturer
    case 0x00080080:   // Institution Name
    case 0x00080081:   // Institution Address
    case 0x00080090:   // Referring Physician's Name
    case DicomTag::TimezoneOffsetFromUTC:
    case 0x00081010:   // Station Name
    case 0x00081030:   // Study Description
    case 0x0008103E:   // Series Description
    case 0x00081040:   // Institutional Department Name
    case 0x00081048:   // Physician(s) of Record
    case 0x00081050:   // Performing Physician's Name
    case 0x00081070:   // Operators' Name
    case 0x00081090:   // Manufacturer's Model Name
    case 0x00181000:   // Device Serial Number
    case MultiFrameTag::SoftwareVersions:
    case 0x00181200:   // Date of Last Calibration
    case 0x00181201:   // Time of Last Calibration
    case 0x00185100:   // Patient Position
    case MultiFrameTag::ContentQualification:
    case MultiFrameTag::ContributingEquipmentSequence:
    case 0x0020000D:   // Study Instance UID
    case DicomTag::SeriesInstanceUID:
    case 0x00200010:   // Study ID
    case DicomTag::SeriesNumber:
    case 0x00200052:   // Frame of Reference UID
    case 0x00200060:   // Laterality
    case 0x00201040:   // Position Reference Indicator
    case MultiFrameTag::BurnedInAnnotation:
    case MultiFrameTag::LossyImageCompression:
    case MultiFrameTag::AcquisitionContextSequence:
    case MultiFrameTag::PresentationLUTShape:
      return true;
    default:
      break;
  }
  return false;
}

// Elements of an image that are given by functional groups or by elements of the
// multi-frame image, or belong to the single image only
bool isReplacedElement(quint32 tag)
{
  switch(tag) {
    case DicomTag::SOPClassUID:
    case DicomTag::SOPInstanceUID:
    case DicomTag::SamplesPerPixel:
    case DicomTag::PhotometricInterpretation:
    case DicomTag::NumberOfFrames:
    case DicomTag::Rows:
    case DicomTag::Columns:
    case DicomTag::BitsAllocated:
    case DicomTag::BitsStored:
    case DicomTag::HighBit:
    case DicomTag::PixelRepresentation:
    case DicomTag::PixelSpacing:
    case DicomTag::SliceThickness:
    case DicomTag::ImageOrientationPatient:
    case DicomTag::ImagePositionPatient:
    case DicomTag::RescaleIntercept:
    case DicomTag::RescaleSlope:
    case MultiFrameTag::RescaleType:
    case MultiFrameTag::WindowCenter:
    case MultiFrameTag::WindowWidth:
    case MultiFrameTag::VOILUTFunction:
    case MultiFrameTag::FrameType:
    case MultiFrameTag::PixelPresentation:
    case MultiFrameTag::VolumetricProperties:
    case MultiFrameTag::VolumeBasedCalculationTechnique:
    // (of a source that is a multi-frame image itself: made anew)
    case MultiFrameTag::PETFrameTypeSequence:
    case MultiFrameTag::CTImageFrameTypeSequence:
    case MultiFrameTag::MRImageFrameTypeSequence:
    case MultiFrameTag::FrameVOILUTSequence:
    case DicomTag::TemporalPositionIndex:
      return true;
    default:
      break;
  }
  return false;
}

bool isPrivateElement(quint32 tag)
{
  return ((tag >> 16) & 1) != 0 && (tag & 0xFFFF) >= 0x1000;
}

// the private creators of the private elements of an item, which belong into the same item
void addPrivateCreators(CDicomDataSet& item, const CDicomDataSet& image)
{
  foreach(const CDicomDataSet::Element& e, item.elements()) {
    const quint32 creator = (e.tag & 0xFFFF0000) | ((e.tag >> 8) & 0xFF);
    if(isPrivateElement(e.tag) && item.contains(creator) == false && image.contains(creator))
      item.insert(*image.find(creator));
  }
}

} // namespace

// The multi-frame image of the images kept: a Legacy Converted Enhanced PET Image, made as
// PS3.3 (A.72, C.7.6.16) and PS3.4 (the conversion of classic single frame images)
// describe it. What all frames share is given once, what the frames differ in with every
// frame:
// - the position, orientation and spacing, the scaling and the window of the values, and
//   the times of a frame in their functional groups,
// - the elements of the patient, study, series and equipment as elements of the image,
// - all other elements of the images (the elements of the PET image, private elements)
//   in the unassigned converted attributes: of all frames if all images have the same
//   value, otherwise of every frame.
// The frames are in the order of the images, with the dimensions temporal position and
// position in the stack. Conversion Source Attributes are not given: the images the
// frames are made of are no stored instances.
CDicomDataSet CDicomSeriesWriter::multiFrameDataSet() const
{
  const int count = m_images.size();
  const int slices = qMax(m_dimensions[2], 1);
  const CDicomDataSet& first = m_images.first();

  // how many images have an element, and whether all of them have the same one
  QMap<quint32, int> having;
  QSet<quint32> differing;
  for(int n=0; n < count; n++) {
    foreach(const CDicomDataSet::Element& e, m_images.at(n).elements()) {
      having[e.tag]++;
      const CDicomDataSet::Element* other = first.find(e.tag);
      if(other == NULL || CDicomDataSet::sameElement(e, *other) == false)
        differing.insert(e.tag);
    }
  }

  CDicomDataSet d;
  d.setUtf8(true);
  CDicomDataSet shared;
  shared.setUtf8(true);
  QVector<CDicomDataSet> own(count);
  // (functional groups the images have of a source that is a multi-frame image itself)
  CDicomDataSet sharedGroups;
  QVector<CDicomDataSet> ownGroups(count);
  for(QMap<quint32, int>::const_iterator it = having.constBegin(); it != having.constEnd(); ++it) {
    const quint32 tag = it.key();
    if(isReplacedElement(tag))
      continue;
    const bool same = (it.value() == count && differing.contains(tag) == false);
    if(tag == DicomTag::RealWorldValueMappingSequence && m_modality != CT) {
      // the real world values of the frames are a functional group of the legacy
      // converted PET and MR images as well (not of the CT image): of all frames or of
      // every frame, not an unassigned attribute
      for(int n=0; n < count && same == false; n++) {
        const CDicomDataSet::Element* e = m_images.at(n).find(tag);
        if(e != NULL)
          ownGroups[n].insert(*e);
      }
      if(same)
        sharedGroups.insert(*first.find(tag));
    } else if(same && isImageLevelElement(tag)) {
      d.insert(*first.find(tag));
    } else if(same) {
      shared.insert(*first.find(tag));
    } else {
      // (an element of the image that the frames differ in is the one of its first frame:
      // Content Date and Time, which every image has)
      if(isImageLevelElement(tag) && first.contains(tag))
        d.insert(*first.find(tag));
      for(int n=0; n < count; n++) {
        const CDicomDataSet::Element* e = m_images.at(n).find(tag);
        if(e != NULL)
          own[n].insert(*e);
      }
    }
  }
  addPrivateCreators(shared, first);
  for(int n=0; n < count; n++)
    addPrivateCreators(own[n], m_images.at(n));

  // the image
  // (the legacy converted image of the modality of the series)
  d.insert(CDicomDataSet::Element(DicomTag::SOPClassUID, "UI",
                                  m_modality == CT ? LegacyConvertedEnhancedCTImageStorage
                                  : (m_modality == MR ? LegacyConvertedEnhancedMRImageStorage
                                                      : LegacyConvertedEnhancedPETImageStorage)));
  d.insert(CDicomDataSet::Element(DicomTag::SOPInstanceUID, "UI", createUID()));
  d.insert(CDicomDataSet::Element(DicomTag::InstanceNumber, "IS", "1"));
  d.insert(CDicomDataSet::Element(DicomTag::NumberOfFrames, "IS", QByteArray::number(count)));
  const quint32 pixelElements[] = { DicomTag::SamplesPerPixel, DicomTag::PhotometricInterpretation, DicomTag::Rows,
                                    DicomTag::Columns, DicomTag::BitsAllocated, DicomTag::BitsStored, DicomTag::HighBit,
                                    DicomTag::PixelRepresentation };
  for(unsigned i=0; i < sizeof(pixelElements) / sizeof(pixelElements[0]); i++) {
    if(first.contains(pixelElements[i]))
      d.insert(*first.find(pixelElements[i]));
  }
  // (the bits of the unsigned values of CT and MR images: those the values of all frames need)
  double bitsStored = 0.0;
  for(int n=0; n < count; n++)
    bitsStored = qMax(bitsStored, m_images.at(n).number(DicomTag::BitsStored, 16.0));
  d.setUnsigned(DicomTag::BitsStored, static_cast<quint16>(bitsStored));
  d.setUnsigned(DicomTag::HighBit, static_cast<quint16>(bitsStored - 1.0));
  // the kind of the image and of its frames: the first two values of the Image Type of
  // the images, volumes without a contrast derived from the pixels
  QStringList type = first.texts(Tag::ImageType);
  while(type.size() < 2)
    type << QString(type.isEmpty() ? "DERIVED" : "PRIMARY");
  if(type.size() < 4)
    type = QStringList() << type.at(0) << type.at(1) << "VOLUME" << "NONE";
  const QByteArray imageType = type.mid(0, 4).join("\\").toLatin1();
  d.insert(CDicomDataSet::Element(Tag::ImageType, "CS", imageType));
  d.insert(CDicomDataSet::Element(MultiFrameTag::PixelPresentation, "CS", "MONOCHROME"));
  d.insert(CDicomDataSet::Element(MultiFrameTag::VolumetricProperties, "CS", "VOLUME"));
  d.insert(CDicomDataSet::Element(MultiFrameTag::VolumeBasedCalculationTechnique, "CS", "NONE"));
  if(d.text(MultiFrameTag::ContentQualification).isEmpty())
    d.insert(CDicomDataSet::Element(MultiFrameTag::ContentQualification, "CS", "RESEARCH"));
  if(d.text(MultiFrameTag::PresentationLUTShape).isEmpty())
    d.insert(CDicomDataSet::Element(MultiFrameTag::PresentationLUTShape, "CS", "IDENTITY"));
  if(d.text(MultiFrameTag::BurnedInAnnotation).isEmpty())
    d.insert(CDicomDataSet::Element(MultiFrameTag::BurnedInAnnotation, "CS", "NO"));
  if(d.text(MultiFrameTag::LossyImageCompression).isEmpty())
    d.insert(CDicomDataSet::Element(MultiFrameTag::LossyImageCompression, "CS", "00"));
  require(d, MultiFrameTag::AcquisitionContextSequence, "SQ");
  // Content Date and Time, which a multi-frame image needs: those of the images, or, for
  // CT and MR images without any time, the time this image is made at (in the time zone
  // of the image, if it has one; otherwise the local time, as times without a zone are)
  if(d.text(Tag::ContentDate).isEmpty() || d.text(Tag::ContentTime).isEmpty()) {
    int zone = 0;
    const bool zoneKnown = parseZone(d.text(DicomTag::TimezoneOffsetFromUTC), zone);
    const QDateTime now = zoneKnown ? QDateTime::currentDateTimeUtc().addSecs(zone * 60) : QDateTime::currentDateTime();
    d.insert(CDicomDataSet::Element(Tag::ContentDate, "DA", now.toString("yyyyMMdd").toLatin1()));
    d.insert(CDicomDataSet::Element(Tag::ContentTime, "TM", now.toString("hhmmss").toLatin1()));
  }

  // the equipment that made the multi-frame image of the images
  CDicomDataSet purpose;
  purpose.insert(CDicomDataSet::Element(DicomTag::CodeValue, "SH", "109106"));
  purpose.insert(CDicomDataSet::Element(DicomTag::CodingSchemeDesignator, "SH", "DCM"));
  purpose.insert(CDicomDataSet::Element(DicomTag::CodeMeaning, "LO", "Enhanced Multi-frame Conversion Equipment"));
  CDicomDataSet equipment;
  equipment.insert(CDicomDataSet::Element(Tag::Manufacturer, "LO", "libmedio"));
  equipment.insert(CDicomDataSet::Element(MultiFrameTag::SoftwareVersions, "LO", CDicomInstance::implementationVersionName()));
  equipment.insert(CDicomDataSet::Element(MultiFrameTag::ContributionDescription, "ST",
                                          "Legacy Enhanced Image created from Classic Images"));
  equipment.insert(sequenceOf(MultiFrameTag::PurposeOfReferenceCodeSequence, purpose));
  CDicomDataSet::Element contributing(MultiFrameTag::ContributingEquipmentSequence, "SQ", QByteArray());
  if(d.contains(MultiFrameTag::ContributingEquipmentSequence))
    contributing = *d.find(MultiFrameTag::ContributingEquipmentSequence);
  contributing.items << equipment;
  d.insert(contributing);

  // the dimensions of the frames: the volume (temporal position) and the slice in it
  const QByteArray organization = createUID();
  CDicomDataSet organizationItem;
  organizationItem.insert(CDicomDataSet::Element(MultiFrameTag::DimensionOrganizationUID, "UI", organization));
  d.insert(sequenceOf(MultiFrameTag::DimensionOrganizationSequence, organizationItem));
  d.insert(CDicomDataSet::Element(MultiFrameTag::DimensionOrganizationType, "CS", m_frames > 1 ? "3D_TEMPORAL" : "3D"));
  CDicomDataSet::Element dimensions(DicomTag::DimensionIndexSequence, "SQ", QByteArray());
  const quint32 pointers[] = { DicomTag::TemporalPositionIndex, DicomTag::InStackPositionNumber };
  for(unsigned i=0; i < sizeof(pointers) / sizeof(pointers[0]); i++) {
    CDicomDataSet dimension;
    dimension.insert(CDicomDataSet::Element(MultiFrameTag::DimensionOrganizationUID, "UI", organization));
    dimension.insert(CDicomDataSet::Element(DicomTag::DimensionIndexPointer, "AT", tagValue(pointers[i])));
    dimension.insert(CDicomDataSet::Element(MultiFrameTag::FunctionalGroupPointer, "AT",
                                            tagValue(MultiFrameTag::FrameContentSequence)));
    dimensions.items << dimension;
  }
  d.insert(dimensions);

  // The scaling of the values and their window: of all frames if they are the same,
  // otherwise of every frame. Images without a window get one for all of them, which
  // shows all of their values.
  double lowest = 0.0, highest = 0.0;
  bool anyValues = false;
  for(int n=0; n < count; n++) {
    const CDicomDataSet& image = m_images.at(n);
    if(image.hasNumbers(MultiFrameTag::WindowCenter) && image.hasNumbers(MultiFrameTag::WindowWidth))
      continue;
    const double slope = image.number(DicomTag::RescaleSlope, 1.0), intercept = image.number(DicomTag::RescaleIntercept, 0.0);
    const double a = m_smallest.at(n) * slope + intercept, b = m_largest.at(n) * slope + intercept;
    lowest = anyValues ? qMin(lowest, qMin(a, b)) : qMin(a, b);
    highest = anyValues ? qMax(highest, qMax(a, b)) : qMax(a, b);
    anyValues = true;
  }
  // (The frames of an MR image have a scaling only if the images have one, see
  // writeVolume(). The values of a CT image are Hounsfield units, if the images do not
  // say something else; of others the unit of the scaling is not specified.)
  bool anyScaling = (m_modality != MR);
  for(int n=0; n < count && anyScaling == false; n++)
    anyScaling = m_images.at(n).contains(DicomTag::RescaleSlope);
  QVector<CDicomDataSet> scaling(count), window(count);
  bool sameScaling = true, sameWindow = true;
  for(int n=0; n < count; n++) {
    const CDicomDataSet& image = m_images.at(n);
    scaling[n].insert(CDicomDataSet::Element(DicomTag::RescaleIntercept, "DS", "0"));
    if(image.contains(DicomTag::RescaleIntercept))
      scaling[n].insert(*image.find(DicomTag::RescaleIntercept));
    scaling[n].insert(CDicomDataSet::Element(DicomTag::RescaleSlope, "DS", "1"));
    if(image.contains(DicomTag::RescaleSlope))
      scaling[n].insert(*image.find(DicomTag::RescaleSlope));
    scaling[n].insert(CDicomDataSet::Element(MultiFrameTag::RescaleType, "LO", m_modality == CT ? "HU" : "US"));
    if(image.text(MultiFrameTag::RescaleType).isEmpty() == false)
      scaling[n].insert(*image.find(MultiFrameTag::RescaleType));

    if(image.hasNumbers(MultiFrameTag::WindowCenter) && image.hasNumbers(MultiFrameTag::WindowWidth)) {
      window[n].insert(*image.find(MultiFrameTag::WindowCenter));
      window[n].insert(*image.find(MultiFrameTag::WindowWidth));
      if(image.contains(MultiFrameTag::VOILUTFunction))
        window[n].insert(*image.find(MultiFrameTag::VOILUTFunction));
    } else {
      const double width = highest - lowest;
      window[n].setDecimals(MultiFrameTag::WindowCenter, QList<double>() << (highest + lowest) / 2.0);
      window[n].setDecimals(MultiFrameTag::WindowWidth, QList<double>() << (width > 0.0 ? width : 1.0));
      // (a window of less than 1 is one of the exact linear function only)
      if(width > 0.0 && width < 1.0)
        window[n].insert(CDicomDataSet::Element(MultiFrameTag::VOILUTFunction, "CS", "LINEAR_EXACT"));
    }
    foreach(const CDicomDataSet::Element& e, scaling[n].elements())
      sameScaling = sameScaling && CDicomDataSet::sameElement(e, *scaling[0].find(e.tag)) && scaling[0].size() == scaling[n].size();
    foreach(const CDicomDataSet::Element& e, window[n].elements())
      sameWindow = sameWindow && window[0].contains(e.tag) && CDicomDataSet::sameElement(e, *window[0].find(e.tag)) &&
                   window[0].size() == window[n].size();
  }

  // the functional groups all frames share
  CDicomDataSet groups;
  CDicomDataSet measures;
  if(first.contains(DicomTag::PixelSpacing))
    measures.insert(*first.find(DicomTag::PixelSpacing));
  if(first.contains(DicomTag::SliceThickness))
    measures.insert(*first.find(DicomTag::SliceThickness));
  // (the distance of the slices, which is not their thickness in every series)
  if(m_spacing > 0.0)
    measures.setDecimals(DicomTag::SpacingBetweenSlices, QList<double>() << m_spacing);
  groups.insert(sequenceOf(MultiFrameTag::PixelMeasuresSequence, measures));
  CDicomDataSet orientation;
  if(first.contains(DicomTag::ImageOrientationPatient))
    orientation.insert(*first.find(DicomTag::ImageOrientationPatient));
  groups.insert(sequenceOf(MultiFrameTag::PlaneOrientationSequence, orientation));
  CDicomDataSet frameType;
  frameType.insert(CDicomDataSet::Element(MultiFrameTag::FrameType, "CS", imageType));
  frameType.insert(CDicomDataSet::Element(MultiFrameTag::PixelPresentation, "CS", "MONOCHROME"));
  frameType.insert(CDicomDataSet::Element(MultiFrameTag::VolumetricProperties, "CS", "VOLUME"));
  frameType.insert(CDicomDataSet::Element(MultiFrameTag::VolumeBasedCalculationTechnique, "CS", "NONE"));
  groups.insert(sequenceOf(m_modality == CT ? MultiFrameTag::CTImageFrameTypeSequence
                           : (m_modality == MR ? MultiFrameTag::MRImageFrameTypeSequence
                                               : MultiFrameTag::PETFrameTypeSequence), frameType));
  if(sameScaling && anyScaling)
    groups.insert(sequenceOf(MultiFrameTag::PixelValueTransformationSequence, scaling[0]));
  if(sameWindow)
    groups.insert(sequenceOf(MultiFrameTag::FrameVOILUTSequence, window[0]));
  foreach(const CDicomDataSet::Element& e, sharedGroups.elements())
    groups.insert(e);
  if(shared.isEmpty() == false)
    groups.insert(sequenceOf(MultiFrameTag::UnassignedSharedConvertedAttributesSequence, shared));
  d.insert(sequenceOf(DicomTag::SharedFunctionalGroupsSequence, groups));

  // the functional groups of every frame
  CDicomDataSet::Element frames(DicomTag::PerFrameFunctionalGroupsSequence, "SQ", QByteArray());
  for(int n=0; n < count; n++) {
    const CDicomDataSet& image = m_images.at(n);
    CDicomDataSet frame;

    // its place in the dimensions and its times, as the dates and times enhanced images
    // give them with: the start of its acquisition, the time the activity has its mean
    // at (Frame Reference Time after the start of the series), its duration in ms
    CDicomDataSet content;
    const quint32 temporal = static_cast<quint32>(n / slices + 1), inStack = static_cast<quint32>(n % slices + 1);
    content.insert(CDicomDataSet::Element(MultiFrameTag::StackID, "SH", "1"));
    content.insert(CDicomDataSet::Element(DicomTag::InStackPositionNumber, "UL", unsignedLongs(QList<quint32>() << inStack)));
    content.insert(CDicomDataSet::Element(DicomTag::TemporalPositionIndex, "UL", unsignedLongs(QList<quint32>() << temporal)));
    content.insert(CDicomDataSet::Element(DicomTag::DimensionIndexValues, "UL",
                                          unsignedLongs(QList<quint32>() << temporal << inStack)));
    qint64 acquisition = 0;
    if(parseDateTime(image.text(DicomTag::AcquisitionDate), image.text(DicomTag::AcquisitionTime), acquisition))
      content.insert(CDicomDataSet::Element(DicomTag::FrameAcquisitionDateTime, "DT", dateValue(acquisition) + timeValue(acquisition)));
    if(image.hasNumbers(DicomTag::FrameReferenceTime)) {
      const qint64 reference = m_reference + qRound64(image.number(DicomTag::FrameReferenceTime) * 1000.0);
      content.insert(CDicomDataSet::Element(DicomTag::FrameReferenceDateTime, "DT", dateValue(reference) + timeValue(reference)));
    }
    if(image.hasNumbers(DicomTag::ActualFrameDuration))
      content.insert(CDicomDataSet::Element(DicomTag::FrameAcquisitionDuration, "FD",
                                            doubleValue(image.number(DicomTag::ActualFrameDuration))));
    frame.insert(sequenceOf(MultiFrameTag::FrameContentSequence, content));

    CDicomDataSet position;
    if(image.contains(DicomTag::ImagePositionPatient))
      position.insert(*image.find(DicomTag::ImagePositionPatient));
    frame.insert(sequenceOf(MultiFrameTag::PlanePositionSequence, position));
    if(sameScaling == false && anyScaling)
      frame.insert(sequenceOf(MultiFrameTag::PixelValueTransformationSequence, scaling[n]));
    if(sameWindow == false)
      frame.insert(sequenceOf(MultiFrameTag::FrameVOILUTSequence, window[n]));
    foreach(const CDicomDataSet::Element& e, ownGroups.at(n).elements())
      frame.insert(e);
    if(own[n].isEmpty() == false)
      frame.insert(sequenceOf(MultiFrameTag::UnassignedPerFrameConvertedAttributesSequence, own[n]));
    frames.items << frame;
  }
  d.insert(frames);

  return d;
}

bool CDicomSeriesWriter::finish(QString& error)
{
  ENTER();
  error.clear();

  if(isActive() == false) {
    error = QString("no series was started");
    RETURN(false);
    return false;
  }

  if(m_bSeries == false || m_written.isEmpty())
    error = QString("no main header or no volume was written");
  else if(m_written.size() != m_frames)
    error = QString("only %1 of the %2 frames of the series were written").arg(m_written.size()).arg(m_frames);
  else if(m_bMultiFrame) {
    // the file of the multi-frame image: it gets its name when it is complete
    if(canWriteFile(m_directory, error)) {
      const qint64 length = static_cast<qint64>(m_images.size()) * m_dimensions[0] * m_dimensions[1] * 2;
      QString reason;
      if(m_pixels.flush() == false || m_pixels.seek(0) == false || m_pixels.size() != length) {
        error = QString("%1: %2").arg(m_pixels.fileName(), m_pixels.errorString());
      } else if(m_bCompressed) {
        // the frames as RLE Lossless, one fragment each: they are compressed into a file
        // next to the pixels first, as the offsets of all of them precede them
        const int frameSize = m_dimensions[0] * m_dimensions[1] * 2;
        QFile fragments(QDir(m_temporary).filePath("frames"));
        QVector<qint64> lengths;
        bool compressed = fragments.open(QIODevice::ReadWrite | QIODevice::Truncate);
        for(int n=0; n < m_images.size() && compressed; n++) {
          QByteArray fragment;
          const QByteArray frame = m_pixels.read(frameSize);
          compressed = frame.size() == frameSize &&
                       DicomCodec::encodeRLE(frame, m_dimensions[1], m_dimensions[0], 2, fragment) &&
                       fragments.write(fragment) == fragment.size();
          lengths << fragment.size();
        }
        if(compressed == false || fragments.flush() == false || fragments.seek(0) == false)
          error = QString("%1: the frames cannot be compressed").arg(m_directory);
        else if(CDicomInstance::writeEncapsulated(m_directory, multiFrameDataSet(), CDicomTransferSyntax::RLELossless,
                                                  fragments, lengths, reason) == false)
          error = QString("%1: %2").arg(m_directory, reason);
      } else if(CDicomInstance::write(m_directory, multiFrameDataSet(), m_pixels, length, reason) == false) {
        error = QString("%1: %2").arg(m_directory, reason);
      }
    }
  } else if(canWriteInto(m_directory, error)) {
    // the directory gets its name; one that exists is moved aside until then. The new
    // directory takes the place of the one it replaces with its access rights, as a file
    // that replaces one does (its files are new ones).
    QString replaced;
    quint32 own = 0, mode = 0;
    bool changed = false;
    if(QFileInfo::exists(m_directory)) {
      const bool known = MedIOFileMode::read(m_directory, mode) && MedIOFileMode::read(m_temporary, own);
      replaced = MedIOFileMode::unusedName(m_directory);
      if(replaced.isEmpty() || QDir().rename(m_directory, replaced) == false) {
        error = QString("cannot replace the directory %1").arg(m_directory);
        replaced.clear();
      } else if(known && mode != own) {
        changed = MedIOFileMode::apply(m_temporary, mode);
        if(changed == false)
          W("cannot give %s the access rights of the directory it replaces", qPrintable(m_directory));
      }
    }
    if(error.isEmpty() && QDir().rename(m_temporary, m_directory) == false) {
      error = QString("cannot rename the directory %1 to %2").arg(m_temporary, m_directory);
      // (its own rights again; abort() removes it)
      if(changed)
        MedIOFileMode::apply(m_temporary, own);
      if(replaced.isEmpty() == false && QDir().rename(replaced, m_directory) == false)
        error += QString("; the series that was there is now %1").arg(replaced);
    } else if(error.isEmpty() && replaced.isEmpty() == false) {
      // the series that was replaced, whatever its rights were: the new directory has them
      // now. canWriteInto() made sure that it can be removed; should it be changed in the
      // meantime, the new series stays and what is left is named.
      if(MedIOFileMode::removeDirectory(replaced) == false)
        W("the series that %s replaces cannot be removed completely: what is left of it is in %s",
          qPrintable(m_directory), qPrintable(replaced));
    }
  }

  const bool result = error.isEmpty();
  QStringList names;
  const QByteArray uid = result ? m_seriesUID : QByteArray();
  if(result && m_bMultiFrame) {
    names << m_directory;
  } else if(result) {
    const QDir directory(m_directory);
    for(int index=1; index <= m_frames * m_dimensions[2]; index++)
      names << directory.filePath(imageName(index));
    m_temporary.clear();
  }
  abort();
  m_fileNames = names;
  m_finishedUID = uid;

  RETURN(result);
  return result;
}

void CDicomSeriesWriter::abort()
{
  ENTER();

  if(m_pixels.isOpen())
    m_pixels.close();
  if(m_temporary.isEmpty() == false && MedIOFileMode::removeDirectory(m_temporary) == false)
    W("cannot remove the temporary directory %s", qPrintable(m_temporary));
  m_temporary.clear();
  m_directory.clear();
  m_bMultiFrame = false;
  m_images.clear();
  m_smallest.clear();
  m_largest.clear();
  m_spacing = 0.0;
  m_bSeries = false;
  m_modality = PET;
  m_bDefaultsWarned = false;
  m_representation = -1;
  m_frames = 0;
  m_series.clear();
  m_seriesUID.clear();
  m_reference = 0;
  m_bReferenceKnown = false;
  m_halfLife = 0.0;
  m_bDecayCorrected = false;
  m_bDecayNone = false;
  m_decayScale = 1.0;
  m_bFloatGeometry = false;
  m_dimensions[0] = m_dimensions[1] = m_dimensions[2] = 0;
  m_written.clear();

  LEAVE();
}
