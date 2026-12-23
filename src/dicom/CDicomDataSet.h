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

//! @file CDicomDataSet.h
//! @brief private: contains the definition of the class CDicomDataSet

#ifndef CDICOMDATASET_H
#define CDICOMDATASET_H

#include <QByteArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

#include "CMedIOHeaderDictionary.h"

//! DICOM tags used by libmedio besides those of CMedIOHeaderDictionary
namespace DicomTag {
  const quint32 SpecificCharacterSet = 0x00080005;     // (0008,0005) CS
  const quint32 CodeValue = 0x00080100;                // (0008,0100) SH
  const quint32 CodingSchemeDesignator = 0x00080102;   // (0008,0102) SH
  const quint32 CodingSchemeVersion = 0x00080103;      // (0008,0103) SH
  const quint32 CodeMeaning = 0x00080104;              // (0008,0104) LO
  const quint32 PixelRepresentation = 0x00280103;      // (0028,0103) US
  const quint32 ExtendedOffsetTable = 0x7FE00001;      // (7FE0,0001) OV
  const quint32 FloatPixelData = 0x7FE00008;           // (7FE0,0008) OF
  const quint32 DoubleFloatPixelData = 0x7FE00009;     // (7FE0,0009) OD
  const quint32 PixelData = 0x7FE00010;                // (7FE0,0010) OB or OW
  const quint32 Item = 0xFFFEE000;
  const quint32 ItemDelimitation = 0xFFFEE00D;
  const quint32 SequenceDelimitation = 0xFFFEE0DD;
  const quint32 DataSetTrailingPadding = 0xFFFCFFFC;   // (FFFC,FFFC) OB
}

//! @class CDicomDataSet
//! @brief a DICOM data set (PS3.5): elements with their tag, value representation and
//!        value, in the order of their tags
//!
//! The data set is decoded from and encoded into the bytes of a DICOM file or of the
//! DICOM header extension of a NIfTI file (see CNIFTIExtensions.h). It converts the
//! values of the attributes of CMedIOHeaderDictionary between DICOM and the JSON values
//! of the format independent header attributes (CMedIOHeader::attributes()).
//!
//! The values are held as they are stored in a little endian data set: text as in the
//! file (see text()), binary numbers in little endian byte order (the values of a big
//! endian data set are swapped when it is decoded).
//!
//! Implicit VR: the value representations are those of the data dictionary of DICOM
//! (DicomDictionary); private elements other than private creators and unknown elements
//! are UN. The elements whose value representation depends on Pixel Representation
//! (0028,0103), e.g. Smallest Image Pixel Value, are SS for signed pixels and US otherwise.
//!
//! Text is decoded with the Specific Character Set (0008,0005) of the data set, which
//! the items of its sequences inherit: the single byte sets of ISO 8859 (ISO_IR 100 to
//! 203), TIS 620 (ISO_IR 166), JIS X 0201 (ISO_IR 13), UTF-8 (ISO_IR 192), GB18030 and
//! GBK, and with the code extensions of ISO 2022 the multi byte sets of Japanese (ISO
//! 2022 IR 87 and 159), Korean (ISO 2022 IR 149) and simplified Chinese (ISO 2022 IR
//! 58). Without a character set, and for sets that are not known, text is taken as
//! Latin-1.
class CDicomDataSet
{
  public:
    //! an element of a data set
    struct Element {
      Element() : tag(0) { }
      Element(quint32 t, const QByteArray& r, const QByteArray& v) : tag(t), vr(r), value(v) { }

      quint32 tag;                  //!< (gggg,eeee) as 0xggggeeee
      QByteArray vr;                //!< value representation, e.g. "DS"
      QByteArray value;             //!< the value (without the padding to an even length when set by libmedio)
      QList<CDicomDataSet> items;   //!< the items of a sequence (SQ)
    };

    //! how the value representations of the elements are given
    enum VRMode { DetectVR = 0,     //!< explicit if the bytes after the first tag are a VR, otherwise implicit
                  ExplicitVR,
                  ImplicitVR
                };

    //! how a data set is decoded
    struct DecodeOptions {
      DecodeOptions() : vr(DetectVR), bigEndian(false), zeroPadded(false), maxDepth(8), stopAtPixelData(false) { }

      VRMode vr;
      bool bigEndian;     //!< byte order of the data
      bool zeroPadded;    //!< zero bytes behind the last element are padding (header extensions of NIfTI)
      int maxDepth;       //!< deepest nesting of sequences
      bool stopAtPixelData; //!< stop before the value of Pixel Data, Float Pixel Data or Double Float
                            //!< Pixel Data of the data set itself (not of the items of its sequences)
    };

    //! where the decoding of a data set ended
    struct DecodeResult {
      DecodeResult() : end(0), pixelTag(0), pixelLength(0), pixelOffset(0) { }

