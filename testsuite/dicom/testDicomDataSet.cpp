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


// Tests of the DICOM data sets and files of libmedio (src/dicom): the data dictionary,
// decoding and encoding of data sets and reading DICOM files in the transfer syntaxes
// without compression. The files of data/ are synthetic and made with pydicom, which
// also gives the expected values (data/expected.json, see data/generate_fixtures.py).

#include <QtTest/QtTest>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include "CDicomDataSet.h"
#include "CDicomDictionary.h"
#include "CDicomInstance.h"
#include "CMedIOHeaderDictionary.h"

class TestDicomDataSet : public QObject
{
  Q_OBJECT

  private slots:
    void initTestCase();
    void dictionary();
    void headerDictionary();
    void transferSyntaxes();
    void identify_data();
    void identify();
    void files_data();
    void files();
    void characterSets_data();
    void characterSets();
    void encodeAndDecode();
    void attributes();
    void stopAtPixelData();
    void invalidData();

  private:
    QJsonObject m_expected;
};

static QString fixture(const QString& name)
{
  return QString(MEDIO_DICOM_FIXTURE_DIR) + "/" + name;
}

static QString tagText(quint32 tag)
{
  return CMedIOHeaderDictionary::tagString(tag);
}

void TestDicomDataSet::initTestCase()
{
  QFile file(fixture("expected.json"));
  QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.fileName()));
  const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
  QVERIFY(doc.isObject());
  m_expected = doc.object().value("files").toObject();
  QVERIFY(m_expected.isEmpty() == false);
}

void TestDicomDataSet::dictionary()
{
  DicomDictionary::Element e = DicomDictionary::element(0x00101030);
  QVERIFY(e.known);
  QCOMPARE(QByteArray(e.vr), QByteArray("DS"));
  QCOMPARE(QString(e.keyword), QString("PatientWeight"));
  QVERIFY(e.multiple == false);

  e = DicomDictionary::element(0x00200032);    // Image Position (Patient): 3 values
  QCOMPARE(QByteArray(e.vr), QByteArray("DS"));
  QVERIFY(e.multiple);

  // the first and the last element of the table
  QCOMPARE(QString(DicomDictionary::element(0x00000000).keyword), QString("CommandGroupLength"));
  QCOMPARE(QString(DicomDictionary::element(0xFFFCFFFC).keyword), QString("DataSetTrailingPadding"));

  // value representations that depend on the data: as in implicit VR
  QCOMPARE(DicomDictionary::vr(0x7FE00010), QByteArray("OW"));    // OB or OW
  QCOMPARE(DicomDictionary::vr(0x00280106), QByteArray("US"));    // US or SS
  QCOMPARE(DicomDictionary::vr(0x00540016), QByteArray("SQ"));

  // repeating groups
  e = DicomDictionary::element(0x60020010);
  QVERIFY(e.known);
  QCOMPARE(QString(e.keyword), QString("OverlayRows"));
  QCOMPARE(QByteArray(e.vr), QByteArray("US"));

  // elements that are not in the dictionary
  e = DicomDictionary::element(0x00090010);
  QVERIFY(e.known == false);
  QCOMPARE(QByteArray(e.vr), QByteArray("LO"));                   // private creator
  QCOMPARE(QString(e.keyword), QString());
  QCOMPARE(DicomDictionary::vr(0x00091001), QByteArray("UN"));    // private element
  QCOMPARE(DicomDictionary::vr(0x00090000), QByteArray("UL"));    // group length
  QCOMPARE(DicomDictionary::vr(0x00180000), QByteArray("UL"));
  QCOMPARE(DicomDictionary::vr(0x0018FFF0), QByteArray("UN"));    // unknown
  QVERIFY(DicomDictionary::isPrivate(0x00091001));
  QVERIFY(DicomDictionary::isPrivate(0x00100010) == false);

  QCOMPARE(DicomDictionary::tagOfKeyword("PatientWeight"), quint32(0x00101030));
  QCOMPARE(DicomDictionary::tagOfKeyword("CommandGroupLength"), quint32(0x00000000));
  QCOMPARE(DicomDictionary::tagOfKeyword("PixelData"), quint32(0x7FE00010));
  QCOMPARE(DicomDictionary::tagOfKeyword("OverlayRows"), quint32(0x60000010));
  QCOMPARE(DicomDictionary::tagOfKeyword("patientweight"), quint32(0));
  QCOMPARE(DicomDictionary::tagOfKeyword("NoSuchKeyword"), quint32(0));
  QCOMPARE(DicomDictionary::tagOfKeyword(""), quint32(0));
  QCOMPARE(DicomDictionary::tagOfKeyword(QString::fromUtf8("Pati\xc3\xabnt")), quint32(0));
}

