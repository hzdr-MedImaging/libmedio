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
#include "CDicomInstance.h"
#include "CDicomSeries.h"
#include "CMedIOHeaderDictionary.h"
#include "CMedIOHeaderMapping.h"
#include "MedIOLimits.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QRegExp>
#include <QTemporaryDir>
#include <QUuid>
#include <QtEndian>

#include <cmath>

#include <rtdebug.h>

const char* const CDicomSeriesWriter::PETImageStorage = "1.2.840.10008.5.1.4.1.1.128";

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
  const quint32 FrameTime = 0x00181063;                               // DS
  const quint32 BeatRejectionFlag = 0x00181080;                       // CS
  const quint32 CollimatorType = 0x00181181;                          // CS
  const quint32 StudyInstanceUID = 0x0020000D;                        // UI
  const quint32 StudyID = 0x00200010;                                 // SH
  const quint32 FrameOfReferenceUID = 0x00200052;                     // UI
  const quint32 PositionReferenceIndicator = 0x00201040;              // LO
  const quint32 SliceLocation = 0x00201041;                           // DS
  const quint32 CorrectedImage = 0x00280051;                          // CS
  const quint32 PixelPaddingValue = 0x00280120;                       // US or SS
  const quint32 PixelPaddingRangeLimit = 0x00280121;                  // US or SS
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

// a name next to a directory that is not used: the name with a suffix
QString unusedName(const QString& directory)
{
  QTemporaryDir unique(directory + ".XXXXXX");
  // (the directory made is removed again: only its name is needed)
  return unique.isValid() ? unique.path() : QString();
}

} // namespace

//=============================================================================================