      qint64 end;            //!< offset behind the last byte decoded
      quint32 pixelTag;      //!< tag of the pixel data element decoding stopped at, 0 if it did not
      QByteArray pixelVR;    //!< its value representation
      quint32 pixelLength;   //!< length of its value, 0xFFFFFFFF if undefined (encapsulated pixel data)
      qint64 pixelOffset;    //!< offset of its value (encapsulated: of the first item)
    };

    CDicomDataSet();

    bool isEmpty() const;
    int size() const;
    void clear();

    //! @brief the element of a tag, NULL if the data set has none
    const Element* find(quint32 tag) const;
    bool contains(quint32 tag) const;
    //! @brief all elements in the order of their tags
    QList<Element> elements() const;
    //! @brief add an element; an element of the same tag is replaced
    void insert(const Element& element);
    void remove(quint32 tag);

    //---------------------------------------------------------------------------------------
    // decoding and encoding

    //! @brief add the elements of an encoded data set
    //! @return false if the data cannot be decoded; the elements read before the error
    //!         are kept. Of elements with the same tag the first one is kept.
    bool decode(const QByteArray& data, const DecodeOptions& options = DecodeOptions(), DecodeResult* result = NULL);

    //! @brief the data set in explicit VR little endian, sequences and items with their
    //!        lengths. Elements whose value is too long for the length field of their VR
    //!        are left out.
    QByteArray encode() const;

    //! @brief an element in explicit VR little endian (value padded to an even length);
    //!        empty if the value is too long for the length field of its VR
    static QByteArray encodeElement(quint32 tag, const QByteArray& vr, const QByteArray& value);

    //! @brief the data set in implicit VR little endian, the default transfer syntax of
    //!        DICOM (PS3.5 annex A.1) and the encoding of the command sets of the
    //!        messages of the network protocol (PS3.7 6.3.1): sequences and items with
    //!        their lengths, the values as encode() gives them
    QByteArray encodeImplicit() const;

    //! @brief an element in implicit VR little endian (value padded to an even length as
    //!        its value representation @p vr says, which is not stored)
    static QByteArray encodeImplicitElement(quint32 tag, const QByteArray& vr, const QByteArray& value);

    //---------------------------------------------------------------------------------------
    // value representations (PS3.5 6.2)

    static bool isKnownVR(const QByteArray& vr);
    //! @brief true for the value representations with a 4 byte value length in explicit VR
    static bool hasLongLength(const QByteArray& vr);
    //! @brief maximum length of a value of the text VRs limited here (AS, CS, SH, DS, IS,
    //!        LO, PN, UI), 0 for the others
    static int maxLength(const QByteArray& vr);
    //! @brief size of the binary numbers of a VR in bytes (US 2, FL 4, FD 8, ...), 1 for
    //!        the other value representations
    static int numberSize(const QByteArray& vr);

    //---------------------------------------------------------------------------------------
    // values

    //! @brief the Specific Character Set (0008,0005) the text of the data set is decoded
    //!        with: its own one, otherwise the one of the data set holding it
    QByteArray characterSet() const;
    //! @brief set the character set of a data set without Specific Character Set and of
    //!        the items of its sequences that have none (decode() does this for the
    //!        data set it decodes)
    void inheritCharacterSet(const QByteArray& characterSet);

    //! @brief the text of an element without leading and trailing spaces and padding;
    //!        empty if there is none
    QString text(quint32 tag) const;
    //! @brief the values of an element with text, which a backslash separates, each
    //!        without leading and trailing spaces; empty if there is none
    QStringList texts(quint32 tag) const;
    //! @brief text of a value in a character set (see above)
    //! @param trim false: only the padding at the end is removed, not the white space at
    //!        the beginning of the text
    static QString decodeText(const QByteArray& value, const QByteArray& characterSet = QByteArray(), bool trim = true);

    //! @brief the numbers of an element: the values of the text VRs DS and IS and of
    //!        other text, the binary numbers of US, SS, UL, SL, UV, SV, FL and FD, and
    //!        the tags of AT (as 0xggggeeee)
    //! @return false (no values) if the data set has no such element, the element is
    //!         empty or a value is no finite number
    bool numbers(quint32 tag, QList<double>& values) const;
    //! @brief number index of an element (see numbers()), defaultValue if it has none
    double number(quint32 tag, double defaultValue = 0.0, int index = 0) const;
    //! @brief true if the element has at least count numbers
    bool hasNumbers(quint32 tag, int count = 1) const;

    //! @brief text of a string value in Latin-1 (ISO_IR 100) or UTF-8 (ISO_IR 192),
    //!        shortened to the maxLength() characters of the VR; a backslash, which
    //!        separates values in DICOM, is replaced by a space unless the text holds
    //!        several values
    //! @param nonAscii set to true if the text has characters beyond ASCII (not changed otherwise)
    static QByteArray encodeText(const QString& text, const QByteArray& vr, bool multiple = false, bool* nonAscii = NULL,
                                 bool utf8 = false);

    //! @brief a number as value of DS: the shortest decimal string giving the number
    //!        again, rounded to the 16 characters of DS if it needs more; empty for a
    //!        number that is not finite
    static QByteArray encodeDecimal(double value);