// the attributes of libmedio have the keyword and the VR of the data dictionary of DICOM
void TestDicomDataSet::headerDictionary()
{
  foreach(const CMedIOHeaderDictionary::Entry* entry, CMedIOHeaderDictionary::entries()) {
    const DicomDictionary::Element e = DicomDictionary::element(entry->tag);
    QVERIFY2(e.known, entry->keyword);
    QCOMPARE(QString(e.keyword), QString(entry->keyword));
    QCOMPARE(QByteArray(e.vr), QByteArray(entry->vr));
    QCOMPARE(DicomDictionary::tagOfKeyword(entry->keyword), entry->tag);
    if(entry->sequence != 0)
      QCOMPARE(DicomDictionary::vr(entry->sequence), QByteArray("SQ"));
  }
}

void TestDicomDataSet::transferSyntaxes()
{
  CDicomTransferSyntax s = CDicomTransferSyntax::ofUID("1.2.840.10008.1.2");
  QVERIFY(s.explicitVR == false && s.bigEndian == false && s.deflated == false && s.encapsulated == false);
  QCOMPARE(s.name, QString("Implicit VR Little Endian"));
  s = CDicomTransferSyntax::ofUID("1.2.840.10008.1.2.1");
  QVERIFY(s.explicitVR && s.bigEndian == false && s.deflated == false && s.encapsulated == false);
  s = CDicomTransferSyntax::ofUID("1.2.840.10008.1.2.1.99");
  QVERIFY(s.explicitVR && s.bigEndian == false && s.deflated && s.encapsulated == false);
  s = CDicomTransferSyntax::ofUID("1.2.840.10008.1.2.2");
  QVERIFY(s.explicitVR && s.bigEndian && s.deflated == false && s.encapsulated == false);
  s = CDicomTransferSyntax::ofUID("1.2.840.10008.1.2.4.90");
  QVERIFY(s.explicitVR && s.bigEndian == false && s.deflated == false && s.encapsulated);
  QCOMPARE(s.name, QString("JPEG 2000 Image Compression (Lossless Only)"));
  // an unknown transfer syntax: compressed pixel data, named by its UID
  s = CDicomTransferSyntax::ofUID("1.2.3.4");
  QVERIFY(s.explicitVR && s.encapsulated);
  QCOMPARE(s.name, QString("1.2.3.4"));
}

void TestDicomDataSet::identify_data()
{
  QTest::addColumn<QString>("name");
  QTest::addColumn<bool>("dicom");

  foreach(const QString& name, m_expected.keys()) {
    // (a truncated file still starts like a DICOM file)
    QTest::newRow(qPrintable(name)) << fixture(name) << (name != "not-dicom.bin");
  }
  QTest::newRow("expected.json") << fixture("expected.json") << false;
  QTest::newRow("missing file") << fixture("missing.dcm") << false;
  QTest::newRow("directory") << QString(MEDIO_DICOM_FIXTURE_DIR) << false;
}

void TestDicomDataSet::identify()
{
  QFETCH(QString, name);
  QFETCH(bool, dicom);
  QCOMPARE(CDicomInstance::isDicomFile(name), dicom);
}

