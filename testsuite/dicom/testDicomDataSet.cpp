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

#include "CDicomClassic.h"
#include "CDicomCodec.h"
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
    void codecRLE();
    void codecRLEEncoder();
    void codecJPEGLossless();
    void fragments();
    void identify_data();
    void identify();
    void files_data();
    void files();
    void characterSets_data();
    void characterSets();
    void encodeAndDecode();
    void encodeImplicit();
    void attributes();
    void stopAtPixelData();
    void invalidData();
    void json_data();
    void json();
    void jsonValues();
    void jsonNumbers_data();
    void jsonNumbers();
    void jsonInvalid();
    void classicElements_data();
    void classicElements();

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
  QVERIFY(s.decodable == false);
  // an unknown transfer syntax: compressed pixel data, named by its UID
  s = CDicomTransferSyntax::ofUID("1.2.3.4");
  QVERIFY(s.explicitVR && s.encapsulated && s.decodable == false);
  QCOMPARE(s.name, QString("1.2.3.4"));

  // the transfer syntaxes whose compressed pixel data is decoded
  QVERIFY(CDicomTransferSyntax::ofUID("1.2.840.10008.1.2").decodable);
  QVERIFY(CDicomTransferSyntax::ofUID("1.2.840.10008.1.2.1.99").decodable);
  s = CDicomTransferSyntax::ofUID(CDicomTransferSyntax::RLELossless);
  QVERIFY(s.explicitVR && s.encapsulated && s.decodable);
  QCOMPARE(s.name, QString("RLE Lossless"));
  s = CDicomTransferSyntax::ofUID(CDicomTransferSyntax::JPEGLossless);
  QVERIFY(s.encapsulated && s.decodable);
  QCOMPARE(s.name, QString("JPEG Lossless, Non-Hierarchical (Process 14)"));
  s = CDicomTransferSyntax::ofUID(CDicomTransferSyntax::JPEGLosslessSV1);
  QVERIFY(s.encapsulated && s.decodable);
  QVERIFY(DicomCodec::isSupported("1.2.840.10008.1.2.5") && DicomCodec::isSupported("1.2.840.10008.1.2.4.70"));
  const char* const others[] = { "1.2.840.10008.1.2.1", "1.2.840.10008.1.2.1.98", "1.2.840.10008.1.2.4.50", "1.2.840.10008.1.2.4.51",
                                 "1.2.840.10008.1.2.4.80", "1.2.840.10008.1.2.4.81", "1.2.840.10008.1.2.4.90",
                                 "1.2.840.10008.1.2.4.91", "1.2.840.10008.1.2.4.201", "1.2.840.10008.1.2.4.100" };
  for(unsigned i=0; i < sizeof(others) / sizeof(others[0]); i++)
    QVERIFY2(DicomCodec::isSupported(others[i]) == false, others[i]);
  QCOMPARE(CDicomTransferSyntax::ofUID("1.2.840.10008.1.2.1.98").name, QString("Encapsulated Uncompressed Explicit VR Little Endian"));

  // the frames of JPEG images end with a marker, those of the other formats do not
  QVERIFY(DicomCodec::isJPEG("1.2.840.10008.1.2.4.70") && DicomCodec::isJPEG("1.2.840.10008.1.2.4.90"));
  QVERIFY(DicomCodec::isJPEG("1.2.840.10008.1.2.5") == false && DicomCodec::isJPEG("1.2.840.10008.1.2.4.100") == false);

  QByteArray data("x");
  QString error;
  QVERIFY(DicomCodec::decode("1.2.840.10008.1.2.4.90", QByteArray(100, '\0'), 2, 2, 2, data, error) == false);
  QVERIFY(data.isEmpty());
  QVERIFY2(error.contains("1.2.840.10008.1.2.4.90 is not decoded"), qPrintable(error));
}

namespace {

// a frame of RLE Lossless (PS3.5 annex G): the header with the number of segments and
// their offsets, and the segments
QByteArray rleFrame(const QList<QByteArray>& segments)
{
  QByteArray header(64, '\0');
  QByteArray body;
  qToLittleEndian<quint32>(static_cast<quint32>(segments.size()), reinterpret_cast<uchar*>(header.data()));
  for(int i=0; i < segments.size() && i < 15; i++) {
    qToLittleEndian<quint32>(static_cast<quint32>(64 + body.size()), reinterpret_cast<uchar*>(header.data()) + 4 + 4 * i);
    body += segments[i];
  }
  return header + body;
}

} // namespace

// RLE Lossless, frames made by hand: a byte n of 0...127 is followed by n+1 bytes, a
// byte n of 129...255 by a byte to repeat 257-n times, a byte 128 by nothing
void TestDicomDataSet::codecRLE()
{
  QByteArray data;
  QString error;

  // values of one byte: two bytes, three times 7F, nothing, one byte; a byte that
  // makes the length of the segment even
  QByteArray frame = rleFrame(QList<QByteArray>() << QByteArray::fromHex("011020" "FE7F" "80" "0005" "00"));
  QVERIFY2(DicomCodec::decodeRLE(frame, 2, 3, 1, data, error), qPrintable(error));
  QCOMPARE(data.toHex(), QByteArray("10207f7f7f05"));
  QVERIFY(error.isEmpty());
  QVERIFY(DicomCodec::decode("1.2.840.10008.1.2.5", frame, 2, 3, 1, data, error));
  QCOMPARE(data.toHex(), QByteArray("10207f7f7f05"));

  // values of four bytes, 0x11223344 and 0xA1B2C3D4: a segment for every byte of the
  // values, the most significant byte first; the values are little endian
  frame = rleFrame(QList<QByteArray>() << QByteArray::fromHex("0111A100") << QByteArray::fromHex("0122B200")
                                       << QByteArray::fromHex("0133C300") << QByteArray::fromHex("0144D400"));
  QVERIFY2(DicomCodec::decodeRLE(frame, 1, 2, 4, data, error), qPrintable(error));
  QCOMPARE(data.toHex(), QByteArray("44332211d4c3b2a1"));

  // values of two bytes: 0x0102 three times, with runs of the high and the low bytes
  frame = rleFrame(QList<QByteArray>() << QByteArray::fromHex("FE01") << QByteArray::fromHex("FE02"));
  QVERIFY2(DicomCodec::decodeRLE(frame, 3, 1, 2, data, error), qPrintable(error));
  QCOMPARE(data.toHex(), QByteArray("020102010201"));

  // the longest runs: 128 times a byte, 128 bytes
  QByteArray bytes;
  for(int i=0; i < 128; i++)
    bytes.append(static_cast<char>(i));
  frame = rleFrame(QList<QByteArray>() << QByteArray::fromHex("81AA") + QByteArray::fromHex("7F") + bytes);
  QVERIFY2(DicomCodec::decodeRLE(frame, 16, 16, 1, data, error), qPrintable(error));
  QCOMPARE(data, QByteArray(128, '\xAA') + bytes);

  // bytes behind the last value of a segment are ignored
  frame = rleFrame(QList<QByteArray>() << QByteArray::fromHex("03010203" "04"));
  QVERIFY2(DicomCodec::decodeRLE(frame, 1, 3, 1, data, error), qPrintable(error));
  QCOMPARE(data.toHex(), QByteArray("010203"));

  // frames that cannot be decoded: no data, the reason
  data = "x";
  QVERIFY(DicomCodec::decodeRLE(QByteArray(63, '\0'), 1, 1, 1, data, error) == false);
  QVERIFY(data.isEmpty());
  QVERIFY2(error.contains("has 63 bytes, less than its header"), qPrintable(error));

  frame = rleFrame(QList<QByteArray>() << QByteArray::fromHex("FE01") << QByteArray::fromHex("FE02"));
  QVERIFY(DicomCodec::decodeRLE(frame, 3, 1, 1, data, error) == false);
  QVERIFY2(error.contains("has 2 segments instead of 1"), qPrintable(error));
  QVERIFY(DicomCodec::decodeRLE(frame, 3, 1, 4, data, error) == false);
  QVERIFY2(error.contains("has 2 segments instead of 4"), qPrintable(error));

  // a segment that ends within a run, and one with too few values
  QVERIFY(DicomCodec::decodeRLE(frame, 2, 3, 2, data, error) == false);
  QVERIFY2(error.contains("segment 1 of the RLE compressed frame holds 3 values instead of 6"), qPrintable(error));
  QVERIFY(data.isEmpty());
  frame = rleFrame(QList<QByteArray>() << QByteArray::fromHex("050102"));
  QVERIFY(DicomCodec::decodeRLE(frame, 2, 3, 1, data, error) == false);
  QVERIFY2(error.contains("holds 0 values instead of 6"), qPrintable(error));

  // offsets of segments outside of the frame
  frame = rleFrame(QList<QByteArray>() << QByteArray::fromHex("FE01") << QByteArray::fromHex("FE02"));
  frame[8] = 100;
  QVERIFY(DicomCodec::decodeRLE(frame, 3, 1, 2, data, error) == false);
  QVERIFY2(error.contains("segment 1 of the RLE compressed frame is not within the frame"), qPrintable(error));
  frame[8] = 66;
  frame[4] = 10;
  QVERIFY(DicomCodec::decodeRLE(frame, 3, 1, 2, data, error) == false);
  QVERIFY2(error.contains("segment 1 of the RLE compressed frame is not within the frame (offset 10)"), qPrintable(error));

  // no frame of that size
  QVERIFY(DicomCodec::decodeRLE(frame, 0, 1, 2, data, error) == false);
  QVERIFY2(error.contains("no frame of 1 x 0 values"), qPrintable(error));
  QVERIFY(DicomCodec::decodeRLE(frame, 3, 1, 3, data, error) == false);
  QVERIFY(DicomCodec::decodeRLE(frame, 65536, 65536, 2, data, error) == false);
}

