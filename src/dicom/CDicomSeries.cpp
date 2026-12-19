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
#include <QJsonArray>
#include <QMap>
#include <QRegExp>
#include <QSet>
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

// a date and time (DT) of a data set in ms since 1970: UTC if it has a time zone, its own
// one or the one of the data set (zoned), otherwise as it is written
bool instant(const CDicomDataSet& d, const QString& dt, qint64& ms, bool& zoned)
{
  if(dateTime(dt, ms) == false)
    return false;

  QString zone = dt.trimmed().right(5);
  if(QRegExp("^[+-]\\d{4}$").exactMatch(zone) == false)
    zone = d.text(DicomTag::TimezoneOffsetFromUTC).trimmed();
  zoned = QRegExp("^[+-]\\d{4}$").exactMatch(zone);
  if(zoned) {
    const qint64 offset = (zone.mid(1, 2).toInt() * 60 + zone.mid(3, 2).toInt()) * Q_INT64_C(60000);
    ms -= (zone[0] == QChar('-')) ? -offset : offset;
  }
  return true;
}

// true if two dates and times (DT) of a data set are the same time, within a second
bool sameInstant(const CDicomDataSet& d, const QString& dt, const QString& other)
{
  qint64 a = 0, b = 0;
  bool zonedA = false, zonedB = false;
  return instant(d, dt, a, zonedA) && instant(d, other, b, zonedB) && zonedA == zonedB && qAbs(a - b) < 1000;
}