    //! @brief set an element with text, encoded as setUtf8() says (several values are
    //!        separated by a backslash)
    void setText(quint32 tag, const QByteArray& vr, const QString& text);
    //! @brief set an element of the VR DS with the numbers (see encodeDecimal())
    void setDecimals(quint32 tag, const QList<double>& values);
    //! @brief set an element of the VR US with one number
    void setUnsigned(quint32 tag, quint16 value);

    //! @brief FD values of an element as numbers multiplied by factor; empty if the value
    //!        is no array of finite doubles
    //! @param bigEndian byte order of the value (elements decoded with the VR FD are little endian)
    static QJsonArray decodeDoubles(const QByteArray& value, bool bigEndian, double factor);
    //! @brief FD value of an array of numbers multiplied by factor
    static QByteArray encodeDoubles(const QJsonArray& numbers, double factor);

    //---------------------------------------------------------------------------------------
    // attributes of CMedIOHeaderDictionary

    //! @brief set the element of an attribute from its JSON value; attributes DICOM
    //!        stores in a sequence are set in the first item of that sequence. A code
    //!        is set in the first item of its code sequence, whose other elements and
    //!        the other items of the sequence are kept. Text is encoded in Latin-1 or
    //!        UTF-8 (see setUtf8()).
    //! @return false (nothing changed) if the value cannot be encoded
    bool setAttribute(const CMedIOHeaderDictionary::Entry& entry, const QJsonValue& value);

    //! @brief set the elements of all attributes of a scope that are valid values of
    //!        their dictionary entries (see setAttribute())
    void setAttributes(const QJsonObject& attributes, CMedIOHeaderDictionary::Scope scope);

    //! @brief JSON value of the element of an attribute, Undefined if the data set has
    //!        no element for it or its value cannot be converted
    QJsonValue attribute(const CMedIOHeaderDictionary::Entry& entry) const;

    //! @brief add the attributes of a scope the data set has valid values for
    void attributes(CMedIOHeaderDictionary::Scope scope, QJsonObject& attributes) const;

    //! @brief true if a text set by setAttribute() or fromJson() has characters beyond
    //!        ASCII: the data set needs a Specific Character Set then (ISO_IR 100, or
    //!        ISO_IR 192 if its text is UTF-8)
    bool hasNonAscii() const;

    //! @brief encode the text set by setAttribute(), setText() and fromJson() in UTF-8
    //!        (ISO_IR 192) instead of Latin-1 (ISO_IR 100), which is the default
    void setUtf8(bool utf8);
    bool isUtf8() const;

    //---------------------------------------------------------------------------------------
    // all elements as JSON: the section "DICOM" of the header attributes (docs/dicom.md)
    //
    // The key of an element is its keyword ("SliceThickness"), or its tag "(gggg,eeee)" if
    // it has none: private elements, elements that are not in the data dictionary and
    // those of repeating groups. The value of an element with a keyword whose value
    // representation is the one of the data dictionary is given as it is:
    //
    // - text (AE, AS, CS, DA, DT, LO, PN, SH, TM, UC, UI, UR; LT, ST, UT): a string, in
    //   Unicode, without the padding; dates and times as DICOM stores them ("20260603")
    // - DS, IS and the binary numbers US, SS, UL, SL, UV, SV, FL, FD: a number. DS and IS
    //   that are no numbers are strings.
    // - AT: the tag as string "(gggg,eeee)"
    // - several values, and one value of an element that can have several: an array
    // - SQ: an array with an object per item
    // - no value: null
    //
    // All other elements are objects with their value representation: {"vr": "LO",
    // "Value": ...} with a value as above, or {"vr": "OB", "InlineBinary": "..."} with
    // the bytes of the value (little endian) in Base64: OB, OD, OF, OL, OV, OW and UN, and
    // values that are no JSON numbers (not finite, integers beyond 2^53) or have a wrong
    // length.

    //! @brief true if two elements have the same tag, value representation and value
    //!        (sequences: the same items)
    static bool sameElement(const Element& a, const Element& b);

    //! @brief the JSON key of an element (see above)
    static QString jsonKey(quint32 tag);

    //! @brief the elements as JSON object (see above)
    QJsonObject toJson() const;

    //! @brief add the elements of a JSON object as toJson() gives it; an element of the
    //!        same tag is replaced. Text is encoded in Latin-1 or UTF-8 (see setUtf8()),
    //!        numbers of DS with at most 16 characters.
    //! @param invalid the keys that are no elements or whose values cannot be encoded
    //!        (keys of items as "Sequence[0].Key")
    //! @return false if there are such keys; the other elements are added
    bool fromJson(const QJsonObject& json, QStringList* invalid = NULL);

  private:
    QMap<quint32, Element> m_elements;
    QByteArray m_characterSet;   //!< inherited Specific Character Set
    bool m_bNonAscii;
    bool m_bUtf8;
};

#endif // CDICOMDATASET_H