// The encoder of RLE Lossless (PS3.5 annex G). The expected frames are made by hand: a
// segment for every byte of the values, the most significant one first; every row on its
// own; n equal bytes as the count 257 - n and the byte (2 to 128 of them), other bytes
// as their number less one and the bytes (1 to 128 of them); segments of an even length.
void TestDicomDataSet::codecRLEEncoder()
{
  QByteArray frame, data;
  QString error;

  // values of one byte: four equal ones, then four that are no run of three
  QVERIFY(DicomCodec::encodeRLE(QByteArray::fromHex("0505050501020303"), 1, 8, 1, frame));
  QCOMPARE(frame, rleFrame(QList<QByteArray>() << QByteArray::fromHex("FD05" "0301020303" "00")));
  // a run of three ends the other bytes
  QVERIFY(DicomCodec::encodeRLE(QByteArray::fromHex("0102030303"), 1, 5, 1, frame));
  QCOMPARE(frame, rleFrame(QList<QByteArray>() << QByteArray::fromHex("010102" "FE03" "00")));
  // every row on its own: two rows of equal bytes are two runs
  QVERIFY(DicomCodec::encodeRLE(QByteArray(6, '\x07'), 2, 3, 1, frame));
  QCOMPARE(frame, rleFrame(QList<QByteArray>() << QByteArray::fromHex("FE07" "FE07")));
  // values of two bytes in little endian byte order: the high bytes, then the low bytes
  QVERIFY(DicomCodec::encodeRLE(QByteArray::fromHex("020102010403"), 1, 3, 2, frame));
  QCOMPARE(frame, rleFrame(QList<QByteArray>() << QByteArray::fromHex("FF01" "0003") << QByteArray::fromHex("FF02" "0004")));
  // values of four bytes: four segments
  QVERIFY(DicomCodec::encodeRLE(QByteArray::fromHex("04030201" "08070605"), 2, 1, 4, frame));
  QCOMPARE(frame, rleFrame(QList<QByteArray>() << QByteArray::fromHex("0001" "0005") << QByteArray::fromHex("0002" "0006")
                                               << QByteArray::fromHex("0003" "0007") << QByteArray::fromHex("0004" "0008")));
  // more than 128 equal bytes, and more than 128 other ones
  QVERIFY(DicomCodec::encodeRLE(QByteArray(300, '\x09'), 1, 300, 1, frame));
  QCOMPARE(frame, rleFrame(QList<QByteArray>() << QByteArray::fromHex("8109" "8109" "D509")));
  QByteArray counting(200, '\0');
  for(int i=0; i < 200; i++)
    counting[i] = static_cast<char>(i);
  QVERIFY(DicomCodec::encodeRLE(counting, 1, 200, 1, frame));
  QCOMPARE(frame, rleFrame(QList<QByteArray>() << (QByteArray::fromHex("7F") + counting.left(128) +
                                                   QByteArray::fromHex("47") + counting.mid(128))));

  // data that is no frame of these sizes
  QVERIFY(DicomCodec::encodeRLE(QByteArray(5, '\0'), 2, 3, 1, frame) == false && frame.isEmpty());
  QVERIFY(DicomCodec::encodeRLE(QByteArray(6, '\0'), 2, 3, 3, frame) == false);
  QVERIFY(DicomCodec::encodeRLE(QByteArray(), 0, 3, 1, frame) == false);

  // frames of values of 1, 2 and 4 bytes are decoded to what was encoded: runs, single
  // values and noise
  const int sizes[] = { 1, 2, 4 };
  for(int s=0; s < 3; s++) {
    const int rows = 13, columns = 301;
    QByteArray values(rows * columns * sizes[s], '\0');
    quint32 state = 12345u + static_cast<quint32>(s);
    for(int i=0; i < values.size(); i++) {
      state = state * 1664525u + 1013904223u;
      const int row = (i / sizes[s]) / columns;
      // (rows of noise, rows of long runs, rows of short runs)
      values[i] = (row % 3 == 0) ? static_cast<char>(state >> 24)
                                 : static_cast<char>(((i / sizes[s]) % columns) / (row % 3 == 1 ? 150 : 3));
    }
    QVERIFY(DicomCodec::encodeRLE(values, rows, columns, sizes[s], frame));
    QVERIFY(frame.size() % 2 == 0);
    QCOMPARE(qFromLittleEndian<quint32>(reinterpret_cast<const uchar*>(frame.constData())), quint32(sizes[s]));
    QVERIFY2(DicomCodec::decodeRLE(frame, rows, columns, sizes[s], data, error), qPrintable(error));
    QCOMPARE(data, values);
  }
}