// compare the elements of a data set with those pydicom reads
static void compareElements(const CDicomDataSet& dataSet, const QJsonArray& expected, const QString& where, QStringList& errors)
{
  QSet<quint32> tags;
  foreach(const QJsonValue& value, expected) {
    const QJsonObject x = value.toObject();
    quint32 tag = 0;
    if(CMedIOHeaderDictionary::parseTag(x.value("tag").toString(), tag) == false) {
      errors << where + ": invalid tag in expected.json";
      continue;
    }
    tags.insert(tag);
    const QString name = where + x.value("tag").toString();

    const CDicomDataSet::Element* e = dataSet.find(tag);
    if(e == NULL) {
      errors << name + ": missing";
      continue;
    }
    if(QString::fromLatin1(e->vr) != x.value("vr").toString())
      errors << QString("%1: VR %2 instead of %3").arg(name, QString::fromLatin1(e->vr), x.value("vr").toString());

    if(x.contains("items")) {
      const QJsonArray items = x.value("items").toArray();
      if(items.size() != e->items.size()) {
        errors << QString("%1: %2 items instead of %3").arg(name).arg(e->items.size()).arg(items.size());
        continue;
      }
      for(int i=0; i < items.size(); i++)
        compareElements(e->items[i], items[i].toArray(), QString("%1[%2].").arg(name).arg(i), errors);
    } else if(x.contains("hex")) {
      if(QString::fromLatin1(e->value.toHex()) != x.value("hex").toString())
        errors << QString("%1: value %2 instead of %3").arg(name, QString::fromLatin1(e->value.toHex()), x.value("hex").toString());
    } else if(x.contains("numbers")) {
      QList<double> numbers;
      dataSet.numbers(tag, numbers);
      const QJsonArray values = x.value("numbers").toArray();
      bool same = (numbers.size() == values.size());
      for(int i=0; same && i < numbers.size(); i++)
        same = (numbers[i] == values[i].toDouble());
      if(same == false) {
        QStringList got;
        foreach(double d, numbers)
          got << QString::number(d, 'g', 17);
        errors << QString("%1: numbers %2 instead of %3").arg(name, got.join(","),
                                                               QString::fromUtf8(QJsonDocument(values).toJson(QJsonDocument::Compact)));
      }
      for(int i=0; i < numbers.size(); i++) {
        if(dataSet.number(tag, -1.0, i) != numbers[i] || dataSet.hasNumbers(tag, i + 1) == false)
          errors << name + ": number()";
      }
      if(dataSet.number(tag, -1.5, numbers.size()) != -1.5 || dataSet.hasNumbers(tag, numbers.size() + 1))
        errors << name + ": number() of a missing value";
    } else {
      QStringList values;
      foreach(const QJsonValue& v, x.value("text").toArray())
        values << v.toString();
      const QStringList texts = dataSet.texts(tag);
      if(texts != values)
        errors << QString("%1: text '%2' instead of '%3'").arg(name, texts.join("|"), values.join("|"));
      if(values.size() == 1 && dataSet.text(tag) != values.first())
        errors << name + ": text()";
    }
  }

  foreach(const CDicomDataSet::Element& e, dataSet.elements()) {
    if(tags.contains(e.tag) == false)
      errors << where + tagText(e.tag) + ": not expected";
  }
}

void TestDicomDataSet::files_data()
{
  QTest::addColumn<QString>("name");
  foreach(const QString& name, m_expected.keys())
    QTest::newRow(qPrintable(name)) << name;
}

void TestDicomDataSet::files()
{
  QFETCH(QString, name);
  const QJsonObject expected = m_expected.value(name).toObject();

  CDicomInstance instance;
  const bool readable = instance.read(fixture(name));
  QCOMPARE(readable, expected.value("readable").toBool());
  QCOMPARE(instance.fileName(), fixture(name));
  if(readable == false) {
    QVERIFY(instance.error().isEmpty() == false);
    QVERIFY(instance.pixelTag() == 0);
    QByteArray data("x");
    QVERIFY(instance.readPixelData(data) == false);
    QVERIFY(data.isEmpty());
    return;
  }
  QVERIFY2(instance.error().isEmpty(), qPrintable(instance.error()));

  QCOMPARE(QString::fromLatin1(instance.transferSyntax().uid), expected.value("transfer_syntax").toString());

  QStringList errors;
  compareElements(instance.metaInformation(), expected.value("meta").toArray(), "meta ", errors);
  compareElements(instance.dataSet(), expected.value("elements").toArray(), "", errors);
  QVERIFY2(errors.isEmpty(), qPrintable(errors.join("\n")));

  // the pixel data
  if(expected.contains("pixel") == false) {
    QCOMPARE(instance.pixelTag(), quint32(0));
    QByteArray data;
    QVERIFY(instance.readPixelData(data) == false);
    QVERIFY(instance.error().contains("no pixel data"));
    return;
  }

  const QJsonObject pixel = expected.value("pixel").toObject();
  QCOMPARE(tagText(instance.pixelTag()), pixel.value("tag").toString());
  QByteArray data;
  if(pixel.value("encapsulated").toBool()) {
    QCOMPARE(instance.pixelLength(), qint64(-1));
    QVERIFY(instance.readPixelData(data) == false);
    QVERIFY2(instance.error().contains("RLE Lossless"), qPrintable(instance.error()));
    return;
  }

  QCOMPARE(instance.pixelLength(), qint64(pixel.value("length").toInt()));
  QVERIFY2(instance.readPixelData(data), qPrintable(instance.error()));
  const QJsonArray values = pixel.value("values").toArray();
  QCOMPARE(data.size(), values.size() * 2);
  for(int i=0; i < values.size(); i++) {
    const qint16 v = qFromLittleEndian<qint16>(reinterpret_cast<const uchar*>(data.constData()) + 2 * i);
    QCOMPARE(int(v), values[i].toInt());
  }
}

