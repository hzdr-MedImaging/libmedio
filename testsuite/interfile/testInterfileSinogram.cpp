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

// The compressed sinograms ("%compression := on", compressor version 1.1):
// - data/sinogram-ecat8.s holds planes copied unchanged from a compressed ECAT8
//   sinogram; the expected values (data/sinogram-ecat8.expected.json) are
//   the values of these planes (see data/make_sinogram_fixture.py),
// - planes coded by this test for the cases the fixture does not hold,
// - damaged data, which has to be rejected.

#include <QtTest/QtTest>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include <cstring>

#include "CInterfileFile.h"
#include "CInterfileFrameHeader.h"
#include "CInterfileSinogramCompression.h"
#include "CMedIODataFactory.h"
#include "CMedIOVolume.h"

namespace {

QByteArray readFile(const QString& name)
{
  QFile file(name);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool writeFile(const QString& name, const QByteArray& content)
{
  QFile file(name);
  return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
}

// a size as stored: one byte (1..255), or 0 and 2 bytes (big endian)
QByteArray number(int value)
{
  QByteArray bytes;
  if(value > 0 && value < 256)
    bytes.append(char(value));
  else
  {
    bytes.append('\0');
    bytes.append(char(value >> 8));
    bytes.append(char(value & 0xff));
  }
  return bytes;
}

// a plane coding the bytes with codes of the same length for all of its different bytes
// (the size of the plane, the code table, the coded data)
QByteArray codedPlane(const QByteArray& bytes)
{
  QByteArray symbols;
  foreach(char byte, bytes)
  {
    if(symbols.contains(byte) == false)
      symbols.append(byte);
  }
  int length = 1;
  while((1 << length) < symbols.size())
    length++;

  QByteArray plane;
  plane.append(char(length));
  for(int l = 1; l <= length; l++)
    plane.append(char(l == length ? symbols.size() : 0));
  plane.append(symbols);

  // 3 bits for the position of the last bit, then the codes from the most significant bit
  QVector<bool> bits(3, false);
  foreach(char byte, bytes)
  {
    const int code = symbols.indexOf(byte);
    for(int b = length - 1; b >= 0; b--)
      bits.append(((code >> b) & 1) != 0);
  }
  const int last = (bits.size() - 1) % 8;
  for(int b = 0; b < 3; b++)
    bits[b] = ((last >> (2 - b)) & 1) != 0;
  QByteArray coded((bits.size() + 7) / 8, '\0');
  for(int i = 0; i < bits.size(); i++)
  {
    if(bits[i])
      coded[i / 8] = char(uchar(coded[i / 8]) | (0x80 >> (i % 8)));
  }
  plane.append(coded);

  return number(plane.size() + 1) + plane;
}

QByteArray bytesOf(std::initializer_list<int> values)
{
  QByteArray bytes;
  for(int value : values)
    bytes.append(char(value));
  return bytes;
}

} // namespace

class TestInterfileSinogram : public QObject
{
  Q_OBJECT

  private:
    QTemporaryDir m_tmp;
    QString m_header;
    QString m_data;

  private slots:
    void initTestCase();
    void fixture();
    void codedPlanes();
    void rejected();
    void damagedData();
    void otherCompression();
};

void TestInterfileSinogram::initTestCase()
{
  QVERIFY(m_tmp.isValid());
  // a copy of the fixture: the tests change it
  const QDir source(INTERFILE_TEST_DATA_DIR);
  m_header = m_tmp.filePath("sinogram-ecat8.s.hdr");
  m_data = m_tmp.filePath("sinogram-ecat8.s");
  QVERIFY(QFile::copy(source.filePath("sinogram-ecat8.s.hdr"), m_header));
  QVERIFY(QFile::copy(source.filePath("sinogram-ecat8.s"), m_data));
}

// planes of a compressed sinogram of a scanner and their values
void TestInterfileSinogram::fixture()
{
  const QJsonObject expected =
      QJsonDocument::fromJson(readFile(QDir(INTERFILE_TEST_DATA_DIR).filePath("sinogram-ecat8.expected.json"))).object();
  const QJsonArray size = expected.value("matrix size").toArray();
  const QJsonArray sets = expected.value("data sets").toArray();
  QCOMPARE(size.size(), 3);
  QCOMPARE(sets.size(), 3);
  const int nx = size.at(0).toInt();
  const int ny = size.at(1).toInt();
  const int nz = size.at(2).toInt();
  QVERIFY(nx > 0 && ny > 0 && nz > 0);

  foreach(const QString& name, QStringList() << m_header << m_data)
  {
    QCOMPARE(CMedIODataFactory::identify(name), CMedIOData::Interfile);
    CInterfileFile file(name);
    QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.openError()));
    QCOMPARE(file.numFrames(), sets.size());

