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
#include "CDicomDictionary.h"
#include "CMedIOHeaderMapping.h"

#include <QJsonArray>
#include <QRegExp>
#include <QStringList>
#include <QTextCodec>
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

// The elements whose value representation is US or SS, depending on Pixel Representation
// (0028,0103) of their data set (PS3.6). The data dictionary gives US: elements decoded
// in implicit VR become SS if the pixels are signed.
void signedPixelElements(CDicomDataSet& dataSet)
{
  static const quint32 tags[] = { 0x00280106, 0x00280107, 0x00280108, 0x00280109, 0x00280110, 0x00280111,
                                  0x00280120, 0x00280121 };

  const CDicomDataSet::Element* representation = dataSet.find(DicomTag::PixelRepresentation);
  if(representation == NULL || representation->value.size() != 2 || representation->value[0] != 1)
    return;

  for(unsigned i=0; i < sizeof(tags) / sizeof(tags[0]); i++) {
    const CDicomDataSet::Element* e = dataSet.find(tags[i]);
    if(e != NULL && e->vr == "US" && DicomDictionary::isPrivate(e->tag) == false) {
      CDicomDataSet::Element changed = *e;
      changed.vr = "SS";
      dataSet.insert(changed);
    }
  }
}

// the codec of a defined term of Specific Character Set (PS3.3 C.12.1.1.2), with or
// without code extensions ("ISO_IR 100", "ISO 2022 IR 100"); NULL for Latin-1, the
// default repertoire and unknown terms
QTextCodec* codecOfCharacterSet(const QByteArray& term)
{
  static const struct { const char* number; const char* codec; } sets[] = {
    { "101", "ISO-8859-2" }, { "109", "ISO-8859-3" }, { "110", "ISO-8859-4" }, { "144", "ISO-8859-5" },
    { "127", "ISO-8859-6" }, { "126", "ISO-8859-7" }, { "138", "ISO-8859-8" }, { "148", "ISO-8859-9" },
    { "203", "ISO-8859-15" }, { "166", "TIS-620" }, { "13", "Shift_JIS" }, { "192", "UTF-8" },
  };

  const QByteArray name = term.trimmed();
  if(name == "GB18030" || name == "GBK")
    return QTextCodec::codecForName(name);

  QByteArray number;
  if(name.startsWith("ISO_IR "))
    number = name.mid(7).trimmed();
  else if(name.startsWith("ISO 2022 IR "))
    number = name.mid(12).trimmed();
  for(unsigned i=0; i < sizeof(sets) / sizeof(sets[0]); i++) {
    if(number == sets[i].number)
      return QTextCodec::codecForName(sets[i].codec);
  }
  return NULL;
}

//---------------------------------------------------------------------------------------------
// decoding (explicit or implicit VR)

class Decoder
{
  public:
    Decoder(const QByteArray& data, const CDicomDataSet::DecodeOptions& options, CDicomDataSet::DecodeResult* result)
      : m_d(data), m_options(options), m_pResult(result), m_big(options.bigEndian),
        m_explicit(options.vr != CDicomDataSet::ImplicitVR), m_stopped(false)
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
          e.vr = DicomDictionary::vr(tag);
          length = u32(pos + 4);
          pos += 8;
        }

        if(depth == 0 && m_options.stopAtPixelData &&
           (tag == DicomTag::PixelData || tag == DicomTag::FloatPixelData || tag == DicomTag::DoubleFloatPixelData)) {
          if(m_pResult != NULL) {
            m_pResult->pixelTag = tag;
            m_pResult->pixelVR = e.vr;
            m_pResult->pixelLength = length;
            m_pResult->pixelOffset = pos;
          }
          m_stopped = true;
          return true;
        }

        if((e.vr == "OB" || e.vr == "OW") && length == 0xFFFFFFFF) {
          // an encapsulated value (e.g. the compressed pixel data of an icon): its
          // fragments are skipped, the element has no value
          if(fragments(pos, end) == false)
            return false;
        } else if(e.vr == "SQ" || length == 0xFFFFFFFF) {
          const bool undefinedSequence = (length == 0xFFFFFFFF);
          const qint64 sequenceEnd = undefinedSequence ? end : pos + length;
          // a sequence of unknown VR in an explicit VR data set is encoded in implicit VR
          // little endian (PS3.5 6.2.2)
          const bool unknown = m_explicit && e.vr == "UN";
          const bool explicitVR = m_explicit;
          const bool big = m_big;
          if(unknown) {
            m_explicit = false;
            m_big = false;
            e.vr = "SQ";
          }
          const bool ok = sequenceEnd <= end && items(pos, sequenceEnd, undefinedSequence, depth + 1, e.items);
          m_explicit = explicitVR;
          m_big = big;
          if(ok == false)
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

    bool stopped() const { return m_stopped; }

  private:
    // the fragments of an encapsulated value, up to the sequence delimitation
    bool fragments(qint64& pos, qint64 end)
    {
      while(pos + 8 <= end) {
        const quint32 tag = tagAt(pos);
        const quint32 length = u32(pos + 4);
        pos += 8;
        if(tag == DicomTag::SequenceDelimitation)
          return true;
        if(tag != DicomTag::Item || length == 0xFFFFFFFF || pos + length > end)
          return false;
        pos += length;
      }
      return false;
    }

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
        signedPixelElements(item);
        list.append(item);
      }
      return undefinedLength == false && pos == end;
    }

    const QByteArray& m_d;
    const CDicomDataSet::DecodeOptions m_options;
    CDicomDataSet::DecodeResult* m_pResult;
    bool m_big;
    bool m_explicit;
    bool m_stopped;
};