void TestDicomDataSet::characterSets_data()
{
  QTest::addColumn<QByteArray>("value");
  QTest::addColumn<QByteArray>("characterSet");
  QTest::addColumn<QString>("text");

  QTest::newRow("default") << QByteArray("Doe^John ") << QByteArray() << "Doe^John";
  QTest::newRow("padding") << QByteArray("  1.2.840\0", 10) << QByteArray() << "1.2.840";
  QTest::newRow("latin1 without set") << QByteArray("M\xfcller") << QByteArray() << QString::fromUtf8("M\xc3\xbcller");
  QTest::newRow("ISO_IR 6") << QByteArray("abc") << QByteArray("ISO_IR 6") << "abc";
  QTest::newRow("ISO_IR 100") << QByteArray("M\xfcller") << QByteArray("ISO_IR 100 ") << QString::fromUtf8("M\xc3\xbcller");
  QTest::newRow("ISO_IR 101") << QByteArray("Ji\xf8\xed") << QByteArray("ISO_IR 101") << QString::fromUtf8("Ji\xc5\x99\xc3\xad");
  QTest::newRow("ISO_IR 144") << QByteArray("\xb8\xd2\xd0\xdd") << QByteArray("ISO_IR 144") << QString::fromUtf8("\xd0\x98\xd0\xb2\xd0\xb0\xd0\xbd");
  QTest::newRow("ISO_IR 192") << QByteArray("M\xc3\xbcller") << QByteArray("ISO_IR 192") << QString::fromUtf8("M\xc3\xbcller");
  QTest::newRow("ISO 2022 IR 100") << QByteArray("M\xfcller") << QByteArray("ISO 2022 IR 100") << QString::fromUtf8("M\xc3\xbcller");
  QTest::newRow("unknown set") << QByteArray("M\xfcller") << QByteArray("ISO_IR 999") << QString::fromUtf8("M\xc3\xbcller");
  // code extensions without an escape sequence: the first character set
  QTest::newRow("no escape") << QByteArray("Yamada^Tarou") << QByteArray("\\ISO 2022 IR 87") << "Yamada^Tarou";
}

void TestDicomDataSet::characterSets()
{
  QFETCH(QByteArray, value);
  QFETCH(QByteArray, characterSet);
  QFETCH(QString, text);
  QCOMPARE(CDicomDataSet::decodeText(value, characterSet), text);

  // as value of an element of a data set with this character set, and of an item of it
  CDicomDataSet item;
  item.insert(CDicomDataSet::Element(0x00100010, "PN", value));
  CDicomDataSet::Element sequence(0x00540016, "SQ", QByteArray());
  sequence.items.append(item);
  CDicomDataSet dataSet;
  if(characterSet.isEmpty() == false)
    dataSet.insert(CDicomDataSet::Element(DicomTag::SpecificCharacterSet, "CS", characterSet));
  dataSet.insert(CDicomDataSet::Element(0x00100010, "PN", value));
  dataSet.insert(sequence);
  dataSet.inheritCharacterSet(QByteArray());
  QCOMPARE(dataSet.text(0x00100010), text);
  QCOMPARE(dataSet.find(0x00540016)->items.first().text(0x00100010), text);
  QCOMPARE(dataSet.text(0x00100020), QString());
  QVERIFY(dataSet.texts(0x00100020).isEmpty());
}

