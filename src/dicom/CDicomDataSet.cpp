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

//! @file CDicomDataSet.cpp
//! @brief private: contains the implementation of the class CDicomDataSet

#include "CDicomDataSet.h"
#include "CMedIOHeaderMapping.h"

#include <QJsonArray>
#include <QRegExp>
#include <QStringList>
#include <QtEndian>

#include <cmath>
#include <cstring>

#include <rtdebug.h>

namespace {

// value representations of DICOM (PS3.5 6.2)
const char* const knownVRs[] = { "AE", "AS", "AT", "CS", "DA", "DS", "DT", "FD", "FL", "IS", "LO", "LT",
                                 "OB", "OD", "OF", "OL", "OV", "OW", "PN", "SH", "SL", "SQ", "SS", "ST",
                                 "SV", "TM", "UC", "UI", "UL", "UN", "UR", "US", "UT", "UV" };

void append16(QByteArray& out, quint16 v)
{
  uchar b[2];
  qToLittleEndian(v, b);
  out.append(reinterpret_cast<const char*>(b), 2);
}

void append32(QByteArray& out, quint32 v)
{
  uchar b[4];
  qToLittleEndian(v, b);
  out.append(reinterpret_cast<const char*>(b), 4);
}

// VR of an element in implicit VR
QByteArray implicitVR(quint32 tag)
{
  const CMedIOHeaderDictionary::Entry* entry = CMedIOHeaderDictionary::entry(tag);
  if(entry != NULL)
    return QByteArray(entry->vr);
  if(tag == 0x00540016 || tag == 0x00540013)
    return "SQ";
  if(tag == DicomTag::SpecificCharacterSet) return "CS";
  if(tag == DicomTag::CodeValue || tag == DicomTag::CodingSchemeDesignator || tag == DicomTag::CodingSchemeVersion) return "SH";
  if(tag == DicomTag::CodeMeaning) return "LO";
  if(((tag >> 16) & 1) != 0 && (tag & 0xFF00) == 0)
    return "LO"; // private creator
  return "UN";
}

// swap the binary numbers of a value
void swapNumbers(QByteArray& value, int size)
{
  if(size < 2 || value.size() % size != 0)
    return;
  char* p = value.data();
  for(int i=0; i < value.size(); i += size) {
    for(int a=0, b=size-1; a < b; a++, b--)
      qSwap(p[i + a], p[i + b]);
  }
}

//---------------------------------------------------------------------------------------------
// decoding (explicit or implicit VR)

class Decoder
{
  public:
    Decoder(const QByteArray& data, const CDicomDataSet::DecodeOptions& options)
      : m_d(data), m_options(options), m_big(options.bigEndian), m_explicit(options.vr != CDicomDataSet::ImplicitVR)
    {
      // explicit VR if the bytes after the first tag are a VR (as nibabel does it)
      if(options.vr == CDicomDataSet::DetectVR)
        m_explicit = data.size() >= 6 && CDicomDataSet::isKnownVR(data.mid(4, 2));
    }