// The corrections of an Enhanced PET image (PS3.3 C.8.22.3) as a PET image of a series of
// single images gives them (C.8.9.1), if it does not have these elements: Corrected Image
// has the term of every correction the image says to be made, and Decay Correction tells
// the time of Decay Correction DateTime: the start of the acquisition (or the date and time
// of the series, the reference of the times of single images) or the start of the
// administration. There is no term for another time.
void setCorrections(CDicomDataSet& d)
{
  static const struct { quint32 tag; const char* term; } corrections[] = {
    { DicomTag::DecayCorrected, "DECY" },                    { DicomTag::AttenuationCorrected, "ATTN" },
    { DicomTag::ScatterCorrected, "SCAT" },                  { DicomTag::DeadTimeCorrected, "DTIM" },
    { DicomTag::GantryMotionCorrected, "MOTN" },             { DicomTag::PatientMotionCorrected, "PMOT" },
    { DicomTag::CountLossNormalizationCorrected, "CLN" },    { DicomTag::RandomsCorrected, "RAN" },
    { DicomTag::NonUniformRadialSamplingCorrected, "RADL" }, { DicomTag::SensitivityCalibrated, "DCAL" },
    { DicomTag::DetectorNormalizationCorrection, "NORM" }
  };

  if(d.text(DicomTag::CorrectedImage).isEmpty()) {
    QByteArray terms;
    for(unsigned i=0; i < sizeof(corrections) / sizeof(corrections[0]); i++) {
      if(d.text(corrections[i].tag) == "YES")
        terms += (terms.isEmpty() ? "" : "\\") + QByteArray(corrections[i].term);
    }
    if(terms.isEmpty() == false)
      d.insert(CDicomDataSet::Element(DicomTag::CorrectedImage, "CS", terms));
  }

  const QString corrected = d.text(DicomTag::DecayCorrected);
  if(d.text(DicomTag::DecayCorrection).isEmpty() == false || (corrected != "YES" && corrected != "NO"))
    return;

  QByteArray term;
  if(corrected == "NO") {
    term = "NONE";
  } else {
    const QString time = d.text(DicomTag::DecayCorrectionDateTime);
    const CDicomDataSet::Element* sequence = d.find(DicomTag::RadiopharmaceuticalInformationSequence);
    if(sameInstant(d, time, d.text(DicomTag::AcquisitionDateTime)) ||
       sameInstant(d, time, QString::fromLatin1(dateTimeValue(d, d.text(DicomTag::SeriesDate), d.text(DicomTag::SeriesTime)))))
      term = "START";
    else if(sequence != NULL && sequence->items.isEmpty() == false &&
            sameInstant(d, time, sequence->items.first().text(DicomTag::RadiopharmaceuticalStartDateTime)))
      term = "ADMIN";
  }
  if(term.isEmpty() == false)
    d.insert(CDicomDataSet::Element(DicomTag::DecayCorrection, "CS", term));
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

// the first item of a sequence of a data set, NULL if it has none
const CDicomDataSet* firstItem(const CDicomDataSet& d, quint32 tag)
{
  const CDicomDataSet::Element* e = d.find(tag);
  return (e != NULL && e->items.isEmpty() == false) ? &e->items.first() : NULL;
}

//---------------------------------------------------------------------------------------------
// multi-frame images with functional groups

const char* const NuclearMedicineImageStorage = "1.2.840.10008.5.1.4.1.1.20";

bool hasFunctionalGroups(const CDicomDataSet& d)
{
  return d.contains(DicomTag::SharedFunctionalGroupsSequence) || d.contains(DicomTag::PerFrameFunctionalGroupsSequence);
}

// the functional groups that are given by the elements of their item (see CDicomSeries.h)
bool isHoistedGroup(quint32 tag)
{
  switch(tag) {
    case 0x00189736:   // PET Frame Correction Factors Sequence
    case 0x00209111:   // Frame Content Sequence
    case 0x00209113:   // Plane Position Sequence
    case 0x00209116:   // Plane Orientation Sequence
    case 0x00209170:   // Unassigned Shared Converted Attributes Sequence
    case 0x00209171:   // Unassigned Per-Frame Converted Attributes Sequence
    case 0x00289110:   // Pixel Measures Sequence
    case 0x00289132:   // Frame VOI LUT Sequence
    case 0x00289145:   // Pixel Value Transformation Sequence
      return true;
    default:
      break;
  }
  return false;
}

// add functional groups to the elements of a frame; elements that are there are replaced
void addFunctionalGroups(CDicomDataSet& d, const CDicomDataSet& groups)
{
  foreach(const CDicomDataSet::Element& e, groups.elements()) {
    if(isHoistedGroup(e.tag) && e.items.isEmpty() == false) {
      foreach(const CDicomDataSet::Element& nested, e.items.first().elements()) {
        // (the text of the frame is the one of the image)
        if(nested.tag != DicomTag::SpecificCharacterSet)
          d.insert(nested);
      }
    } else {
      d.insert(e);
    }
  }
}

// the elements all frames of an image with functional groups have: those of the image
// without its functional groups, and the functional groups the frames share
CDicomDataSet sharedDataSet(const CDicomDataSet& d)
{
  CDicomDataSet result = d;
  result.remove(DicomTag::SharedFunctionalGroupsSequence);
  result.remove(DicomTag::PerFrameFunctionalGroupsSequence);
  const CDicomDataSet* shared = firstItem(d, DicomTag::SharedFunctionalGroupsSequence);
  if(shared != NULL)
    addFunctionalGroups(result, *shared);
  return result;
}

// the unit of the values of a frame as Units (0054,1001) of PET: the UCUM code of the
// first Real World Value Mapping, if it is one of the PET units (PS3.16 CID 84); empty otherwise
QByteArray unitsOfMapping(const CDicomDataSet& d)
{
  static const struct { const char* ucum; const char* units; } codes[] = {
    { "bq/ml", "BQML" }, { "{counts}", "CNTS" }, { "{counts}/s", "CPS" }, { "{propcounts}", "PROPCNTS" },
    { "{propcounts}/s", "PROPCPS" }, { "cm2", "CM2" }, { "cm2/ml", "CM2ML" }, { "%", "PCNT" },
    { "mg/min/ml", "MGMINML" }, { "umol/min/ml", "UMOLMINML" }, { "ml/min/g", "MLMING" }, { "ml/g", "MLG" },
    { "/cm", "1CM" }, { "umol/ml", "UMOLML" }, { "ml/min/ml", "MLMINML" }, { "ml/ml", "MLML" }, { "g/ml", "GML" },
  };

  const CDicomDataSet* mapping = firstItem(d, DicomTag::RealWorldValueMappingSequence);
  const CDicomDataSet* unit = (mapping != NULL) ? firstItem(*mapping, DicomTag::MeasurementUnitsCodeSequence) : NULL;
  if(unit == NULL || unit->text(DicomTag::CodingSchemeDesignator) != "UCUM")
    return QByteArray();

  // (litres are written "l" and "L")
  const QString code = unit->text(DicomTag::CodeValue).toLower();
  for(unsigned i=0; i < sizeof(codes) / sizeof(codes[0]); i++) {
    if(code == QLatin1String(codes[i].ucum))
      return QByteArray(codes[i].units);
  }
  return QByteArray();
}

// the first number of a private element: element xx of the block that the private creator
// reserves in the group. A number given as text (DS) has no value representation in
// implicit VR little endian (UN) and is read from its bytes.
bool privateNumber(const CDicomDataSet& d, quint32 group, const char* creator, quint32 element, double& number)
{
  for(quint32 block=0x10; block <= 0xFF; block++) {
    const quint32 reservation = (group << 16) | block;
    if(d.contains(reservation) == false || d.text(reservation) != QLatin1String(creator))
      continue;

    const CDicomDataSet::Element* e = d.find((group << 16) | (block << 8) | element);
    if(e == NULL)
      return false;
    if(e->vr == "UN" || e->vr == "OB") {
      QByteArray text = e->value;
      while(text.endsWith('\0') || text.endsWith(' '))
        text.chop(1);
      bool ok = false;
      number = text.split('\\').first().trimmed().toDouble(&ok);
      return ok && std::isfinite(number);
    }
    QList<double> values;
    if(d.numbers(e->tag, values) == false)
      return false;
    number = values.first();
    return true;
  }
  return false;
}

// PET images of Philips with their values in counts (Units CNTS) give the factors to
// other units with the private elements of the creator "Philips PET Private Group" in
// the group 7053: (7053,xx09), Activity Concentration Scale Factor, to Bq/ml, and
// (7053,xx00), SUV Scale Factor, to the SUV of the body weight (g/ml). The unit the
// values get with the factor, as Units (0054,1001); empty if the image has none.
QByteArray privateUnits(const CDicomDataSet& d, double& factor)
{
  static const char* const creator = "Philips PET Private Group";

  if(d.text(DicomTag::Units) != "CNTS")
    return QByteArray();
  if(privateNumber(d, 0x7053, creator, 0x09, factor) && factor > 0.0)
    return QByteArray("BQML");
  if(privateNumber(d, 0x7053, creator, 0x00, factor) && factor > 0.0)
    return QByteArray("GML");
  factor = 1.0;
  return QByteArray();
}

// DICOMDIR, the directory of a medium (PS3.10, PS3.3 annex F): a DICOM file with the
// records of the patients, studies, series and files of the medium
bool isMediaDirectory(const CDicomInstance& instance)
{
  const CDicomDataSet::Element* records = instance.dataSet().find(DicomTag::DirectoryRecordSequence);
  return (records != NULL && records->vr == "SQ") ||
         instance.metaInformation().text(DicomTag::MediaStorageSOPClassUID) == "1.2.840.10008.1.3.10";
}

// the entry of a directory with a name, whatever the case of its letters is: the names of
// a medium are upper case letters, which a copy of it does not always keep
QString entryOf(const QDir& directory, const QString& name)
{
  if(directory.exists(name))
    return name;
  foreach(const QString& entry, directory.entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot)) {
    if(entry.compare(name, Qt::CaseInsensitive) == 0)
      return entry;
  }
  return QString();
}