QByteArray decimalString(double d);

//---------------------------------------------------------------------------------------------
// values of the attributes of CMedIOHeaderDictionary

const struct { const char* key; quint32 tag; const char* vr; } codeFields[] = {
  { "CodeValue", DicomTag::CodeValue, "SH" },
  { "CodingSchemeDesignator", DicomTag::CodingSchemeDesignator, "SH" },
  { "CodingSchemeVersion", DicomTag::CodingSchemeVersion, "SH" },
  { "CodeMeaning", DicomTag::CodeMeaning, "LO" },
};

// value of an attribute in the encoding of its VR, empty if not possible
QByteArray encodedValue(const CMedIOHeaderDictionary::Entry& entry, const QJsonValue& v, bool* nonAscii, bool utf8)
{
  const QByteArray vr(entry.vr);

  switch(entry.type) {
    case CMedIOHeaderDictionary::String:
      return CDicomDataSet::encodeText(v.toString(), vr, false, nonAscii, utf8);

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
        joined.append(CDicomDataSet::encodeText(array[i].toString().replace(QChar('\\'), QChar(' ')), vr, true, nonAscii, utf8));
      }
      return joined;
    }

    case CMedIOHeaderDictionary::Code:
      break; // a sequence, see setCode()
  }

  return QByteArray();
}

// set the code of a code sequence item: its other elements are kept
// @return false (item not changed) if the code has none of the fields
bool setCode(CDicomDataSet& item, const QJsonObject& code, bool* nonAscii, bool utf8)
{
  CDicomDataSet fields;
  for(unsigned i=0; i < sizeof(codeFields) / sizeof(codeFields[0]); i++) {
    const QString s = code.value(QLatin1String(codeFields[i].key)).toString();
    if(s.isEmpty() == false)
      fields.insert(CDicomDataSet::Element(codeFields[i].tag, codeFields[i].vr,
                                           CDicomDataSet::encodeText(s, codeFields[i].vr, false, nonAscii, utf8)));
  }
  if(fields.isEmpty())
    return false;

  for(unsigned i=0; i < sizeof(codeFields) / sizeof(codeFields[0]); i++)
    item.remove(codeFields[i].tag);
  foreach(const CDicomDataSet::Element& field, fields.elements())
    item.insert(field);
  return true;
}