    int counts = 0;
    int emptyPlanes = 0;
    for(int f = 1; f <= sets.size(); f++)
    {
      const QJsonObject set = sets.at(f - 1).toObject();
      QByteArray* matrix = NULL;
      CInterfileFrameHeader* subHeader = NULL;
      QVERIFY(file.readMatrix(matrix, subHeader, short(f)));
      QScopedPointer<QByteArray> matrixGuard(matrix);
      QScopedPointer<CInterfileFrameHeader> headerGuard(subHeader);

      QCOMPARE(subHeader->dimension(0), nx);
      QCOMPARE(subHeader->dimension(1), ny);
      QCOMPARE(subHeader->dimension(2), nz);
      QCOMPARE(subHeader->dataType(), CMedIOVolume::Int16);
      QCOMPARE(matrix->size(), nx * ny * nz * 2);

      // the expected values: [index in the plane, value] of the values that are not 0
      QVector<qint16> values(nx * ny * nz, 0);
      const QJsonArray planes = set.value("planes").toArray();
      QCOMPARE(planes.size(), nz);
      for(int p = 0; p < nz; p++)
      {
        const QJsonArray plane = planes.at(p).toArray();
        if(plane.isEmpty())
          emptyPlanes++;
        foreach(const QJsonValue& entry, plane)
        {
          const int index = entry.toArray().at(0).toInt();
          QVERIFY(index >= 0 && index < nx * ny);
          values[p * nx * ny + index] = qint16(entry.toArray().at(1).toInt());
          counts++;
        }
      }
      QVERIFY(memcmp(matrix->constData(), values.constData(), size_t(matrix->size())) == 0);

      const QJsonObject section = subHeader->attributes().value("Interfile").toObject();
      QCOMPARE(section.value("scan data type").toString(), set.value("scan data type").toString());
      QCOMPARE(section.contains("TOF bin"), f <= 2);
      QCOMPARE(subHeader->frameDuration(), 60.0);
    }
    // the fixture holds counts, values above 1 and a plane without counts
    QVERIFY(counts > 1000);
    QCOMPARE(emptyPlanes, 1);
  }
}

// planes coded by this test
void TestInterfileSinogram::codedPlanes()
{
  QString error;
  QByteArray result;

  // distances of one byte and of 3 bytes (0, high, low), values of one byte
  const QByteArray first = codedPlane(bytesOf({ 1, 7, 255, 3, 0, 1, 0, 200, 0, 2, 88, 9 }));
  // a plane without counts, and one with a single count coded with a single code
  const QByteArray data = first + number(1) + codedPlane(bytesOf({ 5, 5 }));
  QVERIFY2(InterfileSinogramCompression::decode(data, 3, 1200, 2, true, result, &error), qPrintable(error));
  QCOMPARE(result.size(), 3 * 1200 * 2);
  const qint16* values = reinterpret_cast<const qint16*>(result.constData());
  for(int i = 0; i < 3600; i++)
  {
    int expected = 0;
    switch(i)
    {
      case 0: expected = 7; break;
      case 255: expected = 3; break;
      case 255 + 256: expected = 200; break;
      case 255 + 256 + 600: expected = 9; break;
      case 2404: expected = 5; break;
      default: break;
    }
    QCOMPARE(int(values[i]), expected);
  }

  // the number formats: the values in the byte order of this machine
  QVERIFY(InterfileSinogramCompression::decode(first, 1, 1200, 1, false, result, &error));
  QCOMPARE(result.size(), 1200);
  QCOMPARE(int(uchar(result.at(511))), 200);
  QVERIFY(InterfileSinogramCompression::decode(first, 1, 1200, 4, true, result, &error));
  QCOMPARE(result.size(), 4800);
  QCOMPARE(reinterpret_cast<const qint32*>(result.constData())[511], qint32(200));
  QCOMPARE(reinterpret_cast<const qint32*>(result.constData())[1111], qint32(9));

  // the last value of a plane
  QVERIFY(InterfileSinogramCompression::decode(codedPlane(bytesOf({ 0, 3, 232, 4 })), 1, 1000, 2, true, result, &error));
  QCOMPARE(int(reinterpret_cast<const qint16*>(result.constData())[999]), 4);
}