// JPEG lossless: an image of 4 x 3 samples of 16 bits made with the encoder of DCMTK
// (dcmcjpeg +el +sv 4 +pt 2 of DCMTK 3.6.7: predictor 4, point transform 2) of the
// values below, which are multiples of 4. The image has an application segment (JFIF)
// in front of its frame header. The fixtures of the series have images of the other
// predictors and precisions, with restart intervals and other Huffman codes.
void TestDicomDataSet::codecJPEGLossless()
{
  const QByteArray image = QByteArray::fromHex(
    "ffd8ffe000104a46494600010100000100010000ffc3000b100003000401011100ffc4001700010101010000000000000000000000000d0e010f"
    "ffda00080101000400029fff00dbff00e0001fff0003e6000ba30a0004f82e4cf5ff00ffffd9");
  const quint16 values[12] = { 0, 4, 65532, 32768, 32764, 1000, 1004, 40000, 8, 8, 8, 12 };

  QByteArray data;
  QString error;
  QVERIFY2(DicomCodec::decodeJPEGLossless(image, 3, 4, 2, data, error), qPrintable(error));
  QVERIFY(error.isEmpty());
  QCOMPARE(data.size(), 24);
  for(int i=0; i < 12; i++)
    QCOMPARE(qFromLittleEndian<quint16>(reinterpret_cast<const uchar*>(data.constData()) + 2 * i), values[i]);
  QVERIFY(DicomCodec::decode("1.2.840.10008.1.2.4.57", image, 3, 4, 2, data, error));
  QVERIFY(DicomCodec::decode("1.2.840.10008.1.2.4.70", image, 3, 4, 2, data, error));

  // the samples in values of 32 bits
  QVERIFY2(DicomCodec::decodeJPEGLossless(image, 3, 4, 4, data, error), qPrintable(error));
  QCOMPARE(data.size(), 48);
  for(int i=0; i < 12; i++)
    QCOMPARE(qFromLittleEndian<quint32>(reinterpret_cast<const uchar*>(data.constData()) + 4 * i), quint32(values[i]));

  // a byte 00 behind the image, which makes the length of a fragment even
  QVERIFY(DicomCodec::decodeJPEGLossless(image + QByteArray(1, '\0'), 3, 4, 2, data, error));

  // images that do not fit the frame
  data = "x";
  QVERIFY(DicomCodec::decodeJPEGLossless(image, 3, 4, 1, data, error) == false);
  QVERIFY(data.isEmpty());
  QVERIFY2(error.contains("samples of 16 bits, more than the 8 bits allocated"), qPrintable(error));
  QVERIFY(DicomCodec::decodeJPEGLossless(image, 4, 4, 2, data, error) == false);
  QVERIFY2(error.contains("has 4 x 3 samples, the frame 4 x 4"), qPrintable(error));
  QVERIFY(DicomCodec::decodeJPEGLossless(image, 3, 0, 2, data, error) == false);
  QVERIFY2(error.contains("no frame of 0 x 3 values"), qPrintable(error));

  // no JPEG image, an image without scan, one that ends within a marker segment
  QVERIFY(DicomCodec::decodeJPEGLossless(QByteArray(100, '\0'), 3, 4, 2, data, error) == false);
  QVERIFY2(error.contains("does not start with the marker SOI"), qPrintable(error));
  QVERIFY(DicomCodec::decodeJPEGLossless(QByteArray(), 3, 4, 2, data, error) == false);
  const int frameHeader = image.indexOf("\xFF\xC3");
  const int scanHeader = image.indexOf("\xFF\xDA");
  QVERIFY(frameHeader > 0 && scanHeader > frameHeader);
  QVERIFY(DicomCodec::decodeJPEGLossless(image.left(scanHeader) + QByteArray::fromHex("ffd9"), 3, 4, 2, data, error) == false);
  QVERIFY2(error.contains("has no scan"), qPrintable(error));
  QVERIFY(DicomCodec::decodeJPEGLossless(image.left(scanHeader), 3, 4, 2, data, error) == false);
  QVERIFY2(error.contains("has no scan"), qPrintable(error));
  QVERIFY(DicomCodec::decodeJPEGLossless(image.left(scanHeader + 6), 3, 4, 2, data, error) == false);
  QVERIFY2(error.contains("ends within the segment of a marker"), qPrintable(error));

  // a scan that ends too early
  QVERIFY(DicomCodec::decodeJPEGLossless(image.left(image.size() - 14) + QByteArray::fromHex("ffd9"), 3, 4, 2, data, error) == false);
  QVERIFY2(error.contains("the scan of the JPEG image cannot be decoded (line"), qPrintable(error));
  QVERIFY(data.isEmpty());

  // another JPEG process: baseline (SOF0), JPEG-LS (SOF55 is no marker of JPEG: no frame header)
  QByteArray other = image;
  other[frameHeader + 1] = '\xC0';
  QVERIFY(DicomCodec::decodeJPEGLossless(other, 3, 4, 2, data, error) == false);
  QVERIFY2(error.contains("is not coded in the lossless mode with Huffman coding (start of frame marker FFC0)"), qPrintable(error));
  other[frameHeader + 1] = '\xF7';
  QVERIFY(DicomCodec::decodeJPEGLossless(other, 3, 4, 2, data, error) == false);
  QVERIFY2(error.contains("has no frame header in front of its scan"), qPrintable(error));

  // a colour image, samples of 17 bits
  other = image;
  other[frameHeader + 9] = 3;
  QVERIFY(DicomCodec::decodeJPEGLossless(other, 3, 4, 2, data, error) == false);
  QVERIFY2(error.contains("frame header of the JPEG image is too short"), qPrintable(error));
  other = image;
  other[frameHeader + 4] = 17;
  QVERIFY(DicomCodec::decodeJPEGLossless(other, 3, 4, 4, data, error) == false);
  QVERIFY2(error.contains("has samples of 17 bits"), qPrintable(error));

  // the scan header: a predictor that is none, a Huffman table that is not defined, a
  // point transform that leaves no bits
  other = image;
  other[scanHeader + 7] = 0;
  QVERIFY(DicomCodec::decodeJPEGLossless(other, 3, 4, 2, data, error) == false);
  QVERIFY2(error.contains("has the predictor 0"), qPrintable(error));
  other[scanHeader + 7] = 8;
  QVERIFY(DicomCodec::decodeJPEGLossless(other, 3, 4, 2, data, error) == false);
  QVERIFY2(error.contains("has the predictor 8"), qPrintable(error));
  other = image;
  other[scanHeader + 6] = 0x20;
  QVERIFY(DicomCodec::decodeJPEGLossless(other, 3, 4, 2, data, error) == false);
  QVERIFY2(error.contains("has no Huffman table 2 for its scan"), qPrintable(error));
  other = image;
  other[scanHeader + 9] = 0x0F;
  QVERIFY(DicomCodec::decodeJPEGLossless(other, 3, 4, 2, data, error));
  other[frameHeader + 4] = 12;
  QVERIFY(DicomCodec::decodeJPEGLossless(other, 3, 4, 2, data, error) == false);
  QVERIFY2(error.contains("has the point transform 15 for samples of 12 bits"), qPrintable(error));

  // a restart interval that is no number of lines; a restart marker that is missing
  const QByteArray interval = QByteArray::fromHex("ffdd00040003");
  other = image.left(scanHeader) + interval + image.mid(scanHeader);
  QVERIFY(DicomCodec::decodeJPEGLossless(other, 3, 4, 2, data, error) == false);
  QVERIFY2(error.contains("a restart interval of 3 samples, which are no whole lines of 4 samples"), qPrintable(error));
  other[scanHeader + 5] = 4;
  QVERIFY(DicomCodec::decodeJPEGLossless(other, 3, 4, 2, data, error) == false);
  QVERIFY2(error.contains("the restart marker in front of line 2 of the JPEG image is missing"), qPrintable(error));

  // a Huffman table that is no code (two codes of one bit and two longer ones instead of
  // a code of 1, 2, 3 and 4 bits each), and one that is longer than its segment
  const int table = image.indexOf("\xFF\xC4");
  QVERIFY(table > 0);
  other = image;
  other[table + 5] = 2;
  other[table + 8] = 0;
  QVERIFY(DicomCodec::decodeJPEGLossless(other, 3, 4, 2, data, error) == false);
  QVERIFY2(error.contains("is no Huffman code"), qPrintable(error));
  other = image;
  other[table + 5] = 3;
  QVERIFY(DicomCodec::decodeJPEGLossless(other, 3, 4, 2, data, error) == false);
  QVERIFY2(error.contains("a Huffman table of the JPEG image is too short"), qPrintable(error));
}

// the fragments of compressed pixel data and its frames
void TestDicomDataSet::fragments()
{
  // a frame in one fragment
  CDicomInstance instance;
  QVERIFY2(instance.read(fixture("rle.dcm")), qPrintable(instance.error()));
  QCOMPARE(instance.pixelLength(), qint64(-1));
  QCOMPARE(instance.fragments(), 1);
  QVERIFY(instance.hasAllFragments());
  QString error = "x";
  QVERIFY(instance.hasFrames(1, &error));
  QVERIFY(error.isEmpty());
  QVERIFY(instance.hasFrames(1));
  QVERIFY(instance.hasFrames(2, &error) == false);
  QVERIFY2(error.contains("has compressed pixel data of 1 fragments, too few for its 2 frames"), qPrintable(error));
  QVERIFY(instance.hasFrames(0) == false);

  QByteArray data("x");
  QVERIFY(instance.readFrame(1, 1, 3, 4, 2, data) == false);
  QVERIFY(data.isEmpty());
  QVERIFY2(instance.error().contains("the image has no frame 2"), qPrintable(instance.error()));
  QVERIFY(instance.readFrame(0, 2, 3, 4, 2, data) == false);
  QVERIFY2(instance.error().contains("too few for its 2 frames"), qPrintable(instance.error()));
  // (the frame has two segments, the bytes of values of 16 bits)
  QVERIFY(instance.readFrame(0, 1, 3, 4, 1, data) == false);
  QVERIFY2(instance.error().contains("has 2 segments instead of 1"), qPrintable(instance.error()));
  QVERIFY2(instance.readFrame(0, 1, 3, 4, 2, data), qPrintable(instance.error()));
  QCOMPARE(data.size(), 24);

  // pixel data that is not compressed has no fragments
  QVERIFY(instance.read(fixture("explicit-le.dcm")));
  QCOMPARE(instance.fragments(), 0);
  QVERIFY(instance.hasFrames(1, &error) == false);
  QVERIFY2(error.contains("has no compressed pixel data"), qPrintable(error));
  QVERIFY(instance.readFrame(0, 1, 3, 4, 2, data) == false);
  QVERIFY2(instance.error().contains("is not compressed"), qPrintable(instance.error()));
  QVERIFY(instance.read(fixture("utf8.dcm")));
  QVERIFY(instance.readFrame(0, 1, 3, 4, 2, data) == false);
  QVERIFY2(instance.error().contains("no pixel data"), qPrintable(instance.error()));

  // a transfer syntax that is not decoded: its fragments are known, its frames are not read
  QVERIFY2(instance.read(fixture("jpeg2000.dcm")), qPrintable(instance.error()));
  QCOMPARE(instance.transferSyntax().name, QString("JPEG 2000 Image Compression (Lossless Only)"));
  QCOMPARE(instance.fragments(), 1);
  QVERIFY(instance.hasAllFragments());
  QVERIFY(instance.readFrame(0, 1, 3, 4, 2, data) == false);
  QVERIFY2(instance.error().contains("is compressed (JPEG 2000 Image Compression (Lossless Only)), which is not supported"),
           qPrintable(instance.error()));
  QVERIFY(instance.readPixelData(data) == false);
  QVERIFY2(instance.error().contains("which is not supported"), qPrintable(instance.error()));

  // a file that ends within a fragment, and one without the delimiter behind its fragments
  QFile source(fixture("rle.dcm"));
  QVERIFY(source.open(QIODevice::ReadOnly));
  const QByteArray bytes = source.readAll();
  QVERIFY(bytes.endsWith(QByteArray::fromHex("feffdde000000000")));
  QTemporaryDir tmp;
  QVERIFY(tmp.isValid());
  const int cuts[2] = { 20, 8 };
  for(int i=0; i < 2; i++) {
    const QString name = tmp.filePath(QString("cut%1.dcm").arg(cuts[i]));
    QFile cut(name);
    QVERIFY(cut.open(QIODevice::WriteOnly));
    cut.write(bytes.left(bytes.size() - cuts[i]));
    cut.close();
    QVERIFY2(instance.read(name), qPrintable(instance.error()));
    QVERIFY(instance.hasAllFragments() == false);
    QCOMPARE(instance.fragments(), i);
    QVERIFY(instance.readFrame(0, 1, 3, 4, 2, data) == false);
    QVERIFY2(instance.error().contains("ends within its pixel data"), qPrintable(instance.error()));
  }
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
    // compressed pixel data (RLE Lossless) is read frame by frame
    QCOMPARE(instance.pixelLength(), qint64(-1));
    QVERIFY(instance.readPixelData(data) == false);
    QVERIFY2(instance.error().contains("is compressed (RLE Lossless): it is read frame by frame"), qPrintable(instance.error()));
    const int rows = static_cast<int>(instance.dataSet().number(0x00280010, 0.0));
    const int columns = static_cast<int>(instance.dataSet().number(0x00280011, 0.0));
    QVERIFY2(instance.readFrame(0, 1, rows, columns, 2, data), qPrintable(instance.error()));
  } else {
    QCOMPARE(instance.pixelLength(), qint64(pixel.value("length").toInt()));
    QVERIFY2(instance.readPixelData(data), qPrintable(instance.error()));
  }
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