    // elements of a data set up to end (or the item delimitation of an item
    // of undefined length)
    bool dataSet(qint64& pos, qint64 end, bool undefinedLength, int depth, CDicomDataSet& elements)
    {
      if(depth > m_options.maxDepth)
        return false;

      while(pos + 8 <= end) {
        // the padding of a header extension ends the data set
        if(depth == 0 && m_options.zeroPadded && zeros(pos, end))
          break;

        const quint32 tag = tagAt(pos);
        if(tag == DicomTag::ItemDelimitation) {
          pos += 8;
          return undefinedLength;
        }
        if((tag >> 16) == 0xFFFE)
          return false;

        CDicomDataSet::Element e;
        e.tag = tag;
        quint32 length = 0;
        if(m_explicit) {
          e.vr = m_d.mid(static_cast<int>(pos + 4), 2);
          if(CDicomDataSet::isKnownVR(e.vr) == false)
            return false;
          if(CDicomDataSet::hasLongLength(e.vr)) {
            if(pos + 12 > end)
              return false;
            length = u32(pos + 8);
            pos += 12;
          } else {
            length = u16(pos + 6);
            pos += 8;
          }
        } else {
          e.vr = implicitVR(tag);
          length = u32(pos + 4);
          pos += 8;
        }

        if(e.vr == "SQ" || length == 0xFFFFFFFF) {
          const bool undefinedSequence = (length == 0xFFFFFFFF);
          const qint64 sequenceEnd = undefinedSequence ? end : pos + length;
          if(sequenceEnd > end || items(pos, sequenceEnd, undefinedSequence, depth + 1, e.items) == false)
            return false;
          if(undefinedSequence == false)
            pos = sequenceEnd;
        } else {
          if(pos + length > end)
            return false;
          e.value = m_d.mid(static_cast<int>(pos), static_cast<int>(length));
          if(m_big)
            swapNumbers(e.value, CDicomDataSet::numberSize(e.vr));
          pos += length;
        }
        if(elements.contains(e.tag) == false)
          elements.insert(e);
      }

      // the rest of a data set is padding (the size of an extension is a multiple of 16 bytes)
      if(undefinedLength)
        return false;
      pos = end;
      return true;
    }

  private:
    quint16 u16(qint64 pos) const
    {
      const uchar* p = reinterpret_cast<const uchar*>(m_d.constData()) + pos;
      return m_big ? qFromBigEndian<quint16>(p) : qFromLittleEndian<quint16>(p);
    }

    quint32 u32(qint64 pos) const
    {
      const uchar* p = reinterpret_cast<const uchar*>(m_d.constData()) + pos;
      return m_big ? qFromBigEndian<quint32>(p) : qFromLittleEndian<quint32>(p);
    }

    quint32 tagAt(qint64 pos) const
    {
      return (static_cast<quint32>(u16(pos)) << 16) | u16(pos + 2);
    }

    bool zeros(qint64 pos, qint64 end) const
    {
      for(qint64 i=pos; i < end; i++) {
        if(m_d[static_cast<int>(i)] != '\0')
          return false;
      }
      return true;
    }

    // items of a sequence
    bool items(qint64& pos, qint64 end, bool undefinedLength, int depth, QList<CDicomDataSet>& list)
    {
      while(pos + 8 <= end) {
        const quint32 tag = tagAt(pos);
        const quint32 length = u32(pos + 4);
        pos += 8;
        if(tag == DicomTag::SequenceDelimitation)
          return undefinedLength;
        if(tag != DicomTag::Item)
          return false;

        CDicomDataSet item;
        if(length == 0xFFFFFFFF) {
          if(dataSet(pos, end, true, depth, item) == false)
            return false;
        } else {
          const qint64 itemEnd = pos + length;
          if(itemEnd > end || dataSet(pos, itemEnd, false, depth, item) == false)
            return false;
          pos = itemEnd;
        }
        list.append(item);
      }
      return undefinedLength == false && pos == end;
    }