// a data set encoded by libmedio is decoded again, and read by pydicom as the same
// (python/tests reads the DICOM extension of NIfTI files written by libmedio)
void TestDicomDataSet::encodeAndDecode()
{
  CDicomInstance instance;
  QVERIFY(instance.read(fixture("implicit-le.dcm")));
  const CDicomDataSet& source = instance.dataSet();

  const QByteArray encoded = source.encode();
  QVERIFY(encoded.size() % 2 == 0);

  CDicomDataSet::DecodeOptions options;
  options.vr = CDicomDataSet::ExplicitVR;
  CDicomDataSet::DecodeResult result;
  CDicomDataSet decoded;
  QVERIFY(decoded.decode(encoded, options, &result));
  QCOMPARE(result.end, qint64(encoded.size()));
  QCOMPARE(result.pixelTag, quint32(0));

  // the same elements as pydicom reads from the file
  QStringList errors;
  compareElements(decoded, m_expected.value("implicit-le.dcm").toObject().value("elements").toArray(), "", errors);
  QVERIFY2(errors.isEmpty(), qPrintable(errors.join("\n")));
  QCOMPARE(decoded.encode(), encoded);

  // the VR is detected
  CDicomDataSet detected;
  QVERIFY(detected.decode(encoded));
  QCOMPARE(detected.encode(), encoded);

  // values of odd length are padded: UI and OB with a zero byte, text with a space
  QCOMPARE(CDicomDataSet::encodeElement(0x00080018, "UI", "1.2.3").toHex(), QByteArray("0800180055490600312e322e3300"));
  QCOMPARE(CDicomDataSet::encodeElement(0x00100020, "LO", "abc").toHex(), QByteArray("100020004c4f040061626320"));
  QCOMPARE(CDicomDataSet::encodeElement(0x00091003, "OB", QByteArray("\x01", 1)).toHex(), QByteArray("090003104f420000020000000100"));
  // a value that is too long for the 16 bit length of its VR
  QVERIFY(CDicomDataSet::encodeElement(0x00104000, "LT", QByteArray(70000, 'x')).isEmpty());
  QVERIFY(CDicomDataSet::encodeElement(0x00189087, "UT", QByteArray(70000, 'x')).isEmpty() == false);

  // elements are held in the order of their tags; the first of the same tag is kept
  CDicomDataSet ordered;
  ordered.insert(CDicomDataSet::Element(0x00100020, "LO", "id"));
  ordered.insert(CDicomDataSet::Element(0x00080060, "CS", "PT"));
  QCOMPARE(ordered.elements().first().tag, quint32(0x00080060));
  QCOMPARE(ordered.size(), 2);
  QVERIFY(ordered.contains(0x00100020));
  ordered.remove(0x00100020);
  QVERIFY(ordered.contains(0x00100020) == false);
  ordered.clear();
  QVERIFY(ordered.isEmpty());

  QByteArray twice = CDicomDataSet::encodeElement(0x00080060, "CS", "PT") + CDicomDataSet::encodeElement(0x00080060, "CS", "CT");
  CDicomDataSet first;
  QVERIFY(first.decode(twice));
  QCOMPARE(first.text(0x00080060), QString("PT"));
}