// data that is no compressed data set of the size, or cannot be read
void TestInterfileSinogram::rejected()
{
  struct Case { const char* name; QByteArray data; int planes; int planeSize; int bytes; bool isSigned; const char* reason; };
  const QByteArray plane = codedPlane(bytesOf({ 1, 7, 255, 3 }));
  const Case cases[] = {
    { "no data", QByteArray(), 1, 100, 2, true, "invalid size" },
    { "a plane is missing", plane, 2, 1000, 2, true, "plane 2: invalid size" },
    { "data after the last plane", plane + number(1), 1, 1000, 2, true, "after the last plane" },
    { "truncated", plane.left(plane.size() - 1), 1, 1000, 2, true, "plane 1: invalid size" },
    { "a size of 0", QByteArray(3, '\0'), 1, 1000, 2, true, "invalid size" },
    { "outside of the plane", plane, 1, 255, 2, true, "outside of the plane" },
    { "first distance outside of the plane", codedPlane(bytesOf({ 0, 3, 233, 4 })), 1, 1000, 2, true, "outside of the plane" },
    { "a distance of 0", codedPlane(bytesOf({ 0, 0, 0, 4 })), 1, 1000, 2, true, "outside of the plane" },
    { "a value of 3 bytes", codedPlane(bytesOf({ 1, 0, 1, 44 })), 1, 1000, 2, true, "more than one byte" },
    { "no value", codedPlane(bytesOf({ 1, 7, 2 })), 1, 1000, 2, true, "ends within a value" },
    { "a distance ends", codedPlane(bytesOf({ 1, 7, 0, 2 })), 1, 1000, 2, true, "ends within a value" },
    { "signed 8 bit", codedPlane(bytesOf({ 1, 200 })), 1, 1000, 1, true, "does not fit" },
    { "no code table", number(2) + QByteArray(1, '\0'), 1, 1000, 2, true, "code lengths" },
    { "too many code lengths", number(3) + bytesOf({ 40, 1 }), 1, 1000, 2, true, "code lengths" },
    { "incomplete table", number(4) + bytesOf({ 2, 0, 3 }), 1, 1000, 2, true, "incomplete" },
    { "no symbols", number(4) + bytesOf({ 2, 0, 0 }), 1, 1000, 2, true, "incomplete" },
    { "too many codes", number(8) + bytesOf({ 1, 3, 1, 2, 3, 0x20, 0 }), 1, 1000, 2, true, "too many codes" },
    { "no coded data", number(4) + bytesOf({ 1, 1, 7 }), 1, 1000, 2, true, "no coded data" },
    { "invalid size", plane, 0, 1000, 2, true, "invalid size of the data set" },
    { "8 bytes per value", plane, 1, 1000, 8, true, "invalid size of the data set" },
    { "too large", plane, 100000, 100000, 2, true, "too large" }
  };

  for(unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
  {
    QString error;
    QByteArray result(10, 'x');
    QVERIFY2(InterfileSinogramCompression::decode(cases[i].data, cases[i].planes, cases[i].planeSize, cases[i].bytes,
                                                  cases[i].isSigned, result, &error) == false, cases[i].name);
    QVERIFY2(result.isEmpty(), cases[i].name);
    QVERIFY2(error.contains(cases[i].reason), qPrintable(QString("%1: %2").arg(cases[i].name, error)));
  }

  // a code that is not in the table: 3 codes of 2 bits (0..2), the data holds the code 3
  QString error;
  QByteArray result;
  const QByteArray invalidCode = number(9) + bytesOf({ 2, 0, 3, 1, 7, 9, 0x9c, 0 });
  QVERIFY(InterfileSinogramCompression::decode(invalidCode, 1, 1000, 2, true, result, &error) == false);
  QVERIFY2(error.contains("invalid code"), qPrintable(error));

  QVERIFY(InterfileSinogramCompression::isSupportedVersion("1.1"));
  QVERIFY(InterfileSinogramCompression::isSupportedVersion("1.100000"));
  QVERIFY(InterfileSinogramCompression::isSupportedVersion("1.2") == false);
  QVERIFY(InterfileSinogramCompression::isSupportedVersion("") == false);
}

// a damaged data file: every byte of the data sets changed, and the file truncated. The
// frames are read or rejected; a frame that is read has the size of the frame
void TestInterfileSinogram::damagedData()
{
  const QByteArray original = readFile(m_data);
  QVERIFY(original.size() > 1000);

  int rejected = 0;
  for(int i = 0; i < original.size(); i += 3)
  {
    QByteArray damaged = original;
    damaged[i] = char(uchar(damaged[i]) ^ (1u << (i % 8)));
    QVERIFY(writeFile(m_data, damaged));

    CInterfileFile file(m_header);
    QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.openError()));
    for(short f = 1; f <= 3; f++)
    {
      QByteArray* matrix = NULL;
      CInterfileFrameHeader* subHeader = NULL;
      if(file.readMatrix(matrix, subHeader, f))
        QCOMPARE(matrix->size(), 520 * 50 * 4 * 2);
      else
      {
        QVERIFY(matrix == NULL && subHeader == NULL);
        rejected++;
      }
      delete matrix;
      delete subHeader;
    }
  }
  QVERIFY(rejected > 100);

  // the file ends within the last data set, or with the directory
  foreach(int size, QList<int>() << original.size() - 1 << original.size() - 700 << original.size() / 2)
  {
    QVERIFY(writeFile(m_data, original.left(size)));
    CInterfileFile file(m_header);
    if(file.open(QIODevice::ReadOnly) == false)
      continue;
    QByteArray* matrix = NULL;
    CInterfileFrameHeader* subHeader = NULL;
    QVERIFY2(file.readMatrix(matrix, subHeader, 3) == false, qPrintable(QString::number(size)));
    QVERIFY(matrix == NULL && subHeader == NULL);
  }

  QVERIFY(writeFile(m_data, original));
}