    const QByteArray& m_d;
    const CDicomDataSet::DecodeOptions m_options;
    bool m_big;
    bool m_explicit;
};

//---------------------------------------------------------------------------------------------
// values of the attributes of CMedIOHeaderDictionary

const struct { const char* key; quint32 tag; const char* vr; } codeFields[] = {
  { "CodeValue", DicomTag::CodeValue, "SH" },
  { "CodingSchemeDesignator", DicomTag::CodingSchemeDesignator, "SH" },
  { "CodingSchemeVersion", DicomTag::CodingSchemeVersion, "SH" },
  { "CodeMeaning", DicomTag::CodeMeaning, "LO" },
};

// value of an attribute in the encoding of its VR, empty if not possible
QByteArray encodedValue(const CMedIOHeaderDictionary::Entry& entry, const QJsonValue& v, bool* nonAscii)
{
  const QByteArray vr(entry.vr);

  switch(entry.type) {
    case CMedIOHeaderDictionary::String:
      return CDicomDataSet::encodeText(v.toString(), vr, false, nonAscii);

    case CMedIOHeaderDictionary::Number: {
      const double d = v.toDouble();
      if(std::isfinite(d) == false)
        return QByteArray();
      if(vr == "IS") {
        const double r = std::floor(d + 0.5);
        if(r < -2147483648.0 || r > 2147483647.0)
          return QByteArray();
        return QByteArray::number(static_cast<qint64>(r));
      }
      // DS: at most 16 characters
      for(int precision=15; precision > 0; precision--) {
        const QByteArray s = QByteArray::number(d, 'g', precision);
        if(s.size() <= 16)
          return s;
      }
      return QByteArray();
    }

    case CMedIOHeaderDictionary::Date:
      return v.toString().remove(QChar('-')).toLatin1();

    case CMedIOHeaderDictionary::Time:
      return v.toString().remove(QChar(':')).toLatin1();

    case CMedIOHeaderDictionary::DateTime: {
      QRegExp iso("^(\\d{4})-(\\d{2})-(\\d{2})T(\\d{2}):(\\d{2})(?::(\\d{2})(\\.\\d{1,6})?)?(Z|[+-]\\d{2}:\\d{2})?$");
      if(iso.exactMatch(v.toString()) == false)
        return QByteArray();
      QString s = iso.cap(1) + iso.cap(2) + iso.cap(3) + iso.cap(4) + iso.cap(5) + iso.cap(6) + iso.cap(7);
      const QString zone = iso.cap(8);
      if(zone == "Z")
        s += "+0000";
      else if(zone.isEmpty() == false)
        s += QString(zone).remove(QChar(':'));
      return s.toLatin1();
    }

    case CMedIOHeaderDictionary::Strings: {
      const QJsonArray array = v.toArray();
      QByteArray joined;
      for(int i=0; i < array.size(); i++) {
        if(i > 0)
          joined.append('\\');
        joined.append(CDicomDataSet::encodeText(array[i].toString().replace(QChar('\\'), QChar(' ')), vr, true, nonAscii));
      }
      return joined;
    }

    case CMedIOHeaderDictionary::Code:
      break; // a sequence, see codeItem()
  }

  return QByteArray();
}

// data set of a code sequence item
CDicomDataSet codeItem(const QJsonObject& code, bool* nonAscii)
{
  CDicomDataSet item;
  for(unsigned i=0; i < sizeof(codeFields) / sizeof(codeFields[0]); i++) {
    const QString s = code.value(QLatin1String(codeFields[i].key)).toString();
    if(s.isEmpty() == false)
      item.insert(CDicomDataSet::Element(codeFields[i].tag, codeFields[i].vr,
                                         CDicomDataSet::encodeText(s, codeFields[i].vr, false, nonAscii)));
  }
  return item;
}

// JSON value of a DICOM value, Undefined if it cannot be converted
QJsonValue decodedValue(const CMedIOHeaderDictionary::Entry& entry, const CDicomDataSet::Element& e, bool utf8)
{
  const QString s = CDicomDataSet::decodeText(e.value, utf8);

  switch(entry.type) {
    case CMedIOHeaderDictionary::String:
      if(s.isEmpty() == false)
        return QJsonValue(s);
    break;

    case CMedIOHeaderDictionary::Number: {
      bool ok = false;
      const double d = s.section(QChar('\\'), 0, 0).trimmed().toDouble(&ok);
      if(ok && std::isfinite(d))
        return MedIOHeaderMapping::number(d);
    }
    break;

    case CMedIOHeaderDictionary::Date: {
      const QString digits = QString(s).remove(QChar('.')).remove(QChar('-'));
      if(QRegExp("^\\d{8}$").exactMatch(digits))
        return QJsonValue(digits.left(4) + "-" + digits.mid(4, 2) + "-" + digits.mid(6, 2));
    }
    break;

    case CMedIOHeaderDictionary::Time: {
      QRegExp tm("^(\\d{2}):?(\\d{2})(?::?(\\d{2})(\\.\\d{1,6})?)?$");
      if(tm.exactMatch(s)) {
        QString t = tm.cap(1) + ":" + tm.cap(2);
        if(tm.cap(3).isEmpty() == false)
          t += ":" + tm.cap(3) + tm.cap(4);
        return QJsonValue(t);
      }
    }
    break;

    case CMedIOHeaderDictionary::DateTime: {
      QRegExp dt("^(\\d{4})(\\d{2})(\\d{2})(\\d{2})(\\d{2})(\\d{2})?(\\.\\d{1,6})?([+-]\\d{4})?$");
      if(dt.exactMatch(s)) {
        QString iso = dt.cap(1) + "-" + dt.cap(2) + "-" + dt.cap(3) + "T" + dt.cap(4) + ":" + dt.cap(5);
        if(dt.cap(6).isEmpty() == false)
          iso += ":" + dt.cap(6) + dt.cap(7);
        const QString zone = dt.cap(8);
        if(zone == "+0000" || zone == "-0000")
          iso += "Z";
        else if(zone.isEmpty() == false)
          iso += zone.left(3) + ":" + zone.mid(3);
        return QJsonValue(iso);
      }
    }
    break;

    case CMedIOHeaderDictionary::Strings: {
      QJsonArray array;
      foreach(const QString& part, s.split(QChar('\\'))) {
        if(part.trimmed().isEmpty() == false)
          array.append(part.trimmed());
      }
      if(array.isEmpty() == false)
        return QJsonValue(array);
    }
    break;

    case CMedIOHeaderDictionary::Code: {
      if(e.items.isEmpty())
        break;
      QJsonObject code;
      for(unsigned i=0; i < sizeof(codeFields) / sizeof(codeFields[0]); i++) {
        const CDicomDataSet::Element* field = e.items.first().find(codeFields[i].tag);
        if(field != NULL && CDicomDataSet::decodeText(field->value, utf8).isEmpty() == false)
          code[QLatin1String(codeFields[i].key)] = CDicomDataSet::decodeText(field->value, utf8);
      }
      if(code.isEmpty() == false)
        return QJsonValue(code);
    }
    break;
  }

  return QJsonValue(QJsonValue::Undefined);
}

} // namespace