// the attributes of CMedIOHeaderDictionary as elements of a data set
void TestDicomDataSet::attributes()
{
  QJsonObject code;
  code["CodeValue"] = "C-111A1";
  code["CodingSchemeDesignator"] = "SRT";
  code["CodeMeaning"] = "^18^Fluorine";

  QJsonObject json;
  json["PatientName"] = QString::fromUtf8("M\xc3\xbcller^J\xc3\xb6rg");
  json["PatientWeight"] = 72.5;
  json["PatientBirthDate"] = "1970-01-31";
  json["AcquisitionDateTime"] = "2026-06-03T17:04:56.5+02:00";
  json["RadiopharmaceuticalStartDateTime"] = "2026-06-03T15:00:00Z";
  json["SeriesNumber"] = 7;
  json["RadionuclideTotalDose"] = 60780000;
  json["RadionuclideHalfLife"] = 6586.2;
  json["RadionuclideCodeSequence"] = code;
  json["EnergyWindowLowerLimit"] = 435;
  json["CorrectedImage"] = QJsonArray() << "DECY" << "ATTN";
  json["DecayFactor"] = 1.25;                  // an attribute of the frames
  json["NoAttribute"] = "ignored";
  json["PatientSex"] = 5;                      // no valid value

  CDicomDataSet dataSet;
  dataSet.setAttributes(json, CMedIOHeaderDictionary::MainHeader);
  QVERIFY(dataSet.hasNonAscii());
  QCOMPARE(dataSet.find(0x00100010)->value, QByteArray("M\xfcller^J\xf6rg"));
  QCOMPARE(dataSet.find(0x00101030)->value, QByteArray("72.5"));
  QCOMPARE(dataSet.find(0x00100030)->value, QByteArray("19700131"));
  QCOMPARE(dataSet.find(0x0008002A)->value, QByteArray("20260603170456.5+0200"));
  QCOMPARE(dataSet.find(0x00200011)->value, QByteArray("7"));
  QCOMPARE(dataSet.find(0x00280051)->value, QByteArray("DECY\\ATTN"));
  QVERIFY(dataSet.contains(0x00541321) == false);
  QVERIFY(dataSet.contains(0x00100040) == false);

  // attributes of a sequence are in its first item
  const CDicomDataSet::Element* sequence = dataSet.find(0x00540016);
  QVERIFY(sequence != NULL);
  QCOMPARE(sequence->vr, QByteArray("SQ"));
  QCOMPARE(sequence->items.size(), 1);
  QCOMPARE(sequence->items.first().find(0x00181074)->value, QByteArray("60780000"));
  QCOMPARE(sequence->items.first().find(0x00181078)->value, QByteArray("20260603150000+0000"));
  const CDicomDataSet::Element* nuclide = sequence->items.first().find(0x00540300);
  QVERIFY(nuclide != NULL && nuclide->items.size() == 1);
  QCOMPARE(nuclide->items.first().find(DicomTag::CodeMeaning)->value, QByteArray("^18^Fluorine"));
  QVERIFY(dataSet.find(0x00540013) != NULL);

  // and are read from there, also after encoding and decoding the data set
  dataSet.insert(CDicomDataSet::Element(DicomTag::SpecificCharacterSet, "CS", "ISO_IR 100"));
  CDicomDataSet decoded;
  QVERIFY(decoded.decode(dataSet.encode()));
  QJsonObject read;
  decoded.attributes(CMedIOHeaderDictionary::MainHeader, read);
  QJsonObject expected = json;
  expected.remove("DecayFactor");
  expected.remove("NoAttribute");
  expected.remove("PatientSex");
  QCOMPARE(read, expected);

  QJsonObject frame;
  decoded.attributes(CMedIOHeaderDictionary::FrameHeader, frame);
  QVERIFY(frame.isEmpty());
  CDicomDataSet frameSet;
  frameSet.setAttributes(json, CMedIOHeaderDictionary::FrameHeader);
  QCOMPARE(frameSet.size(), 1);
  QCOMPARE(frameSet.attribute(*CMedIOHeaderDictionary::entry("DecayFactor")).toDouble(), 1.25);
  QVERIFY(frameSet.attribute(*CMedIOHeaderDictionary::entry("PatientName")).isUndefined());
  QVERIFY(frameSet.hasNonAscii() == false);

  // values that cannot be encoded
  CDicomDataSet invalid;
  QVERIFY(invalid.setAttribute(*CMedIOHeaderDictionary::entry("AcquisitionDateTime"), QString("yesterday")) == false);
  QVERIFY(invalid.setAttribute(*CMedIOHeaderDictionary::entry("RadionuclideCodeSequence"), QJsonObject()) == false);
  QVERIFY(invalid.setAttribute(*CMedIOHeaderDictionary::entry("PatientName"), QString()) == false);
  QVERIFY(invalid.isEmpty());
}