CDicomSeriesWriter::CDicomSeriesWriter()
  : m_bSeries(false), m_frames(0), m_reference(0), m_bReferenceKnown(false), m_halfLife(0.0), m_bDecayCorrected(false), m_bDecayNone(false),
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
  } else if(info.isDir() == false) {
    error = QString("%1 is a file: a DICOM series is written into a directory of its own").arg(directory);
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
  bool result = canWriteInto(path, error);
  if(result) {
    QTemporaryDir temporary(path + ".XXXXXX");
    temporary.setAutoRemove(false);
    if(temporary.isValid()) {
      m_directory = path;
      m_temporary = temporary.path();
    } else {
      error = QString("cannot create a directory next to %1: %2").arg(path, temporary.errorString());
      result = false;
    }
  }

  RETURN(result);
  return result;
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
  else if(modality.isEmpty() == false && modality != "PT")
    // (images of MR and CT are to follow)
    error = QString("images of the modality %1 cannot be written yet: only PET images (modality PT)").arg(modality);

  if(error.isEmpty() == false) {
    RETURN(false);
    return false;
  }

  // the elements of the source and the attributes
  CDicomDataSet d;
  d.setUtf8(true);
  QStringList invalid;
  if(d.fromJson(section, &invalid) == false)
    W("elements of the section DICOM that cannot be written are left out: %s", qPrintable(invalid.join(", ")));
  removeImageElements(d);
  d.setAttributes(attributes, CMedIOHeaderDictionary::MainHeader);
  // (the acquisition of the images of a frame is given by Acquisition Date and Time)
  d.remove(DicomTag::AcquisitionDateTime);

  // a new series of PET images
  m_seriesUID = createUID();
  d.insert(CDicomDataSet::Element(DicomTag::SOPClassUID, "UI", PETImageStorage));
  d.insert(CDicomDataSet::Element(DicomTag::Modality, "CS", "PT"));
  d.insert(CDicomDataSet::Element(DicomTag::SeriesInstanceUID, "UI", m_seriesUID));
  if(isUID(d.text(Tag::StudyInstanceUID)) == false)
    d.insert(CDicomDataSet::Element(Tag::StudyInstanceUID, "UI", createUID()));
  if(isUID(d.text(Tag::FrameOfReferenceUID)) == false)
    d.insert(CDicomDataSet::Element(Tag::FrameOfReferenceUID, "UI", createUID()));
  if(d.text(Tag::ImageType).isEmpty())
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
    } else {
      // (whole seconds of UTC, so that the result does not depend on the time zone of this machine)
      m_bReferenceKnown = false;
      reference = (QDateTime::currentMSecsSinceEpoch() / 1000) * Second;
      if(zoneKnown) {
        reference += zone * 60 * Second;
      } else {
        zoneKnown = true;
        d.insert(CDicomDataSet::Element(DicomTag::TimezoneOffsetFromUTC, "SH", zoneValue(0)));
      }
    }
    d.insert(CDicomDataSet::Element(DicomTag::SeriesDate, "DA", dateValue(reference)));
    d.insert(CDicomDataSet::Element(DicomTag::SeriesTime, "TM", timeValue(reference)));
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
  require(d, DicomTag::RadiopharmaceuticalInformationSequence, "SQ");
  CDicomDataSet::Element radiopharmaceutical = *d.find(DicomTag::RadiopharmaceuticalInformationSequence);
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
    // corrected to. DICOM has no term for another time (it is written as Decay
    // Correction DateTime).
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
        W("the values are decay corrected to %s, which is neither the start of the series nor of the administration: "
          "Decay Correction START is written", qPrintable(time));
      }
    }
    d.insert(CDicomDataSet::Element(Tag::DecayCorrection, "CS", term));
  }
  m_bDecayCorrected = (d.text(Tag::DecayCorrection) == "START");
  m_bDecayNone = (d.text(Tag::DecayCorrection) == "NONE");

  // NIfTI and ECAT7 files store the positions and sizes of their voxels as 32 bit
  // floating point values: an image read from one (its attributes have the section of
  // the native fields of the format) has them with that precision
  m_bFloatGeometry = attributes.value("NIfTI").isObject() || attributes.value("ECAT7").isObject();

  // the elements a PET image has, with or without value
  require(d, DicomTag::StudyDate, "DA");
  require(d, DicomTag::StudyTime, "TM");
  require(d, Tag::AccessionNumber, "SH");
  require(d, Tag::Manufacturer, "LO");
  require(d, Tag::ReferringPhysicianName, "PN");
  require(d, Tag::PatientName, "PN");
  require(d, Tag::PatientID, "LO");
  require(d, Tag::PatientBirthDate, "DA");
  require(d, Tag::PatientSex, "CS");
  // (the images of PET scanners without septa, which is what is known of an image
  // without this element)
  if(d.text(Tag::CollimatorType).isEmpty())
    d.insert(CDicomDataSet::Element(Tag::CollimatorType, "CS", "NONE"));
  require(d, Tag::StudyID, "SH");
  require(d, DicomTag::SeriesNumber, "IS");
  require(d, Tag::PositionReferenceIndicator, "LO");
  require(d, Tag::CorrectedImage, "CS");
  require(d, Tag::PatientOrientationCodeSequence, "SQ");
  require(d, Tag::PatientGantryRelationshipCodeSequence, "SQ");

  // the stored values: 16 bit integers with the scale factor of the image
  d.setUnsigned(DicomTag::SamplesPerPixel, 1);
  d.insert(CDicomDataSet::Element(DicomTag::PhotometricInterpretation, "CS", "MONOCHROME2"));
  d.setUnsigned(DicomTag::BitsAllocated, 16);
  d.setUnsigned(DicomTag::BitsStored, 16);
  d.setUnsigned(DicomTag::HighBit, 15);
  d.setUnsigned(DicomTag::PixelRepresentation, 1);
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
    error = QString("a PET series has at most %1 images of 65535 x 65535 pixels (%2 frames of %3 x %4 x %5 voxels)")
            .arg(MaxImages).arg(m_frames).arg(nx).arg(ny).arg(nz);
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
  if(m_series.texts(Tag::SeriesType).value(0) == "GATED" &&
     (d.hasNumbers(DicomTag::TriggerTime) == false || d.hasNumbers(Tag::FrameTime) == false))
    W("frame %d of the gated series has no Trigger Time or no Frame Time: its images are written without", frame);

  // the times of a frame of a multi-frame image, which the images of a PET series give
  // with other elements: the start of its acquisition is their Acquisition Date and Time
  setAcquisitionOfFrame(d);

  // the frame times: the duration, and the time the activity has its mean of the frame
  // at. The Frame Reference Time of the attributes is kept if it is that time or the
  // middle of the frame, which is what images give as well: the start of a frame is
  // read from one of the two (see CDicomSeries), so another time would move the frame.
  d.insert(CDicomDataSet::Element(DicomTag::ActualFrameDuration, "IS", QByteArray::number(qRound64(duration * 1000.0))));
  const double reference = (start + CDicomSeries::meanTime(duration, m_halfLife)) * 1000.0;
  const double middle = (start + duration / 2.0) * 1000.0;
  const double given = d.hasNumbers(DicomTag::FrameReferenceTime) ? d.number(DicomTag::FrameReferenceTime) : -1.0;
  if(d.hasNumbers(DicomTag::FrameReferenceTime) == false || (std::fabs(given - reference) > 0.5 && std::fabs(given - middle) > 0.5))
    d.setDecimals(DicomTag::FrameReferenceTime, QList<double>() << reference);

  // the factor of a decay correction to the start of the series; images without decay
  // correction have none
  if(m_bDecayNone) {
    d.remove(Tag::DecayFactor);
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
  if(d.text(DicomTag::AcquisitionDate).isEmpty() || d.text(DicomTag::AcquisitionTime).isEmpty()) {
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
  d.setUnsigned(DicomTag::NumberOfSlices, static_cast<quint16>(nz));
  if(d.hasNumbers(DicomTag::SliceThickness) == false) {
    const double distance = std::fabs(m[0][2] * normal[0] + m[1][2] * normal[1] + m[2][2] * normal[2]);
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

  // an image per slice
  const bool keep = keepsStoredValues(volume);
  const QDir directory(m_temporary);
  bool result = MedIOLimits::fitsByteArray(static_cast<qint64>(nx) * ny * 2);
  if(result == false)
    error = QString("the slices of the volume are too large");
  for(int k=0; k < nz && result; k++) {
    const int index = (frame - 1) * nz + k + 1;
    QByteArray pixels;
    double slope = 1.0;
    storedSlice(volume, k, keep, pixels, slope);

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
      // a slice with times of its own and without the start of its acquisition (the
      // slices of a format other than DICOM): the Frame Reference Time is its middle
      if(elements.contains(DicomTag::AcquisitionTime) == false && slice.value("FrameReferenceTime").isDouble() &&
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
    if(image.text(Tag::ContentDate).isEmpty())
      image.insert(CDicomDataSet::Element(Tag::ContentDate, "DA", image.text(DicomTag::AcquisitionDate).toLatin1()));
    if(image.text(Tag::ContentTime).isEmpty())
      image.insert(CDicomDataSet::Element(Tag::ContentTime, "TM", image.text(DicomTag::AcquisitionTime).toLatin1()));

    image.insert(CDicomDataSet::Element(DicomTag::SOPInstanceUID, "UI", createUID()));
    image.insert(CDicomDataSet::Element(DicomTag::InstanceNumber, "IS", QByteArray::number(index)));
    image.setUnsigned(DicomTag::ImageIndex, static_cast<quint16>(index));
    if(m_bFloatGeometry) {
      for(int i=0; i < 3; i++)
        position[i] = floatPrecision(position[i], positionScale[i]);
      location = floatPrecision(location, locationScale);
    }
    image.setDecimals(DicomTag::ImagePositionPatient, position);
    image.setDecimals(Tag::SliceLocation, QList<double>() << location);
    image.setDecimals(DicomTag::RescaleSlope, QList<double>() << slope);

    const QString name = directory.filePath(imageName(index));
    QString reason;
    if(CDicomInstance::write(name, image, pixels, reason) == false) {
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
  else if(canWriteInto(m_directory, error)) {
    // the directory gets its name; one that exists is moved aside until then
    QString replaced;
    if(QFileInfo::exists(m_directory)) {
      replaced = unusedName(m_directory);
      if(replaced.isEmpty() || QDir().rename(m_directory, replaced) == false) {
        error = QString("cannot replace the directory %1").arg(m_directory);
        replaced.clear();
      }
    }
    if(error.isEmpty() && QDir().rename(m_temporary, m_directory) == false) {
      error = QString("cannot rename the directory %1 to %2").arg(m_temporary, m_directory);
      if(replaced.isEmpty() == false)
        QDir().rename(replaced, m_directory);
    } else if(error.isEmpty() && replaced.isEmpty() == false) {
      QDir(replaced).removeRecursively();
    }
  }

  const bool result = error.isEmpty();
  QStringList names;
  const QByteArray uid = result ? m_seriesUID : QByteArray();
  if(result) {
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

  if(m_temporary.isEmpty() == false)
    QDir(m_temporary).removeRecursively();
  m_temporary.clear();
  m_directory.clear();
  m_bSeries = false;
  m_frames = 0;
  m_series.clear();
  m_seriesUID.clear();
  m_reference = 0;
  m_bReferenceKnown = false;
  m_halfLife = 0.0;
  m_bDecayCorrected = false;
  m_bDecayNone = false;
  m_bFloatGeometry = false;
  m_dimensions[0] = m_dimensions[1] = m_dimensions[2] = 0;
  m_written.clear();

  LEAVE();
}