//=============================================================================================

CDicomDataSet::CDicomDataSet() : m_bNonAscii(false)
{
}

bool CDicomDataSet::isEmpty() const
{
  return m_elements.isEmpty();
}

int CDicomDataSet::size() const
{
  return m_elements.size();
}

void CDicomDataSet::clear()
{
  m_elements.clear();
  m_bNonAscii = false;
}

const CDicomDataSet::Element* CDicomDataSet::find(quint32 tag) const
{
  const QMap<quint32, Element>::const_iterator it = m_elements.constFind(tag);
  return it == m_elements.constEnd() ? NULL : &it.value();
}

bool CDicomDataSet::contains(quint32 tag) const
{
  return m_elements.contains(tag);
}

QList<CDicomDataSet::Element> CDicomDataSet::elements() const
{
  return m_elements.values();
}

void CDicomDataSet::insert(const Element& element)
{
  m_elements.insert(element.tag, element);
}

void CDicomDataSet::remove(quint32 tag)
{
  m_elements.remove(tag);
}

//---------------------------------------------------------------------------------------------
// decoding and encoding

bool CDicomDataSet::decode(const QByteArray& data, const DecodeOptions& options)
{
  ENTER();
  qint64 pos = 0;
  bool result = Decoder(data, options).dataSet(pos, data.size(), false, 0, *this);
  RETURN(result);
  return result;
}

QByteArray CDicomDataSet::encode() const
{
  QByteArray out;
  for(QMap<quint32, Element>::const_iterator e = m_elements.constBegin(); e != m_elements.constEnd(); ++e) {
    if(e->vr == "SQ") {
      QByteArray items;
      foreach(const CDicomDataSet& item, e->items) {
        const QByteArray dataSet = item.encode();
        append16(items, static_cast<quint16>(DicomTag::Item >> 16));
        append16(items, static_cast<quint16>(DicomTag::Item & 0xFFFF));
        append32(items, static_cast<quint32>(dataSet.size()));
        items.append(dataSet);
      }
      out.append(encodeElement(e->tag, e->vr, items));
    } else {
      out.append(encodeElement(e->tag, e->vr, e->value));
    }
  }
  return out;
}