// JSON value of a DICOM value, Undefined if it cannot be converted
QJsonValue decodedValue(const CMedIOHeaderDictionary::Entry& entry, const CDicomDataSet::Element& e, const QByteArray& characterSet)
{
  const QString s = CDicomDataSet::decodeText(e.value, characterSet);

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
        const QString text = e.items.first().text(codeFields[i].tag);
        if(field != NULL && text.isEmpty() == false)
          code[QLatin1String(codeFields[i].key)] = text;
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

CDicomDataSet::CDicomDataSet() : m_bNonAscii(false), m_bUtf8(false)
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
  m_characterSet.clear();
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

bool CDicomDataSet::decode(const QByteArray& data, const DecodeOptions& options, DecodeResult* decoded)
{
  ENTER();
  qint64 pos = 0;
  if(decoded != NULL)
    *decoded = DecodeResult();

  Decoder decoder(data, options, decoded);
  bool result = decoder.dataSet(pos, data.size(), false, 0, *this);
  if(decoded != NULL)
    decoded->end = decoder.stopped() ? decoded->pixelOffset : pos;

  signedPixelElements(*this);
  inheritCharacterSet(m_characterSet);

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

QByteArray CDicomDataSet::encodeImplicit() const
{
  QByteArray out;
  for(QMap<quint32, Element>::const_iterator e = m_elements.constBegin(); e != m_elements.constEnd(); ++e) {
    if(e->vr == "SQ") {
      QByteArray items;
      foreach(const CDicomDataSet& item, e->items) {
        const QByteArray dataSet = item.encodeImplicit();
        append16(items, static_cast<quint16>(DicomTag::Item >> 16));
        append16(items, static_cast<quint16>(DicomTag::Item & 0xFFFF));
        append32(items, static_cast<quint32>(dataSet.size()));
        items.append(dataSet);
      }
      out.append(encodeImplicitElement(e->tag, e->vr, items));
    } else {
      out.append(encodeImplicitElement(e->tag, e->vr, e->value));
    }
  }
  return out;
}

QByteArray CDicomDataSet::encodeImplicitElement(quint32 tag, const QByteArray& vr, const QByteArray& elementValue)
{
  QByteArray value = elementValue;
  if(value.size() % 2 != 0)
    value.append(vr == "UI" || vr == "OB" ? '\0' : ' ');

  QByteArray out;
  append16(out, static_cast<quint16>(tag >> 16));
  append16(out, static_cast<quint16>(tag & 0xFFFF));
  append32(out, static_cast<quint32>(value.size()));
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

QByteArray CDicomDataSet::characterSet() const
{
  const Element* own = find(DicomTag::SpecificCharacterSet);
  return own != NULL ? own->value : m_characterSet;
}

void CDicomDataSet::inheritCharacterSet(const QByteArray& characterSet)
{
  m_characterSet = characterSet;

  const QByteArray set = this->characterSet();
  for(QMap<quint32, Element>::iterator e = m_elements.begin(); e != m_elements.end(); ++e) {
    for(int i=0; i < e->items.size(); i++)
      e->items[i].inheritCharacterSet(set);
  }
}

QString CDicomDataSet::text(quint32 tag) const
{
  const Element* e = find(tag);
  return e == NULL ? QString() : decodeText(e->value, characterSet());
}

QStringList CDicomDataSet::texts(quint32 tag) const
{
  QStringList values;
  const Element* e = find(tag);
  if(e != NULL && e->value.isEmpty() == false) {
    const QString decoded = decodeText(e->value, characterSet());
    if(e->vr == "LT" || e->vr == "ST" || e->vr == "UT" || e->vr == "UR") {
      // text with a single value, which may contain a backslash
      values.append(decoded);
    } else {
      foreach(const QString& part, decoded.split(QChar('\\')))
        values.append(part.trimmed());
    }
  }
  return values;
}

QString CDicomDataSet::decodeText(const QByteArray& value, const QByteArray& characterSet, bool trim)
{
  QByteArray b = value;
  while(b.endsWith('\0') || b.endsWith(' '))
    b.chop(1);

  const QList<QByteArray> terms = characterSet.split('\\');
  QTextCodec* codec = NULL;
  for(int i=0; i < terms.size() && codec == NULL; i++)
    codec = codecOfCharacterSet(terms[i]);

  // code extensions (ISO 2022): the multi byte character sets are switched to with
  // escape sequences
  if(terms.size() > 1 && b.contains('\x1b')) {
    QTextCodec* extended = NULL;
    foreach(const QByteArray& term, terms) {
      const QByteArray name = term.trimmed();
      if(name == "ISO 2022 IR 87" || name == "ISO 2022 IR 159") {
        extended = QTextCodec::codecForName("ISO-2022-JP");
      } else if(name == "ISO 2022 IR 149") {
        extended = QTextCodec::codecForName("EUC-KR");
        b.replace("\x1b$)C", "");
      } else if(name == "ISO 2022 IR 58") {
        extended = QTextCodec::codecForName("GB2312");
        b.replace("\x1b$)A", "");
      }
    }
    if(extended != NULL)
      codec = extended;
  }

  const QString text = (codec != NULL ? codec->toUnicode(b) : QString::fromLatin1(b));
  return trim ? text.trimmed() : text;
}

bool CDicomDataSet::numbers(quint32 tag, QList<double>& values) const
{
  values.clear();
  const Element* e = find(tag);
  if(e == NULL || e->value.isEmpty())
    return false;

  const QByteArray& vr = e->vr;
  const uchar* p = reinterpret_cast<const uchar*>(e->value.constData());
  const int size = numberSize(vr);
  const bool binary = (vr == "US" || vr == "SS" || vr == "UL" || vr == "SL" || vr == "UV" || vr == "SV" ||
                       vr == "FL" || vr == "FD");

  if(binary) {
    if(e->value.size() % size != 0)
      return false;
    for(int i=0; i < e->value.size(); i += size) {
      double d = 0.0;
      if(vr == "US")      d = qFromLittleEndian<quint16>(p + i);
      else if(vr == "SS") d = qFromLittleEndian<qint16>(p + i);
      else if(vr == "UL") d = qFromLittleEndian<quint32>(p + i);
      else if(vr == "SL") d = qFromLittleEndian<qint32>(p + i);
      else if(vr == "UV") d = static_cast<double>(qFromLittleEndian<quint64>(p + i));
      else if(vr == "SV") d = static_cast<double>(qFromLittleEndian<qint64>(p + i));
      else if(vr == "FL") {
        const quint32 bits = qFromLittleEndian<quint32>(p + i);
        float f = 0.0f;
        memcpy(&f, &bits, sizeof(f));
        d = f;
      } else {
        const quint64 bits = qFromLittleEndian<quint64>(p + i);
        memcpy(&d, &bits, sizeof(d));
      }
      values.append(d);
    }
  } else if(vr == "AT") {
    // tags: group and element
    if(e->value.size() % 4 != 0)
      return false;
    for(int i=0; i < e->value.size(); i += 4)
      values.append((static_cast<quint32>(qFromLittleEndian<quint16>(p + i)) << 16) | qFromLittleEndian<quint16>(p + i + 2));
  } else if(vr == "OB" || vr == "OW" || vr == "OF" || vr == "OD" || vr == "OL" || vr == "OV" || vr == "UN" ||
            vr == "SQ") {
    return false;
  } else {
    foreach(const QString& part, decodeText(e->value).split(QChar('\\'))) {
      bool ok = false;
      const double d = part.trimmed().toDouble(&ok);
      if(ok == false) {
        values.clear();
        return false;
      }
      values.append(d);
    }
  }

  foreach(double d, values) {
    if(std::isfinite(d) == false) {
      values.clear();
      return false;
    }
  }
  return values.isEmpty() == false;
}

double CDicomDataSet::number(quint32 tag, double defaultValue, int index) const
{
  QList<double> values;
  return (numbers(tag, values) && index >= 0 && index < values.size()) ? values[index] : defaultValue;
}

bool CDicomDataSet::hasNumbers(quint32 tag, int count) const
{
  QList<double> values;
  return numbers(tag, values) && values.size() >= count;
}

QByteArray CDicomDataSet::encodeText(const QString& text, const QByteArray& vr, bool multiple, bool* nonAscii, bool utf8)
{
  QString s = text;
  if(multiple == false)
    s.replace(QChar('\\'), QChar(' '));

  // (the lengths of the value representations count characters)
  const int max = maxLength(vr);
  if(max > 0 && s.size() > max) {
    s.truncate(max);
    if(s.isEmpty() == false && s.at(s.size() - 1).isHighSurrogate())
      s.chop(1);
  }
  for(int i=0; i < s.size(); i++) {
    if(s[i].unicode() > 127 && nonAscii != NULL)
      *nonAscii = true;
  }
  return utf8 ? s.toUtf8() : s.toLatin1();
}

QByteArray CDicomDataSet::encodeDecimal(double value)
{
  return std::isfinite(value) ? decimalString(value) : QByteArray();
}

void CDicomDataSet::setText(quint32 tag, const QByteArray& vr, const QString& text)
{
  // (the length of every value is limited)
  QByteArray value;
  const bool single = (vr == "LT" || vr == "ST" || vr == "UT" || vr == "UR");
  const QStringList parts = single ? QStringList(text) : text.split(QChar('\\'));
  for(int i=0; i < parts.size(); i++) {
    if(i > 0)
      value.append('\\');
    value.append(encodeText(parts[i], vr, true, &m_bNonAscii, m_bUtf8));
  }
  insert(Element(tag, vr, value));
}

void CDicomDataSet::setDecimals(quint32 tag, const QList<double>& values)
{
  QByteArray value;
  for(int i=0; i < values.size(); i++) {
    if(i > 0)
      value.append('\\');
    value.append(encodeDecimal(values[i]));
  }
  insert(Element(tag, "DS", value));
}

void CDicomDataSet::setUnsigned(quint32 tag, quint16 value)
{
  QByteArray bytes;
  append16(bytes, value);
  insert(Element(tag, "US", bytes));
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

  // the data set holding the element: this one, or the first item of a sequence
  Element sequence(entry.sequence, "SQ", QByteArray());
  if(entry.sequence != 0) {
    const Element* existing = find(entry.sequence);
    if(existing != NULL && existing->vr == "SQ")
      sequence = *existing;
    if(sequence.items.isEmpty())
      sequence.items.append(CDicomDataSet());
  }
  CDicomDataSet& target = (entry.sequence != 0) ? sequence.items[0] : *this;

  if(entry.type == CMedIOHeaderDictionary::Code) {
    // the code of the first item of the code sequence, whose other elements and the
    // other items of the sequence are kept
    e.vr = "SQ";
    const Element* existing = target.find(entry.tag);
    if(existing != NULL && existing->vr == "SQ")
      e.items = existing->items;
    if(e.items.isEmpty())
      e.items.append(CDicomDataSet());
    if(setCode(e.items[0], value.toObject(), &m_bNonAscii, m_bUtf8) == false)
      return false;
  } else {
    bool nonAscii = false;
    e.value = encodedValue(entry, value, &nonAscii, m_bUtf8);
    if(e.value.isEmpty() || encodeElement(e.tag, e.vr, e.value).isEmpty())
      return false;
    m_bNonAscii = m_bNonAscii || nonAscii;
  }

  target.insert(e);
  if(entry.sequence != 0)
    insert(sequence);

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
    const QJsonValue value = decodedValue(entry, *e, characterSet());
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

void CDicomDataSet::setUtf8(bool utf8)
{
  m_bUtf8 = utf8;
}

bool CDicomDataSet::isUtf8() const
{
  return m_bUtf8;
}

//---------------------------------------------------------------------------------------------
// all elements as JSON

namespace {

const double maxJsonInteger = 9007199254740992.0;   // 2^53: the integers a JSON number holds exactly

bool isBinaryVR(const QByteArray& vr)
{
  return vr == "OB" || vr == "OD" || vr == "OF" || vr == "OL" || vr == "OV" || vr == "OW" || vr == "UN";
}

bool isBinaryNumberVR(const QByteArray& vr)
{
  return vr == "US" || vr == "SS" || vr == "UL" || vr == "SL" || vr == "UV" || vr == "SV" || vr == "FL" || vr == "FD";
}

// text with one value, in which a backslash is no separator
bool isSingleTextVR(const QByteArray& vr)
{
  return vr == "LT" || vr == "ST" || vr == "UT" || vr == "UR";
}

// one value or, of elements that can have several values, an array
QJsonValue valueOrArray(const QJsonArray& values, bool multiple)
{
  if(values.size() == 1 && multiple == false)
    return values.first();
  return QJsonValue(values);
}

// the value of an element as JSON; Undefined if it has to be given by its bytes
QJsonValue jsonValue(const CDicomDataSet::Element& e, const QByteArray& characterSet, bool multiple)
{
  const QByteArray& vr = e.vr;

  if(vr == "SQ") {
    QJsonArray items;
    foreach(const CDicomDataSet& item, e.items)
      items.append(item.toJson());
    return QJsonValue(items);
  }
  if(isBinaryVR(vr) || CDicomDataSet::isKnownVR(vr) == false)
    return QJsonValue(QJsonValue::Undefined);
  if(e.value.isEmpty())
    return QJsonValue(QJsonValue::Null);

  QJsonArray values;

  if(isBinaryNumberVR(vr) || vr == "AT") {
    const int size = (vr == "AT") ? 4 : CDicomDataSet::numberSize(vr);
    const uchar* p = reinterpret_cast<const uchar*>(e.value.constData());
    if(e.value.size() % size != 0)
      return QJsonValue(QJsonValue::Undefined);
    for(int i=0; i < e.value.size(); i += size) {
      if(vr == "AT") {
        const quint32 tag = (static_cast<quint32>(qFromLittleEndian<quint16>(p + i)) << 16) | qFromLittleEndian<quint16>(p + i + 2);
        values.append(CMedIOHeaderDictionary::tagString(tag));
        continue;
      }
      double d = 0.0;
      if(vr == "US")      d = qFromLittleEndian<quint16>(p + i);
      else if(vr == "SS") d = qFromLittleEndian<qint16>(p + i);
      else if(vr == "UL") d = qFromLittleEndian<quint32>(p + i);
      else if(vr == "SL") d = qFromLittleEndian<qint32>(p + i);
      else if(vr == "UV") {
        const quint64 v = qFromLittleEndian<quint64>(p + i);
        if(v > static_cast<quint64>(maxJsonInteger))
          return QJsonValue(QJsonValue::Undefined);
        d = static_cast<double>(v);
      } else if(vr == "SV") {
        const qint64 v = qFromLittleEndian<qint64>(p + i);
        if(v > static_cast<qint64>(maxJsonInteger) || v < -static_cast<qint64>(maxJsonInteger))
          return QJsonValue(QJsonValue::Undefined);
        d = static_cast<double>(v);
      } else if(vr == "FL") {
        const quint32 bits = qFromLittleEndian<quint32>(p + i);
        float f = 0.0f;
        memcpy(&f, &bits, sizeof(f));
        d = f;
      } else {
        const quint64 bits = qFromLittleEndian<quint64>(p + i);
        memcpy(&d, &bits, sizeof(d));
      }
      if(std::isfinite(d) == false)
        return QJsonValue(QJsonValue::Undefined);
      values.append(d);
    }
    return valueOrArray(values, multiple);
  }

  if(isSingleTextVR(vr)) {
    // (leading spaces can be part of the text of LT, ST and UT)
    const QString text = CDicomDataSet::decodeText(e.value, characterSet, vr == "UR");
    return text.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(text);
  }

  // the text is decoded before it is split: a byte of a multi byte character can be the
  // one of a backslash
  QStringList parts = CDicomDataSet::decodeText(e.value, characterSet).split(QChar('\\'));
  for(int i=0; i < parts.size(); i++)
    parts[i] = parts[i].trimmed();
  if(parts.size() == 1 && parts.first().isEmpty())
    return QJsonValue(QJsonValue::Null);

  if(vr == "DS" || vr == "IS") {
    // numbers, unless one of the values is none
    const QRegExp integer("^[+-]?[0-9]+$");
    const QRegExp decimal("^[+-]?([0-9]+\\.?[0-9]*|\\.[0-9]+)([eE][+-]?[0-9]+)?$");
    foreach(const QString& part, parts) {
      bool ok = false;
      const double d = part.toDouble(&ok);
      if(ok == false || std::isfinite(d) == false || (vr == "IS" ? integer : decimal).exactMatch(part) == false ||
         (vr == "IS" && std::fabs(d) > maxJsonInteger)) {
        values = QJsonArray();
        break;
      }
      values.append(d);
    }
    if(values.isEmpty() == false)
      return valueOrArray(values, multiple);
  }

  foreach(const QString& part, parts)
    values.append(part);
  return valueOrArray(values, multiple);
}

// the shortest decimal string of a number that gives the number again, without exponent
// if that is not longer than the 16 characters of a value of DS; a number that needs more
// characters is rounded to 16 characters
QByteArray decimalString(double d)
{
  if(d == 0.0)
    return QByteArray("0");

  for(int precision=1; precision <= 17; precision++) {
    const QByteArray s = QByteArray::number(d, 'g', precision);
    if(s.toDouble() != d)
      continue;
    if(s.contains('e')) {
      const int exponent = static_cast<int>(std::floor(std::log10(std::fabs(d))));
      const QByteArray fixed = QByteArray::number(d, 'f', qBound(0, precision - 1 - exponent, 30));
      if(fixed.size() <= 16 && fixed.toDouble() == d)
        return fixed;
    }
    if(s.size() <= 16)
      return s;
    break;
  }
  for(int precision=15; precision > 0; precision--) {
    const QByteArray s = QByteArray::number(d, 'g', precision);
    if(s.size() <= 16)
      return s;
  }
  return QByteArray();
}

QByteArray encodedText(const QString& text, bool utf8, bool* nonAscii)
{
  for(int i=0; i < text.size(); i++) {
    if(text[i].unicode() > 127)
      *nonAscii = true;
  }
  return utf8 ? text.toUtf8() : text.toLatin1();
}

template <typename T> void appendNumber(QByteArray& out, T v)
{
  uchar b[sizeof(T)];
  qToLittleEndian(v, b);
  out.append(reinterpret_cast<const char*>(b), sizeof(T));
}

// the value of an element from its JSON value (not of SQ); false if it is no value of the VR
bool encodedJsonValue(const QByteArray& vr, const QJsonValue& json, bool utf8, bool* nonAscii, QByteArray& value)
{
  value.clear();
  if(json.isNull())
    return true;
  if(isBinaryVR(vr) || CDicomDataSet::isKnownVR(vr) == false || vr == "SQ")
    return false;

  QJsonArray values;
  if(json.isArray())
    values = json.toArray();
  else
    values.append(json);
  if(isSingleTextVR(vr) && (json.isString() == false))
    return false;

  for(int i=0; i < values.size(); i++) {
    const QJsonValue v = values.at(i);

    if(isBinaryNumberVR(vr)) {
      if(v.isDouble() == false)
        return false;
      const double d = v.toDouble();
      const bool whole = (std::floor(d) == d);
      if(vr == "FL") {
        float f = static_cast<float>(d);
        quint32 bits = 0;
        memcpy(&bits, &f, sizeof(bits));
        appendNumber<quint32>(value, bits);
      } else if(vr == "FD") {
        quint64 bits = 0;
        memcpy(&bits, &d, sizeof(bits));
        appendNumber<quint64>(value, bits);
      } else if(whole == false || std::fabs(d) > maxJsonInteger) {
        return false;
      } else if(vr == "US" && d >= 0.0 && d <= 65535.0) {
        appendNumber<quint16>(value, static_cast<quint16>(d));
      } else if(vr == "SS" && d >= -32768.0 && d <= 32767.0) {
        appendNumber<qint16>(value, static_cast<qint16>(d));
      } else if(vr == "UL" && d >= 0.0 && d <= 4294967295.0) {
        appendNumber<quint32>(value, static_cast<quint32>(d));
      } else if(vr == "SL" && d >= -2147483648.0 && d <= 2147483647.0) {
        appendNumber<qint32>(value, static_cast<qint32>(d));
      } else if(vr == "UV" && d >= 0.0) {
        appendNumber<quint64>(value, static_cast<quint64>(d));
      } else if(vr == "SV") {
        appendNumber<qint64>(value, static_cast<qint64>(d));
      } else {
        return false;
      }
      continue;
    }

    if(vr == "AT") {
      quint32 tag = 0;
      if(v.isString() == false || CMedIOHeaderDictionary::parseTag(v.toString(), tag) == false)
        return false;
      appendNumber<quint16>(value, static_cast<quint16>(tag >> 16));
      appendNumber<quint16>(value, static_cast<quint16>(tag & 0xFFFF));
      continue;
    }

    QByteArray part;
    if(v.isDouble() && (vr == "DS" || vr == "IS")) {
      const double d = v.toDouble();
      if(std::isfinite(d) == false)
        return false;
      if(vr == "IS") {
        if(std::floor(d) != d || std::fabs(d) > maxJsonInteger)
          return false;
        part = QByteArray::number(static_cast<qint64>(d));
      } else {
        part = decimalString(d);
      }
      if(part.isEmpty())
        return false;
    } else if(v.isString()) {
      // (a backslash separates the values: only the text with one value can have one)
      if(isSingleTextVR(vr) == false && v.toString().contains(QChar('\\')))
        return false;
      part = encodedText(v.toString(), utf8, nonAscii);
    } else {
      return false;
    }
    if(i > 0)
      value.append('\\');
    value.append(part);
  }

  return true;
}

} // namespace

bool CDicomDataSet::sameElement(const Element& a, const Element& b)
{
  if(a.tag != b.tag || a.vr != b.vr || a.value != b.value || a.items.size() != b.items.size())
    return false;

  for(int i=0; i < a.items.size(); i++) {
    const QMap<quint32, Element>& x = a.items[i].m_elements;
    const QMap<quint32, Element>& y = b.items[i].m_elements;
    if(x.size() != y.size())
      return false;
    QMap<quint32, Element>::const_iterator ix = x.constBegin();
    QMap<quint32, Element>::const_iterator iy = y.constBegin();
    for(; ix != x.constEnd(); ++ix, ++iy) {
      if(sameElement(ix.value(), iy.value()) == false)
        return false;
    }
  }
  return true;
}

QString CDicomDataSet::jsonKey(quint32 tag)
{
  const DicomDictionary::Element known = DicomDictionary::element(tag);
  const QString keyword = QString::fromLatin1(known.keyword);
  // (the keyword of an element of a repeating group is the one of all its groups)
  if(known.known && known.repeating == false && keyword.isEmpty() == false &&
     DicomDictionary::tagOfKeyword(keyword) == tag)
    return keyword;
  return CMedIOHeaderDictionary::tagString(tag);
}

QJsonObject CDicomDataSet::toJson() const
{
  QJsonObject json;
  const QByteArray set = characterSet();

  for(QMap<quint32, Element>::const_iterator it = m_elements.constBegin(); it != m_elements.constEnd(); ++it) {
    const Element& e = it.value();
    const DicomDictionary::Element known = DicomDictionary::element(e.tag);
    const QString key = jsonKey(e.tag);
    const bool keyword = (key.startsWith(QChar('(')) == false);
    const QJsonValue value = jsonValue(e, set, keyword && known.multiple);

    if(keyword && value.isUndefined() == false && e.vr == known.vr) {
      json[key] = value;
      continue;
    }

    QJsonObject object;
    object["vr"] = QString::fromLatin1(e.vr);
    if(value.isUndefined())
      object["InlineBinary"] = QString::fromLatin1(e.value.toBase64());
    else
      object["Value"] = value;
    json[key] = object;
  }

  return json;
}

bool CDicomDataSet::fromJson(const QJsonObject& json, QStringList* invalid)
{
  bool result = true;

  for(QJsonObject::const_iterator it = json.constBegin(); it != json.constEnd(); ++it) {
    Element e;
    QJsonValue value = it.value();
    QStringList invalidItems;
    bool valid = true;
    bool binary = false;

    if(it.key().startsWith(QChar('('))) {
      valid = CMedIOHeaderDictionary::parseTag(it.key(), e.tag);
    } else {
      e.tag = DicomDictionary::tagOfKeyword(it.key());
      valid = (e.tag != 0 && jsonKey(e.tag) == it.key());
    }

    if(valid && value.isObject()) {
      const QJsonObject object = value.toObject();
      e.vr = object.value("vr").toString().toLatin1();
      binary = object.contains("InlineBinary");
      valid = isKnownVR(e.vr) && (binary ? object.value("InlineBinary").isString() : object.contains("Value")) &&
              object.size() == 2;
      value = object.value(binary ? "InlineBinary" : "Value");
    } else if(valid) {
      e.vr = DicomDictionary::element(e.tag).vr;
      valid = (it.key().startsWith(QChar('(')) == false);
    }

    if(valid && binary) {
      const QByteArray text = value.toString().toLatin1();
      e.value = QByteArray::fromBase64(text);
      valid = (e.vr != "SQ" && e.value.toBase64() == text);
    } else if(valid && e.vr == "SQ") {
      valid = value.isArray();
      const QJsonArray items = value.toArray();
      for(int i=0; valid && i < items.size(); i++) {
        CDicomDataSet item;
        item.setUtf8(m_bUtf8);
        QStringList keys;
        if(items.at(i).isObject() == false) {
          valid = false;
        } else if(item.fromJson(items.at(i).toObject(), &keys) == false) {
          foreach(const QString& key, keys)
            invalidItems << QString("%1[%2].%3").arg(it.key()).arg(i).arg(key);
        }
        m_bNonAscii = m_bNonAscii || item.hasNonAscii();
        e.items.append(item);
      }
    } else if(valid) {
      valid = encodedJsonValue(e.vr, value, m_bUtf8, &m_bNonAscii, e.value);
    }

    if(valid) {
      insert(e);
    } else {
      invalidItems.clear();
      invalidItems << it.key();
    }
    if(invalidItems.isEmpty() == false) {
      result = false;
      if(invalid != NULL)
        invalid->append(invalidItems);
    }
  }

  return result;
}