void TestDicomDataSet::stopAtPixelData()
{
  CDicomDataSet icon;
  icon.insert(CDicomDataSet::Element(DicomTag::PixelData, "OB", QByteArray("\x01\x02", 2)));
  CDicomDataSet::Element sequence(0x00880200, "SQ", QByteArray());      // Icon Image Sequence
  sequence.items.append(icon);

  CDicomDataSet dataSet;
  dataSet.insert(CDicomDataSet::Element(0x00280010, "US", QByteArray("\x02\x00", 2)));
  dataSet.insert(sequence);
  dataSet.insert(CDicomDataSet::Element(DicomTag::PixelData, "OW", QByteArray("\x01\x00\x02\x00\x03\x00\x04\x00", 8)));
  dataSet.insert(CDicomDataSet::Element(DicomTag::DataSetTrailingPadding, "OB", QByteArray("  ")));
  const QByteArray encoded = dataSet.encode();

  // without stopping all elements are decoded
  CDicomDataSet all;
  CDicomDataSet::DecodeResult result;
  QVERIFY(all.decode(encoded, CDicomDataSet::DecodeOptions(), &result));
  QCOMPARE(all.size(), 4);
  QCOMPARE(result.pixelTag, quint32(0));
  QCOMPARE(result.end, qint64(encoded.size()));

  // the pixel data of the data set stops the decoding, the one of the icon does not
  CDicomDataSet::DecodeOptions options;
  options.stopAtPixelData = true;
  CDicomDataSet header;
  QVERIFY(header.decode(encoded, options, &result));
  QCOMPARE(header.size(), 2);
  QVERIFY(header.find(0x00880200)->items.first().contains(DicomTag::PixelData));
  QCOMPARE(result.pixelTag, quint32(DicomTag::PixelData));
  QCOMPARE(result.pixelVR, QByteArray("OW"));
  QCOMPARE(result.pixelLength, quint32(8));
  QCOMPARE(encoded.mid(static_cast<int>(result.pixelOffset), 8), dataSet.find(DicomTag::PixelData)->value);
  QCOMPARE(result.end, result.pixelOffset);
}

void TestDicomDataSet::invalidData()
{
  CDicomDataSet dataSet;
  dataSet.insert(CDicomDataSet::Element(0x00080060, "CS", "PT"));
  dataSet.insert(CDicomDataSet::Element(0x00100010, "PN", "Doe^John"));
  const QByteArray encoded = dataSet.encode();

  // a value that ends behind the data: the elements in front of it are kept
  CDicomDataSet cut;
  QVERIFY(cut.decode(encoded.left(encoded.size() - 2)) == false);
  QCOMPARE(cut.size(), 1);
  QCOMPARE(cut.text(0x00080060), QString("PT"));

  // an unknown VR in explicit VR
  QByteArray unknown = encoded;
  unknown[4] = 'Z';
  unknown[5] = 'Z';
  CDicomDataSet::DecodeOptions options;
  options.vr = CDicomDataSet::ExplicitVR;
  CDicomDataSet invalid;
  QVERIFY(invalid.decode(unknown, options) == false);

  // an item outside a sequence
  CDicomDataSet item;
  QVERIFY(item.decode(QByteArray::fromHex("feff00e000000000")) == false);

  // a sequence that is nested too deeply
  CDicomDataSet nested;
  nested.insert(CDicomDataSet::Element(0x00080060, "CS", "PT"));
  for(int i=0; i < 12; i++) {
    CDicomDataSet::Element sequence(0x00540016, "SQ", QByteArray());
    sequence.items.append(nested);
    nested.clear();
    nested.insert(sequence);
  }
  CDicomDataSet deep;
  QVERIFY(deep.decode(nested.encode()) == false);
  options.maxDepth = 16;
  QVERIFY(deep.decode(nested.encode(), options));

  // numbers
  CDicomDataSet numbers;
  numbers.insert(CDicomDataSet::Element(0x00101030, "DS", "72.5\\abc"));
  numbers.insert(CDicomDataSet::Element(0x00280010, "US", QByteArray("\x01", 1)));
  numbers.insert(CDicomDataSet::Element(0x00091003, "OB", QByteArray("\x01\x02", 2)));
  numbers.insert(CDicomDataSet::Element(0x00189087, "FD", QByteArray::fromHex("000000000000f07f")));    // infinity
  QList<double> values;
  QVERIFY(numbers.numbers(0x00101030, values) == false && values.isEmpty());
  QVERIFY(numbers.numbers(0x00280010, values) == false);
  QVERIFY(numbers.numbers(0x00091003, values) == false);
  QVERIFY(numbers.numbers(0x00189087, values) == false);
  QVERIFY(numbers.numbers(0x00280011, values) == false);
  QCOMPARE(numbers.number(0x00101030, 3.0), 3.0);
}

QTEST_GUILESS_MAIN(TestDicomDataSet)
#include "testDicomDataSet.moc"