// a data set encoded in implicit VR little endian has the bytes pydicom wrote for it
void TestDicomDataSet::encodeImplicit()
{
  // the data set of the file in explicit VR, with its pixel data
  QFile explicitFile(fixture("explicit-le.dcm"));
  QVERIFY(explicitFile.open(QIODevice::ReadOnly));
  const QByteArray explicitBytes = explicitFile.readAll();
  CDicomInstance instance;
  QVERIFY(instance.read(fixture("explicit-le.dcm")));
  const qint64 start = instance.pixelOffset() - 12 - instance.dataSet().encode().size();

  CDicomDataSet::DecodeOptions options;
  options.vr = CDicomDataSet::ExplicitVR;
  CDicomDataSet::DecodeResult result;
  CDicomDataSet dataSet;
  QVERIFY(dataSet.decode(explicitBytes.mid(static_cast<int>(start)), options, &result));
  QCOMPARE(result.end, explicitBytes.size() - start);
  QVERIFY(dataSet.contains(DicomTag::PixelData));

  // ... is the data set of the file pydicom wrote in implicit VR: the bytes behind its
  // file meta information, whose length is the value of its first element
  QFile implicitFile(fixture("implicit-le.dcm"));
  QVERIFY(implicitFile.open(QIODevice::ReadOnly));
  const QByteArray implicitBytes = implicitFile.readAll();
  QCOMPARE(implicitBytes.mid(128, 4), QByteArray("DICM"));
  const quint32 metaLength = qFromLittleEndian<quint32>(reinterpret_cast<const uchar*>(implicitBytes.constData() + 140));
  const QByteArray expected = implicitBytes.mid(144 + static_cast<int>(metaLength));

  const QByteArray encoded = dataSet.encodeImplicit();
  QCOMPARE(encoded.size(), expected.size());
  QVERIFY(encoded == expected);

  // ... and is decoded as the same elements (whose value representations are those
  // of the data dictionary then, e.g. UN for private elements)
  options.vr = CDicomDataSet::ImplicitVR;
  CDicomDataSet decoded;
  QVERIFY(decoded.decode(encoded, options, &result));
  QCOMPARE(result.end, qint64(encoded.size()));
  QCOMPARE(decoded.size(), dataSet.size());
  QCOMPARE(decoded.encodeImplicit(), encoded);

  // values of odd length are padded: UI and OB with a zero byte, text with a space
  QCOMPARE(CDicomDataSet::encodeImplicitElement(0x00080018, "UI", "1.2.3").toHex(), QByteArray("0800180006000000312e322e3300"));
  QCOMPARE(CDicomDataSet::encodeImplicitElement(0x00100020, "LO", "abc").toHex(), QByteArray("100020000400000061626320"));
  QCOMPARE(CDicomDataSet::encodeImplicitElement(0x00091003, "OB", QByteArray("\x01", 1)).toHex(), QByteArray("09000310020000000100"));
  // the length of a value has 32 bits for every VR
  QCOMPARE(CDicomDataSet::encodeImplicitElement(0x00104000, "LT", QByteArray(70000, 'x')).size(), 70008);
  QVERIFY(CDicomDataSet().encodeImplicit().isEmpty());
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

//---------------------------------------------------------------------------------------------
// the elements as JSON

// the first difference between two JSON values, empty if they are the same
static QString jsonDifference(const QJsonValue& actual, const QJsonValue& expected, const QString& path)
{
  if(actual.isObject() && expected.isObject()) {
    const QJsonObject a = actual.toObject(), e = expected.toObject();
    foreach(const QString& key, e.keys()) {
      if(a.contains(key) == false)
        return QString("%1.%2 is missing").arg(path, key);
      const QString difference = jsonDifference(a.value(key), e.value(key), path + "." + key);
      if(difference.isEmpty() == false)
        return difference;
    }
    foreach(const QString& key, a.keys()) {
      if(e.contains(key) == false)
        return QString("%1.%2 is not expected").arg(path, key);
    }
    return QString();
  }
  if(actual.isArray() && expected.isArray()) {
    const QJsonArray a = actual.toArray(), e = expected.toArray();
    if(a.size() != e.size())
      return QString("%1 has %2 instead of %3 values").arg(path).arg(a.size()).arg(e.size());
    for(int i=0; i < e.size(); i++) {
      const QString difference = jsonDifference(a.at(i), e.at(i), QString("%1[%2]").arg(path).arg(i));
      if(difference.isEmpty() == false)
        return difference;
    }
    return QString();
  }
  if(actual == expected)
    return QString();

  QJsonArray both;
  both.append(actual);
  both.append(expected);
  return QString("%1: %2 (actual, expected)").arg(path, QString::fromUtf8(QJsonDocument(both).toJson(QJsonDocument::Compact)));
}

static QJsonObject jsonOf(const char* text)
{
  QJsonParseError error;
  const QJsonDocument doc = QJsonDocument::fromJson(QByteArray(text), &error);
  if(error.error != QJsonParseError::NoError)
    qWarning("%s: %s", text, qPrintable(error.errorString()));
  return doc.object();
}

void TestDicomDataSet::json_data()
{
  QTest::addColumn<QString>("name");
  foreach(const QString& name, m_expected.keys()) {
    if(m_expected.value(name).toObject().value("readable").toBool())
      QTest::newRow(qPrintable(name)) << name;
  }
}

// the elements of the files as JSON are those the reference implementation makes with
// pydicom (dicom_section.py), and the JSON gives the elements again
void TestDicomDataSet::json()
{
  QFETCH(QString, name);
  const QJsonObject expected = m_expected.value(name).toObject().value("json").toObject();
  QVERIFY(expected.isEmpty() == false);

  CDicomInstance instance;
  QVERIFY2(instance.read(fixture(name)), qPrintable(instance.error()));
  const CDicomDataSet& source = instance.dataSet();
  const QJsonObject json = source.toJson();
  const QString difference = jsonDifference(json, expected, QString());
  QVERIFY2(difference.isEmpty(), qPrintable(difference));

  // all keys are keywords or tags that give the tag of their element
  foreach(const CDicomDataSet::Element& e, source.elements()) {
    const QString key = CDicomDataSet::jsonKey(e.tag);
    QVERIFY2(json.contains(key), qPrintable(key));
    quint32 tag = DicomDictionary::tagOfKeyword(key);
    if(key.startsWith(QChar('(')))
      QVERIFY(CMedIOHeaderDictionary::parseTag(key, tag));
    QCOMPARE(tagText(tag), tagText(e.tag));
  }

  // back: text in UTF-8, which the character set of the data set has to tell then
  CDicomDataSet utf8;
  utf8.setUtf8(true);
  QStringList invalid;
  QVERIFY2(utf8.fromJson(json, &invalid), qPrintable(invalid.join(", ")));
  QVERIFY(invalid.isEmpty());
  QCOMPARE(utf8.size(), source.size());
  QJsonObject expectedUtf8 = json;
  if(source.contains(DicomTag::SpecificCharacterSet)) {
    utf8.insert(CDicomDataSet::Element(DicomTag::SpecificCharacterSet, "CS", "ISO_IR 192"));
    expectedUtf8["SpecificCharacterSet"] = QJsonArray() << QString("ISO_IR 192");
  }
  // (the character set is the one of the items as well)
  CDicomDataSet decoded;
  QVERIFY(decoded.decode(utf8.encode()));
  const QString differenceUtf8 = jsonDifference(decoded.toJson(), expectedUtf8, QString());
  QVERIFY2(differenceUtf8.isEmpty(), qPrintable(differenceUtf8));

  // text in Latin-1 gives the bytes of a data set in Latin-1 again
  if(source.characterSet() == "ISO_IR 100") {
    CDicomDataSet latin1;
    QVERIFY(latin1.fromJson(json));
    QVERIFY(latin1.hasNonAscii());
    QCOMPARE(latin1.encode().toHex(), source.encode().toHex());
  }
}

// values of the kinds the files do not have (expected values: PS3.5 and docs/dicom.md)
void TestDicomDataSet::jsonValues()
{
  typedef CDicomDataSet::Element Element;
  const uchar nan[8] = { 0, 0, 0, 0, 0, 0, 0xF8, 0x7F };
  const uchar big[8] = { 1, 0, 0, 0, 0, 0, 0x20, 0 };      // 2^53 + 1

  CDicomDataSet d;
  d.insert(Element(0x00101030, "DS", " 72.50 "));                   // Patient's Weight
  d.insert(Element(0x00101020, "DS", "abc"));                       // Patient's Size: no number
  d.insert(Element(0x00200032, "DS", "1.5\\x\\3"));                 // Image Position (Patient): one is no number
  d.insert(Element(0x00280030, "DS", "1e400\\1"));                  // Pixel Spacing: not finite
  d.insert(Element(0x00200013, "IS", "12345678901234567890"));      // Instance Number: beyond 2^53
  d.insert(Element(0x00200011, "IS", "7.5"));                       // Series Number: no integer
  d.insert(Element(0x00200012, "IS", "-12 "));                      // Acquisition Number
  d.insert(Element(0x00189087, "FD", QByteArray(reinterpret_cast<const char*>(nan), 8)));   // Diffusion b-value
  d.insert(Element(0x00720083, "UV", QByteArray(reinterpret_cast<const char*>(big), 8)));   // Selector UV Value
  d.insert(Element(0x00280010, "US", QByteArray("\x01\x02\x03", 3)));                       // Rows: no 16 bit values
  d.insert(Element(0x00080050, "SH", QByteArray()));                // Accession Number: no value
  d.insert(Element(0x00104000, "LT", "  indented\\text \r\n  "));   // Patient Comments: one value
  d.insert(Element(0x00080120, "UR", " http://example.org/a\\b "));  // URN Code Value
  d.insert(Element(0x00100010, "LO", "Doe^Jane"));                  // Patient's Name with another VR
  d.insert(Element(0x00100020, "LO", "A \\ B"));                    // Patient ID: two values
  d.insert(Element(0x00080008, "CS", "ORIGINAL"));                  // Image Type: can have several values
  d.insert(Element(0x00089999, "LO", "unknown"));                   // not in the data dictionary
  d.insert(Element(0x60020010, "US", QByteArray("\x05\x00", 2)));   // Overlay Rows of the group 6002
  d.insert(Element(0x60000011, "US", QByteArray("\x06\x00", 2)));   // Overlay Columns of the group 6000
  d.insert(Element(0x00280009, "AT", QByteArray("\x18\x00\x63\x10", 4)));   // Frame Increment Pointer
  d.insert(Element(0x00082218, "SQ", QByteArray()));                // Anatomic Region Sequence without items
  d.insert(Element(0x00091001, "XX", "raw"));                       // a value representation that is none

  const QJsonObject expected = jsonOf(
    "{\"PatientWeight\": 72.5, \"PatientSize\": \"abc\", \"ImagePositionPatient\": [\"1.5\", \"x\", \"3\"],"
    " \"PixelSpacing\": [\"1e400\", \"1\"], \"InstanceNumber\": \"12345678901234567890\", \"SeriesNumber\": \"7.5\","
    " \"AcquisitionNumber\": -12,"
    " \"DiffusionBValue\": {\"vr\": \"FD\", \"InlineBinary\": \"AAAAAAAA+H8=\"},"
    " \"SelectorUVValue\": {\"vr\": \"UV\", \"InlineBinary\": \"AQAAAAAAIAA=\"},"
    " \"Rows\": {\"vr\": \"US\", \"InlineBinary\": \"AQID\"},"
    " \"AccessionNumber\": null, \"PatientComments\": \"  indented\\\\text \\r\\n\","
    " \"URNCodeValue\": \"http://example.org/a\\\\b\","
    " \"PatientName\": {\"vr\": \"LO\", \"Value\": \"Doe^Jane\"}, \"PatientID\": [\"A\", \"B\"],"
    " \"ImageType\": [\"ORIGINAL\"], \"(0008,9999)\": {\"vr\": \"LO\", \"Value\": \"unknown\"},"
    " \"(6002,0010)\": {\"vr\": \"US\", \"Value\": 5}, \"(6000,0011)\": {\"vr\": \"US\", \"Value\": 6},"
    " \"FrameIncrementPointer\": [\"(0018,1063)\"],"
    " \"AnatomicRegionSequence\": [], \"(0009,1001)\": {\"vr\": \"XX\", \"InlineBinary\": \"cmF3\"}}");
  QCOMPARE(expected.size(), d.size());
  const QJsonObject json = d.toJson();
  const QString difference = jsonDifference(json, expected, QString());
  QVERIFY2(difference.isEmpty(), qPrintable(difference));

  // back: all but the element with the unknown VR
  CDicomDataSet back;
  QStringList invalid;
  QVERIFY(back.fromJson(json, &invalid) == false);
  QCOMPARE(invalid, QStringList() << "(0009,1001)");
  QCOMPARE(back.size(), d.size() - 1);
  QVERIFY(back.hasNonAscii() == false);
  QCOMPARE(back.find(0x00101030)->value, QByteArray("72.5"));
  QCOMPARE(back.find(0x00101020)->value, QByteArray("abc"));
  QCOMPARE(back.find(0x00200032)->value, QByteArray("1.5\\x\\3"));
  QCOMPARE(back.find(0x00200013)->value, QByteArray("12345678901234567890"));
  QCOMPARE(back.find(0x00200012)->value, QByteArray("-12"));
  QCOMPARE(back.find(0x00189087)->value, d.find(0x00189087)->value);
  QCOMPARE(back.find(0x00720083)->value, d.find(0x00720083)->value);
  QCOMPARE(back.find(0x00280010)->value, d.find(0x00280010)->value);
  QVERIFY(back.find(0x00080050)->value.isEmpty());
  QCOMPARE(back.find(0x00104000)->value, QByteArray("  indented\\text \r\n"));
  QCOMPARE(back.find(0x00100010)->vr, QByteArray("LO"));
  QCOMPARE(back.find(0x00100020)->value, QByteArray("A\\B"));
  QCOMPARE(back.find(0x00080008)->value, QByteArray("ORIGINAL"));
  QCOMPARE(back.find(0x00089999)->vr, QByteArray("LO"));
  QCOMPARE(back.find(0x60020010)->value, d.find(0x60020010)->value);
  QCOMPARE(back.find(0x00280009)->value, d.find(0x00280009)->value);
  QCOMPARE(back.find(0x00082218)->vr, QByteArray("SQ"));
  QVERIFY(back.find(0x00082218)->items.isEmpty());
  QJsonObject expectedBack = expected;
  expectedBack.remove("(0009,1001)");
  const QString differenceBack = jsonDifference(back.toJson(), expectedBack, QString());
  QVERIFY2(differenceBack.isEmpty(), qPrintable(differenceBack));

  // text beyond ASCII: Latin-1 by default (other characters are lost), or UTF-8
  const QJsonObject text = jsonOf("{\"StudyDescription\": \"\\u00c4rztliche Untersuchung \\u2013 \\u30c6\\u30b9\\u30c8\","
                                  " \"ReferencedStudySequence\": [{\"StudyDescription\": \"M\\u00fcller\"}]}");
  CDicomDataSet latin1;
  QVERIFY(latin1.fromJson(text));
  QVERIFY(latin1.hasNonAscii());
  QCOMPARE(latin1.find(0x00081030)->value, QByteArray("\xC4rztliche Untersuchung ? ???"));
  QCOMPARE(latin1.find(0x00081110)->items.first().find(0x00081030)->value, QByteArray("M\xFCller"));
  CDicomDataSet utf8;
  utf8.setUtf8(true);
  QVERIFY(utf8.isUtf8());
  QVERIFY(utf8.fromJson(text));
  QVERIFY(utf8.hasNonAscii());
  QCOMPARE(utf8.find(0x00081030)->value, text.value("StudyDescription").toString().toUtf8());
  QCOMPARE(utf8.find(0x00081110)->items.first().find(0x00081030)->value, QByteArray("M\xC3\xBCller"));
  CDicomDataSet ascii;
  QVERIFY(ascii.fromJson(jsonOf("{\"StudyDescription\": \"plain\"}")));
  QVERIFY(ascii.hasNonAscii() == false);

  // elements are the same if their tags, value representations, values and items are
  QVERIFY(CDicomDataSet::sameElement(*d.find(0x00101030), *d.find(0x00101030)));
  QVERIFY(CDicomDataSet::sameElement(*d.find(0x00101030), Element(0x00101030, "DS", "72.5")) == false);
  QVERIFY(CDicomDataSet::sameElement(*d.find(0x00101030), Element(0x00101030, "LO", " 72.50 ")) == false);
  QVERIFY(CDicomDataSet::sameElement(*d.find(0x00101030), Element(0x00101031, "DS", " 72.50 ")) == false);
  Element sequence = *utf8.find(0x00081110);
  QVERIFY(CDicomDataSet::sameElement(sequence, *utf8.find(0x00081110)));
  sequence.items[0].insert(Element(0x00080050, "SH", "1"));
  QVERIFY(CDicomDataSet::sameElement(sequence, *utf8.find(0x00081110)) == false);
  sequence = *utf8.find(0x00081110);
  sequence.items.append(CDicomDataSet());
  QVERIFY(CDicomDataSet::sameElement(sequence, *utf8.find(0x00081110)) == false);
}

void TestDicomDataSet::jsonNumbers_data()
{
  QTest::addColumn<double>("number");
  QTest::addColumn<QByteArray>("text");

  QTest::newRow("zero") << 0.0 << QByteArray("0");
  QTest::newRow("integer") << 60780000.0 << QByteArray("60780000");
  QTest::newRow("negative") << -1024.0 << QByteArray("-1024");
  QTest::newRow("fraction") << 0.1 << QByteArray("0.1");
  QTest::newRow("digits") << 6586.2 << QByteArray("6586.2");
  QTest::newRow("small") << 1e-7 << QByteArray("0.0000001");
  QTest::newRow("16 characters") << 123456789012.125 << QByteArray("123456789012.125");
  QTest::newRow("large") << 1.5e20 << QByteArray("1.5e+20");
  QTest::newRow("very small") << 2.5e-20 << QByteArray("2.5e-20");
  QTest::newRow("rounded") << 1.0 / 3.0 << QByteArray("0.33333333333333");
  QTest::newRow("rounded with exponent") << 1.23456789012345e30 << QByteArray("1.2345678901e+30");
}

// numbers are written as decimal strings of at most 16 characters (DS), the shortest
// ones that give the number again if there is one
void TestDicomDataSet::jsonNumbers()
{
  QFETCH(double, number);
  QFETCH(QByteArray, text);

  QJsonObject json;
  json["PatientWeight"] = number;
  CDicomDataSet d;
  QVERIFY(d.fromJson(json));
  QCOMPARE(d.find(0x00101030)->vr, QByteArray("DS"));
  QCOMPARE(d.find(0x00101030)->value, text);
  QVERIFY(text.size() <= 16);
  if(QByteArray(QTest::currentDataTag()).startsWith("rounded") == false)
    QCOMPARE(text.toDouble(), number);
}

// keys and values that are no elements are told and left out
void TestDicomDataSet::jsonInvalid()
{
  const QJsonObject json = jsonOf(
    "{\"Modality\": \"PT\","
    " \"NoSuchElement\": 1,"                                             // no keyword
    " \"OverlayRows\": 5,"                                               // the keyword of all its groups
    " \"(0009,1001)\": \"value without a value representation\","
    " \"(0009,10)\": {\"vr\": \"LO\", \"Value\": \"no tag\"},"
    " \"PatientWeight\": true,"                                          // no number
    " \"PatientID\": 5,"                                                 // no text
    " \"Rows\": 70000,"                                                  // no 16 bit value
    " \"Columns\": 1.5,"
    " \"BitsStored\": \"16\","
    " \"PatientComments\": [\"a\", \"b\"],"                              // text with one value
    " \"StudyID\": \"a\\\\b\","                                          // a backslash separates values
    " \"(0009,1002)\": {\"vr\": \"ZZ\", \"InlineBinary\": \"AAEC\"},"     // no value representation
    " \"(0009,1003)\": {\"vr\": \"OB\", \"InlineBinary\": \"not base64!\"},"
    " \"(0009,1004)\": {\"vr\": \"OB\", \"Value\": \"AAEC\"},"           // bytes are InlineBinary
    " \"(0009,1005)\": {\"vr\": \"LO\"},"
    " \"(0009,1006)\": {\"vr\": \"SQ\", \"InlineBinary\": \"AAEC\"},"
    " \"FrameIncrementPointer\": [\"0018\"],"                            // no tag
    " \"SeriesNumber\": 1.5,"                                            // no integer
    " \"AnatomicRegionSequence\": [5],"                                  // no item
    " \"ReferencedStudySequence\": [{\"StudyID\": \"1\", \"Rows\": -1}, {\"NoSuchElement\": 2}],"
    " \"(0009,1007)\": {\"vr\": \"US\", \"Value\": [1, 65535]}}");

  CDicomDataSet d;
  QStringList invalid;
  QVERIFY(d.fromJson(json, &invalid) == false);
  invalid.sort();
  QStringList expected;
  expected << "NoSuchElement" << "OverlayRows" << "(0009,1001)" << "(0009,10)" << "PatientWeight" << "PatientID"
           << "Rows" << "Columns" << "BitsStored" << "PatientComments" << "StudyID" << "(0009,1002)" << "(0009,1003)"
           << "(0009,1004)" << "(0009,1005)" << "(0009,1006)" << "FrameIncrementPointer" << "SeriesNumber"
           << "AnatomicRegionSequence" << "ReferencedStudySequence[0].Rows" << "ReferencedStudySequence[1].NoSuchElement";
  expected.sort();
  QCOMPARE(invalid.join(" "), expected.join(" "));

  // the other elements are added, also the other elements of the items
  QCOMPARE(d.size(), 3);
  QCOMPARE(d.text(0x00080060), QString("PT"));
  QCOMPARE(d.find(0x00091007)->value.toHex(), QByteArray("0100ffff"));
  QCOMPARE(d.find(0x00081110)->items.size(), 2);
  QCOMPARE(d.find(0x00081110)->items.first().text(0x00200010), QString("1"));
  QVERIFY(d.find(0x00081110)->items.last().isEmpty());

  // without the list of the keys
  CDicomDataSet other;
  QVERIFY(other.fromJson(json) == false);
  QCOMPARE(other.size(), 3);
  QVERIFY(other.fromJson(QJsonObject()));
}

//---------------------------------------------------------------------------------------------
// The elements of single CT and MR images for those of a frame of an Enhanced CT or MR image
// (DicomClassic::fromEnhanced(), CDicomClassic.h). The elements are given as JSON (see
// toJson()); the expected ones are written by hand after PS3.3: the MR Image and CT Image
// Modules (C.8.3.1, C.8.2.1), the MR Pulse Sequence Module (C.8.13.4) and the functional
// group macros of the Enhanced objects (C.8.13.5, C.8.15.3, C.7.6.16.2.7).

void TestDicomDataSet::classicElements_data()
{
  QTest::addColumn<int>("modality");
  QTest::addColumn<QString>("elements");
  QTest::addColumn<QString>("expected");
  QTest::addColumn<bool>("changed");

  const int MR = DicomClassic::MR, CT = DicomClassic::CT;

  // the functional groups are taken apart, and the elements single images have with
  // another tag get it: the frame type is the image type; echo, inversion and repetition
  // times, the frequency and the nucleus, the name of the sequence, the phase encoding
  // (COL for COLUMN), the whole body SAR and a gradient output in T/s; the terms of the
  // sequence: a gradient echo with inversion pulse, segmented and spoiled, partial
  // Fourier in the frequency direction
  QTest::newRow("MR, functional groups") << MR
    << R"json({"ImageType":["ORIGINAL","PRIMARY","MIXED","NONE"],"PulseSequenceName":"fl2d","EchoPulseSequence":"GRADIENT",
           "EchoPlanarPulseSequence":"NO","SteadyStatePulseSequence":"NONE","SegmentedKSpaceTraversal":"PARTIAL",
           "OversamplingPhase":"NONE","ResonantNucleus":["1H"],"RepetitionTime":null,"EchoTime":null,"ScanOptions":null,
           "MRImageFrameTypeSequence":[{"FrameType":["ORIGINAL","PRIMARY","T1","NONE"],"ComplexImageComponent":"MAGNITUDE"}],
           "MRTimingAndRelatedParametersSequence":[{"RepetitionTime":35.5,"FlipAngle":40,"EchoTrainLength":1,
             "GradientOutputType":"DB_DT","GradientOutput":21.5,"SpecificAbsorptionRateSequence":[
               {"SpecificAbsorptionRateDefinition":"IEC_HEAD","SpecificAbsorptionRateValue":1.25},
               {"SpecificAbsorptionRateDefinition":"IEC_WHOLE_BODY","SpecificAbsorptionRateValue":0.45}]}],
           "MREchoSequence":[{"EffectiveEchoTime":1.6}],
           "MRModifierSequence":[{"InversionRecovery":"YES","InversionTimes":[850.5],"Spoiling":"RF","PartialFourier":"YES",
             "PartialFourierDirection":"FREQUENCY","SpatialPresaturation":"NONE","FlowCompensation":"NONE"}],
           "MRImagingModifierSequence":[{"MagnetizationTransfer":"NONE","TransmitterFrequency":[123.25],"PixelBandwidth":130}],
           "MRFOVGeometrySequence":[{"InPlanePhaseEncodingDirection":"COLUMN","MRAcquisitionFrequencyEncodingSteps":256,
             "MRAcquisitionPhaseEncodingStepsInPlane":192,"PercentSampling":75}],
           "MRAveragesSequence":[{"NumberOfAverages":2}],
           "MRTransmitCoilSequence":[{"TransmitCoilName":"Body"}],
           "MRReceiveCoilSequence":[{"ReceiveCoilName":"Head"}]})json"
    << R"json({"ImageType":["ORIGINAL","PRIMARY","T1","NONE"],"ComplexImageComponent":"MAGNITUDE","SequenceName":"fl2d",
           "EchoPulseSequence":"GRADIENT","EchoPlanarPulseSequence":"NO","SteadyStatePulseSequence":"NONE",
           "SegmentedKSpaceTraversal":"PARTIAL","OversamplingPhase":"NONE","ImagedNucleus":"1H",
           "RepetitionTime":35.5,"FlipAngle":40,"EchoTrainLength":1,"GradientOutputType":"DB_DT","GradientOutput":21.5,
           "dBdt":21.5,"SAR":0.45,"SpecificAbsorptionRateSequence":[
             {"SpecificAbsorptionRateDefinition":"IEC_HEAD","SpecificAbsorptionRateValue":1.25},
             {"SpecificAbsorptionRateDefinition":"IEC_WHOLE_BODY","SpecificAbsorptionRateValue":0.45}],
           "EchoTime":1.6,"InversionRecovery":"YES","InversionTime":850.5,"Spoiling":"RF","PartialFourier":"YES",
           "PartialFourierDirection":"FREQUENCY","SpatialPresaturation":"NONE","FlowCompensation":"NONE",
           "MagnetizationTransfer":"NONE","ImagingFrequency":123.25,"PixelBandwidth":130,
           "InPlanePhaseEncodingDirection":"COL","MRAcquisitionFrequencyEncodingSteps":256,"NumberOfPhaseEncodingSteps":192,
           "PercentSampling":75,"NumberOfAverages":2,"TransmitCoilName":"Body","ReceiveCoilName":"Head",
           "ScanningSequence":["GR","IR"],"SequenceVariant":["SK","SP"],"ScanOptions":["PFF"]})json"
    << true;

  // an element of single images that has a value keeps it: the element of the Enhanced
  // object stays beside it then
  QTest::newRow("MR, values of the image are kept") << MR
    << R"json({"EchoTime":12,"ScanningSequence":["SE"],"SequenceVariant":["NONE"],"ScanOptions":["FS"],"SequenceName":"se2d",
           "InversionTime":100,"ImagingFrequency":63.9,"ImagedNucleus":"31P","TriggerTime":10,"NominalInterval":900,
           "SAR":0.1,"dBdt":5,"NumberOfPhaseEncodingSteps":128,
           "PulseSequenceName":"other","EchoPulseSequence":"GRADIENT","Spoiling":"RF","ResonantNucleus":["1H"],
           "MREchoSequence":[{"EffectiveEchoTime":4.5}],
           "MRModifierSequence":[{"InversionRecovery":"YES","InversionTimes":[850.5],"FlowCompensation":"VELOCITY"}],
           "MRImagingModifierSequence":[{"TransmitterFrequency":[123.25]}],
           "MRFOVGeometrySequence":[{"MRAcquisitionPhaseEncodingStepsInPlane":192,"InPlanePhaseEncodingDirection":"ROW"}],
           "CardiacSynchronizationSequence":[{"NominalCardiacTriggerDelayTime":50,"RRIntervalTimeNominal":857.4}],
           "MRTimingAndRelatedParametersSequence":[{"GradientOutputType":"DB_DT","GradientOutput":21.5,
             "SpecificAbsorptionRateSequence":[
               {"SpecificAbsorptionRateDefinition":"IEC_WHOLE_BODY","SpecificAbsorptionRateValue":0.45}]}]})json"
    << R"json({"EchoTime":12,"ScanningSequence":["SE"],"SequenceVariant":["NONE"],"ScanOptions":["FS"],"SequenceName":"se2d",
           "InversionTime":100,"ImagingFrequency":63.9,"ImagedNucleus":"31P","TriggerTime":10,"NominalInterval":900,
           "SAR":0.1,"dBdt":5,"NumberOfPhaseEncodingSteps":128,
           "PulseSequenceName":"other","EchoPulseSequence":"GRADIENT","Spoiling":"RF","ResonantNucleus":["1H"],
           "EffectiveEchoTime":4.5,"InversionRecovery":"YES","InversionTimes":[850.5],"FlowCompensation":"VELOCITY",
           "TransmitterFrequency":[123.25],"MRAcquisitionPhaseEncodingStepsInPlane":192,"InPlanePhaseEncodingDirection":"ROW",
           "NominalCardiacTriggerDelayTime":50,"RRIntervalTimeNominal":857.4,"GradientOutputType":"DB_DT","GradientOutput":21.5,
           "SpecificAbsorptionRateSequence":[
             {"SpecificAbsorptionRateDefinition":"IEC_WHOLE_BODY","SpecificAbsorptionRateValue":0.45}]})json"
    << true;

  // Elements with several values have no element in single images, which holds one; a
  // group with several items stays a sequence. The phase encoding direction OTHER is no
  // term of single images, and SE with GR no valid Scanning Sequence: IR is what is left
  // of a sequence with spin and gradient echoes and an inversion pulse.
  QTest::newRow("MR, several values and items") << MR
    << R"json({"ResonantNucleus":["1H","31P"],"EchoPulseSequence":"BOTH",
           "MRModifierSequence":[{"InversionRecovery":"YES","InversionTimes":[100.5,900]}],
           "MRImagingModifierSequence":[{"TransmitterFrequency":[123.25,49.9]}],
           "MRReceiveCoilSequence":[{"ReceiveCoilName":"A"},{"ReceiveCoilName":"B"}],
           "MRFOVGeometrySequence":[{"InPlanePhaseEncodingDirection":"OTHER"}]})json"
    << R"json({"ResonantNucleus":["1H","31P"],"EchoPulseSequence":"BOTH","InversionRecovery":"YES","InversionTimes":[100.5,900],
           "TransmitterFrequency":[123.25,49.9],"MRReceiveCoilSequence":[{"ReceiveCoilName":"A"},{"ReceiveCoilName":"B"}],
           "ScanningSequence":["IR"]})json"
    << true;

  // the other terms: a spin echo with echo planar readout; a magnetization transfer, a
  // time reversed steady state and an oversampled phase (FULL is no segmented traversal,
  // and nothing is spoiled); respiratory and peripheral pulse gating, flow compensation,
  // partial Fourier in the phase direction, a saturation slab and fat suppression (a
  // LINEAR order of the phase encoding is no reordering)
  QTest::newRow("MR, terms of the sequence") << MR
    << R"json({"EchoPulseSequence":"SPIN","EchoPlanarPulseSequence":"YES","SteadyStatePulseSequence":"TIME_REVERSED",
           "MagnetizationTransfer":"ON_RESONANCE","SegmentedKSpaceTraversal":"FULL","OversamplingPhase":"3D","Spoiling":"NONE",
           "RectilinearPhaseEncodeReordering":"LINEAR","RespiratoryMotionCompensationTechnique":"RETROSPECTIVE",
           "CardiacSynchronizationTechnique":"RETROSPECTIVE","CardiacSignalSource":"PP","FlowCompensation":"ACCELERATION",
           "PartialFourier":"YES","PartialFourierDirection":"PHASE","SpatialPresaturation":"SLAB",
           "SpectrallySelectedSuppression":"FAT_AND_WATER"})json"
    << R"json({"EchoPulseSequence":"SPIN","EchoPlanarPulseSequence":"YES","SteadyStatePulseSequence":"TIME_REVERSED",
           "MagnetizationTransfer":"ON_RESONANCE","SegmentedKSpaceTraversal":"FULL","OversamplingPhase":"3D","Spoiling":"NONE",
           "RectilinearPhaseEncodeReordering":"LINEAR","RespiratoryMotionCompensationTechnique":"RETROSPECTIVE",
           "CardiacSynchronizationTechnique":"RETROSPECTIVE","CardiacSignalSource":"PP","FlowCompensation":"ACCELERATION",
           "PartialFourier":"YES","PartialFourierDirection":"PHASE","SpatialPresaturation":"SLAB",
           "SpectrallySelectedSuppression":"FAT_AND_WATER",
           "ScanningSequence":["SE","EP"],"SequenceVariant":["MTC","TRSS","OSP"],"ScanOptions":["RG","PPG","FC","PFP","SP","FS"]})json"
    << true;
  // (a steady state; no term for a partial Fourier in several directions, for an
  // acquisition without gating, a held breath and water suppression: no Scan Options)
  QTest::newRow("MR, a steady state without options") << MR
    << R"json({"EchoPulseSequence":"GRADIENT","SteadyStatePulseSequence":"FREE_PRECESSION","PartialFourier":"YES",
           "PartialFourierDirection":"COMBINATION","CardiacSynchronizationTechnique":"REALTIME",
           "RespiratoryMotionCompensationTechnique":"BREATH_HOLD","SpectrallySelectedSuppression":"WATER",
           "RectilinearPhaseEncodeReordering":"CENTRIC","ScanOptions":null})json"
    << R"json({"EchoPulseSequence":"GRADIENT","SteadyStatePulseSequence":"FREE_PRECESSION","PartialFourier":"YES",
           "PartialFourierDirection":"COMBINATION","CardiacSynchronizationTechnique":"REALTIME",
           "RespiratoryMotionCompensationTechnique":"BREATH_HOLD","SpectrallySelectedSuppression":"WATER",
           "RectilinearPhaseEncodeReordering":"CENTRIC","ScanningSequence":["GR"],"SequenceVariant":["SS"],"ScanOptions":["PER"]})json"
    << true;
  // (the image says that nothing of a variant was used: NONE. Without the elements of an
  // echo there is no Scanning Sequence, and a direction alone is no partial Fourier.)
  QTest::newRow("MR, no variant") << MR
    << R"json({"Spoiling":"NONE","PartialFourier":"NO","PartialFourierDirection":"PHASE"})json"
    << R"json({"Spoiling":"NONE","PartialFourier":"NO","PartialFourierDirection":"PHASE","SequenceVariant":["NONE"]})json"
    << true;

  // private elements stay in their item, with their private creator: of a group with
  // other elements, and of a group with nothing else
  QTest::newRow("MR, private elements") << MR
    << R"json({"MRTimingAndRelatedParametersSequence":[{"RepetitionTime":35.5,
             "(0019,0010)":{"vr":"LO","Value":"LIBMEDIO TEST"},"(0019,1001)":{"vr":"DS","Value":7.5}}],
           "MREchoSequence":[{"(0019,0010)":{"vr":"LO","Value":"LIBMEDIO TEST"},"(0019,1002)":{"vr":"LO","Value":"x"}}]})json"
    << R"json({"RepetitionTime":35.5,
           "MRTimingAndRelatedParametersSequence":[{
             "(0019,0010)":{"vr":"LO","Value":"LIBMEDIO TEST"},"(0019,1001)":{"vr":"DS","Value":7.5}}],
           "MREchoSequence":[{"(0019,0010)":{"vr":"LO","Value":"LIBMEDIO TEST"},"(0019,1002)":{"vr":"LO","Value":"x"}}]})json"
    << true;

  // the diffusion of a frame with the direction of its gradient, and its place in the
  // cardiac cycle: the trigger delay is the Trigger Time, the nominal R-R interval as a
  // whole number the Nominal Interval (857.4 ms stays where it is)
  QTest::newRow("MR, diffusion and cardiac synchronization") << MR
    << R"json({"MRDiffusionSequence":[{"DiffusionBValue":1000,"DiffusionDirectionality":"DIRECTIONAL",
             "DiffusionGradientDirectionSequence":[{"DiffusionGradientOrientation":[0.6,0,0.8]}]}],
           "CardiacSynchronizationSequence":[{"NominalCardiacTriggerDelayTime":350.25,"RRIntervalTimeNominal":857.4,
             "LowRRValue":700,"IntervalsAcquired":12}]})json"
    << R"json({"DiffusionBValue":1000,"DiffusionDirectionality":"DIRECTIONAL","DiffusionGradientOrientation":[0.6,0,0.8],
           "TriggerTime":350.25,"NominalInterval":857,"RRIntervalTimeNominal":857.4,"LowRRValue":700,"IntervalsAcquired":12})json"
    << true;
  QTest::newRow("MR, the groups of CT images stay") << MR
    << R"json({"CTExposureSequence":[{"ExposureInmAs":10}],"MREchoSequence":[{"EffectiveEchoTime":4.5}]})json"
    << R"json({"CTExposureSequence":[{"ExposureInmAs":10}],"EchoTime":4.5})json"
    << true;

  // CT: the elements of the groups, most of which single images have as well; the
  // exposure as whole numbers (833.4 ms, 250.5 mA, 208.767 mAs: 833, 251, 209, and
  // 208767 uAs), beside the values of the Enhanced image
  QTest::newRow("CT, functional groups") << CT
    << R"json({"ImageType":["ORIGINAL","PRIMARY","VOLUME","NONE"],"KVP":null,
           "CTImageFrameTypeSequence":[{"FrameType":["DERIVED","PRIMARY","LOCALIZER","NONE"],"PixelPresentation":"MONOCHROME"}],
           "CTXRayDetailsSequence":[{"KVP":120,"FocalSpots":[1.2],"FilterType":"FLAT"}],
           "CTExposureSequence":[{"ExposureTimeInms":833.4,"XRayTubeCurrentInmA":250.5,"ExposureInmAs":208.767,"CTDIvol":12.3}],
           "CTGeometrySequence":[{"DistanceSourceToDetector":1085.6,"DistanceSourceToDataCollectionCenter":595}],
           "CTReconstructionSequence":[{"ConvolutionKernel":["Br40"],"ReconstructionDiameter":350}],
           "CTAcquisitionDetailsSequence":[{"GantryDetectorTilt":-12.5,"TableHeight":155.5,"RevolutionTime":0.5}],
           "CTTableDynamicsSequence":[{"SpiralPitchFactor":0.6}],
           "CTPositionSequence":[{"TablePosition":120}],
           "CTAcquisitionTypeSequence":[{"AcquisitionType":"SPIRAL"}],
           "MREchoSequence":[{"EffectiveEchoTime":4.5}]})json"
    << R"json({"ImageType":["DERIVED","PRIMARY","LOCALIZER","NONE"],"PixelPresentation":"MONOCHROME",
           "KVP":120,"FocalSpots":[1.2],"FilterType":"FLAT",
           "ExposureTimeInms":833.4,"ExposureTime":833,"XRayTubeCurrentInmA":250.5,"XRayTubeCurrent":251,
           "ExposureInmAs":208.767,"Exposure":209,"ExposureInuAs":208767,"CTDIvol":12.3,
           "DistanceSourceToDetector":1085.6,"DistanceSourceToPatient":595,"ConvolutionKernel":["Br40"],
           "ReconstructionDiameter":350,"GantryDetectorTilt":-12.5,"TableHeight":155.5,"RevolutionTime":0.5,
           "SpiralPitchFactor":0.6,"TablePosition":120,"AcquisitionType":"SPIRAL",
           "MREchoSequence":[{"EffectiveEchoTime":4.5}]})json"
    << true;
  // (the groups of a multi-energy image have an item per source or path)
  QTest::newRow("CT, several sources") << CT
    << R"json({"CTXRayDetailsSequence":[{"KVP":80},{"KVP":140}],"CTExposureSequence":[{"ExposureInmAs":100},{"ExposureInmAs":50}],
           "Exposure":150,"ExposureTime":500})json"
    << R"json({"CTXRayDetailsSequence":[{"KVP":80},{"KVP":140}],"CTExposureSequence":[{"ExposureInmAs":100},{"ExposureInmAs":50}],
           "Exposure":150,"ExposureTime":500})json"
    << false;
  // (values of the image are kept; an exposure that is no 32 bit number of uAs has none)
  QTest::newRow("CT, values of the image are kept") << CT
    << R"json({"Exposure":200,"XRayTubeCurrent":300,"ExposureTime":500,"DistanceSourceToPatient":600,
           "CTExposureSequence":[{"ExposureTimeInms":833,"XRayTubeCurrentInmA":250,"ExposureInmAs":3000000.5}],
           "CTGeometrySequence":[{"DistanceSourceToDataCollectionCenter":595}]})json"
    << R"json({"Exposure":200,"XRayTubeCurrent":300,"ExposureTime":500,"DistanceSourceToPatient":600,
           "ExposureTimeInms":833,"XRayTubeCurrentInmA":250,"ExposureInmAs":3000000.5,
           "DistanceSourceToDataCollectionCenter":595})json"
    << true;

  // the elements of single images stay as they are
  const char* const single = R"json({"ImageType":["ORIGINAL","PRIMARY","AXIAL"],"KVP":120,"Exposure":200,"EchoTime":4.5,
                                 "RepetitionTime":2500,"ScanningSequence":["SE"],"SequenceVariant":["NONE"],"ScanOptions":null,
                                 "ConvolutionKernel":["B30f"],"TriggerTime":0})json";
  QTest::newRow("MR, a single image") << MR << single << single << false;
  QTest::newRow("CT, a single image") << CT << single << single << false;
}

