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

//! @file CMedIOHeaderMapping.cpp
//! @brief private: format independent header attributes of the headers (see CMedIOHeaderMapping.h)

#include "CMedIOHeaderMapping.h"
#include "CMedIOHeaderDictionary.h"
#include "CMedIOHeader.h"
#include "CECATMainHeader.h"
#include "CECATSubHeader.h"
#include "CNIFTIMainHeader.h"

#include <QDateTime>
#include <QJsonArray>
#include <QRegExp>
#include <QScopedPointer>

#include <rtdebug.h>

namespace MedIOHeaderMapping {

//=============================================================================================
// adapters

const Adapter* adapter(const CMedIOHeader& header)
{
  switch(header.headerFormat()) {
    case CMedIOHeader::ECATMainHeader:
      if(static_cast<const CECATMainHeader&>(header).mainHeaderType() == CECATMainHeader::ECAT7MainHeader)
        return ecat7MainHeaderAdapter();
    break;

    case CMedIOHeader::ECATSubHeader:
      if(static_cast<const CECATSubHeader&>(header).subHeaderType() == CECATSubHeader::ECAT7_Image)
        return ecat7ImageSubHeaderAdapter();
    break;

    case CMedIOHeader::PhilipsMainHeader:
      return philipsMainHeaderAdapter();

    case CMedIOHeader::PhilipsSubHeader:
      return philipsSubHeaderAdapter();

    case CMedIOHeader::ConcordeMicroPetMainHeader:
      return concordeMainHeaderAdapter();

    case CMedIOHeader::ConcordeMicroPetFrameHeader:
      return concordeFrameHeaderAdapter();

    case CMedIOHeader::NIFTIMainHeader:
      if(static_cast<const CNIFTIMainHeader&>(header).mainHeaderType() == CNIFTIMainHeader::NIFTI1MainHeader)
        return nifti1MainHeaderAdapter();
      if(static_cast<const CNIFTIMainHeader&>(header).mainHeaderType() == CNIFTIMainHeader::NIFTI2MainHeader)
        return nifti2MainHeaderAdapter();
    break;

    default:
    break;
  }
  return NULL;
}

namespace {

const Field* findField(const Field* fields, int count, const QString& key)
{
  for(int i=0; i < count; i++) {
    if(key == QLatin1String(fields[i].key))
      return &fields[i];
  }
  return NULL;
}

bool isArrayOfObjects(const QJsonValue& value)
{
  if(value.isArray() == false)
    return false;
  const QJsonArray array = value.toArray();
  for(int i=0; i < array.size(); i++) {
    if(array[i].isObject() == false)
      return false;
  }
  return true;
}

// The value of a derived field (see Field::derived) for which the header object
// keeps the attribute as given: true if the kept attribute is still the one of the
// header, i.e. it gives the value the field has (or none: the format has no value
// for it, as for an unknown reconstruction method).
bool keptIsCurrent(const CMedIOHeader& header, const Field& field, const QJsonValue& kept, const QJsonValue& stored)
{
  QScopedPointer<CMedIOHeader> copy(header.clone());
  if(copy.isNull())
    return false;
  return field.set(*copy, kept) == false || field.get(*copy) == stored;
}

} // namespace

//=============================================================================================
// attributes of a header

QJsonObject attributes(const CMedIOHeader& header, const QJsonObject& other)
{
  QJsonObject json = other;

  const Adapter* a = adapter(header);
  if(a != NULL) {
    // the keys stored by the format: the values of its fields replace
    // values kept for keys the format could not store before (but not the
    // attribute of which the format stores a derived value)
    for(int i=0; i < a->keyCount; i++) {
      const QString key = QString::fromLatin1(a->keys[i].key);
      const QJsonValue value = a->keys[i].get(header);
      if(a->keys[i].derived && json.contains(key) && json.value(key) != value) {
        // (also without a value of the field: an attribute that would give the
        // field another value is not the one of the header any more)
        if(keptIsCurrent(header, a->keys[i], json.value(key), value))
          continue;
        if(value.isUndefined())
          json.remove(key);
      }
      if(value.isUndefined())
        continue;
      json[key] = value;
    }

    QJsonObject native;
    for(int i=0; i < a->nativeCount; i++) {
      const QJsonValue value = a->native[i].get(header);
      if(value.isUndefined() == false)
        native[QString::fromLatin1(a->native[i].key)] = value;
    }
    json[QString::fromLatin1(a->section)] = native;
  }

  return json;
}

bool update(CMedIOHeader& header, QJsonObject& other, const QJsonObject& changes)
{
  ENTER();

  const Adapter* a = adapter(header);
  const QString section = a ? QString::fromLatin1(a->section) : QString();
  const QJsonObject before = attributes(header, other);

  // keys given as tag are stored by their keyword ("(0010,1030)" -> "PatientWeight")
  QJsonObject keys;
  for(QJsonObject::const_iterator it = changes.begin(); it != changes.end(); ++it) {
    const QString key = CMedIOHeaderDictionary::normalizedKey(it.key());
    if(keys.contains(key)) {
      E("attribute %s given twice", key.toLatin1().constData());
      RETURN(false);
      return false;
    }
    keys[key] = it.value();
  }

  // native fields of the format of the header (only changed fields, so that
  // a changed attribute wins over the unchanged field in the same object)
  if(a != NULL && keys.contains(section)) {
    const QJsonValue value = keys.take(section);
    if(value.isObject()) {
      const QJsonObject fields = value.toObject();
      const QJsonObject old = before.value(section).toObject();
      for(QJsonObject::const_iterator it = fields.begin(); it != fields.end(); ++it) {
        const Field* field = findField(a->native, a->nativeCount, it.key());
        if(field == NULL) {
          E("%s has no field %s", section.toLatin1().constData(), it.key().toLatin1().constData());
          RETURN(false);
          return false;
        }
        if(it.value() == old.value(it.key()))
          continue;
        if(field->set(header, it.value()) == false) {
          E("invalid value of %s.%s", section.toLatin1().constData(), it.key().toLatin1().constData());
          RETURN(false);
          return false;
        }
      }

      // setters can change other fields (e.g. Philips date and time fields
      // set the deprecated fields of the same time): set them again
      for(int pass=0; pass < 2; pass++) {
        for(QJsonObject::const_iterator it = fields.begin(); it != fields.end(); ++it) {
          const Field* field = findField(a->native, a->nativeCount, it.key());
          if(field->get(header) != it.value())
            field->set(header, it.value());
        }
      }
    } else if(value.isNull() == false) {
      E("the native fields of %s have to be an object", section.toLatin1().constData());
      RETURN(false);
      return false;
    }
  }

  // attributes, other formats and unknown keys
  for(QJsonObject::const_iterator it = keys.begin(); it != keys.end(); ++it) {
    const QString key = it.key();
    const QJsonValue value = it.value();

    const CMedIOHeaderDictionary::Entry* k = CMedIOHeaderDictionary::entry(key);
    if(value.isNull() == false && value.isUndefined() == false) {
      if((k != NULL && CMedIOHeaderDictionary::isValid(*k, value) == false) ||
         (key == QLatin1String(CMedIOHeaderDictionary::FramesKey) && isArrayOfObjects(value) == false)) {
        E("invalid value of attribute %s", key.toLatin1().constData());
        RETURN(false);
        return false;
      }
    }

    // unchanged
    if(value == before.value(key) || (value.isNull() && before.contains(key) == false))
      continue;

    const Field* field = a ? findField(a->keys, a->keyCount, key) : NULL;
    if(field != NULL) {
      other.remove(key);
      if(field->set(header, value) == false) {
        // the format cannot store the value: keep it in the header object
        field->set(header, QJsonValue(QJsonValue::Null));
        other[key] = value;
      } else if(field->derived && value.isNull() == false && field->get(header) != value) {
        // the format stores a derived value: keep the attribute as given
        other[key] = value;
      }
    } else if(value.isNull()) {
      other.remove(key);
    } else {
      other[key] = value;
    }
  }

  RETURN(true);
  return true;
}

void transfer(const QJsonObject& source, CMedIOHeader& target, const QStringList& skip)
{
  ENTER();

  const Adapter* a = adapter(target);
  const QString section = a ? QString::fromLatin1(a->section) : QString();

  for(QJsonObject::const_iterator it = source.begin(); it != source.end(); ++it) {
    if(skip.contains(it.key()))
      continue;

    // native fields of the target format: the fields that can be set (a
    // field that cannot, e.g. a read only one, does not stop the others),
    // set together (setters can change other fields, see update())
    if(a != NULL && it.key() == section && it.value().isObject()) {
      const QJsonObject fields = it.value().toObject();
      QJsonObject valid;
      for(QJsonObject::const_iterator field = fields.begin(); field != fields.end(); ++field) {
        QScopedPointer<CMedIOHeader> copy(target.clone());
        QJsonObject change;
        change[section] = QJsonObject{{field.key(), field.value()}};
        if(copy.isNull() == false && copy->updateAttributes(change))
          valid[field.key()] = field.value();
        else
          W("native field %s.%s not copied", section.toLatin1().constData(), field.key().toLatin1().constData());
      }
      QJsonObject change;
      change[section] = valid;
      if(target.updateAttributes(change) == false)
        W("native fields of %s not copied", section.toLatin1().constData());
      continue;
    }

    QJsonObject change;
    change[it.key()] = it.value();
    if(target.updateAttributes(change) == false)
      W("attribute %s not copied", it.key().toLatin1().constData());
  }

  LEAVE();
}

QStringList frameKeys()
{
  return QStringList() << QString::fromLatin1(CMedIOHeaderDictionary::FramesKey)
                       << "FrameTimesStart" << "FrameDuration";
}

//=============================================================================================
// values

QJsonValue number(double value, int digits)
{
  if(std::isfinite(value) == false)
    return QJsonValue(value);
  return QJsonValue(QString::number(value, 'g', digits).toDouble());
}

QJsonValue floatNumber(float value)
{
  if(std::isfinite(value) == false)
    return QJsonValue(static_cast<double>(value));

  // the shortest decimal number giving the float
  for(int digits = 6; digits < 9; digits++) {
    const double d = QString::number(static_cast<double>(value), 'g', digits).toDouble();
    if(static_cast<float>(d) == value)
      return QJsonValue(d);
  }
  return number(static_cast<double>(value), 9);
}

QJsonValue floatNumber(float value, double factor)
{
  // float precision: 7 significant digits
  return number(floatNumber(value).toDouble() * factor, 7);
}

QJsonValue text(const char* latin1)
{
  return text(QString::fromLatin1(latin1));
}

QJsonValue text(const QString& string)
{
  const QString s = string.trimmed();
  return s.isEmpty() ? QJsonValue(QJsonValue::Undefined) : QJsonValue(s);
}

QByteArray latin1(const QJsonValue& value)
{
  return value.isString() ? value.toString().toLatin1() : QByteArray();
}

QJsonValue dateTimeOfUnixTime(qint64 seconds)
{
  if(seconds == 0)
    return QJsonValue(QJsonValue::Undefined);
  return QJsonValue(QDateTime::fromMSecsSinceEpoch(seconds * 1000, Qt::UTC).toString(Qt::ISODate));
}

bool unixTimeOfDateTime(const QJsonValue& value, qint64& seconds)
{
  seconds = 0;
  if(value.isNull())
    return true;
  if(value.isString() == false)
    return false;

  const QString s = value.toString();
  QDateTime dt = QDateTime::fromString(s, Qt::ISODate);
  if(dt.isValid() == false)
    return false;

  // without time zone: local time of this machine (as in DICOM, where date
  // and time are the local time of the scanner)
  if(QRegExp(".*(Z|[+-]\\d{2}:\\d{2})$").exactMatch(s) == false)
    dt = QDateTime(dt.date(), dt.time(), Qt::LocalTime);

  seconds = dt.toMSecsSinceEpoch() / 1000;
  return true;
}

QJsonValue dateOfUnixTime(qint64 seconds)
{
  if(seconds == 0)
    return QJsonValue(QJsonValue::Undefined);

  // nearest midnight UTC
  const qint64 days = static_cast<qint64>(std::floor((static_cast<double>(seconds) + 43200.0) / 86400.0));
  return QJsonValue(QDate(1970, 1, 1).addDays(days).toString(Qt::ISODate));
}

bool unixTimeOfDate(const QJsonValue& value, qint64& seconds)
{
  seconds = 0;
  if(value.isNull())
    return true;
  const QDate d = date(value);
  if(d.isValid() == false)
    return false;

  // midnight of the local time of this machine, as the times of ECAT7 files are
  // the local time of the scanner (CTI/Siemens, ROVER and
  // CECAT7MainHeader::setPatient_Birth_Date_Qt() write the birth date this way);
  // midnight UTC for a day whose local midnight does not exist
  const QDateTime midnight(d, QTime(0, 0), Qt::LocalTime);
  if(midnight.isValid() && midnight.date() == d && midnight.time() == QTime(0, 0))
    seconds = midnight.toMSecsSinceEpoch() / 1000;
  else
    seconds = static_cast<qint64>(QDate(1970, 1, 1).daysTo(d)) * 86400;
  return true;
}

QDate date(const QJsonValue& value)
{
  return value.isString() ? QDate::fromString(value.toString(), Qt::ISODate) : QDate();
}

QJsonValue strings(const QJsonValue& string)
{
  if(string.isUndefined())
    return string;
  QJsonArray array;
  array.append(string);
  return QJsonValue(array);
}

QJsonValue firstString(const QJsonValue& strings)
{
  const QJsonArray array = strings.toArray();
  return array.isEmpty() ? QJsonValue(QJsonValue::Null) : array.first();
}

QJsonValue code(const QString& value, const QString& scheme, const QString& version, const QString& meaning)
{
  QJsonObject item;
  if(value.trimmed().isEmpty() == false)   item["CodeValue"] = value.trimmed();
  if(scheme.trimmed().isEmpty() == false)  item["CodingSchemeDesignator"] = scheme.trimmed();
  if(version.trimmed().isEmpty() == false) item["CodingSchemeVersion"] = version.trimmed();
  if(meaning.trimmed().isEmpty() == false) item["CodeMeaning"] = meaning.trimmed();
  return item.isEmpty() ? QJsonValue(QJsonValue::Undefined) : QJsonValue(item);
}

//=============================================================================================
// radionuclides

namespace {

// names (as in the DICOM code meanings, e.g. "^18^Fluorine") and chemical
// symbols of the elements up to americium
const struct { const char* name; const char* symbol; } elements[] = {
  { "Hydrogen", "H" },      { "Helium", "He" },       { "Lithium", "Li" },      { "Beryllium", "Be" },
  { "Boron", "B" },         { "Carbon", "C" },        { "Nitrogen", "N" },      { "Oxygen", "O" },
  { "Fluorine", "F" },      { "Neon", "Ne" },         { "Sodium", "Na" },       { "Magnesium", "Mg" },
  { "Aluminum", "Al" },     { "Silicon", "Si" },      { "Phosphorus", "P" },    { "Sulfur", "S" },
  { "Chlorine", "Cl" },     { "Argon", "Ar" },        { "Potassium", "K" },     { "Calcium", "Ca" },
  { "Scandium", "Sc" },     { "Titanium", "Ti" },     { "Vanadium", "V" },      { "Chromium", "Cr" },
  { "Manganese", "Mn" },    { "Iron", "Fe" },         { "Cobalt", "Co" },       { "Nickel", "Ni" },
  { "Copper", "Cu" },       { "Zinc", "Zn" },         { "Gallium", "Ga" },      { "Germanium", "Ge" },
  { "Arsenic", "As" },      { "Selenium", "Se" },     { "Bromine", "Br" },      { "Krypton", "Kr" },
  { "Rubidium", "Rb" },     { "Strontium", "Sr" },    { "Yttrium", "Y" },       { "Zirconium", "Zr" },
  { "Niobium", "Nb" },      { "Molybdenum", "Mo" },   { "Technetium", "Tc" },   { "Ruthenium", "Ru" },
  { "Rhodium", "Rh" },      { "Palladium", "Pd" },    { "Silver", "Ag" },       { "Cadmium", "Cd" },
  { "Indium", "In" },       { "Tin", "Sn" },          { "Antimony", "Sb" },     { "Tellurium", "Te" },
  { "Iodine", "I" },        { "Xenon", "Xe" },        { "Cesium", "Cs" },       { "Barium", "Ba" },
  { "Lanthanum", "La" },    { "Cerium", "Ce" },       { "Praseodymium", "Pr" }, { "Neodymium", "Nd" },
  { "Promethium", "Pm" },   { "Samarium", "Sm" },     { "Europium", "Eu" },     { "Gadolinium", "Gd" },
  { "Terbium", "Tb" },      { "Dysprosium", "Dy" },   { "Holmium", "Ho" },      { "Erbium", "Er" },
  { "Thulium", "Tm" },      { "Ytterbium", "Yb" },    { "Lutetium", "Lu" },     { "Hafnium", "Hf" },
  { "Tantalum", "Ta" },     { "Tungsten", "W" },      { "Rhenium", "Re" },      { "Osmium", "Os" },
  { "Iridium", "Ir" },      { "Platinum", "Pt" },     { "Gold", "Au" },         { "Mercury", "Hg" },
  { "Thallium", "Tl" },     { "Lead", "Pb" },         { "Bismuth", "Bi" },      { "Polonium", "Po" },
  { "Astatine", "At" },     { "Radon", "Rn" },        { "Francium", "Fr" },     { "Radium", "Ra" },
  { "Actinium", "Ac" },     { "Thorium", "Th" },      { "Protactinium", "Pa" }, { "Uranium", "U" },
  { "Neptunium", "Np" },    { "Plutonium", "Pu" },    { "Americium", "Am" },
};

} // namespace

QString bidsRadionuclide(const QString& name)
{
  const QString s = QString(name).remove(QChar('^')).trimmed();
  QRegExp symbolFirst("^([A-Za-z]+)[\\s_-]*(\\d{1,3})(m?)$");
  QRegExp massFirst("^(\\d{1,3})(m?)[\\s_-]*([A-Za-z]+)$");

  QString element, mass, metastable;
  if(symbolFirst.exactMatch(s)) {
    element = symbolFirst.cap(1);
    mass = symbolFirst.cap(2);
    metastable = symbolFirst.cap(3);
  } else if(massFirst.exactMatch(s)) {
    mass = massFirst.cap(1);
    metastable = massFirst.cap(2);
    element = massFirst.cap(3);
  } else {
    return QString();
  }

  QString symbol;
  if(element.size() <= 2) {
    symbol = element.left(1).toUpper() + element.mid(1).toLower();
  } else {
    for(unsigned i=0; i < sizeof(elements) / sizeof(elements[0]); i++) {
      if(element.compare(QLatin1String(elements[i].name), Qt::CaseInsensitive) == 0)
        symbol = QString::fromLatin1(elements[i].symbol);
    }
  }
  if(symbol.isEmpty())
    return QString();

  return symbol + QString::number(mass.toInt()) + metastable;
}

void radionuclideNames(const QString& nuclide, QString& isotope, QString& meaning)
{
  isotope.clear();
  meaning.clear();
  QRegExp parts("^([A-Z][a-z]?)(\\d{1,3})(m?)$");
  if(parts.exactMatch(nuclide) == false)
    return;

  isotope = parts.cap(1) + "-" + parts.cap(2) + parts.cap(3);
  for(unsigned i=0; i < sizeof(elements) / sizeof(elements[0]); i++) {
    if(parts.cap(1) == QLatin1String(elements[i].symbol))
      meaning = "^" + parts.cap(2) + parts.cap(3) + "^" + QString::fromLatin1(elements[i].name);
  }
}

QJsonValue radionuclideCode(const QString& name)
{
  QString isotope, meaning;
  radionuclideNames(bidsRadionuclide(name), isotope, meaning);
  return code(QString(), QString(), QString(), meaning);
}

namespace {

// The codes of the PET radionuclides: DICOM PS3.16, context group CID 4020 "PET
// Radionuclide" (BIDS radionuclide, code value, coding scheme designator: SNOMED CT or
// DICOM). The attributes test checks the table against the context group of pydicom
// (testsuite/attributes/data/dicom_dictionary.json).
const struct { const char* nuclide; const char* value; const char* scheme; } petRadionuclides[] = {
  { "C11",   "40565003",  "SCT"  },   // ^11^Carbon
  { "N13",   "21576001",  "SCT"  },   // ^13^Nitrogen
  { "O14",   "424875009", "SCT"  },   // ^14^Oxygen
  { "O15",   "129504001", "SCT"  },   // ^15^Oxygen
  { "F18",   "77004003",  "SCT"  },   // ^18^Fluorine
  { "Na22",  "71633006",  "SCT"  },   // ^22^Sodium
  { "K38",   "423764008", "SCT"  },   // ^38^Potassium
  { "Sc43",  "126605",    "DCM"  },   // ^43^Scandium
  { "Sc44",  "126600",    "DCM"  },   // ^44^Scandium
  { "Ti45",  "75696008",  "SCT"  },   // ^45^Titanium
  { "Mn51",  "126601",    "DCM"  },   // ^51^Manganese
  { "Fe52",  "69089000",  "SCT"  },   // ^52^Iron
  { "Mn52",  "37225000",  "SCT"  },   // ^52^Manganese
  { "Mn52m", "126607",    "DCM"  },   // ^52m^Manganese
  { "Cu60",  "425364008", "SCT"  },   // ^60^Copper
  { "Cu61",  "71425003",  "SCT"  },   // ^61^Copper
  { "Cu62",  "422934004", "SCT"  },   // ^62^Copper
  { "Zn62",  "65054007",  "SCT"  },   // ^62^Zinc
  { "Cu64",  "3932008",   "SCT"  },   // ^64^Copper
  { "Ga66",  "79477007",  "SCT"  },   // ^66^Gallium
  { "Ga68",  "35337001",  "SCT"  },   // ^68^Gallium
  { "Ge68",  "53315004",  "SCT"  },   // ^68^Germanium
  { "As70",  "126602",    "DCM"  },   // ^70^Arsenic
  { "As72",  "2705002",   "SCT"  },   // ^72^Arsenic
  { "Se73",  "87437000",  "SCT"  },   // ^73^Selenium
  { "Br75",  "17910003",  "SCT"  },   // ^75^Bromine
  { "Br76",  "79523006",  "SCT"  },   // ^76^Bromine
  { "Br77",  "86521004",  "SCT"  },   // ^77^Bromine
  { "Rb82",  "79197006",  "SCT"  },   // ^82^Rubidium
  { "Y86",   "10738001",  "SCT"  },   // ^86^Yttrium
  { "Zr89",  "63360001",  "SCT"  },   // ^89^Zirconium
  { "Nb90",  "126603",    "DCM"  },   // ^90^Niobium
  { "Y90",   "14691008",  "SCT"  },   // ^90^Yttrium
  { "Tc94m", "424079002", "SCT"  },   // ^94m^Technetium
  { "I124",  "40937006",  "SCT"  },   // ^124^Iodine
  { "Tb152", "126606",    "DCM"  },   // ^152^Terbium
};

} // namespace

QJsonValue petRadionuclideCode(const QString& name)
{
  const QString nuclide = bidsRadionuclide(name);
  QString isotope, meaning;
  radionuclideNames(nuclide, isotope, meaning);
  for(unsigned i=0; i < sizeof(petRadionuclides) / sizeof(petRadionuclides[0]) && meaning.isEmpty() == false; i++) {
    if(nuclide == QLatin1String(petRadionuclides[i].nuclide))
      return code(QString::fromLatin1(petRadionuclides[i].value), QString::fromLatin1(petRadionuclides[i].scheme), QString(),
                  meaning);
  }
  return QJsonValue(QJsonValue::Undefined);
}

QString isotopeOfRadionuclideCode(const QJsonValue& code)
{
  QString isotope, meaning;
  radionuclideNames(bidsRadionuclide(code.toObject().value("CodeMeaning").toString()), isotope, meaning);
  return meaning.isEmpty() ? QString() : isotope;
}

QString petUnits(const QString& text)
{
  // (in the order of the standard)
  static const char* const terms[] = {
    "CNTS", "NONE", "CM2", "CM2ML", "PCNT", "CPS", "BQML", "MGMINML", "UMOLMINML", "MLMING", "MLG", "1CM", "UMOLML",
    "PROPCNTS", "PROPCPS", "MLMINML", "MLML", "GML", "STDDEV"
  };

  const QString term = text.trimmed().toUpper();
  for(unsigned i=0; i < sizeof(terms) / sizeof(terms[0]); i++) {
    if(term == QLatin1String(terms[i]))
      return term;
  }
  return QString();
}

} // namespace MedIOHeaderMapping