QByteArray CDicomDataSet::encodeElement(quint32 tag, const QByteArray& vr, const QByteArray& elementValue)
{
  QByteArray value = elementValue;
  if(value.size() % 2 != 0)
    value.append(vr == "UI" || vr == "OB" ? '\0' : ' ');

  QByteArray out;
  append16(out, static_cast<quint16>(tag >> 16));
  append16(out, static_cast<quint16>(tag & 0xFFFF));
  out.append(vr);
  if(hasLongLength(vr)) {
    append16(out, 0);
    append32(out, static_cast<quint32>(value.size()));
  } else {
    if(value.size() > 0xFFFF)
      return QByteArray();
    append16(out, static_cast<quint16>(value.size()));
  }
  out.append(value);
  return out;
}

//---------------------------------------------------------------------------------------------
// value representations

bool CDicomDataSet::isKnownVR(const QByteArray& vr)
{
  for(unsigned i=0; i < sizeof(knownVRs) / sizeof(knownVRs[0]); i++) {
    if(vr == knownVRs[i])
      return true;
  }
  return false;
}

bool CDicomDataSet::hasLongLength(const QByteArray& vr)
{
  static const char* const vrs[] = { "OB", "OD", "OF", "OL", "OV", "OW", "SQ", "SV", "UC", "UN", "UR", "UT", "UV" };
  for(unsigned i=0; i < sizeof(vrs) / sizeof(vrs[0]); i++) {
    if(vr == vrs[i])
      return true;
  }
  return false;
}

int CDicomDataSet::maxLength(const QByteArray& vr)
{
  if(vr == "AS") return 4;
  if(vr == "CS" || vr == "SH" || vr == "DS") return 16;
  if(vr == "IS") return 12;
  if(vr == "LO" || vr == "PN" || vr == "UI") return 64;
  return 0;
}

int CDicomDataSet::numberSize(const QByteArray& vr)
{
  if(vr == "US" || vr == "SS" || vr == "OW" || vr == "AT") return 2;   // AT: group and element
  if(vr == "UL" || vr == "SL" || vr == "FL" || vr == "OF" || vr == "OL") return 4;
  if(vr == "FD" || vr == "OD" || vr == "SV" || vr == "UV" || vr == "OV") return 8;
  return 1;
}

//---------------------------------------------------------------------------------------------
// values

bool CDicomDataSet::isUtf8() const
{
  const Element* charset = find(DicomTag::SpecificCharacterSet);
  return charset != NULL && charset->value.contains("ISO_IR 192");
}

QString CDicomDataSet::text(quint32 tag) const
{
  const Element* e = find(tag);
  return e == NULL ? QString() : decodeText(e->value, isUtf8());
}

QString CDicomDataSet::decodeText(const QByteArray& value, bool utf8)
{
  QByteArray b = value;
  while(b.endsWith('\0') || b.endsWith(' '))
    b.chop(1);
  return (utf8 ? QString::fromUtf8(b) : QString::fromLatin1(b)).trimmed();
}

QByteArray CDicomDataSet::encodeText(const QString& text, const QByteArray& vr, bool multiple, bool* nonAscii)
{
  QString s = text;
  if(multiple == false)
    s.replace(QChar('\\'), QChar(' '));
  for(int i=0; i < s.size(); i++) {
    if(s[i].unicode() > 127 && nonAscii != NULL)
      *nonAscii = true;
  }
  QByteArray b = s.toLatin1();
  const int max = maxLength(vr);
  if(max > 0 && b.size() > max)
    b = b.left(max);
  return b;
}