// the files the records of a DICOMDIR refer to with their Referenced File ID, whose
// values are the directories and the name of a file below the directory of the DICOMDIR.
// Records that are not in use are left out. missing: the files that do not exist
void mediaFiles(const CDicomInstance& instance, QList<QFileInfo>& files, QStringList& missing)
{
  const QDir root = QFileInfo(instance.fileName()).absoluteDir();
  const CDicomDataSet::Element* records = instance.dataSet().find(DicomTag::DirectoryRecordSequence);
  if(records == NULL)
    return;

  QSet<QString> known;
  foreach(const CDicomDataSet& record, records->items) {
    const QStringList components = record.texts(DicomTag::ReferencedFileID);
    if(components.isEmpty() || (record.hasNumbers(DicomTag::RecordInUseFlag) && record.number(DicomTag::RecordInUseFlag) == 0.0))
      continue;

    // (a name must not lead out of the directory of the medium)
    QDir directory = root;
    QString path;
    for(int i=0; i < components.size(); i++) {
      const QString& component = components[i];
      const bool valid = (component.isEmpty() == false && component != "." && component != ".." &&
                          component.contains(QChar('/')) == false && component.contains(QChar(':')) == false);
      const QString entry = valid ? entryOf(directory, component) : QString();
      if(entry.isEmpty()) {
        path.clear();
        break;
      }
      path = directory.filePath(entry);
      if(i + 1 < components.size())
        directory = QDir(path);
    }

    const QFileInfo file(path);
    if(path.isEmpty() || file.isFile() == false) {
      missing << components.join("/");
    } else if(known.contains(file.absoluteFilePath()) == false) {
      known.insert(file.absoluteFilePath());
      files << file;
    }
  }
}

struct LexicographicLess
{
  bool operator()(const QVector<double>& a, const QVector<double>& b) const
  {
    return std::lexicographical_compare(a.constBegin(), a.constEnd(), b.constBegin(), b.constEnd());
  }
};

//---------------------------------------------------------------------------------------------
// the section "DICOM" of the attributes

// longest value (bytes, with the items of a sequence) of an element of the section of the
// main attributes and of the attributes of a volume: every image has its own values of
// the latter until the volumes are known
const qint64 MaxMainValue = 1 << 20;
const qint64 MaxVolumeValue = 4096;
const qint64 MaxSliceValue = 256;

qint64 valueSize(const CDicomDataSet::Element& e)
{
  qint64 size = e.value.size();
  foreach(const CDicomDataSet& item, e.items) {
    foreach(const CDicomDataSet::Element& child, item.elements())
      size += valueSize(child);
  }
  return size;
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

// elements that are no part of the section: group lengths, the pixels with their overlays
// and curves, the character set the text is decoded with, and what the volumes give: the
// matrix, the stored values, their scaling, the position of an image and the place of a
// frame in a multi-frame image
bool CDicomSeries::isLayoutElement(quint32 tag)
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
    // the frames of a multi-frame image: their order, their positions and their scaling
    case 0x00540010:   // Energy Window Vector
    case 0x00540020:   // Detector Vector
    case 0x00540030:   // Phase Vector
    case 0x00540050:   // Rotation Vector
    case 0x00540060:   // R-R Interval Vector
    case 0x00540070:   // Time Slot Vector
    case DicomTag::SliceVector:
    case 0x00540090:   // Angular View Vector
    case 0x00540100:   // Time Slice Vector
    case 0x00209056:   // Stack ID
    case DicomTag::InStackPositionNumber:
    case DicomTag::DimensionIndexValues:
    case 0x00209221:   // Dimension Organization Sequence
    case DicomTag::DimensionIndexSequence:
    case 0x00209311:   // Dimension Organization Type
    case DicomTag::GridFrameOffsetVector:
    case DicomTag::DoseGridScaling:
      return true;
    default:
      break;
  }
  return false;
}

double CDicomSeries::meanTime(double duration, double halfLife)
{
  if(halfLife > 0.0 && duration > 0.0) {
    const double x = std::log(2.0) * duration / halfLife;
    if(x > 1e-9)
      return duration / x * std::log(x / (1.0 - std::exp(-x)));
  }
  return duration / 2.0;
}

CDicomSeries::Image::Image()
  : frame(0), seriesNumber(0), encapsulated(false), decodable(true), pixelLength(0), complete(true), pixelTag(0), rows(0), columns(0), samples(1),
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

QString CDicomSeries::nameOf(const Image& image)
{
  QString name = baseName(image.fileName);
  if(image.numberOfFrames > 1)
    name += QString(" (frame %1)").arg(image.frame + 1);
  return name;
}

// the elements of an image of a file: those of the data set, or of a frame of a
// multi-frame image with functional groups (see CDicomSeries.h)
CDicomDataSet CDicomSeries::imageDataSet(const CDicomInstance& instance, int frame)
{
  const CDicomDataSet& d = instance.dataSet();
  if(hasFunctionalGroups(d) == false)
    return d;

  CDicomDataSet result = sharedDataSet(d);
  const CDicomDataSet::Element* perFrame = d.find(DicomTag::PerFrameFunctionalGroupsSequence);
  if(perFrame != NULL && frame >= 0 && frame < perFrame->items.size())
    addFunctionalGroups(result, perFrame->items[frame]);
  return result;
}