// compressed data that cannot be read are identified and rejected
void TestInterfileSinogram::otherCompression()
{
  const QByteArray original = readFile(m_header);
  QVERIFY(original.contains("%compressor version:=1.100000"));

  struct Case { const char* from; const char* to; const char* reason; bool identified; };
  const Case cases[] = {
    { "%compressor version:=1.100000", "%compressor version:=2.0", "compressor version 2.0", true },
    { "%compressor version:=1.100000\r\n", "", "are compressed", true },
    { "!number of bytes per pixel:=2", "!number of bytes per pixel:=8", "are compressed", true },
    { "data format:=sinogram", "data format:=image", "are compressed", true },
    { "data offset in bytes[2]:=", "data offset in bytes[9]:=", "no \"data offset in bytes[2]\"", false },
    { "data offset in bytes[1]:=24", "data offset in bytes[1]:=3000", "not after the previous data set", false }
  };
  for(unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
  {
    QByteArray header = original;
    QVERIFY2(header.contains(cases[i].from), cases[i].from);
    header.replace(cases[i].from, cases[i].to);
    QVERIFY(writeFile(m_header, header));

    foreach(const QString& name, QStringList() << m_header << m_data)
    {
      CInterfileFile file(name);
      QVERIFY2(file.open(QIODevice::ReadOnly) == false, cases[i].to);
      if(name == m_header)
        QVERIFY2(file.openError().contains(cases[i].reason), qPrintable(file.openError()));
      QCOMPARE(CInterfileFile::isOfType(name), cases[i].identified);
      QCOMPARE(CMedIODataFactory::identify(name), cases[i].identified ? CMedIOData::Interfile : CMedIOData::Unknown);
    }
  }

  QVERIFY(writeFile(m_header, original));
  QVERIFY(CInterfileFile::isOfType(m_header));
}

QTEST_GUILESS_MAIN(TestInterfileSinogram)
#include "testInterfileSinogram.moc"
