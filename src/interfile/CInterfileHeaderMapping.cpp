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

//! @file CInterfileHeaderMapping.cpp
//! @brief private: the format independent header attributes of Interfile headers
//!        (see CInterfileHeaderMapping.h)

#include "CInterfileHeaderMapping.h"
#include "CInterfileKeys.h"
#include "CMedIOHeaderMapping.h"

#include <QDate>
#include <QDateTime>
#include <QJsonArray>
#include <QRegularExpression>
#include <QStringList>
#include <QTime>
#include <QVector>

#include <cmath>

namespace InterfileMapping {

namespace {

// the name of the section of the native keys
const char* const SectionName = "Interfile";

// a source of keys: the keys [begin, end) of a header
struct Source
{
  const CInterfileKeys* keys;
  int begin;
  int end;
};

// the value of the first of the keys (normalized names, without indices) in the
// sources, in the order of the sources; null if none is given with a value
QString lookup(const QList<Source>& sources, const QStringList& names, QString* foundName = NULL)
{
  foreach(const Source& source, sources)
  {
    foreach(const QString& name, names)
    {
      for(int i = source.begin; i < source.end; i++)
      {
        const CInterfileKey& key = source.keys->at(i);
        if(key.comment == false && key.name == name && key.value.isEmpty() == false)
        {
          if(foundName)
            *foundName = key.name;
          return key.value;
        }
      }
    }
  }

  return QString();
}

// the value of the first key whose name starts with one of the prefixes (e.g. "study
// date" for "study date (yyyy:mm:dd)"), with the name of that key
QString lookupPrefix(const QList<Source>& sources, const QStringList& prefixes, QString* foundName)
{
  foreach(const Source& source, sources)
  {
    foreach(const QString& prefix, prefixes)
    {
      for(int i = source.begin; i < source.end; i++)
      {
        const CInterfileKey& key = source.keys->at(i);
        if(key.comment == false && key.value.isEmpty() == false &&
           (key.name == prefix || key.name.startsWith(prefix + " (")))
        {
          *foundName = key.name;
          return key.value;
        }
      }
    }
  }

  return QString();
}

bool toNumber(const QString& value, double* number)
{
  return CInterfileKeys::toDouble(value, number) && std::isfinite(*number);
}

void putString(QJsonObject& json, const char* key, const QString& value)
{
  const QString text = value.trimmed();
  if(text.isEmpty() == false)
    json[QString::fromLatin1(key)] = text;
}

void putNumber(QJsonObject& json, const char* key, const QString& value, double factor = 1.0)
{
  double number = 0.0;
  if(value.isEmpty() == false && toNumber(value, &number))
    json[QString::fromLatin1(key)] = number * factor;
}

// the time zone given in the name of a key, e.g. "study time (hh:mm:ss gmt+00:00)":
// true and the offset from UTC (s) if there is one
bool zoneOfName(const QString& name, int* offset)
{
  static const QRegularExpression expression("gmt\\s*([+-])(\\d{1,2}):?(\\d{2})");
  const QRegularExpressionMatch match = expression.match(name);
  if(match.hasMatch() == false)
    return false;

  *offset = (match.captured(2).toInt() * 3600 + match.captured(3).toInt() * 60) * (match.captured(1) == "-" ? -1 : 1);
  return true;
}

QDate dateOf(const QString& value)
{
  // Interfile writes dates as yyyy:mm:dd
  const QStringList parts = value.trimmed().split(QRegularExpression("[:\\-/.]"));
  if(parts.size() != 3)
    return QDate();

  return QDate(parts[0].toInt(), parts[1].toInt(), parts[2].toInt());
}

QTime timeOf(const QString& value)
{
  const QStringList parts = value.trimmed().split(':');
  if(parts.size() < 2 || parts.size() > 3)
    return QTime();

  double seconds = 0.0;
  if(parts.size() == 3 && toNumber(parts[2], &seconds) == false)
    return QTime();

  return QTime(parts[0].toInt(), parts[1].toInt(), int(seconds), int(std::floor((seconds - std::floor(seconds)) * 1000.0 + 0.5)) % 1000);
}

// date and time as DICOM date time (ISO 8601): with the zone of the name of the time
// key (Siemens: GMT+00:00), otherwise without zone
QString dateTime(const QList<Source>& sources, const QString& dateKey, const QString& timeKey)
{
  QString dateName;
  QString timeName;
  const QDate date = dateOf(lookupPrefix(sources, QStringList() << dateKey, &dateName));
  const QTime time = timeOf(lookupPrefix(sources, QStringList() << timeKey, &timeName));
  if(date.isValid() == false || time.isValid() == false)
    return QString();

  QString text = date.toString("yyyy-MM-dd") + "T" + time.toString(time.msec() ? "hh:mm:ss.zzz" : "hh:mm:ss");
  int offset = 0;
  if(zoneOfName(timeName, &offset))
  {
    if(offset == 0)
      text += "Z";
    else
      text += QString("%1%2:%3").arg(offset < 0 ? '-' : '+').arg(std::abs(offset) / 3600, 2, 10, QChar('0'))
                                .arg(std::abs(offset) % 3600 / 60, 2, 10, QChar('0'));
  }

  return text;
}

// PMOD writes times as milliseconds since 1970 (UTC)
QString unixTime(const QString& value)
{
  double ms = 0.0;
  if(value.isEmpty() || toNumber(value, &ms) == false || ms <= 0.0)
    return QString();

  return QDateTime::fromMSecsSinceEpoch(qint64(ms), Qt::UTC).toString(Qt::ISODate);
}

// DICOM Patient Position of the Siemens (DICOM terms) or STIR (head_in/feet_in,
// supine/prone) keys
QString patientPosition(const QList<Source>& sources)
{
  const QString orientation = lookup(sources, QStringList() << "patient orientation").trimmed();
  static const QStringList dicom = QStringList() << "HFS" << "FFS" << "HFP" << "FFP" << "HFDR" << "HFDL" << "FFDR"
                                                 << "FFDL";
  if(dicom.contains(orientation.toUpper()))
    return orientation.toUpper();

  const QString rotation = lookup(sources, QStringList() << "patient rotation").trimmed().toLower();
  QString position;
  if(orientation.toLower() == "head_in")
    position = "HF";
  else if(orientation.toLower() == "feet_in")
    position = "FF";
  if(position.isEmpty() == false && (rotation == "supine" || rotation == "prone"))
    return position + (rotation == "supine" ? "S" : "P");

  return QString();
}

// the instant of a DICOM date time (ISO 8601) in ms since 1970, and whether it has a
// time zone (without one: the digits taken as UTC, to compare times without zone)
bool instantOf(const QString& value, qint64* ms, bool* zone)
{
  const QString text = value.trimmed();
  if(text.size() < 19)
    return false;

  *zone = text.endsWith('Z') || QRegularExpression("[+-]\\d\\d:?\\d\\d$").match(text.mid(19)).hasMatch();
  QDateTime dateTime = QDateTime::fromString(text, Qt::ISODateWithMs);
  if(dateTime.isValid() == false)
    dateTime = QDateTime::fromString(text, Qt::ISODate);
  if(dateTime.isValid() == false)
    return false;
  if(*zone == false)
    dateTime.setTimeSpec(Qt::UTC);

  *ms = dateTime.toMSecsSinceEpoch();
  return true;
}

// true if two date times are the same time: both with or both without a time zone, and
// less than a second apart (the headers give whole seconds)
bool sameTime(const QString& first, const QString& second)
{
  qint64 a = 0;
  qint64 b = 0;
  bool zoneA = false;
  bool zoneB = false;
  return instantOf(first, &a, &zoneA) && instantOf(second, &b, &zoneB) && zoneA == zoneB && qAbs(a - b) < 1000;
}

// the corrections of DICOM Corrected Image (0028,0051) and the entries of "applied
// corrections" libmedio writes for them. The first six are in the order of the DICOM
// series of Siemens reconstructions.
const struct { const char* term; const char* entry; } corrections[] = {
  { "NORM", "normalization" },
  { "DTIM", "deadtime" },
  { "ATTN", "attenuation correction" },
  { "SCAT", "scatter correction" },
  { "DECY", "decay correction" },
  { "RAN", "randoms correction" },
  { "MOTN", "gantry motion correction" },
  { "PMOT", "patient motion correction" },
  { "CLN", "count loss normalization" },
  { "RADL", "radial sampling correction" },
  { "DCAL", "dose calibration" },
};
const int correctionCount = sizeof(corrections) / sizeof(corrections[0]);

// the DICOM term of an entry of "applied corrections": the entries of the headers of
// Siemens reconstructions ("normalization", "deadtime", "measured attenuation
// correction", "3d scatter correction", "decay correction") and those libmedio writes.
// Empty for all other entries ("frame-length correction", "randoms smoothing",
// "xy-smoothing", "bed removal", ...), which DICOM has no term for.
QString correctionTerm(const QString& entry)
{
  const QString text = entry.simplified().toLower();
  if(text.isEmpty() || text.startsWith("no ") || text.startsWith("none"))
    return QString();

  for(int i = 0; i < correctionCount; i++)
  {
    if(text == QLatin1String(corrections[i].entry))
      return QString::fromLatin1(corrections[i].term);
  }
  if(text == "normalisation")
    return "NORM";
  if(text == "dead time" || text == "deadtime correction" || text == "dead time correction")
    return "DTIM";
  if(text.endsWith(" attenuation correction"))
    return "ATTN";
  if(text.endsWith(" scatter correction"))
    return "SCAT";
  if(text == "random correction")
    return "RAN";

  return QString();
}

// true if the value of "%decay correction" or "%method of random correction" says that
// there is none
bool isNone(const QString& value)
{
  const QString text = value.trimmed().toLower();
  return text == "none" || text == "no" || text == "off";
}

// the corrections of the image as DICOM Corrected Image: those of "applied corrections",
// the decay correction of "%decay correction" and the randoms correction of "%method of
// random correction" (the list of a Siemens header has no entry for it). listed: true
// if the header lists its corrections
QJsonArray correctedImage(const QList<Source>& sources, bool* listed)
{
  QStringList terms;
  const QString applied = lookup(sources, QStringList() << "applied corrections");
  *listed = (applied.isEmpty() == false);
  foreach(const QString& entry, CInterfileKeys::toList(applied))
  {
    const QString term = correctionTerm(entry);
    if(term.isEmpty() == false && terms.contains(term) == false)
      terms << term;
  }
  const QString decay = lookup(sources, QStringList() << "decay correction");
  if(decay.isEmpty() == false && isNone(decay) == false && terms.contains("DECY") == false)
    terms << "DECY";
  const QString randoms = lookup(sources, QStringList() << "method of random correction");
  if(randoms.isEmpty() == false && isNone(randoms) == false && terms.contains("RAN") == false)
    terms << "RAN";

  // in the order of the table
  QJsonArray values;
  for(int i = 0; i < correctionCount; i++)
  {
    if(terms.contains(QLatin1String(corrections[i].term)))
      values.append(QString::fromLatin1(corrections[i].term));
  }
  return values;
}

// a number as the DICOM series of Siemens reconstructions write it ("2" for "2.0")
QString plainNumber(const QString& value)
{
  double number = 0.0;
  return toNumber(value.trimmed(), &number) ? QString::number(number, 'g', 6) : value.simplified();
}

} // namespace

QString units(const QString& units)
{
  QString text = units.trimmed().toLower();
  text.remove(' ');

  if(text == "bqml" || text == "bq/ml" || text == "bq/cc" || text == "bq/cm3" || text == "bq/cm^3")
    return "BQML";
  if(text == "kbq/ml" || text == "kbq/cc" || text == "kbq/cm3" || text == "kbqcc" || text == "kbqml")
    return "KBQCC";
  // linear attenuation coefficients (the attenuation maps of the Siemens e7_tools)
  if(text == "1/cm" || text == "/cm" || text == "cm-1" || text == "cm^-1" || text == "1cm")
    return "1CM";

  // the terms of DICOM (Units of PET images), as the Siemens e7_tools write them for
  // images that are no activity concentrations ("PROPCPS": without attenuation correction)
  const QString term = MedIOHeaderMapping::petUnits(units);
  if(term.isEmpty() == false)
    return term;

  return units.trimmed();
}

bool isLayoutKey(const QString& name)
{
  static const QStringList names = QStringList()
    // structure of the header
    << "interfile" << "end of interfile" << "data set" << "total number of data sets"
    // layout of the data
    << "name of data file" << "data offset in bytes" << "data starting block" << "imagedata byte order"
    << "image data byte order" << "number format" << "number of bytes per pixel" << "number of dimensions"
    << "matrix size" << "matrix axis label" << "number of slices" << "slice thickness (pixels)"
    << "total number of images" << "number of images/energy window" << "number of time frames"
    << "number of frame groups" << "frame group number" << "number of images this frame group"
    // geometry
    << "scaling factor (mm/pixel)" << "scale factor (mm/pixel)" << "first pixel offset (mm)" << "origin (mm)"
    << "pmod volume position" << "image info" << "slice sensitivity"
    // scaling
    << "data rescale slope" << "data rescale offset" << "image scaling factor" << "image slope"
    << "image intercept" << "quantification units" << "units" << "minimum pixel count" << "maximum pixel count"
    // timing
    << "image duration (sec)" << "image relative start time (sec)" << "pause between images (sec)"
    << "pause between frame groups (sec)";

  return names.contains(name);
}

QJsonObject section(const CInterfileKeys& keys, int begin, int end)
{
  QJsonObject json;

  for(int i = qMax(begin, 0); i < end && i < keys.count(); i++)
  {
    const CInterfileKey& key = keys.at(i);
    if(key.comment || key.value.isEmpty() || isLayoutKey(key.name))
      continue;

    const QString text = key.text.trimmed();
    if(json.contains(text))
    {
      QJsonArray values = json.value(text).isArray() ? json.value(text).toArray()
                                                     : (QJsonArray() << json.value(text));
      values.append(key.value);
      json[text] = values;
    }
    else
      json[text] = key.value;
  }

  return json;
}

QJsonObject mainAttributes(const CInterfileKeys& keys, int begin, int end, const CInterfileKeys* dataSet,
                           const QString& units)
{
  QList<Source> sources;
  const Source main = { &keys, begin, end };
  sources << main;
  if(dataSet)
  {
    const Source set = { dataSet, 0, dataSet->count() };
    sources << set;
  }
  const bool siemens = lookup(sources, QStringList() << "sms-mi header name space").isEmpty() == false;

  QJsonObject json;

  // patient
  putString(json, "PatientName", lookup(sources, QStringList() << "patient name"));
  putString(json, "PatientID", lookup(sources, QStringList() << "patient id"));
  const QDate birthDate = dateOf(lookup(sources, QStringList() << "patient dob" << "patient birth date"));
  if(birthDate.isValid())
    json["PatientBirthDate"] = birthDate.toString("yyyy-MM-dd");
  const QString sex = lookup(sources, QStringList() << "patient sex").trimmed().toUpper();
  if(sex.isEmpty() == false && QString("MFO").contains(sex.at(0)))
    json["PatientSex"] = QString(sex.at(0));
  putNumber(json, "PatientWeight", lookup(sources, QStringList() << "patient weight (kg)" << "patient weight"
                                                                 << "pmod patient weight"));
  const QString height = lookup(sources, QStringList() << "patient height (cm)");
  if(height.isEmpty() == false)
    putNumber(json, "PatientSize", height, 0.01);
  else
    putNumber(json, "PatientSize", lookup(sources, QStringList() << "pmod patient size"));
  putString(json, "PatientPosition", patientPosition(sources));

  // study
  QString studyId = lookup(sources, QStringList() << "study id");
  while(studyId.endsWith('\\'))
    studyId.chop(1);
  putString(json, "StudyID", studyId);
  QString acquisition = unixTime(lookup(sources, QStringList() << "pmod scan datetime utc"));
  if(acquisition.isEmpty())
    acquisition = dateTime(sources, "study date", "study time");
  putString(json, "AcquisitionDateTime", acquisition);
  // Siemens: the time the values are decay corrected to
  putString(json, "DecayCorrectionDateTime", dateTime(sources, "decay correction reference date",
                                                      "decay correction reference time"));

  // equipment
  if(siemens)
    json["Manufacturer"] = QString("SIEMENS");
  putString(json, "ManufacturerModelName", lookup(sources, QStringList() << "originating system"));

  // radiopharmaceutical
  putString(json, "Radiopharmaceutical", lookup(sources, QStringList() << "radiopharmaceutical"));
  // the name of the isotope ("La-133") as code meaning ("^133^Lanthanum"), if it is recognized
  const QJsonValue radionuclide = MedIOHeaderMapping::radionuclideCode(
      lookup(sources, QStringList() << "isotope name" << "radionuclide name" << "isotope" << "radionuclide"));
  if(radionuclide.isUndefined() == false)
    json["RadionuclideCodeSequence"] = radionuclide;
  putNumber(json, "RadionuclideHalfLife", lookup(sources, QStringList() << "isotope gamma halflife (sec)"
                                                                        << "radionuclide halflife (sec)"
                                                                        << "isotope halflife (sec)"
                                                                        << "isotope halflife"));
  putNumber(json, "RadionuclidePositronFraction", lookup(sources, QStringList() << "isotope branching factor"
                                                                                << "radionuclide branching factor"
                                                                                << "branching factor"));
  const QString doseBq = lookup(sources, QStringList() << "tracer activity at time of injection (bq)");
  const QString doseMBq = lookup(sources, QStringList() << "tracer activity at time of injection (mbq)"
                                                        << "pmod tracer activity");
  if(doseBq.isEmpty() == false)
    putNumber(json, "RadionuclideTotalDose", doseBq);
  else
    putNumber(json, "RadionuclideTotalDose", doseMBq, 1e6);
  QString injection = unixTime(lookup(sources, QStringList() << "pmod administration datetime utc"));
  if(injection.isEmpty())
    injection = dateTime(sources, "tracer injection date", "tracer injection time");
  putString(json, "RadiopharmaceuticalStartDateTime", injection);

  // energy window
  putNumber(json, "EnergyWindowLowerLimit", lookup(sources, QStringList() << "energy window lower level (kev)"
                                                                          << "energy window lower level"));
  putNumber(json, "EnergyWindowUpperLimit", lookup(sources, QStringList() << "energy window upper level (kev)"
                                                                          << "energy window upper level"));

  // image
  // (units the header gives in another way are no attribute, as they are no term)
  if(units == "KBQCC" || (units.isEmpty() == false && MedIOHeaderMapping::petUnits(units) == units))
    json["Units"] = units;
  QString method = lookup(sources, QStringList() << "method of reconstruction");
  const QString iterations = lookup(sources, QStringList() << "number of iterations");
  const QString subsets = lookup(sources, QStringList() << "number of subsets");
  if(siemens && method.isEmpty() == false && iterations.isEmpty() == false && subsets.isEmpty() == false)
    method += QString(" %1i %2s").arg(iterations.trimmed(), subsets.trimmed()); // as in the DICOM series
  putString(json, "ReconstructionMethod", method);
  putString(json, "AttenuationCorrectionMethod", lookup(sources, QStringList() << "method of attenuation correction"));
  putString(json, "ScatterCorrectionMethod", lookup(sources, QStringList() << "method of scatter correction"));
  // Siemens: the diameter of the reconstructed field of view (0, as of an attenuation
  // map: none)
  {
    double diameter = 0.0;
    const QString value = lookup(sources, QStringList() << "reconstruction diameter (mm)");
    if(value.isEmpty() == false && toNumber(value, &diameter) && diameter > 0.0)
      json["ReconstructionDiameter"] = diameter;
  }

  // Siemens: a whole body acquisition, as the DICOM series of the reconstructions say it
  // (also for one bed position); several time frames are a dynamic series
  if(siemens)
  {
    double frames = 0.0;
    double beds = 0.0;
    toNumber(lookup(sources, QStringList() << "number of time frames").trimmed(), &frames);
    toNumber(lookup(sources, QStringList() << "number of horizontal bed offsets").trimmed(), &beds);
    const QString exam = lookup(sources, QStringList() << "exam type").simplified().toLower();
    const QString translation = lookup(sources, QStringList() << "horizontal bed translation").simplified().toLower();
    if(frames > 1.0)
      json["SeriesType"] = QJsonArray() << QString("DYNAMIC") << QString("IMAGE");
    else if(exam == "wholebody" || exam == "whole body" || translation == "continuous" || beds > 1.0)
      json["SeriesType"] = QJsonArray() << QString("WHOLE BODY") << QString("IMAGE");
  }

  // the corrections the header says were applied, with the terms of DICOM
  bool listed = false;
  const QJsonArray corrected = correctedImage(sources, &listed);
  if(corrected.isEmpty() == false)
    json["CorrectedImage"] = corrected;
  // the time the values are decay corrected to: the start of the acquisition, of the
  // administration, or another time, which DICOM has no term for (it is the attribute
  // DecayCorrectionDateTime). Without decay correction: none, if the header says so
  // with "%decay correction" or lists its corrections.
  const QString decay = lookup(sources, QStringList() << "decay correction");
  if(corrected.contains(QString("DECY")))
  {
    const QString reference = json.value("DecayCorrectionDateTime").toString();
    if(sameTime(reference, json.value("AcquisitionDateTime").toString()))
      json["DecayCorrection"] = QString("START");
    else if(sameTime(reference, json.value("RadiopharmaceuticalStartDateTime").toString()))
      json["DecayCorrection"] = QString("ADMIN");
  }
  else if(listed || (decay.isEmpty() == false && isNone(decay)))
    json["DecayCorrection"] = QString("NONE");
  const QString randoms = lookup(sources, QStringList() << "method of random correction").simplified();
  if(randoms.isEmpty() == false)
    json["RandomsCorrectionMethod"] = isNone(randoms) ? QString("NONE") : randoms.toUpper();

  // the filter of the reconstruction with its widths (mm) in the planes and along the
  // axis, as the DICOM series of Siemens reconstructions give it ("GAUSSIAN 2 2")
  QString kernel = lookup(sources, QStringList() << "filter name").simplified();
  if(kernel.isEmpty() == false)
  {
    const QString xy = lookup(sources, QStringList() << "xy-filter (mm)");
    const QString z = lookup(sources, QStringList() << "z-filter (mm)");
    if(xy.isEmpty() == false && z.isEmpty() == false)
      kernel += " " + plainNumber(xy) + " " + plainNumber(z);
    json["ConvolutionKernel"] = QJsonArray() << kernel;
  }
  // the largest ring difference of the sinograms, which the DICOM series of Siemens
  // reconstructions give as Axial Acceptance
  // (files written by libmedio have the attribute with a key of their own)
  putNumber(json, "AxialAcceptance", lookup(sources, QStringList() << "maximum ring difference" << "axial acceptance"));

  // the keys of the header
  json[QString::fromLatin1(SectionName)] = section(keys, begin, end);

  return json;
}

namespace {

QString textOf(const QJsonValue& value)
{
  if(value.isString())
    return value.toString().simplified();
  if(value.isDouble())
    return QString::number(value.toDouble(), 'g', 15);
  return QString();
}

// a DICOM date time (ISO 8601) as Interfile date and time keys: with a zone in UTC and
// "GMT+00:00" in the name of the time key, otherwise as given
void putDateTime(QList<QPair<QString, QString> >& keys, const QString& value, const QString& dateKey,
                 const QString& timeKey)
{
  const QString text = value.trimmed();
  if(text.size() < 19)
    return;

  const bool zone = text.endsWith('Z') || QRegularExpression("[+-]\\d\\d:?\\d\\d$").match(text.mid(19)).hasMatch();
  QDateTime dateTime = QDateTime::fromString(text, Qt::ISODateWithMs);
  if(dateTime.isValid() == false)
    dateTime = QDateTime::fromString(text, Qt::ISODate);
  if(dateTime.isValid() == false)
    return;

  if(zone)
  {
    dateTime = dateTime.toUTC();
    keys << qMakePair(dateKey + " (yyyy:mm:dd)", dateTime.date().toString("yyyy:MM:dd"));
    keys << qMakePair(timeKey + " (hh:mm:ss GMT+00:00)", dateTime.time().toString(dateTime.time().msec() ? "hh:mm:ss.zzz" : "hh:mm:ss"));
  }
  else
  {
    keys << qMakePair(dateKey, dateTime.date().toString("yyyy:MM:dd"));
    keys << qMakePair(timeKey, dateTime.time().toString(dateTime.time().msec() ? "hh:mm:ss.zzz" : "hh:mm:ss"));
  }
}

} // namespace

QList<QPair<QString, QString> > keysOfAttributes(const QJsonObject& attributes)
{
  QList<QPair<QString, QString> > keys;

  // the attributes as text, in the order of the keys
  struct Entry { const char* key; const char* attribute; double factor; };
  static const Entry patient[] = {
    { "patient name", "PatientName", 0.0 },
    { "!patient ID", "PatientID", 0.0 },
    { "patient sex", "PatientSex", 0.0 },
    { "patient weight (kg)", "PatientWeight", 0.0 },
    { "patient height (cm)", "PatientSize", 100.0 },
    { "!study ID", "StudyID", 0.0 },
    { "!originating system", "ManufacturerModelName", 0.0 }
  };
  for(unsigned i = 0; i < sizeof(patient) / sizeof(patient[0]); i++)
  {
    const QJsonValue value = attributes.value(QString::fromLatin1(patient[i].attribute));
    QString text = textOf(value);
    if(patient[i].factor != 0.0 && value.isDouble())
      text = QString::number(value.toDouble() * patient[i].factor, 'g', 15);
    if(text.isEmpty() == false)
      keys << qMakePair(QString::fromLatin1(patient[i].key), text);
  }

  const QDate birthDate = QDate::fromString(attributes.value("PatientBirthDate").toString(), "yyyy-MM-dd");
  if(birthDate.isValid())
    keys << qMakePair(QString("patient dob"), birthDate.toString("yyyy:MM:dd"));
  putDateTime(keys, attributes.value("AcquisitionDateTime").toString(), "study date", "study time");
  // (the keys of the Siemens headers: STIR has none for the reference time)
  putDateTime(keys, attributes.value("DecayCorrectionDateTime").toString(), "%decay correction reference date",
              "%decay correction reference time");

  // radiopharmaceutical (the keys of STIR)
  if(attributes.contains("Radiopharmaceutical"))
    keys << qMakePair(QString("radiopharmaceutical"), textOf(attributes.value("Radiopharmaceutical")));
  if(attributes.value("RadionuclideTotalDose").isDouble())
    keys << qMakePair(QString("tracer activity at time of injection (Bq)"),
                      textOf(attributes.value("RadionuclideTotalDose")));
  putDateTime(keys, attributes.value("RadiopharmaceuticalStartDateTime").toString(), "tracer injection date",
              "tracer injection time");
  const QString isotope = MedIOHeaderMapping::isotopeOfRadionuclideCode(attributes.value("RadionuclideCodeSequence"));
  if(isotope.isEmpty() == false || attributes.value("RadionuclideHalfLife").isDouble() ||
     attributes.value("RadionuclidePositronFraction").isDouble())
    keys << qMakePair(QString("number of radionuclides"), QString("1"));
  if(isotope.isEmpty() == false)
    keys << qMakePair(QString("radionuclide name[1]"), isotope);
  if(attributes.value("RadionuclideHalfLife").isDouble())
    keys << qMakePair(QString("radionuclide halflife (sec)[1]"), textOf(attributes.value("RadionuclideHalfLife")));
  if(attributes.value("RadionuclidePositronFraction").isDouble())
    keys << qMakePair(QString("radionuclide branching factor[1]"),
                      textOf(attributes.value("RadionuclidePositronFraction")));

  // energy window, units, reconstruction
  if(attributes.value("EnergyWindowLowerLimit").isDouble() || attributes.value("EnergyWindowUpperLimit").isDouble())
    keys << qMakePair(QString("number of energy windows"), QString("1"));
  if(attributes.value("EnergyWindowLowerLimit").isDouble())
    keys << qMakePair(QString("energy window lower level[1]"), textOf(attributes.value("EnergyWindowLowerLimit")));
  if(attributes.value("EnergyWindowUpperLimit").isDouble())
    keys << qMakePair(QString("energy window upper level[1]"), textOf(attributes.value("EnergyWindowUpperLimit")));
  const QString units = attributes.value("Units").toString().trimmed();
  if(units == "BQML")
    keys << qMakePair(QString("units"), QString("Bq/ml"));
  else if(units == "KBQCC")
    keys << qMakePair(QString("units"), QString("kBq/cc"));
  else if(units == "1CM")
    keys << qMakePair(QString("units"), QString("1/cm"));
  else if(units.isEmpty() == false)
    keys << qMakePair(QString("units"), units);
  static const Entry methods[] = {
    { "method of reconstruction", "ReconstructionMethod", 0.0 },
    { "method of attenuation correction", "AttenuationCorrectionMethod", 0.0 },
    { "method of scatter correction", "ScatterCorrectionMethod", 0.0 }
  };
  for(unsigned i = 0; i < sizeof(methods) / sizeof(methods[0]); i++)
  {
    const QString text = textOf(attributes.value(QString::fromLatin1(methods[i].attribute)));
    if(text.isEmpty() == false)
      keys << qMakePair(QString::fromLatin1(methods[i].key), text);
  }
  // (the key of the Siemens headers)
  if(attributes.value("ReconstructionDiameter").isDouble() && attributes.value("ReconstructionDiameter").toDouble() > 0.0)
    keys << qMakePair(QString("%reconstruction diameter (mm)"), textOf(attributes.value("ReconstructionDiameter")));

  // the corrections (the keys of the Siemens headers): the randoms correction with its
  // method, if that is known, the other ones as list
  QStringList terms;
  foreach(const QJsonValue& term, attributes.value("CorrectedImage").toArray())
    terms << term.toString().trimmed().toUpper();
  const QString randoms = textOf(attributes.value("RandomsCorrectionMethod"));
  if(randoms.isEmpty() == false)
    keys << qMakePair(QString("%method of random correction"), randoms.toLower());
  QStringList applied;
  for(int i = 0; i < correctionCount; i++)
  {
    const QString term = QString::fromLatin1(corrections[i].term);
    if(terms.contains(term) && (term != "RAN" || randoms.isEmpty() || isNone(randoms)))
      applied << QString::fromLatin1(corrections[i].entry);
  }
  if(applied.isEmpty() == false)
    keys << qMakePair(QString("applied corrections"), "{" + applied.join(",") + "}");
  // the decay correction: to the reference time written above or, without one, to the
  // time DecayCorrection names
  const QString decay = textOf(attributes.value("DecayCorrection")).toUpper();
  const bool hasReference = attributes.value("DecayCorrectionDateTime").toString().trimmed().size() >= 19;
  if(decay == "NONE" && terms.contains("DECY") == false)
    keys << qMakePair(QString("%decay correction"), QString("none"));
  else if(decay == "START" || decay == "ADMIN" || hasReference)
  {
    keys << qMakePair(QString("%decay correction"), QString("reftime"));
    if(hasReference == false)
      putDateTime(keys, attributes.value(decay == "START" ? "AcquisitionDateTime" : "RadiopharmaceuticalStartDateTime").toString(),
                  "%decay correction reference date", "%decay correction reference time");
  }

  // the filter of the reconstruction: its name, or its name and widths as read from a
  // Siemens header ("GAUSSIAN 2 2")
  const QJsonValue kernelValue = attributes.value("ConvolutionKernel");
  const QString kernel = textOf(kernelValue.isArray() ? kernelValue.toArray().at(0) : kernelValue);
  if(kernel.isEmpty() == false)
  {
    const QRegularExpressionMatch match =
        QRegularExpression("^(.*\\S)\\s+([0-9.eE+-]+)\\s+([0-9.eE+-]+)$").match(kernel);
    double xy = 0.0;
    double z = 0.0;
    if(match.hasMatch() && toNumber(match.captured(2), &xy) && toNumber(match.captured(3), &z))
    {
      keys << qMakePair(QString("filter name"), match.captured(1));
      keys << qMakePair(QString("%xy-filter (mm)"), match.captured(2));
      keys << qMakePair(QString("%z-filter (mm)"), match.captured(3));
    }
    else
      keys << qMakePair(QString("filter name"), kernel);
  }
  // (with a key of libmedio: Axial Acceptance is the largest ring difference only in the
  // series of Siemens, an angle in those of others)
  if(attributes.value("AxialAcceptance").isDouble())
    keys << qMakePair(QString("axial acceptance"), textOf(attributes.value("AxialAcceptance")));

  return keys;
}

namespace {

// the keys of the frame attributes written by libmedio: key, attribute, factor of the
// value of the key to the attribute
const struct { const char* key; const char* attribute; double factor; } frameAttributeKeys[] = {
  { "decay correction factor", "DecayFactor", 1.0 },
  { "dead time correction factor", "DeadTimeFactor", 1.0 },
  { "frame reference time (sec)", "FrameReferenceTime", 1000.0 },
  { "scatter fraction factor", "ScatterFractionFactor", 1.0 },
};

} // namespace

QList<QPair<QString, QString> > keysOfFrameAttributes(const QJsonObject& attributes, int index)
{
  QList<QPair<QString, QString> > keys;

  for(unsigned i = 0; i < sizeof(frameAttributeKeys) / sizeof(frameAttributeKeys[0]); i++)
  {
    const QJsonValue value = attributes.value(QString::fromLatin1(frameAttributeKeys[i].attribute));
    if(value.isDouble() && std::isfinite(value.toDouble()))
      keys << qMakePair(QString("%1[%2]").arg(QString::fromLatin1(frameAttributeKeys[i].key)).arg(index),
                        QString::number(value.toDouble() / frameAttributeKeys[i].factor, 'g', 15));
  }

  return keys;
}

QString reconstructionMethodOfFrames(const QJsonObject& mainAttributes, const QList<QJsonObject>& frames)
{
  if(textOf(mainAttributes.value("ReconstructionMethod")).isEmpty() == false || frames.isEmpty())
    return QString();

  const QString method = textOf(frames.first().value("ReconstructionMethod"));
  foreach(const QJsonObject& frame, frames)
  {
    if(textOf(frame.value("ReconstructionMethod")) != method)
      return QString();
  }
  return method;
}

namespace {

// indices of the decay correction factor and of the scatter fraction in the Siemens
// "%image info[n]:={...}" of a plane
const int ImageInfoDecayFactor = 9;
const int ImageInfoScatterFraction = 10;
// ... and of the start (s after the start of the frame) and of the duration (s) of the
// plane. A duration of 0: the plane was not in the field of view during the frame (a
// frame of an acquisition with continuous bed motion), and the other values of the
// entry are not those of a plane (decay correction factor 1, any scatter fraction).
const int ImageInfoStart = 11;
const int ImageInfoDuration = 12;

// true if the entry of a plane says that it was not acquired in the frame
bool notAcquired(const QStringList& info)
{
  double duration = 0.0;
  return info.size() > ImageInfoDuration && toNumber(info.at(ImageInfoDuration).trimmed(), &duration) && duration == 0.0;
}

// A value the "%image info[n]" of all planes of a frame give that were acquired in it:
// false if the header has no image info of such planes, or the values cannot be read,
// are not above 0 or differ between the planes (the slices of an acquisition with
// continuous bed motion have values of their own).
bool imageInfoValue(const CInterfileKeys& keys, int begin, int end, int index, double* result)
{
  bool found = false;

  for(int i = qMax(begin, 0); i < end && i < keys.count(); i++)
  {
    const CInterfileKey& key = keys.at(i);
    if(key.comment || key.name != "image info")
      continue;

    const QStringList info = CInterfileKeys::toList(key.value);
    if(notAcquired(info))
      continue;
    double value = 0.0;
    if(info.size() <= index || toNumber(info.at(index).trimmed(), &value) == false || value <= 0.0)
      return false;
    if(found && std::fabs(value - *result) > 1e-6 * std::fabs(*result))
      return false;
    *result = value;
    found = true;
  }

  return found;
}

// true if the header says that the values are decay corrected ("%decay correction" other
// than none, or "decay correction" in "applied corrections")
bool isDecayCorrected(const CInterfileKeys& keys, int begin, int end)
{
  bool corrected = false;

  for(int i = qMax(begin, 0); i < end && i < keys.count(); i++)
  {
    const CInterfileKey& key = keys.at(i);
    if(key.comment)
      continue;

    if(key.name == "decay correction")
    {
      if(key.value.trimmed().isEmpty() == false && isNone(key.value) == false)
        corrected = true;
    }
    else if(key.name == "applied corrections")
    {
      foreach(const QString& correction, CInterfileKeys::toList(key.value))
      {
        if(correctionTerm(correction) == "DECY")
          corrected = true;
      }
    }
  }

  return corrected;
}

// Decay correction factor of a frame of a Siemens image (e7_tools): the factor the
// values of the frame were multiplied with to correct them to the reference time
// ("%decay correction:=reftime", "%decay correction reference time"), i.e. the decay
// from the reference time to the start of the frame and within the frame,
// exp(lambda * t) * lambda * T / (1 - exp(-lambda * T)), as DICOM DecayFactor and
// ECAT7 Decay_Corr_Fctr. It is only given with each plane ("%image info[n]", 10th
// value) and is the same for all planes of a frame.
// False if the header does not say that the values are decay corrected, has no image
// info or the factors cannot be read or differ.
bool decayFactor(const CInterfileKeys& keys, int begin, int end, double* factor)
{
  return isDecayCorrected(keys, begin, end) && imageInfoValue(keys, begin, end, ImageInfoDecayFactor, factor);
}

} // namespace

namespace {

// true if the values of the planes that were acquired differ
bool differ(const QVector<double>& values, const QVector<bool>& acquired)
{
  int first = -1;
  for(int i = 0; i < values.size(); i++)
  {
    if(acquired.at(i) == false)
      continue;
    if(first < 0)
      first = i;
    else if(std::fabs(values.at(i) - values.at(first)) > 1e-6 * std::fabs(values.at(first)))
      return true;
  }
  return false;
}

} // namespace

QJsonArray sliceAttributes(const CInterfileKeys& keys, int begin, int end, double startTime, const double affine[3][4],
                           int planes, bool* unassigned)
{
  if(unassigned)
    *unassigned = false;
  if(planes < 2)
    return QJsonArray();

  // the values of the entries "%image info[n]", n = 1 ... planes, and their z positions
  const int ImageInfoZ = 1;
  QVector<double> z(planes, 0.0), decay(planes, 0.0), scatter(planes, 0.0), start(planes, 0.0), duration(planes, 0.0);
  QVector<bool> found(planes, false), acquired(planes, false);
  bool decayGiven = true;
  bool scatterGiven = true;
  bool readable = true;
  int count = 0;
  int acquiredCount = 0;
  for(int i = qMax(begin, 0); i < end && i < keys.count(); i++)
  {
    const CInterfileKey& key = keys.at(i);
    if(key.comment || key.name != "image info")
      continue;

    count++;
    const QStringList info = CInterfileKeys::toList(key.value);
    const int n = key.indices.size() == 1 ? key.indices.first() : 0;
    if(n < 1 || n > planes || found.at(n - 1) || info.size() <= ImageInfoDuration ||
       toNumber(info.at(ImageInfoZ).trimmed(), &z[n - 1]) == false ||
       toNumber(info.at(ImageInfoStart).trimmed(), &start[n - 1]) == false ||
       toNumber(info.at(ImageInfoDuration).trimmed(), &duration[n - 1]) == false || duration.at(n - 1) < 0.0)
    {
      readable = false;
      continue;
    }
    found[n - 1] = true;
    // (a plane that was not acquired in the frame has no values of its own)
    if(duration.at(n - 1) == 0.0)
      continue;
    acquired[n - 1] = true;
    acquiredCount++;
    decayGiven = decayGiven && toNumber(info.at(ImageInfoDecayFactor).trimmed(), &decay[n - 1]) && decay.at(n - 1) > 0.0;
    scatterGiven = scatterGiven && toNumber(info.at(ImageInfoScatterFraction).trimmed(), &scatter[n - 1]) &&
                   scatter.at(n - 1) > 0.0;
  }
  if(count == 0)
    return QJsonArray();
  if(readable == false || found.contains(false))
  {
    // (entries that are missing or cannot be read: what the planes have is not known)
    if(unassigned)
      *unassigned = true;
    return QJsonArray();
  }

  // What the planes differ in: the acquired ones in their values, or in being acquired
  // at all (a frame of an acquisition with continuous bed motion during which only a
  // part of the planes was in the field of view). The decay correction factor belongs
  // to decay corrected values.
  const bool partly = acquiredCount < planes;
  const bool times = acquiredCount > 0 && (partly || differ(start, acquired) || differ(duration, acquired));
  const bool decays = decayGiven && differ(decay, acquired) && isDecayCorrected(keys, begin, end);
  const bool scatters = scatterGiven && differ(scatter, acquired);
  if(times == false && decays == false && scatters == false)
    return QJsonArray();

  // An entry describes the plane at its z position: its minimum and maximum are those of
  // that plane of the data file, and so are its times and factors. The entries are in
  // the order of the scan, the planes of the data file from the highest to the lowest z,
  // so that plane k is the entry k + 1 only if the scan ran towards lower z (see
  // docs/interfile.md). Every plane needs the one entry at its position, within a
  // twentieth of the distance of the planes.
  const double tolerance = 0.05 * std::fabs(affine[2][2]);
  QVector<int> entryOf(planes, -1);
  QVector<bool> used(planes, false);
  for(int k = 0; k < planes; k++)
  {
    const double position = affine[2][3] + k * affine[2][2];
    for(int n = 0; n < planes; n++)
    {
      if(std::fabs(z.at(n) - position) > tolerance)
        continue;
      if(entryOf.at(k) >= 0 || used.at(n))
      {
        // (two entries at the position of a plane, or an entry at those of two planes)
        if(unassigned)
          *unassigned = true;
        return QJsonArray();
      }
      entryOf[k] = n;
      used[n] = true;
    }
    if(entryOf.at(k) < 0)
    {
      if(unassigned)
        *unassigned = true;
      return QJsonArray();
    }
  }

  // The slices: a plane that was acquired with what the planes differ in, a plane that
  // was not acquired with its position only, so that it has the values of the frame.
  // The Frame Reference Time is the middle of the acquisition of the plane; it is made
  // of the duration in ms, so that it gives the start of the plane again.
  QJsonArray slices;
  for(int k = 0; k < planes; k++)
  {
    const int n = entryOf.at(k);
    QJsonObject slice;
    slice["ImagePositionPatient"] = QJsonArray() << affine[0][3] + k * affine[0][2] << affine[1][3] + k * affine[1][2]
                                                 << affine[2][3] + k * affine[2][2];
    if(acquired.at(n) && times)
    {
      const double milliseconds = std::floor(duration.at(n) * 1000.0 + 0.5);
      slice["ActualFrameDuration"] = milliseconds;
      slice["FrameReferenceTime"] = std::floor((startTime + start.at(n)) * 1e6 + 0.5) / 1000.0 + milliseconds / 2.0;
    }
    if(acquired.at(n) && decays)
      slice["DecayFactor"] = decay.at(n);
    if(acquired.at(n) && scatters)
      slice["ScatterFractionFactor"] = scatter.at(n);
    slices.append(slice);
  }
  return slices;
}

QJsonObject frameAttributes(const CInterfileKeys& keys, int begin, int end, double duration,
                            const QString& scanDataType, int tofBin, int index)
{
  QJsonObject json;

  if(duration > 0.0)
    json["ActualFrameDuration"] = std::floor(duration * 1000.0 + 0.5);
  double factor = 0.0;
  if(decayFactor(keys, begin, end, &factor))
    json["DecayFactor"] = factor;
  // the scatter fraction of the frame, as the DICOM series of Siemens reconstructions
  // give it (11th value of the image info)
  if(imageInfoValue(keys, begin, end, ImageInfoScatterFraction, &factor))
    json["ScatterFractionFactor"] = factor;

  // the attributes of the frame in a file written by libmedio (the factor of the
  // image info of a Siemens image is not replaced)
  for(unsigned i = 0; i < sizeof(frameAttributeKeys) / sizeof(frameAttributeKeys[0]) && index > 0; i++)
  {
    const QString attribute = QString::fromLatin1(frameAttributeKeys[i].attribute);
    double value = 0.0;
    if(json.contains(attribute) == false &&
       toNumber(keys.value(QString::fromLatin1(frameAttributeKeys[i].key), QList<int>() << index).trimmed(), &value))
      json[attribute] = value * frameAttributeKeys[i].factor;
  }

  QJsonObject keysOfFrame = section(keys, begin, end);
  if(scanDataType.isEmpty() == false)
    keysOfFrame["scan data type"] = scanDataType;
  if(tofBin > 0)
    keysOfFrame["TOF bin"] = tofBin;
  if(keysOfFrame.isEmpty() == false)
    json[QString::fromLatin1(SectionName)] = keysOfFrame;

  return json;
}

} // namespace InterfileMapping