// what the elements of an image tell about its position, its scaling, its times and what
// tells the volumes apart
void CDicomSeries::describeImage(const CDicomDataSet& d, Image& image)
{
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
  // the dose of RT Dose
  if(d.hasNumbers(DicomTag::RescaleSlope) == false && d.number(DicomTag::DoseGridScaling, 0.0) > 0.0)
    image.slope = d.number(DicomTag::DoseGridScaling);
  // counts of Philips in the unit of their private factor
  double factor = 1.0;
  image.units = privateUnits(d, factor);
  if(image.units.isEmpty() == false) {
    image.slope *= factor;
    image.intercept *= factor;
  }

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
  const CDicomDataSet* radiopharmaceutical = firstItem(d, DicomTag::RadiopharmaceuticalInformationSequence);
  if(radiopharmaceutical != NULL)
    image.halfLife = radiopharmaceutical->number(DicomTag::RadionuclideHalfLife, 0.0);
}

// what a file tells about its images: its image, or the frames of a multi-frame image,
// each with its elements (see CDicomSeries.h). all: every frame, otherwise only the
// first one. An image that cannot be a slice of a volume is described once, with the reason.
// false if the file holds no image
bool CDicomSeries::describe(const CDicomInstance& instance, QList<Image>& images, QList<CDicomDataSet>& dataSets, bool all)
{
  const CDicomDataSet& d = instance.dataSet();

  images.clear();
  dataSets.clear();
  if(instance.pixelTag() == 0)
    return false;

  // what all images of the file share
  Image file;
  file.fileName = instance.fileName();
  file.seriesInstanceUID = d.text(DicomTag::SeriesInstanceUID);
  file.sopClassUID = d.text(DicomTag::SOPClassUID);
  file.modality = d.text(DicomTag::Modality);
  file.description = d.text(DicomTag::SeriesDescription);
  file.seriesNumber = static_cast<int>(d.number(DicomTag::SeriesNumber, 0.0));
  file.transferSyntax = instance.transferSyntax().name;
  file.encapsulated = (instance.pixelLength() < 0);
  file.pixelLength = instance.pixelLength();
  file.pixelTag = instance.pixelTag();
  // (compressed pixel data is Pixel Data, the frames of the floating point elements are not compressed)
  file.decodable = file.encapsulated == false ||
                   (instance.transferSyntax().decodable && file.pixelTag == DicomTag::PixelData);
  // (the size of a deflated data set is known when it is read)
  if(file.encapsulated)
    file.complete = instance.hasAllFragments();
  else
    file.complete = instance.transferSyntax().deflated ||
                    QFileInfo(instance.fileName()).size() >= instance.pixelOffset() + instance.pixelLength();

  file.rows = static_cast<int>(d.number(DicomTag::Rows, 0.0));
  file.columns = static_cast<int>(d.number(DicomTag::Columns, 0.0));
  file.samples = static_cast<int>(d.number(DicomTag::SamplesPerPixel, 1.0));
  file.numberOfFrames = qMax(1, static_cast<int>(d.number(DicomTag::NumberOfFrames, 1.0)));
  file.photometric = d.text(DicomTag::PhotometricInterpretation);
  file.bitsAllocated = static_cast<int>(d.number(DicomTag::BitsAllocated, 0.0));
  file.bitsStored = static_cast<int>(d.number(DicomTag::BitsStored, file.bitsAllocated));
  file.highBit = static_cast<int>(d.number(DicomTag::HighBit, file.bitsStored - 1));
  file.isSigned = (d.number(DicomTag::PixelRepresentation, 0.0) == 1.0);

  const int frames = file.numberOfFrames;
  const bool groups = hasFunctionalGroups(d);
  const bool nm = groups == false && (file.sopClassUID == NuclearMedicineImageStorage || file.modality == "NM") &&
                  (frames > 1 || d.hasNumbers(DicomTag::ImagePositionPatient, 3) == false);
  const bool dose = groups == false && nm == false && frames > 1 && d.contains(DicomTag::GridFrameOffsetVector);

  // the frames that are described: an image whose pixel data cannot hold its frames or
  // cannot be read is not read anyway
  const qint64 frameBytes = static_cast<qint64>(qMax(0, file.rows)) * qMax(0, file.columns) *
                            CMedIOVolume::bytesPerVoxel(storedType(file.pixelTag, file.bitsAllocated, file.isSigned));
  int count = all ? frames : 1;
  bool hasFrames = (frameBytes > 0);
  if(file.encapsulated) {
    // compressed frames: the fragments of every frame
    hasFrames = hasFrames && file.decodable && file.complete;
    if(file.decodable && file.complete && instance.hasFrames(frames, &file.pixelProblem) == false)
      hasFrames = false;
  } else if(hasFrames) {
    hasFrames = (file.pixelLength / frameBytes >= count);
  }
  if(count > 1 && hasFrames == false)
    count = 1;

  QString problem;
  double direction[3] = { 0.0, 0.0, 0.0 };   // from slice to slice of an NM image, from offset to offset of RT Dose
  QList<double> sliceVector, offsets;
  QVector<bool> stackIndex;                  // the Dimension Index Values that are the position in the stack
  const CDicomDataSet::Element* perFrame = d.find(DicomTag::PerFrameFunctionalGroupsSequence);
  CDicomDataSet shared;
  Image first = file;                        // without functional groups: what the frames share

  if(groups) {
    shared = sharedDataSet(d);
    if(perFrame != NULL && perFrame->items.size() < frames)
      problem = QString("has the functional groups of %1 of its %2 frames").arg(perFrame->items.size()).arg(frames);
    else if(perFrame == NULL && frames > 1)
      problem = QString("has no functional groups of its %1 frames, which give their positions").arg(frames);

    const CDicomDataSet::Element* dimensions = d.find(DicomTag::DimensionIndexSequence);
    if(dimensions != NULL) {
      foreach(const CDicomDataSet& dimension, dimensions->items) {
        const quint32 pointer = static_cast<quint32>(dimension.number(DicomTag::DimensionIndexPointer, 0.0));
        stackIndex.append(pointer == DicomTag::InStackPositionNumber || pointer == DicomTag::ImagePositionPatient);
      }
    }
  } else {
    describeImage(d, first);
  }

  if(nm) {
    // a tomographic NM image: the first slice is where the detector information says, the
    // other ones follow along its normal
    const QString type = d.texts(DicomTag::ImageType).value(2);
    const CDicomDataSet* detector = firstItem(d, DicomTag::DetectorInformationSequence);
    QList<double> position, orientation;
    double spacing = d.number(DicomTag::SpacingBetweenSlices, 0.0);
    if(spacing == 0.0)
      spacing = std::fabs(d.number(DicomTag::SliceThickness, 0.0));
    d.numbers(DicomTag::SliceVector, sliceVector);

    first.hasPosition = first.hasOrientation = false;
    if(type != "RECON TOMO" && type != "RECON GATED TOMO") {
      problem = QString("is an NM image of the type %1, whose frames are no slices of a volume: of the NM images only "
                        "reconstructed tomographic ones (RECON TOMO, RECON GATED TOMO) are read")
                .arg(type.isEmpty() ? QString("unknown") : type);
    } else if(detector == NULL || detector->numbers(DicomTag::ImagePositionPatient, position) == false || position.size() < 3 ||
              detector->numbers(DicomTag::ImageOrientationPatient, orientation) == false || orientation.size() < 6) {
      problem = "has no Image Position (Patient) and Image Orientation (Patient) in its Detector Information Sequence";
    } else if(frames > 1 && sliceVector.size() < frames) {
      problem = QString("has no Slice Vector with the slices of its %1 frames").arg(frames);
    } else if(frames > 1 && spacing == 0.0) {
      problem = "has no Spacing Between Slices";
    } else {
      first.hasPosition = first.hasOrientation = true;
      for(int i=0; i < 3; i++)
        first.position[i] = position[i];
      for(int i=0; i < 6; i++)
        first.orientation[i] = orientation[i];
      const double* o = first.orientation;
      direction[0] = spacing * (o[1] * o[5] - o[2] * o[4]);
      direction[1] = spacing * (o[2] * o[3] - o[0] * o[5]);
      direction[2] = spacing * (o[0] * o[4] - o[1] * o[3]);
      first.thickness = std::fabs(spacing);
    }
  } else if(dose && first.hasPosition && first.hasOrientation) {
    // RT Dose: the planes at their offsets (PS3.3 C.8.8.3.2), from the first one along the
    // normal, or given as the z coordinates of axial planes
    const double* o = first.orientation;
    const double normal[3] = { o[1] * o[5] - o[2] * o[4], o[2] * o[3] - o[0] * o[5], o[0] * o[4] - o[1] * o[3] };
    d.numbers(DicomTag::GridFrameOffsetVector, offsets);
    if(offsets.size() < frames) {
      problem = QString("has no Grid Frame Offset Vector with the offsets of its %1 frames").arg(frames);
    } else if(offsets.first() == 0.0) {
      for(int i=0; i < 3; i++)
        direction[i] = normal[i];
    } else if(std::fabs(std::fabs(normal[2]) - 1.0) <= SameDirection) {
      direction[2] = 1.0;
    } else {
      problem = "has a Grid Frame Offset Vector that does not start with 0: it gives the z coordinates of axial planes, "
                "which the planes of the image are not";
    }
  } else if(groups == false && nm == false && dose == false && frames > 1) {
    problem = QString("is a multi-frame image (%1 frames) whose frames have no positions: of the multi-frame images those "
                      "with functional groups (Enhanced PET, MR and CT, ...), reconstructed tomographic NM images and RT "
                      "Dose are read").arg(frames);
  }
  if(problem.isEmpty() == false)
    count = 1;

  for(int f=0; f < count; f++) {
    Image image = first;
    CDicomDataSet elements = groups ? shared : d;
    image.frame = f;
    image.problem = problem;

    if(groups) {
      if(perFrame != NULL && f < perFrame->items.size())
        addFunctionalGroups(elements, perFrame->items[f]);
      describeImage(elements, image);

      // the times of the frame
      qint64 ms = 0;
      if(dateTime(elements.text(DicomTag::FrameAcquisitionDateTime), ms) ||
         dateTime(elements.text(DicomTag::FrameReferenceDateTime), ms)) {
        image.hasKey[Image::AcquisitionTime] = true;
        image.key[Image::AcquisitionTime] = static_cast<double>(ms);
      }
      if(image.hasKey[Image::TemporalPosition] == false && elements.hasNumbers(DicomTag::TemporalPositionIndex)) {
        image.hasKey[Image::TemporalPosition] = true;
        image.key[Image::TemporalPosition] = elements.number(DicomTag::TemporalPositionIndex);
      }
      if(image.hasDuration == false && elements.hasNumbers(DicomTag::FrameAcquisitionDuration) &&
         elements.number(DicomTag::FrameAcquisitionDuration) >= 0.0) {
        image.hasDuration = true;
        image.duration = elements.number(DicomTag::FrameAcquisitionDuration);
      }

      // without a pixel value transformation: the real world values
      const CDicomDataSet* mapping = firstItem(elements, DicomTag::RealWorldValueMappingSequence);
      if(elements.hasNumbers(DicomTag::RescaleSlope) == false && elements.hasNumbers(DicomTag::RescaleIntercept) == false &&
         mapping != NULL && mapping->number(DicomTag::RealWorldValueSlope, 0.0) != 0.0) {
        image.slope = mapping->number(DicomTag::RealWorldValueSlope);
        image.intercept = mapping->number(DicomTag::RealWorldValueIntercept, 0.0);
      }

      QList<double> indexValues;
      if(elements.numbers(DicomTag::DimensionIndexValues, indexValues) && indexValues.size() == stackIndex.size()) {
        for(int i=0; i < indexValues.size(); i++) {
          if(stackIndex[i] == false)
            image.dimensionIndex.append(indexValues[i]);
        }
      }
    } else if(nm && problem.isEmpty()) {
      const double slice = (f < sliceVector.size()) ? sliceVector[f] : 1.0;
      for(int i=0; i < 3; i++)
        image.position[i] = first.position[i] + (slice - 1.0) * direction[i];
      // (the frames follow the vectors of the Frame Increment Pointer)
      if(frames > 1)
        image.hasKey[Image::FrameNumber] = true;
    } else if(dose && problem.isEmpty() && f < offsets.size()) {
      for(int i=0; i < 3; i++)
        image.position[i] = first.position[i] + (offsets[f] - offsets.first()) * direction[i];
    }

    images.append(image);
    dataSets.append(elements);
  }

  return true;
}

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