void TestDicomDataSet::classicElements()
{
  QFETCH(int, modality);
  QFETCH(QString, elements);
  QFETCH(QString, expected);
  QFETCH(bool, changed);

  CDicomDataSet image;
  QStringList invalid;
  QVERIFY2(image.fromJson(jsonOf(elements.toUtf8().constData()), &invalid), qPrintable(invalid.join(", ")));
  CDicomDataSet wanted;
  QVERIFY2(wanted.fromJson(jsonOf(expected.toUtf8().constData()), &invalid), qPrintable(invalid.join(", ")));
  QVERIFY(wanted.isEmpty() == false);

  QCOMPARE(DicomClassic::fromEnhanced(image, static_cast<DicomClassic::Modality>(modality)), changed);
  QCOMPARE(jsonDifference(image.toJson(), wanted.toJson(), "image"), QString());
  // (the value representations are those of the elements: text and whole numbers, not
  // the binary numbers of the elements they are made of)
  foreach(const CDicomDataSet::Element& e, image.elements()) {
    const CDicomDataSet::Element* other = wanted.find(e.tag);
    QVERIFY(other != NULL);
    QVERIFY2(e.vr == other->vr, qPrintable(CDicomDataSet::jsonKey(e.tag)));
  }

  // what was made of an image is not changed again
  CDicomDataSet again = image;
  QVERIFY(DicomClassic::fromEnhanced(again, static_cast<DicomClassic::Modality>(modality)) == false);
  QCOMPARE(jsonDifference(again.toJson(), image.toJson(), "image"), QString());
}

QTEST_GUILESS_MAIN(TestDicomDataSet)
#include "testDicomDataSet.moc"