QJsonArray CDicomDataSet::decodeDoubles(const QByteArray& value, bool bigEndian, double factor)
{
  QJsonArray array;
  if(value.size() % 8 != 0)
    return array;
  for(int i=0; i < value.size(); i += 8) {
    const uchar* p = reinterpret_cast<const uchar*>(value.constData()) + i;
    const quint64 bits = bigEndian ? qFromBigEndian<quint64>(p) : qFromLittleEndian<quint64>(p);
    double d = 0.0;
    memcpy(&d, &bits, sizeof(d));
    if(std::isfinite(d) == false)
      return QJsonArray();
    array.append(MedIOHeaderMapping::number(d * factor));
  }
  return array;
}

QByteArray CDicomDataSet::encodeDoubles(const QJsonArray& numbers, double factor)
{
  QByteArray out;
  for(int i=0; i < numbers.size(); i++) {
    double d = numbers[i].toDouble() * factor;
    quint64 bits = 0;
    memcpy(&bits, &d, sizeof(bits));
    uchar b[8];
    qToLittleEndian(bits, b);
    out.append(reinterpret_cast<const char*>(b), 8);
  }
  return out;
}

//---------------------------------------------------------------------------------------------
// attributes of CMedIOHeaderDictionary

bool CDicomDataSet::setAttribute(const CMedIOHeaderDictionary::Entry& entry, const QJsonValue& value)
{
  Element e;
  e.tag = entry.tag;
  e.vr = entry.vr;

  if(entry.type == CMedIOHeaderDictionary::Code) {
    const CDicomDataSet item = codeItem(value.toObject(), &m_bNonAscii);
    if(item.isEmpty())
      return false;
    e.vr = "SQ";
    e.items.append(item);
  } else {
    e.value = encodedValue(entry, value, &m_bNonAscii);
    if(e.value.isEmpty() || encodeElement(e.tag, e.vr, e.value).isEmpty())
      return false;
  }

  if(entry.sequence == 0) {
    insert(e);
  } else {
    // the first item of the sequence holding the attribute
    Element sequence(entry.sequence, "SQ", QByteArray());
    if(const Element* existing = find(entry.sequence))
      sequence = *existing;
    if(sequence.items.isEmpty())
      sequence.items.append(CDicomDataSet());
    sequence.items[0].insert(e);
    insert(sequence);
  }

  return true;
}

void CDicomDataSet::setAttributes(const QJsonObject& attributes, CMedIOHeaderDictionary::Scope scope)
{
  foreach(const CMedIOHeaderDictionary::Entry* entry, CMedIOHeaderDictionary::entries()) {
    if(entry->scope != scope)
      continue;
    const QJsonValue value = attributes.value(QLatin1String(entry->keyword));
    if(value.isUndefined() || value.isNull() || CMedIOHeaderDictionary::isValid(*entry, value) == false)
      continue;
    setAttribute(*entry, value);
  }
}

QJsonValue CDicomDataSet::attribute(const CMedIOHeaderDictionary::Entry& entry) const
{
  const Element* e = NULL;
  if(entry.sequence == 0) {
    e = find(entry.tag);
  } else {
    const Element* sequence = find(entry.sequence);
    if(sequence != NULL && sequence->vr == "SQ" && sequence->items.isEmpty() == false)
      e = sequence->items.first().find(entry.tag);
  }

  if(e != NULL) {
    const QJsonValue value = decodedValue(entry, *e, isUtf8());
    if(value.isUndefined() == false && CMedIOHeaderDictionary::isValid(entry, value))
      return value;
  }
  return QJsonValue(QJsonValue::Undefined);
}

void CDicomDataSet::attributes(CMedIOHeaderDictionary::Scope scope, QJsonObject& attributes) const
{
  foreach(const CMedIOHeaderDictionary::Entry* entry, CMedIOHeaderDictionary::entries()) {
    if(entry->scope != scope)
      continue;
    const QJsonValue value = attribute(*entry);
    if(value.isUndefined() == false)
      attributes[QLatin1String(entry->keyword)] = value;
  }
}

bool CDicomDataSet::hasNonAscii() const
{
  return m_bNonAscii;
}