// add the images of a file to those of their series, whose common elements are kept with common
void CDicomSeries::append(QList<Image>& found, CDicomDataSet* common, QList<Image>& images, const QList<CDicomDataSet>& dataSets)
{
  for(int i=0; i < images.size(); i++) {
    // (the number of the frame in the series)
    if(images[i].hasKey[Image::FrameNumber])
      images[i].key[Image::FrameNumber] = found.size();
    if(common != NULL)
      merge(*common, found, images[i], dataSets[i]);
    found.append(images[i]);
  }
}

// the images of a series: of the files of a directory, of the directory of a file, or of the
// files a DICOMDIR refers to (the DICOMDIR given, or the one of a directory that holds no
// images itself). With series: all series found, without choosing one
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
  bool all = false;      // the images of every series are looked at, not only those of the series of the file given
  QString media;         // the DICOMDIR whose files are looked at
  QFileInfoList candidates;
  QStringList missing;
  QMap<QString, CDicomDataSet> commons;   // of every series
  QMap<QString, QList<Image> > found;
  QList<Image> described;
  QList<CDicomDataSet> dataSets;

  if(info.isDir()) {
    directory = QDir(path);
    all = true;
    candidates = directory.entryInfoList(QDir::Files, QDir::Name);
  } else if(info.isFile()) {
    CDicomInstance instance;
    if(instance.read(path) == false) {
      error = QString("%1: %2").arg(path, instance.error());
      return false;
    }
    if(isMediaDirectory(instance)) {
      all = true;
      media = path;
      mediaFiles(instance, candidates, missing);
    } else {
      if(describe(instance, described, dataSets, series == NULL) == false) {
        error = QString("%1 holds no image").arg(path);
        return false;
      }
      if(seriesInstanceUID.isEmpty() == false && seriesInstanceUID != described.first().seriesInstanceUID) {
        error = QString("%1 does not belong to the series %2").arg(path, seriesInstanceUID);
        return false;
      }
      seriesInstanceUID = described.first().seriesInstanceUID;
      // (a file without Series Instance UID is a series of its own)
      single = seriesInstanceUID.isEmpty();
      if(single)
        append(found[QString()], &commons[QString()], described, dataSets);
      else
        candidates = info.dir().entryInfoList(QDir::Files, QDir::Name);
    }
    directory = info.dir();
  } else {
    error = QString("%1: no such file or directory").arg(path);
    return false;
  }

  QStringList unreadable;
  for(int pass=0; pass < 2; pass++) {
    if(pass == 1) {
      // a directory without images: those of its DICOMDIR
      const QFileInfoList names = directory.entryInfoList(QStringList() << "DICOMDIR", QDir::Files, QDir::Name);
      CDicomInstance instance;
      if(found.isEmpty() == false || info.isDir() == false || names.isEmpty() ||
         instance.read(names.first().filePath()) == false || isMediaDirectory(instance) == false)
        break;
      media = names.first().filePath();
      candidates.clear();
      mediaFiles(instance, candidates, missing);
    }

    // a series must not be read without files of the medium, which can be images of it
    if(missing.isEmpty() == false && series == NULL) {
      error = QString("%1 refers to %2 files that do not exist (%3%4)").arg(media).arg(missing.size())
              .arg(missing.first(), missing.size() > 1 ? ", ..." : "");
      return false;
    }

    foreach(const QFileInfo& file, candidates) {
      bool prefix = false;
      if(CDicomInstance::isDicomFile(file.filePath(), &prefix) == false)
        continue;
      CDicomInstance instance;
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
      if(describe(instance, described, dataSets, series == NULL) &&
         (all || described.first().seriesInstanceUID == seriesInstanceUID)) {
        const QString uid = described.first().seriesInstanceUID;
        const bool wanted = (common != NULL && (seriesInstanceUID.isEmpty() || uid == seriesInstanceUID));
        append(found[uid], wanted ? &commons[uid] : NULL, described, dataSets);
      }
    }
  }
  if(missing.isEmpty() == false)
    W("%s refers to %d files that do not exist (%s, ...)", media.toLocal8Bit().constData(), missing.size(),
      missing.first().toLocal8Bit().constData());
  if(unreadable.isEmpty() == false)
    W("%d DICOM files of %s cannot be read and are left out (%s, ...)", unreadable.size(),
      (media.isEmpty() ? directory.path() : media).toLocal8Bit().constData(), unreadable.first().toLocal8Bit().constData());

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
    // (the frames of a multi-frame image are images)
    i.images = 0;
    foreach(const Image& image, it.value())
      i.images += (image.frame == 0) ? image.numberOfFrames : 0;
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
    const qint64 pixelBytes = static_cast<qint64>(image.rows) * image.columns * CMedIOVolume::bytesPerVoxel(type) *
                              image.numberOfFrames;

    if(image.samples != 1 || (image.photometric.isEmpty() == false && image.photometric.startsWith("MONOCHROME") == false))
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
    else if(image.decodable == false)
      error = QString("the pixel data of %1 is compressed (%2), which is not supported").arg(name, image.transferSyntax);
    else if(image.encapsulated == false && image.pixelLength < pixelBytes)
      error = QString("%1 has pixel data of %2 bytes instead of %3").arg(name).arg(image.pixelLength).arg(pixelBytes);
    else if(image.complete == false)
      error = QString("%1 ends within its pixel data").arg(name);
    else if(image.pixelProblem.isEmpty() == false)
      error = QString("%1 %2").arg(name, image.pixelProblem);
    else if(image.problem.isEmpty() == false)
      error = QString("%1 %2").arg(name, image.problem);
    else if(image.hasPosition == false || image.hasOrientation == false)
      error = QString("%1 has no Image Position (Patient) and Image Orientation (Patient)").arg(nameOf(image));
    else if(image.hasSpacing == false)
      error = QString("%1 has no Pixel Spacing").arg(nameOf(image));
    else if(image.rows != first.rows || image.columns != first.columns || image.pixelTag != first.pixelTag ||
            image.bitsAllocated != first.bitsAllocated || image.bitsStored != first.bitsStored ||
            image.highBit != first.highBit || image.isSigned != first.isSigned)
      error = QString("the images of the series differ in their matrix size or number format (%1 and %2)")
              .arg(baseName(first.fileName), name);
    else if(image.units != first.units)
      error = QString("the images of the series differ in the private scale factors of their values (%1 and %2)")
              .arg(nameOf(first), nameOf(image));
    else if(std::fabs(image.spacing[0] - first.spacing[0]) > 1e-6 * first.spacing[0] ||
            std::fabs(image.spacing[1] - first.spacing[1]) > 1e-6 * first.spacing[1])
      error = QString("the images of the series differ in their Pixel Spacing (%1 and %2)").arg(nameOf(first), nameOf(image));
    else {
      for(int i=0; i < 6; i++) {
        if(std::fabs(image.orientation[i] - first.orientation[i]) > SameDirection)
          error = QString("the images of the series differ in their Image Orientation (Patient) (%1 and %2)")
                  .arg(nameOf(first), nameOf(image));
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
    // the Dimension Index Values of the frames as numbers in their order
    bool indexed = (m_images.first().dimensionIndex.isEmpty() == false);
    QList<QVector<double> > indices;
    foreach(const Image& image, m_images) {
      indexed = indexed && (image.dimensionIndex.size() == m_images.first().dimensionIndex.size());
      indices.append(image.dimensionIndex);
    }
    if(indexed) {
      std::sort(indices.begin(), indices.end(), LexicographicLess());
      for(int i=0; i < m_images.size(); i++) {
        m_images[i].hasKey[Image::DimensionIndex] = true;
        m_images[i].key[Image::DimensionIndex] = static_cast<double>(
          std::lower_bound(indices.begin(), indices.end(), m_images[i].dimensionIndex, LexicographicLess()) - indices.begin());
      }
    }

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
                      "Acquisition Number, Instance Number or Dimension Index Values that differ between them").arg(volumes);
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
                .arg(nameOf(image)).arg(k + 1).arg(slices).arg(std::sqrt(d2)).arg(length);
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

      // Slices with acquisition times of their own tell when they started: the volume
      // lasts from the first start to the last end. (Their Frame Reference Time need not
      // be the middle of their acquisition, e.g. if it is weighted with the decay.)
      bool differ = false;
      double began = 0.0, ended = 0.0;   // ms
      for(int k=0; k < volume.images.size() && acquisitionTimes; k++) {
        const Image& image = m_images[volume.images[k]];
        const double acquisition = image.key[Image::AcquisitionTime];
        differ = differ || acquisition != first.key[Image::AcquisitionTime];
        if(k == 0 || acquisition < began)
          began = acquisition;
        if(k == 0 || acquisition + image.duration > ended)
          ended = acquisition + image.duration;
      }
      if(acquisitionTimes && differ && ended > began)
        volume.duration = (ended - began) / 1000.0;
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

// the attributes of the series and of its volumes: those of their first slices, the
// attributes of a volume without those its slices differ in
bool CDicomSeries::setAttributes(QString& error)
{
  CDicomInstance instance;   // of the file read last: a multi-frame image holds the first slices of several volumes
  QString current;
  for(int v=0; v < m_volumes.size(); v++) {
    const Image& image = m_images[m_volumes[v].images.first()];
    if(image.fileName != current) {
      current.clear();
      if(instance.read(image.fileName) == false) {
        error = QString("%1: %2").arg(image.fileName, instance.error());
        return false;
      }
      current = image.fileName;
    }
    CDicomDataSet d = imageDataSet(instance, image.frame);
    m_volumes[v].attributes = attributesOf(d, CMedIOHeaderDictionary::FrameHeader);
    if(v > 0)
      continue;

    // the acquisition of a volume whose slices were acquired at times of their own
    // (continuous bed motion) started with its first one, which need not be its first slice
    const Image* earliest = &image;
    foreach(int index, m_volumes[v].images) {
      const Image& other = m_images[index];
      if(other.hasKey[Image::AcquisitionTime] == false || image.hasKey[Image::AcquisitionTime] == false) {
        earliest = &image;
        break;
      }
      if(other.key[Image::AcquisitionTime] < earliest->key[Image::AcquisitionTime])
        earliest = &other;
    }
    if(earliest != &image) {
      const quint32 acquisition[] = { DicomTag::AcquisitionDate, DicomTag::AcquisitionTime, DicomTag::AcquisitionDateTime };
      for(unsigned i=0; i < sizeof(acquisition) / sizeof(acquisition[0]); i++) {
        const CDicomDataSet::Element* e = earliest->varying.find(acquisition[i]);
        if(e != NULL)
          d.insert(*e);
      }
    }

    // the date and time of the acquisition, which older images give as date and as time,
    // and the frames of an image that has none with their own one
    if(d.contains(DicomTag::AcquisitionDateTime) == false) {
      const QByteArray value = dateTimeValue(d, d.text(DicomTag::AcquisitionDate), d.text(DicomTag::AcquisitionTime));
      if(value.isEmpty() == false)
        d.insert(CDicomDataSet::Element(DicomTag::AcquisitionDateTime, "DT", value));
    }
    const CDicomDataSet::Element* frameTime = d.find(DicomTag::FrameAcquisitionDateTime);
    qint64 ms = 0;
    if(d.contains(DicomTag::AcquisitionDateTime) == false && frameTime != NULL && dateTime(d.text(frameTime->tag), ms))
      d.insert(CDicomDataSet::Element(DicomTag::AcquisitionDateTime, "DT", frameTime->value));

    // the unit of an image that gives it with its real world values
    if(hasFunctionalGroups(instance.dataSet()) && d.text(DicomTag::Units).isEmpty()) {
      const QByteArray units = unitsOfMapping(d);
      if(units.isEmpty() == false)
        d.insert(CDicomDataSet::Element(DicomTag::Units, "CS", units));
    }

    // the unit of values scaled with a private factor
    if(image.units.isEmpty() == false)
      d.insert(CDicomDataSet::Element(DicomTag::Units, "CS", image.units));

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

    // the corrections an Enhanced PET image tells with elements of its own
    setCorrections(d);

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

    // the elements that are not the same in the images of the volume: every slice with
    // its own ones and its position, if there are any (the slices of an acquisition
    // with continuous bed motion have times and factors of their own)
    QJsonArray slices;
    bool differ = false;
    for(int i=0; i < images.size(); i++) {
      const Image& image = m_images[images[i]];
      CDicomDataSet own = image.varying;
      foreach(const CDicomDataSet::Element& e, own.elements()) {
        if(shared.contains(e.tag) || valueSize(e) > MaxSliceValue)
          own.remove(e.tag);
      }
      QJsonObject slice = attributesOf(own, CMedIOHeaderDictionary::FrameHeader);
      // (an attribute of the frame is one of all of its slices)
      foreach(const QString& key, slice.keys())
        m_volumes[v].attributes.remove(key);
      const QJsonObject elements = sectionOf(own, false);
      if(elements.isEmpty() == false)
        slice[sectionKey] = elements;
      differ = differ || slice.isEmpty() == false;
      slice[QLatin1String(SlicePositionKey)] = QJsonArray() << image.position[0] << image.position[1] << image.position[2];
      slices.append(slice);
    }
    if(differ)
      m_volumes[v].attributes[QLatin1String(SlicesKey)] = slices;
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
  QSet<QString> known;
  foreach(const Volume& volume, m_volumes) {
    foreach(int i, volume.images) {
      if(known.contains(m_images[i].fileName) == false) {
        known.insert(m_images[i].fileName);
        names << m_images[i].fileName;
      }
    }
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
  CDicomInstance instance;   // of the file read last: a multi-frame image holds several slices
  QString current;
  QByteArray inflated;       // the frames of a deflated multi-frame image, which is inflated as a whole
  bool hasInflated = false;
  for(int k=0; k < slices && result; k++) {
    const Image& image = m_images[volume.images[k]];
    const qint64 offset = image.frame * voxels * bytes;
    QByteArray pixels;
    bool ok = true;
    if(image.fileName != current) {
      current.clear();
      inflated.clear();
      hasInflated = false;
      ok = instance.read(image.fileName);
      if(ok)
        current = image.fileName;
    }
    if(ok && image.encapsulated) {
      // a compressed frame
      ok = instance.readFrame(image.frame, image.numberOfFrames, image.rows, image.columns, bytes, pixels);
    } else if(ok && instance.transferSyntax().deflated && image.numberOfFrames > 1) {
      if(hasInflated == false)
        hasInflated = ok = instance.readPixelData(inflated, bytes);
      if(ok)
        pixels = inflated.mid(static_cast<int>(offset), static_cast<int>(voxels * bytes));
    } else if(ok) {
      ok = instance.readPixelData(pixels, bytes, offset, voxels * bytes);
    }

    if(ok == false) {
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
