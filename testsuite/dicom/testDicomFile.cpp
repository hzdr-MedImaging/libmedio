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


// Tests of reading DICOM series (CDicomFile): the series of the test data
// (testsuite/data/dicom, compared with the values pydicom reads from them, see
// testsuite/data/tools/make_expected.py) and the synthetic series of data/series, which
// are made with pydicom (data/series.json, see data/generate_fixtures.py): the order of
// the slices and volumes, the positions of the voxels, the stored and the physical
// values, the frame times and the attributes; series that cannot be read.

#include <QtTest/QtTest>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopedPointer>
#include <QTemporaryDir>

#include <cmath>

#include "CDicomFile.h"
#include "CDicomFrameHeader.h"
#include "CDicomMainHeader.h"
#include "CECAT7MainHeader.h"
#include "CECAT7SubHeaderImage.h"
#include "CMedIOData.h"
#include "CMedIODataFactory.h"
#include "CMedIOHeader.h"
#include "CMedIOVolume.h"

#include "MedIOTestData.h"

Q_DECLARE_METATYPE(MedIOTestFile)

namespace {

QString fixture(const QString& name)
{
  return QString(MEDIO_DICOM_FIXTURE_DIR) + "/" + name;
}

// a value of the attributes compared with the expected one: numbers with a relative
// tolerance, everything else has to be equal
bool sameJson(const QJsonValue& actual, const QJsonValue& expected)
{
  if(expected.isDouble())
    return actual.isDouble() && std::fabs(actual.toDouble() - expected.toDouble()) <= 1e-9 * std::fabs(expected.toDouble());
  if(expected.isArray()) {
    const QJsonArray a = actual.toArray(), e = expected.toArray();
    bool same = actual.isArray() && a.size() == e.size();
    for(int i=0; same && i < e.size(); i++)
      same = sameJson(a.at(i), e.at(i));
    return same;
  }
  if(expected.isObject()) {
    const QJsonObject a = actual.toObject(), e = expected.toObject();
    bool same = actual.isObject() && a.size() == e.size();
    for(QJsonObject::const_iterator it = e.constBegin(); same && it != e.constEnd(); ++it)
      same = a.contains(it.key()) && sameJson(a.value(it.key()), it.value());
    return same;
  }
  return actual == expected;
}

QString jsonText(const QJsonValue& value)
{
  QJsonArray array;
  array.append(value);
  return QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact));
}

// the attributes expected are among the attributes; the first one that is not
QString differingAttribute(const QJsonObject& actual, const QJsonObject& expected)
{
  for(QJsonObject::const_iterator it = expected.constBegin(); it != expected.constEnd(); ++it) {
    if(sameJson(actual.value(it.key()), it.value()) == false)
      return QString("%1: %2 instead of %3").arg(it.key(), jsonText(actual.value(it.key())), jsonText(it.value()));
  }
  return QString();
}

// the section "DICOM" of attributes is the one expected (an empty one: there is none)
QString differingSection(const QJsonObject& attributes, const QJsonValue& expected)
{
  const QJsonValue section = attributes.value("DICOM");
  if(expected.toObject().isEmpty())
    return section.isUndefined() ? QString() : QString("DICOM: %1 instead of no section").arg(jsonText(section));
  if(sameJson(section, expected) == false || sameJson(expected, section) == false)
    return QString("DICOM: %1 instead of %2").arg(jsonText(section), jsonText(expected));
  return QString();
}

// The attribute "Slices" of the attributes of a volume is the one expected (null: there is
// none): an object per slice with the frame attributes and the elements (section "DICOM")
// the slices of the volume differ in, and the position of the slice (Image Position
// (Patient), within a micrometre).
QString differingSlices(const QJsonObject& attributes, const QJsonValue& expected)
{
  const QJsonValue slices = attributes.value("Slices");
  if(expected.isArray() == false)
    return slices.isUndefined() ? QString() : QString("Slices: %1 instead of none").arg(jsonText(slices));
  if(slices.isArray() == false || slices.toArray().size() != expected.toArray().size())
    return QString("Slices: %1 instead of %2").arg(jsonText(slices), jsonText(expected));

  for(int k=0; k < expected.toArray().size(); k++) {
    QJsonObject a = slices.toArray().at(k).toObject(), e = expected.toArray().at(k).toObject();
    const QJsonArray positionA = a.take("ImagePositionPatient").toArray(), positionE = e.take("ImagePositionPatient").toArray();
    bool same = positionA.size() == 3 && positionE.size() == 3 && sameJson(a, e) && sameJson(e, a);
    for(int i=0; same && i < 3; i++)
      same = positionA.at(i).isDouble() && std::fabs(positionA.at(i).toDouble() - positionE.at(i).toDouble()) < 1e-6;
    if(same == false)
      return QString("slice %1: %2 instead of %3").arg(k + 1).arg(jsonText(slices.toArray().at(k)), jsonText(expected.toArray().at(k)));
  }
  return QString();
}

CMedIOVolume::DataType dataTypeOfName(const QString& name)
{
  if(name == "uint8")   return CMedIOVolume::UInt8;
  if(name == "int8")    return CMedIOVolume::Int8;
  if(name == "int16")   return CMedIOVolume::Int16;
  if(name == "uint16")  return CMedIOVolume::UInt16;
  if(name == "int32")   return CMedIOVolume::Int32;
  if(name == "uint32")  return CMedIOVolume::UInt32;
  if(name == "float32") return CMedIOVolume::Float32;
  if(name == "float64") return CMedIOVolume::Float64;
  return CMedIOVolume::UnknownDataType;
}

// copy files of a directory into a new directory of the temporary directory
QString copyOf(const QTemporaryDir& tmp, const QString& name, const QString& source, const QStringList& except = QStringList())
{
  const QString target = tmp.filePath(name);
  if(QDir().mkpath(target) == false)
    return QString();
  foreach(const QString& file, QDir(source).entryList(QDir::Files)) {
    if(except.contains(file) == false && QFile::copy(QDir(source).filePath(file), QDir(target).filePath(file)) == false)
      return QString();
  }
  return target;
}

// copy a directory with its directories into a new directory of the temporary directory,
// the names in lower case letters if asked for
QString copyTree(const QTemporaryDir& tmp, const QString& name, const QString& source, bool lowerCase = false)
{
  const QString target = tmp.filePath(name);
  if(QDir().mkpath(target) == false)
    return QString();
  foreach(const QFileInfo& entry, QDir(source).entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot)) {
    const QString entryName = lowerCase ? entry.fileName().toLower() : entry.fileName();
    if(entry.isDir()) {
      if(copyTree(tmp, name + "/" + entryName, entry.filePath(), lowerCase).isEmpty())
        return QString();
    } else if(QFile::copy(entry.filePath(), QDir(target).filePath(entryName)) == false) {
      return QString();
    }
  }
  return target;
}

// replace all occurrences of some bytes of a file by as many other ones; false if it has none
bool patchAll(const QString& name, const QByteArray& before, const QByteArray& after)
{
  QFile file(name);
  if(before.size() != after.size() || file.open(QIODevice::ReadWrite) == false)
    return false;
  QByteArray bytes = file.readAll();
  if(bytes.contains(before) == false)
    return false;
  bytes.replace(before, after);
  return file.seek(0) && file.write(bytes) == bytes.size();
}

// the records of a DICOMDIR (explicit VR little endian) whose Referenced File ID holds a
// text are not in use any more: their Record In-use Flag (0004,1410), which is in front
// of the Referenced File ID of a record. The number of records changed
int disableRecords(const QString& name, const QByteArray& text)
{
  const QByteArray inUse = QByteArray::fromHex("0400101455530200ffff");
  QFile file(name);
  if(file.open(QIODevice::ReadWrite) == false)
    return 0;
  QByteArray bytes = file.readAll();
  int count = 0;
  for(int at = bytes.indexOf(text); at >= 0; at = bytes.indexOf(text, at + text.size())) {
    const int flag = bytes.lastIndexOf(inUse, at);
    if(flag < 0)
      return 0;
    bytes[flag + 8] = '\0';
    bytes[flag + 9] = '\0';
    count++;
  }
  return (file.seek(0) && file.write(bytes) == bytes.size()) ? count : 0;
}

// replace the first occurrence of some bytes of a file; false if it has none
bool patchFile(const QString& name, const QByteArray& before, const QByteArray& after)
{
  QFile file(name);
  if(file.open(QIODevice::ReadWrite) == false)
    return false;
  QByteArray bytes = file.readAll();
  const int at = bytes.indexOf(before);
  if(at < 0)
    return false;
  bytes.replace(at, before.size(), after);
  return file.seek(0) && file.write(bytes) == bytes.size() && file.resize(bytes.size());
}

} // namespace

class TestDicomFile : public QObject
{
  Q_OBJECT

  private slots:
    void initTestCase();
    void identify_data();
    void identify();
    void datasets_data();
    void datasets();
    void datasetAttributes_data();
    void datasetAttributes();
    void series_data();
    void series();
    void seriesOfFile_data();
    void seriesOfFile();
    void headers();
    void otherElements();
    void matrixRepresentations();
    void obliqueAxes();
    void twoSeries();
    void multiFrameImages();
    void compressedPixelData();
    void privateScaleFactors();
    void mediaDirectory();
    void fileNames();
    void notReadable_data();
    void notReadable();
    void notOpen();

  private:
    void compareSeries(CMedIOData& file, const QJsonObject& expected, const QString& directory);

    MedIOTestData m_data;
    QJsonObject m_series;     // data/series.json: "directories"
    QTemporaryDir m_tmp;
};

void TestDicomFile::initTestCase()
{
  m_data = medioTestData("dicom");
  QVERIFY(m_tmp.isValid());

  QString error;
  m_series = medioReadJson(fixture("series.json"), &error).value("directories").toObject();
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QVERIFY(m_series.size() >= 25);
}

// files and directories that are DICOM, and those that are not
void TestDicomFile::identify_data()
{
  QTest::addColumn<QString>("path");
  QTest::addColumn<bool>("dicom");
  QTest::addColumn<bool>("prefix");

  QTest::newRow("file") << fixture("explicit-le.dcm") << true << true;
  QTest::newRow("file without preamble") << fixture("no-preamble.dcm") << true << false;
  QTest::newRow("compressed file") << fixture("rle.dcm") << true << true;
  QTest::newRow("directory of a series") << fixture("series/pet-oblique") << true << true;
  QTest::newRow("directory with a slash") << fixture("series/pet-oblique/") << true << true;
  QTest::newRow("file of a series") << fixture("series/ct-tilted/slice3.dcm") << true << true;
  QTest::newRow("directory of two series") << fixture("series/two-series") << true << true;
  QTest::newRow("directory of files") << fixture("") << true << true;
  QTest::newRow("no DICOM file") << fixture("not-dicom.bin") << false << false;
  QTest::newRow("JSON file") << fixture("expected.json") << false << false;
  QTest::newRow("directory without DICOM files") << fixture("series") << false << false;
  QTest::newRow("no file") << fixture("missing.dcm") << false << false;
  QTest::newRow("empty name") << QString() << false << false;
}

void TestDicomFile::identify()
{
  QFETCH(QString, path);
  QFETCH(bool, dicom);
  QFETCH(bool, prefix);

  QCOMPARE(CDicomFile::isOfType(path), dicom);
  QCOMPARE(CDicomFile::hasDicomPrefix(path), prefix);
  if(path.isEmpty() == false)
    QCOMPARE(CMedIODataFactory::identify(path) == CMedIOData::DICOM, dicom);

  QScopedPointer<CMedIOData> file(CDicomFile::createFromFile(path));
  QCOMPARE(file.isNull(), dicom == false);
  QScopedPointer<CMedIOData> created(path.isEmpty() ? NULL : CMedIODataFactory::create(path));
  if(dicom) {
    QVERIFY(created.isNull() == false);
    QCOMPARE(created->dataFormat(), CMedIOData::DICOM);
    QVERIFY(dynamic_cast<CDicomFile*>(created.data()) != NULL);
    QVERIFY(created->isOpen() == false);
  } else {
    QVERIFY(created.isNull() || created->dataFormat() != CMedIOData::DICOM);
  }
}

// the series of the test data: dimensions, positions, stored and scaled values and the
// frame times as pydicom reads them
void TestDicomFile::datasets_data()
{
  QTest::addColumn<MedIOTestFile>("file");

  foreach(const MedIOTestFile& file, m_data.files)
    QTest::newRow(qPrintable(file.relativePath)) << file;
  if(m_data.files.isEmpty())
    QTest::newRow("no test data") << MedIOTestFile();
}

void TestDicomFile::datasets()
{
  QFETCH(MedIOTestFile, file);
  if(file.path.isEmpty())
    QSKIP("no DICOM test data");

  const QJsonObject header = file.expected.value("header").toObject();
  const QJsonArray frames = file.expected.value("frames").toArray();
  const int columns = header.value("columns").toInt();
  const int rows = header.value("rows").toInt();
  const int slices = header.value("slices").toInt();
  QVERIFY(columns > 0 && rows > 0 && slices > 1 && frames.size() > 0);
  QCOMPARE(frames.size(), header.value("frames").toInt());

  QCOMPARE(CMedIODataFactory::identify(file.path), CMedIOData::DICOM);
  QScopedPointer<CMedIOData> data(CMedIODataFactory::create(file.path));
  QVERIFY(data.isNull() == false);
  CDicomFile* dicom = dynamic_cast<CDicomFile*>(data.data());
  QVERIFY(dicom != NULL);
  QVERIFY2(dicom->open(QIODevice::ReadOnly), qPrintable(dicom->openError()));
  QVERIFY(dicom->isOpen());
  QCOMPARE(dicom->numFrames(), frames.size());
  QCOMPARE(dicom->seriesFileNames().size(), frames.size() * slices);

  QList<short> numbers;
  for(int f=0; f < frames.size(); f++)
    numbers << static_cast<short>(f + 1);
  QCOMPARE(dicom->frameNumbers(), numbers);

  CDicomMainHeader* mainHeader = NULL;
  QVERIFY(dicom->readMainHeader(mainHeader) && mainHeader != NULL);
  const QScopedPointer<CDicomMainHeader> mainHeaderGuard(mainHeader);
  QCOMPARE(mainHeader->numFrames(), frames.size());
  QCOMPARE(mainHeader->numSlices(), slices);
  QCOMPARE(mainHeader->modality(), header.value("modality").toString());

  // the directions of the columns, rows and slices (the slices are sorted along the normal)
  const QJsonArray orientation = header.value("image_orientation").toArray();
  const QJsonArray spacing = header.value("pixel_spacing_mm").toArray();
  const double sliceSpacing = header.value("slice_spacing_mm").toDouble();
  double normal[3];
  for(int i=0; i < 3; i++) {
    const int j = (i + 1) % 3, k = (i + 2) % 3;
    normal[i] = orientation.at(j).toDouble() * orientation.at(3 + k).toDouble() -
                orientation.at(k).toDouble() * orientation.at(3 + j).toDouble();
  }

  for(int f=0; f < frames.size(); f++) {
    const QJsonObject frame = frames.at(f).toObject();
    const QString where = QString("frame %1").arg(f + 1);

    CMedIOVolume volume;
    QVERIFY2(dicom->readVolume(volume, static_cast<short>(f + 1)), qPrintable(where));
    QCOMPARE(volume.dimension(0), columns);
    QCOMPARE(volume.dimension(1), rows);
    QCOMPARE(volume.dimension(2), slices);
    QCOMPARE(volume.dataType(), CMedIOVolume::Int16);

    // the positions of the first and the last slice, and the axes
    const QJsonArray first = frame.value("first_position_mm").toArray();
    const QJsonArray last = frame.value("last_position_mm").toArray();
    for(int i=0; i < 3; i++) {
      QVERIFY2(std::fabs(volume.affine(i, 3) - first.at(i).toDouble()) < 1e-6, qPrintable(where));
      double position[3];
      volume.position(0, 0, slices - 1, position);
      QVERIFY2(std::fabs(position[i] - last.at(i).toDouble()) < 1e-6, qPrintable(where));
      QVERIFY2(std::fabs(volume.affine(i, 0) - orientation.at(i).toDouble() * spacing.at(1).toDouble()) < 1e-9, qPrintable(where));
      QVERIFY2(std::fabs(volume.affine(i, 1) - orientation.at(3 + i).toDouble() * spacing.at(0).toDouble()) < 1e-9, qPrintable(where));
      QVERIFY2(std::fabs(volume.affine(i, 2) - normal[i] * sliceSpacing) < 1e-6, qPrintable(where));
    }

    // the stored and the scaled values
    double rawMin = 0.0, rawMax = 0.0, rawSum = 0.0, min = 0.0, max = 0.0, sum = 0.0;
    for(qint64 i=0; i < volume.voxelCount(); i++) {
      const double raw = volume.storedValue(i), value = volume.value(i);
      rawMin = (i == 0 || raw < rawMin) ? raw : rawMin;
      rawMax = (i == 0 || raw > rawMax) ? raw : rawMax;
      min = (i == 0 || value < min) ? value : min;
      max = (i == 0 || value > max) ? value : max;
      rawSum += raw;
      sum += value;
    }
    QCOMPARE(rawMin, frame.value("raw_min").toDouble());
    QCOMPARE(rawMax, frame.value("raw_max").toDouble());
    QCOMPARE(rawSum, frame.value("raw_sum").toDouble());
    QVERIFY2(std::fabs(min - frame.value("scaled_min").toDouble()) <= 1e-9 * std::fabs(min), qPrintable(where));
    QVERIFY2(std::fabs(max - frame.value("scaled_max").toDouble()) <= 1e-9 * std::fabs(max), qPrintable(where));
    QVERIFY2(std::fabs(sum - frame.value("scaled_sum").toDouble()) <= 1e-9 * std::fabs(sum), qPrintable(where));

    // the matrix of the frame: the stored values and their header
    QByteArray* matrix = NULL;
    CDicomFrameHeader* frameHeader = NULL;
    QVERIFY2(dicom->readMatrix(matrix, frameHeader, static_cast<short>(f + 1)) && matrix != NULL && frameHeader != NULL,
             qPrintable(where));
    const QScopedPointer<QByteArray> matrixGuard(matrix);
    const QScopedPointer<CDicomFrameHeader> frameHeaderGuard(frameHeader);
    QCOMPARE(*matrix, volume.data());
    QCOMPARE(frameHeader->frame(), f + 1);
    QCOMPARE(frameHeader->dataType(), CMedIOVolume::Int16);
    for(int i=0; i < 3; i++)
      QCOMPARE(frameHeader->dimension(i), volume.dimension(i));
    for(int k=0; k < slices; k++)
      QCOMPARE(frameHeader->scaleFactor(k), volume.scaleFactor(k));
    QCOMPARE(frameHeader->intercept(), volume.intercept());

    // the frame times: the frames of the test data follow each other from the start of
    // the series, their Frame Reference Time is in the middle of them
    const double duration = frame.value("frame_duration_ms").toDouble() / 1000.0;
    const double reference = frame.value("frame_reference_time_ms").toDouble() / 1000.0;
    QVERIFY2(std::fabs(volume.frameDuration() - duration) < 1e-6, qPrintable(where));
    QVERIFY2(std::fabs(volume.frameStart() - (reference - duration / 2.0)) < 1e-6, qPrintable(where));
    QCOMPARE(frameHeader->frameStart(), volume.frameStart());
    QCOMPARE(frameHeader->frameDuration(), volume.frameDuration());
  }
}

// the attributes of the series of the test data, as pydicom reads them
void TestDicomFile::datasetAttributes_data()
{
  datasets_data();
}

void TestDicomFile::datasetAttributes()
{
  QFETCH(MedIOTestFile, file);
  if(file.path.isEmpty())
    QSKIP("no DICOM test data");

  const QJsonObject expected = file.expected.value("attributes").toObject().value("main").toObject();
  const QJsonArray expectedFrames = file.expected.value("attributes").toObject().value("frames").toArray();
  QVERIFY(expected.isEmpty() == false && expectedFrames.isEmpty() == false);

  CDicomFile dicom(file.path);
  QVERIFY2(dicom.open(QIODevice::ReadOnly), qPrintable(dicom.openError()));

  QJsonObject attributes;
  QVERIFY(dicom.readAttributes(attributes));
  const QString differing = differingAttribute(attributes, expected);
  QVERIFY2(differing.isEmpty(), qPrintable(differing));

  // the other elements of the images, as pydicom reads them
  const QJsonObject sections = file.expected.value("dicom_section").toObject();
  QVERIFY(sections.value("main").toObject().isEmpty() == false);
  const QString sectionDiffering = differingSection(attributes, sections.value("main"));
  QVERIFY2(sectionDiffering.isEmpty(), qPrintable(sectionDiffering));

  const QJsonArray frames = attributes.value("Frames").toArray();
  QCOMPARE(frames.size(), expectedFrames.size());
  QCOMPARE(sections.value("frames").toArray().size(), frames.size());
  for(int f=0; f < frames.size(); f++) {
    const QString frameDiffering = differingAttribute(frames.at(f).toObject(), expectedFrames.at(f).toObject());
    QVERIFY2(frameDiffering.isEmpty(), qPrintable(QString("frame %1: %2").arg(f + 1).arg(frameDiffering)));
    const QString frameSectionDiffering = differingSection(frames.at(f).toObject(), sections.value("frames").toArray().at(f));
    QVERIFY2(frameSectionDiffering.isEmpty(), qPrintable(QString("frame %1: %2").arg(f + 1).arg(frameSectionDiffering)));

    // the volumes have the attributes of their frame
    CMedIOVolume volume;
    QVERIFY(dicom.readVolume(volume, static_cast<short>(f + 1)));
    const QString volumeDiffering = differingAttribute(volume.attributes(), expectedFrames.at(f).toObject());
    QVERIFY2(volumeDiffering.isEmpty(), qPrintable(QString("volume %1: %2").arg(f + 1).arg(volumeDiffering)));
  }

  // the main header has the attributes as well
  CDicomMainHeader* mainHeader = NULL;
  QVERIFY(dicom.readMainHeader(mainHeader) && mainHeader != NULL);
  const QScopedPointer<CDicomMainHeader> guard(mainHeader);
  const QString headerDiffering = differingAttribute(mainHeader->attributes(), expected);
  QVERIFY2(headerDiffering.isEmpty(), qPrintable(headerDiffering));
}

// the volumes of an open series are those of series.json
void TestDicomFile::compareSeries(CMedIOData& file, const QJsonObject& expected, const QString& directory)
{
  CDicomFile* dicom = dynamic_cast<CDicomFile*>(&file);
  QVERIFY(dicom != NULL);

  const QJsonArray volumes = expected.value("volumes").toArray();
  const int columns = expected.value("columns").toInt();
  const int rows = expected.value("rows").toInt();
  const int slices = expected.value("slices").toInt();
  const CMedIOVolume::DataType dataType = dataTypeOfName(expected.value("data_type").toString());
  QVERIFY(volumes.size() > 0 && columns > 0 && rows > 0 && slices > 0 && dataType != CMedIOVolume::UnknownDataType);

  QCOMPARE(dicom->seriesInstanceUID(), expected.value("series_instance_uid").toString());
  QCOMPARE(dicom->numFrames(), volumes.size());
  QCOMPARE(file.frameNumbers().size(), volumes.size());

  // the files in the order of the volumes and slices; a multi-frame image, which holds
  // several slices, where its first slice is
  QStringList names;
  foreach(const QJsonValue& volume, volumes) {
    foreach(const QJsonValue& name, volume.toObject().value("files").toArray()) {
      if(names.contains(QDir(directory).filePath(name.toString())) == false)
        names << QDir(directory).filePath(name.toString());
    }
  }
  // (the files of a medium are in directories of the one given)
  QStringList actualNames;
  foreach(const QString& name, dicom->seriesFileNames())
    actualNames << QDir(directory).filePath(QDir(directory).relativeFilePath(name));
  QCOMPARE(actualNames, names);

  CDicomMainHeader* mainHeader = NULL;
  QVERIFY(dicom->readMainHeader(mainHeader) && mainHeader != NULL);
  const QScopedPointer<CDicomMainHeader> mainHeaderGuard(mainHeader);
  QCOMPARE(mainHeader->numFrames(), volumes.size());
  QCOMPARE(mainHeader->numSlices(), slices);
  QCOMPARE(mainHeader->modality(), expected.value("modality").toString());
  QCOMPARE(mainHeader->sopClassUID(), expected.value("sop_class_uid").toString());

  for(int v=0; v < volumes.size(); v++) {
    const QJsonObject e = volumes.at(v).toObject();
    const QString where = QString("volume %1").arg(v + 1);

    CMedIOVolume volume;
    QVERIFY2(file.readVolume(volume, static_cast<short>(v + 1)), qPrintable(where));
    QCOMPARE(volume.dimension(0), columns);
    QCOMPARE(volume.dimension(1), rows);
    QCOMPARE(volume.dimension(2), slices);
    QCOMPARE(volume.dataType(), dataType);

    const QJsonArray affine = e.value("affine").toArray();
    for(int i=0; i < 3; i++) {
      for(int j=0; j < 4; j++)
        QVERIFY2(std::fabs(volume.affine(i, j) - affine.at(i).toArray().at(j).toDouble()) < 1e-9,
                 qPrintable(QString("%1: affine[%2][%3] is %4").arg(where).arg(i).arg(j).arg(volume.affine(i, j), 0, 'g', 12)));
    }

    const QJsonArray scaleFactors = e.value("scale_factors").toArray();
    QCOMPARE(scaleFactors.size(), slices);
    for(int k=0; k < slices; k++)
      QCOMPARE(volume.scaleFactor(k), scaleFactors.at(k).toDouble());
    QCOMPARE(volume.intercept(), e.value("intercept").toDouble());

    // integers are the stored values, floating point values have the precision of float32
    const QJsonArray stored = e.value("stored").toArray();
    const QJsonArray values = e.value("values").toArray();
    const bool isFloat = (dataType == CMedIOVolume::Float32 || dataType == CMedIOVolume::Float64);
    QCOMPARE(static_cast<qint64>(stored.size()), volume.voxelCount());
    QCOMPARE(static_cast<qint64>(values.size()), volume.voxelCount());
    for(int i=0; i < stored.size(); i++) {
      const double tolerance = isFloat ? 1e-6 * std::fabs(stored.at(i).toDouble()) : 0.0;
      QVERIFY2(std::fabs(volume.storedValue(i) - stored.at(i).toDouble()) <= tolerance,
               qPrintable(QString("%1: stored value %2 is %3 instead of %4").arg(where).arg(i).arg(volume.storedValue(i))
                          .arg(stored.at(i).toDouble())));
      QVERIFY2(std::fabs(volume.value(i) - values.at(i).toDouble()) <= 1e-6 * std::fabs(values.at(i).toDouble()),
               qPrintable(QString("%1: value %2 is %3 instead of %4").arg(where).arg(i).arg(volume.value(i))
                          .arg(values.at(i).toDouble())));
    }

    QCOMPARE(volume.frameStart(), expected.value("frame_start_s").toArray().at(v).toDouble());
    QCOMPARE(volume.frameDuration(), expected.value("frame_duration_s").toArray().at(v).toDouble());
    const QString differing = differingAttribute(volume.attributes(), expected.value("frame_attributes").toArray().at(v).toObject());
    QVERIFY2(differing.isEmpty(), qPrintable(where + ": " + differing));
    const QString sectionDiffering = differingSection(volume.attributes(),
                                                      expected.value("frame_dicom_sections").toArray().at(v));
    QVERIFY2(sectionDiffering.isEmpty(), qPrintable(QString("volume %1: %2").arg(v + 1).arg(sectionDiffering)));
    // the slices with elements of their own, which are no attributes of the volume
    QCOMPARE(expected.value("frame_slices").toArray().size(), expected.value("volumes").toArray().size());
    const QString slicesDiffering = differingSlices(volume.attributes(), expected.value("frame_slices").toArray().at(v));
    QVERIFY2(slicesDiffering.isEmpty(), qPrintable(QString("volume %1: %2").arg(v + 1).arg(slicesDiffering)));
    foreach(const QJsonValue& key, expected.value("no_frame_attributes").toArray().at(v).toArray())
      QVERIFY2(volume.attributes().contains(key.toString()) == false, qPrintable(where + ": " + key.toString()));

    // the matrix: the same values with their header
    QByteArray* matrix = NULL;
    CDicomFrameHeader* frameHeader = NULL;
    QVERIFY2(dicom->readMatrix(matrix, frameHeader, static_cast<short>(v + 1)) && matrix != NULL && frameHeader != NULL,
             qPrintable(where));
    const QScopedPointer<QByteArray> matrixGuard(matrix);
    const QScopedPointer<CDicomFrameHeader> frameHeaderGuard(frameHeader);
    QCOMPARE(*matrix, volume.data());
    QCOMPARE(frameHeader->dataType(), dataType);
    double m[3][4];
    frameHeader->affine(m);
    for(int i=0; i < 3; i++) {
      QCOMPARE(frameHeader->dimension(i), volume.dimension(i));
      for(int j=0; j < 4; j++)
        QCOMPARE(m[i][j], volume.affine(i, j));
    }
    for(int k=0; k < slices; k++)
      QCOMPARE(frameHeader->scaleFactor(k), volume.scaleFactor(k));
    QCOMPARE(frameHeader->intercept(), volume.intercept());
    QCOMPARE(frameHeader->frameStart(), volume.frameStart());
    QCOMPARE(frameHeader->frameDuration(), volume.frameDuration());
  }

  QJsonObject attributes;
  QVERIFY(file.readAttributes(attributes));
  const QString differing = differingAttribute(attributes, expected.value("attributes").toObject());
  QVERIFY2(differing.isEmpty(), qPrintable(differing));
  QVERIFY(expected.value("dicom_section").toObject().isEmpty() == false);
  const QString sectionDiffering = differingSection(attributes, expected.value("dicom_section"));
  QVERIFY2(sectionDiffering.isEmpty(), qPrintable(sectionDiffering));
}

// the synthetic series, opened with their directories
void TestDicomFile::series_data()
{
  QTest::addColumn<QString>("name");

  foreach(const QString& name, m_series.keys()) {
    if(m_series.value(name).toArray().size() == 1)
      QTest::newRow(qPrintable(name)) << name;
  }
}

void TestDicomFile::series()
{
  QFETCH(QString, name);

  const QString directory = fixture("series/" + name);
  const QJsonObject expected = m_series.value(name).toArray().first().toObject();

  QScopedPointer<CMedIOData> file(CMedIODataFactory::create(directory));
  QVERIFY(file.isNull() == false);
  QCOMPARE(file->dataFormat(), CMedIOData::DICOM);
  QVERIFY2(file->open(QIODevice::ReadOnly), qPrintable(static_cast<CDicomFile*>(file.data())->openError()));
  compareSeries(*file, expected, directory);
  if(QTest::currentTestFailed())
    return;

  // what the directory is listed with: the frames of a multi-frame image are images
  const QList<CDicomFile::Series> found = CDicomFile::seriesOf(directory);
  QCOMPARE(found.size(), 1);
  QCOMPARE(found.first().instanceUID, expected.value("series_instance_uid").toString());
  QCOMPARE(found.first().modality, expected.value("modality").toString());
  QCOMPARE(found.first().description, expected.value("description").toString());
  QCOMPARE(found.first().number, expected.value("number").toInt());
  QCOMPARE(found.first().images, expected.value("images").toInt());

  // closed and opened again
  file->close();
  QVERIFY(file->isOpen() == false);
  QVERIFY(file->frameNumbers().isEmpty());
  QVERIFY(file->open(QIODevice::ReadOnly));
  QCOMPARE(file->frameNumbers().size(), expected.value("volumes").toArray().size());
}

// a series is also opened with any of its files, also in a directory with another series
void TestDicomFile::seriesOfFile_data()
{
  QTest::addColumn<QString>("name");
  QTest::addColumn<int>("index");
  QTest::addColumn<QString>("fileName");

  foreach(const QString& name, m_series.keys()) {
    const QJsonArray all = m_series.value(name).toArray();
    for(int s=0; s < all.size(); s++) {
      QStringList files;   // (a multi-frame image is the file of several slices)
      foreach(const QJsonValue& volume, all.at(s).toObject().value("volumes").toArray()) {
        foreach(const QJsonValue& fileName, volume.toObject().value("files").toArray()) {
          if(files.contains(fileName.toString()) == false)
            files << fileName.toString();
        }
      }
      foreach(const QString& fileName, files)
        QTest::newRow(qPrintable(name + "/" + fileName)) << name << s << fileName;
    }
  }
}

void TestDicomFile::seriesOfFile()
{
  QFETCH(QString, name);
  QFETCH(int, index);
  QFETCH(QString, fileName);

  const QString directory = fixture("series/" + name);
  CDicomFile file(QDir(directory).filePath(fileName));
  QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.openError()));
  compareSeries(file, m_series.value(name).toArray().at(index).toObject(), directory);
}

// the headers: their formats, copies and the attributes they are made of
void TestDicomFile::headers()
{
  CDicomFile file(fixture("series/pet-oblique"));
  QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.openError()));

  CDicomMainHeader* mainHeader = NULL;
  QVERIFY(file.readMainHeader(mainHeader) && mainHeader != NULL);
  const QScopedPointer<CDicomMainHeader> mainHeaderGuard(mainHeader);
  QCOMPARE(mainHeader->headerFormat(), CMedIOHeader::DicomMainHeader);
  QCOMPARE(mainHeader->numFrames(), 2);
  QCOMPARE(mainHeader->numSlices(), 4);
  QCOMPARE(mainHeader->modality(), QString("PT"));
  QCOMPARE(mainHeader->attributes().value("Radiopharmaceutical").toString(), QString("FDG"));

  // the format independent methods give the same headers
  CMedIOHeader* header = NULL;
  QVERIFY(file.readMainHeader(header) && header != NULL);
  const QScopedPointer<CMedIOHeader> headerGuard(header);
  QCOMPARE(header->headerFormat(), CMedIOHeader::DicomMainHeader);
  QCOMPARE(header->attributes(), mainHeader->attributes());

  const CDicomMainHeader copy(*mainHeader);
  QCOMPARE(copy.numFrames(), 2);
  QCOMPARE(copy.numSlices(), 4);
  QCOMPARE(copy.sopClassUID(), mainHeader->sopClassUID());
  QCOMPARE(copy.attributes(), mainHeader->attributes());
  const QScopedPointer<CMedIOHeader> clone(mainHeader->clone());
  QVERIFY(clone.isNull() == false);
  QCOMPARE(clone->headerFormat(), CMedIOHeader::DicomMainHeader);
  QCOMPARE(clone->attributes(), mainHeader->attributes());

  // a header of its own reads the series as well
  CDicomMainHeader loaded(&file);
  QVERIFY(loaded.load());
  QCOMPARE(loaded.numFrames(), 2);
  QCOMPARE(loaded.attributes(), mainHeader->attributes());
  QVERIFY(loaded.save() == false);

  // the frames; -1 is the first one
  for(int f=-1; f <= 2; f++) {
    if(f == 0)
      continue;
    CDicomFrameHeader* frameHeader = NULL;
    QVERIFY(file.readSubHeader(frameHeader, static_cast<short>(f)) && frameHeader != NULL);
    const QScopedPointer<CDicomFrameHeader> guard(frameHeader);
    QCOMPARE(frameHeader->headerFormat(), CMedIOHeader::DicomFrameHeader);
    QCOMPARE(frameHeader->frame(), f < 0 ? 1 : f);
    QCOMPARE(frameHeader->dimension(0), 6);
    QCOMPARE(frameHeader->dimension(1), 5);
    QCOMPARE(frameHeader->dimension(2), 4);
    QCOMPARE(frameHeader->frameStart(), f == 2 ? 10.0 : 0.0);
    QCOMPARE(frameHeader->frameDuration(), f == 2 ? 30.0 : 10.0);
    QCOMPARE(frameHeader->attributes().value("FrameReferenceTime").toDouble(), f == 2 ? 25000.0 : 5000.0);

    const CDicomFrameHeader frameCopy(*frameHeader);
    QCOMPARE(frameCopy.frame(), frameHeader->frame());
    QCOMPARE(frameCopy.dimension(2), 4);
    QCOMPARE(frameCopy.scaleFactor(3), frameHeader->scaleFactor(3));
    QCOMPARE(frameCopy.frameDuration(), frameHeader->frameDuration());
    QCOMPARE(frameCopy.attributes(), frameHeader->attributes());
  }

  // frames the series does not have
  CDicomFrameHeader* none = NULL;
  QVERIFY(file.readSubHeader(none, 3) == false && none == NULL);
  QVERIFY(file.readSubHeader(none, 0) == false && none == NULL);
  QByteArray* matrix = NULL;
  QVERIFY(file.readMatrix(matrix, none, 3) == false && matrix == NULL && none == NULL);
  CMedIOVolume volume;
  QVERIFY(file.readVolume(volume, 3) == false);
}

// the frames of a series in the representation of ECAT7 files: the headers and matrices
// other formats are written from
// the other elements of the images are in the section "DICOM" of the attributes: of the
// headers, of their representations in other formats and of the NIfTI file made of a series
void TestDicomFile::otherElements()
{
  const QJsonObject expected = m_series.value("pet-oblique").toArray().first().toObject();
  const QJsonValue main = expected.value("dicom_section");
  const QJsonArray frames = expected.value("frame_dicom_sections").toArray();
  QCOMPARE(frames.size(), 2);

  // what the section is made of: elements of all images, private ones, elements of a
  // sequence whose other elements are attributes, values that are text, numbers and bytes
  const QJsonObject section = main.toObject();
  QCOMPARE(section.value("Modality").toString(), QString("PT"));
  QCOMPARE(section.value("PerformingPhysicianName").toArray().first().toString(), QString::fromUtf8("M\xC3\xBCller^J\xC3\xB6rg"));
  QVERIFY(section.value("AccessionNumber").isNull());
  QCOMPARE(section.value("(0009,1003)").toObject().value("InlineBinary").toString(), QString("AAECAwQF"));
  QCOMPARE(section.value("RadiopharmaceuticalInformationSequence").toArray().first().toObject().keys(),
           QStringList() << "RadiopharmaceuticalStartTime" << "RadiopharmaceuticalVolume");
  // not in it: attributes, what the volumes give, elements of single frames or images
  foreach(const QString& key, QStringList() << "PatientName" << "SeriesInstanceUID" << "Rows" << "RescaleSlope"
                                            << "ImagePositionPatient" << "SOPInstanceUID" << "SpecificCharacterSet"
                                            << "AcquisitionNumber" << "ContentTime" << "(0009,1020)" << "(0009,1021)")
    QVERIFY2(section.contains(key) == false, qPrintable(key));
  // the elements of a frame: those of all its images; values of more than 4096 bytes are left out
  QCOMPARE(frames.at(0).toObject().value("AcquisitionNumber").toDouble(), 1.0);
  QCOMPARE(frames.at(1).toObject().value("AcquisitionNumber").toDouble(), 2.0);
  QCOMPARE(frames.at(0).toObject().value("DoseCalibrationFactor").toDouble(), 31923500.0);
  QCOMPARE(frames.at(1).toObject().value("DoseCalibrationFactor").toDouble(), 31924500.5);
  QCOMPARE(QByteArray::fromBase64(frames.at(0).toObject().value("(0009,1011)").toObject().value("InlineBinary")
                                  .toString().toLatin1()).size(), 4096);
  QVERIFY(frames.at(0).toObject().contains("(0009,1012)") == false);
  foreach(const QString& key, QStringList() << "FrameReferenceTime" << "ActualFrameDuration" << "DecayFactor"
                                            << "ScatterFractionFactor" << "ImageIndex" << "ContentTime" << "(0009,1020)")
    QVERIFY2(frames.at(0).toObject().contains(key) == false, qPrintable(key));

  CDicomFile file(fixture("series/pet-oblique"));
  QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.openError()));

  // the headers of the series and their representations in another format
  CDicomMainHeader* mainHeader = NULL;
  QVERIFY(file.readMainHeader(mainHeader) && mainHeader != NULL);
  const QScopedPointer<CDicomMainHeader> mainHeaderGuard(mainHeader);
  QString differing = differingSection(mainHeader->attributes(), main);
  QVERIFY2(differing.isEmpty(), qPrintable(differing));

  CMedIOHeader* ecatHeader = NULL;
  QVERIFY(file.readMainHeader(ecatHeader, CMedIOData::ECAT) && ecatHeader != NULL);
  const QScopedPointer<CMedIOHeader> ecatHeaderGuard(ecatHeader);
  differing = differingSection(ecatHeader->attributes(), main);
  QVERIFY2(differing.isEmpty(), qPrintable(differing));

  for(int f=1; f <= 2; f++) {
    CDicomFrameHeader* frameHeader = NULL;
    QVERIFY(file.readSubHeader(frameHeader, static_cast<short>(f)) && frameHeader != NULL);
    const QScopedPointer<CDicomFrameHeader> guard(frameHeader);
    differing = differingSection(frameHeader->attributes(), frames.at(f - 1));
    QVERIFY2(differing.isEmpty(), qPrintable(QString("frame %1: %2").arg(f).arg(differing)));

    QByteArray* matrix = NULL;
    CMedIOHeader* subHeader = NULL;
    QVERIFY(file.readMatrix(matrix, subHeader, CMedIOData::ECAT, static_cast<short>(f)) && subHeader != NULL);
    const QScopedPointer<QByteArray> matrixGuard(matrix);
    const QScopedPointer<CMedIOHeader> subHeaderGuard(subHeader);
    differing = differingSection(subHeader->attributes(), frames.at(f - 1));
    QVERIFY2(differing.isEmpty(), qPrintable(QString("ECAT7 frame %1: %2").arg(f).arg(differing)));
  }

  // a NIfTI file made of the series stores them
  const QString name = m_tmp.filePath("other-elements.nii");
  {
    const QScopedPointer<CMedIOData> target(CMedIODataFactory::createForWriting(name, CMedIOData::NIFTI));
    QVERIFY(target.isNull() == false);
    CMedIOHeader* niftiHeader = NULL;
    QVERIFY(file.readMainHeader(niftiHeader, CMedIOData::NIFTI) && niftiHeader != NULL);
    const QScopedPointer<CMedIOHeader> niftiHeaderGuard(niftiHeader);
    QVERIFY(target->open(QIODevice::WriteOnly));
    QVERIFY(target->writeMainHeader(*niftiHeader));
    for(int f=1; f <= 2; f++) {
      CMedIOVolume volume;
      QVERIFY(file.readVolume(volume, static_cast<short>(f)));
      QVERIFY(target->writeVolume(volume, static_cast<short>(f)));
    }
    target->close();
  }
  const QScopedPointer<CMedIOData> written(CMedIODataFactory::create(name));
  QVERIFY(written.isNull() == false);
  QCOMPARE(written->dataFormat(), CMedIOData::NIFTI);
  QVERIFY(written->open(QIODevice::ReadOnly));
  QJsonObject attributes;
  QVERIFY(written->readAttributes(attributes));
  differing = differingSection(attributes, main);
  QVERIFY2(differing.isEmpty(), qPrintable(differing));
  QCOMPARE(attributes.value("Frames").toArray().size(), 2);
  for(int f=0; f < 2; f++) {
    differing = differingSection(attributes.value("Frames").toArray().at(f).toObject(), frames.at(f));
    QVERIFY2(differing.isEmpty(), qPrintable(QString("NIfTI frame %1: %2").arg(f + 1).arg(differing)));
  }
}

void TestDicomFile::matrixRepresentations()
{
  if(m_data.files.isEmpty())
    QSKIP("no DICOM test data");
  const MedIOTestFile* dataset = NULL;
  foreach(const MedIOTestFile& file, m_data.files) {
    if(file.dataset == "pet-dynamic")
      dataset = &file;
  }
  QVERIFY(dataset != NULL);
  const QJsonObject expected = dataset->expected.value("attributes").toObject().value("main").toObject();
  const QJsonArray frames = dataset->expected.value("frames").toArray();

  CDicomFile file(dataset->path);
  QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.openError()));

  CMedIOHeader* header = NULL;
  QVERIFY(file.readMainHeader(header, CMedIOData::ECAT) && header != NULL);
  const QScopedPointer<CMedIOHeader> headerGuard(header);
  QCOMPARE(header->headerFormat(), CMedIOHeader::ECATMainHeader);
  const CECAT7MainHeader* ecat = static_cast<const CECAT7MainHeader*>(header);
  QCOMPARE(static_cast<int>(ecat->num_Frames()), frames.size());
  QCOMPARE(static_cast<int>(ecat->num_Planes()), dataset->expected.value("header").toObject().value("slices").toInt());
  QCOMPARE(QString(ecat->patient_ID()), expected.value("PatientID").toString());
  QVERIFY(std::fabs(ecat->isotope_Halflife() - expected.value("RadionuclideHalfLife").toDouble()) < 1e-3);

  for(int f=0; f < frames.size(); f++) {
    const QJsonObject frame = frames.at(f).toObject();
    QByteArray* matrix = NULL;
    CMedIOHeader* subHeader = NULL;
    QVERIFY(file.readMatrix(matrix, subHeader, CMedIOData::ECAT, static_cast<short>(f + 1)) && matrix != NULL && subHeader != NULL);
    const QScopedPointer<QByteArray> matrixGuard(matrix);
    const QScopedPointer<CMedIOHeader> subHeaderGuard(subHeader);
    QCOMPARE(subHeader->headerFormat(), CMedIOHeader::ECATSubHeader);
    const CECAT7SubHeaderImage* image = static_cast<const CECAT7SubHeaderImage*>(subHeader);
    QCOMPARE(static_cast<int>(image->z_Dimension()), dataset->expected.value("header").toObject().value("slices").toInt());
    QCOMPARE(static_cast<double>(image->frame_Duration()), frame.value("frame_duration_ms").toDouble());
    QCOMPARE(static_cast<double>(image->frame_Start_Time()),
             frame.value("frame_reference_time_ms").toDouble() - frame.value("frame_duration_ms").toDouble() / 2.0);

    // one scale factor per frame: the stored values are those of the series
    const qint16* values = reinterpret_cast<const qint16*>(matrix->constData());
    const qint64 count = matrix->size() / 2;
    double sum = 0.0;
    for(qint64 i=0; i < count; i++)
      sum += values[i];
    QCOMPARE(sum, frame.value("raw_sum").toDouble());
    const double scaled = sum * image->scale_Factor() * ecat->calibration_Factor();
    QVERIFY(std::fabs(scaled - frame.value("scaled_sum").toDouble()) <= 1e-6 * std::fabs(scaled));
  }
}

// a series keeps its axes if it is read as volume; in the representation of formats
// without rotation it is brought onto the patient axes
void TestDicomFile::obliqueAxes()
{
  CDicomFile file(fixture("series/pet-oblique"));
  QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.openError()));

  CMedIOVolume volume;
  QVERIFY(file.readVolume(volume, 1));
  QVERIFY(volume.hasObliqueAxes());
  QVERIFY(file.wasResampled() == false);
  QVERIFY(std::fabs(volume.voxelSize(0) - 1.25) < 1e-6);
  QVERIFY(std::fabs(volume.voxelSize(1) - 2.5) < 1e-6);
  QVERIFY(std::fabs(volume.voxelSize(2) - 3.0) < 1e-6);

  QByteArray* matrix = NULL;
  CMedIOHeader* subHeader = NULL;
  QVERIFY(file.readMatrix(matrix, subHeader, CMedIOData::ECAT, 1) && matrix != NULL && subHeader != NULL);
  const QScopedPointer<QByteArray> matrixGuard(matrix);
  const QScopedPointer<CMedIOHeader> subHeaderGuard(subHeader);
  QVERIFY(file.wasResampled());

  // a tilted gantry shears the volume: the slices are not stacked along their normal
  CDicomFile tilted(fixture("series/ct-tilted"));
  QVERIFY2(tilted.open(QIODevice::ReadOnly), qPrintable(tilted.openError()));
  QVERIFY(tilted.readVolume(volume, 1));
  QVERIFY(volume.hasObliqueAxes());
  QCOMPARE(volume.affine(0, 2), 0.0);
  QCOMPARE(volume.affine(1, 2), 0.0);
  QCOMPARE(volume.affine(2, 2), 2.0);
  QVERIFY(std::fabs(volume.affine(2, 1) + 0.75 * std::sin(15.0 * M_PI / 180.0)) < 1e-6);
}

// a directory with two series: one of them has to be chosen
void TestDicomFile::twoSeries()
{
  const QString directory = fixture("series/two-series");
  const QJsonArray expected = m_series.value("two-series").toArray();
  QCOMPARE(expected.size(), 2);

  const QList<CDicomFile::Series> found = CDicomFile::seriesOf(directory);
  QCOMPARE(found.size(), 2);
  for(int s=0; s < 2; s++) {
    const QJsonObject e = expected.at(s).toObject();
    QCOMPARE(found[s].instanceUID, e.value("series_instance_uid").toString());
    QCOMPARE(found[s].modality, e.value("modality").toString());
    QCOMPARE(found[s].description, e.value("description").toString());
    QCOMPARE(found[s].number, e.value("number").toInt());
    QCOMPARE(found[s].images, e.value("images").toInt());
  }

  // the series of a file, of a directory with one series, of something else
  const QList<CDicomFile::Series> one = CDicomFile::seriesOf(QDir(directory).filePath("mr2.dcm"));
  QCOMPARE(one.size(), 1);
  QCOMPARE(one.first().instanceUID, expected.at(1).toObject().value("series_instance_uid").toString());
  QCOMPARE(one.first().images, 2);
  QCOMPARE(CDicomFile::seriesOf(fixture("series/pet-oblique")).size(), 1);
  QCOMPARE(CDicomFile::seriesOf(fixture("series/pet-oblique")).first().images, 8);
  QVERIFY(CDicomFile::seriesOf(fixture("series")).isEmpty());
  QVERIFY(CDicomFile::seriesOf(fixture("not-dicom.bin")).isEmpty());
  QVERIFY(CDicomFile::seriesOf(fixture("missing")).isEmpty());

  CDicomFile file(directory);
  QVERIFY(file.open(QIODevice::ReadOnly) == false);
  QVERIFY(file.isOpen() == false);
  QVERIFY2(file.openError().contains("2 series") && file.openError().contains(found[0].instanceUID) &&
           file.openError().contains(found[1].instanceUID), qPrintable(file.openError()));
  QVERIFY(file.frameNumbers().isEmpty());

  for(int s=0; s < 2; s++) {
    file.setSeriesInstanceUID(found[s].instanceUID);
    QCOMPARE(file.seriesInstanceUID(), found[s].instanceUID);
    QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.openError()));
    QVERIFY(file.openError().isEmpty());
    compareSeries(file, expected.at(s).toObject(), directory);
    if(QTest::currentTestFailed())
      return;
    file.close();
  }

  // a series the directory does not have, and a file of another series
  file.setSeriesInstanceUID("1.2.3");
  QVERIFY(file.open(QIODevice::ReadOnly) == false);
  QVERIFY2(file.openError().contains("1.2.3"), qPrintable(file.openError()));
  CDicomFile other(QDir(directory).filePath("ct1.dcm"));
  other.setSeriesInstanceUID(found[1].instanceUID);
  QVERIFY(other.open(QIODevice::ReadOnly) == false);
  QVERIFY2(other.openError().contains("does not belong to the series"), qPrintable(other.openError()));

  // the series chosen is forgotten with an empty one
  file.setSeriesInstanceUID(QString());
  QVERIFY(file.open(QIODevice::ReadOnly) == false);
  QVERIFY(file.openError().contains("2 series"));
}

// PET images of Philips with their values in counts: given in the unit of the private
// factor (the values and the unit are compared with pydicom for the series pet-philips
// and pet-philips-suv, see series())
void TestDicomFile::privateScaleFactors()
{
  const QString source = fixture("series/pet-philips");
  const QByteArray creator("Philips PET Private Group");

  // the factors are those of the private creator: without it the values are counts,
  // scaled with the Rescale Slope the images were made with (see generate_fixtures.py)
  QString copy = copyOf(m_tmp, "philips-other-creator", source);
  foreach(const QString& name, QDir(copy).entryList(QDir::Files))
    QVERIFY(patchFile(QDir(copy).filePath(name), creator, QByteArray("Philips XYZ Private Group")));
  CDicomFile counts(copy);
  QVERIFY2(counts.open(QIODevice::ReadOnly), qPrintable(counts.openError()));
  QJsonObject attributes;
  QVERIFY(counts.readAttributes(attributes));
  QCOMPARE(attributes.value("Units").toString(), QString("CNTS"));
  CMedIOVolume volume;
  QVERIFY(counts.readVolume(volume, 1));
  for(int k=0; k < 3; k++)
    QCOMPARE(volume.scaleFactor(k), 0.75 + 0.5 * k);

  // images in another unit are not scaled
  copy = copyOf(m_tmp, "philips-bqml", source);
  foreach(const QString& name, QDir(copy).entryList(QDir::Files))
    QVERIFY(patchFile(QDir(copy).filePath(name), QByteArray("CNTS"), QByteArray("BQML")));
  CDicomFile activity(copy);
  QVERIFY2(activity.open(QIODevice::ReadOnly), qPrintable(activity.openError()));
  QVERIFY(activity.readAttributes(attributes));
  QCOMPARE(attributes.value("Units").toString(), QString("BQML"));
  QVERIFY(activity.readVolume(volume, 1));
  for(int k=0; k < 3; k++)
    QCOMPARE(volume.scaleFactor(k), 0.75 + 0.5 * k);

  // a series with the factor in some of its images only has values in two units
  copy = copyOf(m_tmp, "philips-mixed", source);
  QVERIFY(patchFile(QDir(copy).filePath("pet2.dcm"), creator, QByteArray("Philips XYZ Private Group")));
  CDicomFile mixed(copy);
  QVERIFY(mixed.open(QIODevice::ReadOnly) == false);
  QVERIFY2(mixed.openError().contains("differ in the private scale factors of their values (pet1.dcm and pet2.dcm)"),
           qPrintable(mixed.openError()));
}

// A medium: the series of the files its DICOMDIR refers to, opened with the DICOMDIR or
// with the directory that holds it (the volumes of the series are compared with pydicom,
// which also wrote the DICOMDIR)
void TestDicomFile::mediaDirectory()
{
  const QString directory = fixture("series/media");
  const QString dicomdir = QDir(directory).filePath("DICOMDIR");
  const QJsonArray expected = m_series.value("media").toArray();
  QCOMPARE(expected.size(), 2);

  foreach(const QString& path, QStringList() << dicomdir << directory) {
    QCOMPARE(CMedIODataFactory::identify(path), CMedIOData::DICOM);
    QVERIFY(CDicomFile::isOfType(path) && CDicomFile::hasDicomPrefix(path));

    const QList<CDicomFile::Series> found = CDicomFile::seriesOf(path);
    QCOMPARE(found.size(), 2);
    for(int s=0; s < 2; s++) {
      const QJsonObject e = expected.at(s).toObject();
      QCOMPARE(found[s].instanceUID, e.value("series_instance_uid").toString());
      QCOMPARE(found[s].modality, e.value("modality").toString());
      QCOMPARE(found[s].description, e.value("description").toString());
      QCOMPARE(found[s].images, e.value("images").toInt());
    }

    CDicomFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly) == false);
    QVERIFY2(file.openError().contains("2 series") && file.openError().contains(found[0].instanceUID) &&
             file.openError().contains(found[1].instanceUID), qPrintable(file.openError()));
    for(int s=0; s < 2; s++) {
      file.setSeriesInstanceUID(found[s].instanceUID);
      QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.openError()));
      compareSeries(file, expected.at(s).toObject(), directory);
      if(QTest::currentTestFailed())
        return;
      file.close();
    }
    file.setSeriesInstanceUID("1.2.3");
    QVERIFY(file.open(QIODevice::ReadOnly) == false);
    QVERIFY2(file.openError().contains("holds no images of the series 1.2.3"), qPrintable(file.openError()));
  }

  // records that are not in use any more are left out: the only series that is left is
  // opened without choosing it, whatever files the directories still hold
  QString copy = copyTree(m_tmp, "media-one-series", directory);
  QCOMPARE(disableRecords(QDir(copy).filePath("DICOMDIR"), QByteArray("SE000001")), 4);
  foreach(const QString& path, QStringList() << QDir(copy).filePath("DICOMDIR") << copy) {
    QCOMPARE(CDicomFile::seriesOf(path).size(), 1);
    CDicomFile file(path);
    QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.openError()));
    compareSeries(file, expected.at(0).toObject(), copy);
    if(QTest::currentTestFailed())
      return;
  }

  // a copy of the medium whose names are not in upper case letters any more
  copy = copyTree(m_tmp, "media-lower-case", directory, true);
  QVERIFY(QFileInfo(QDir(copy).filePath("pt000000/st000000/se000001/im000003")).isFile());
  {
    CDicomFile file(copy);
    file.setSeriesInstanceUID(expected.at(1).toObject().value("series_instance_uid").toString());
    QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.openError()));
    QCOMPARE(file.numFrames(), 2);
    QCOMPARE(file.seriesFileNames().size(), 4);
    foreach(const QString& name, file.seriesFileNames())
      QVERIFY2(QFileInfo(name).isFile(), qPrintable(name));
    CMedIOVolume volume;
    QVERIFY(file.readVolume(volume, 2));
    const QJsonArray values = expected.at(1).toObject().value("volumes").toArray().at(1).toObject().value("values").toArray();
    QCOMPARE(static_cast<qint64>(values.size()), volume.voxelCount());
    for(int i=0; i < values.size(); i++)
      QCOMPARE(volume.value(i), values.at(i).toDouble());
  }

  // a file of the medium is missing: none of its series is read, as it can be an image
  // of it; the series are still listed
  copy = copyTree(m_tmp, "media-file-missing", directory);
  QVERIFY(QFile::remove(QDir(copy).filePath("PT000000/ST000000/SE000001/IM000002")));
  foreach(const QString& path, QStringList() << QDir(copy).filePath("DICOMDIR") << copy) {
    CDicomFile file(path);
    file.setSeriesInstanceUID(expected.at(0).toObject().value("series_instance_uid").toString());
    QVERIFY(file.open(QIODevice::ReadOnly) == false);
    QVERIFY2(file.openError().contains("DICOMDIR refers to 1 files that do not exist (PT000000/ST000000/SE000001/IM000002)"),
             qPrintable(file.openError()));
    const QList<CDicomFile::Series> found = CDicomFile::seriesOf(path);
    QCOMPARE(found.size(), 2);
    QCOMPARE(found[0].images, 4);
    QCOMPARE(found[1].images, 3);
  }
  // (the directory of the other series is still read as such)
  {
    CDicomFile file(QDir(copy).filePath("PT000000/ST000000/SE000000"));
    QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.openError()));
    QCOMPARE(file.numFrames(), 2);
  }

  // the name of a file must not lead out of the directory of the medium
  copy = copyTree(m_tmp, "media-outside/medium", directory);
  QVERIFY(copyTree(m_tmp, "media-outside/ST000000", QDir(directory).filePath("PT000000/ST000000")).isEmpty() == false);
  QVERIFY(patchAll(QDir(copy).filePath("DICOMDIR"), QByteArray("PT000000\\ST000000\\SE000000"),
                   QByteArray("..      \\ST000000\\SE000000")));
  {
    CDicomFile file(QDir(copy).filePath("DICOMDIR"));
    QVERIFY(file.open(QIODevice::ReadOnly) == false);
    QVERIFY2(file.openError().contains("refers to 4 files that do not exist (../ST000000/SE000000/IM000000, ...)"),
             qPrintable(file.openError()));
  }

  // a directory with images is the one of their series, also if it holds a DICOMDIR
  copy = copyOf(m_tmp, "media-with-images", fixture("series/single-slice"));
  QVERIFY(QFile::copy(dicomdir, QDir(copy).filePath("DICOMDIR")));
  {
    CDicomFile file(copy);
    QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.openError()));
    QCOMPARE(file.seriesInstanceUID(), m_series.value("single-slice").toArray().first().toObject()
                                       .value("series_instance_uid").toString());
    // (the DICOMDIR alone refers to files that are not there)
    CDicomFile media(QDir(copy).filePath("DICOMDIR"));
    QVERIFY(media.open(QIODevice::ReadOnly) == false);
    QVERIFY2(media.openError().contains("refers to 8 files that do not exist"), qPrintable(media.openError()));
  }

  // a DICOMDIR without records of files holds no images (the records of the files of
  // the two series and the one that is not in use already)
  copy = copyTree(m_tmp, "media-empty", directory);
  QCOMPARE(disableRecords(QDir(copy).filePath("DICOMDIR"), QByteArray("\\IM00000")), 9);
  {
    CDicomFile file(QDir(copy).filePath("DICOMDIR"));
    QVERIFY(file.open(QIODevice::ReadOnly) == false);
    QVERIFY2(file.openError().contains("holds no DICOM images"), qPrintable(file.openError()));
    QVERIFY(CDicomFile::seriesOf(copy).isEmpty());
  }
}

// the files of a series: those of the open series, the name given otherwise
// Multi-frame images: the frames are the slices of the volumes, whichever file holds
// them. (The volumes, their values, positions, times and attributes are compared with
// pydicom for every series of series.json, see series().)
void TestDicomFile::multiFrameImages()
{
  // one file with all slices of two volumes; its frames are not stored in their order
  const QString pet = fixture("series/enhanced-pet");
  CDicomFile file(pet);
  QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.openError()));
  QCOMPARE(file.numFrames(), 2);
  QCOMPARE(file.seriesFileNames(), QStringList() << QDir(pet).filePath("enhanced-pet.dcm"));
  QCOMPARE(file.fileNames(), file.seriesFileNames());
  QCOMPARE(m_series.value("enhanced-pet").toArray().first().toObject().value("volumes").toArray().first().toObject()
           .value("frames").toArray(), QJsonArray() << 4 << 6 << 2);

  // the functional groups are no elements of the section "DICOM", and neither is what
  // they tell of a frame that the volumes give; the other functional groups are
  QJsonObject attributes;
  QVERIFY(file.readAttributes(attributes));
  QCOMPARE(attributes.value("Units").toString(), QString("BQML"));
  const QJsonObject section = attributes.value("DICOM").toObject();
  const QStringList layout = QStringList() << "SharedFunctionalGroupsSequence" << "PerFrameFunctionalGroupsSequence"
                                            << "PlanePositionSequence" << "PixelMeasuresSequence" << "FrameContentSequence"
                                            << "DimensionIndexSequence" << "DimensionIndexValues" << "InStackPositionNumber"
                                            << "StackID" << "NumberOfFrames" << "RescaleSlope" << "ImagePositionPatient"
                                            << "RealWorldValueMappingSequence";
  foreach(const QString& key, layout)
    QVERIFY2(section.contains(key) == false, qPrintable(key));
  QVERIFY(section.contains("PETFrameTypeSequence"));
  QCOMPARE(section.value("RescaleType").toString(), QString("US"));
  const QJsonArray frames = attributes.value("Frames").toArray();
  QCOMPARE(frames.size(), 2);
  QCOMPARE(frames.at(1).toObject().value("DICOM").toObject().value("TemporalPositionIndex").toInt(), 2);

  // a volume in two files, each with two of its slices; any of them opens the series
  const QString mr = fixture("series/enhanced-mr");
  CDicomFile second(QDir(mr).filePath("mr2.dcm"));
  QVERIFY2(second.open(QIODevice::ReadOnly), qPrintable(second.openError()));
  QCOMPARE(second.numFrames(), 1);
  QCOMPARE(second.seriesFileNames(), QStringList() << QDir(mr).filePath("mr1.dcm") << QDir(mr).filePath("mr2.dcm"));
  CMedIOVolume volume;
  QVERIFY(second.readVolume(volume, 1));
  QCOMPARE(volume.dimension(2), 4);

  // a file that is gone when its frames are read
  const QString copy = copyOf(m_tmp, "enhanced-mr-copy", mr);
  CDicomFile third(copy);
  QVERIFY2(third.open(QIODevice::ReadOnly), qPrintable(third.openError()));
  QVERIFY(QFile::remove(QDir(copy).filePath("mr2.dcm")));
  QVERIFY(third.readVolume(volume, 1) == false);
  QByteArray* matrix = NULL;
  CDicomFrameHeader* frameHeader = NULL;
  QVERIFY(third.readMatrix(matrix, frameHeader, 1) == false && matrix == NULL && frameHeader == NULL);

  // the multi-frame images that are no volumes are listed with their frames, but not read
  const QString other = fixture("series/no-volumes");
  const QList<CDicomFile::Series> found = CDicomFile::seriesOf(other);
  QCOMPARE(found.size(), 4);
  foreach(const CDicomFile::Series& series, found)
    QCOMPARE(series.images, 2);
  CDicomFile directory(other);
  QVERIFY(directory.open(QIODevice::ReadOnly) == false);
  QVERIFY2(directory.openError().contains("holds 4 series"), qPrintable(directory.openError()));
}

// Compressed pixel data (RLE Lossless, JPEG Lossless): the volumes of these series are
// those of series.json (series()). A frame that cannot be decoded is found when it is read.
void TestDicomFile::compressedPixelData()
{
  const QString rle = fixture("series/rle");
  CDicomFile file(QDir(rle).filePath("pet2.dcm"));
  QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.openError()));
  QCOMPARE(file.seriesFileNames().size(), 3);
  CMedIOVolume volume;
  QVERIFY(file.readVolume(volume, 1));
  QCOMPARE(volume.dimension(0), 10);
  QCOMPARE(volume.dimension(1), 6);
  QCOMPARE(volume.dimension(2), 3);

  // a multi-frame image, the slices in one compressed frame each
  CDicomFile dose(fixture("series/rle-frames"));
  QVERIFY2(dose.open(QIODevice::ReadOnly), qPrintable(dose.openError()));
  QCOMPARE(dose.seriesFileNames().size(), 1);
  QVERIFY(dose.readVolume(volume, 1));
  QCOMPARE(volume.dimension(2), 3);

  // an RLE frame with three segments instead of the two bytes of its values
  QString copy = copyOf(m_tmp, "rle-damaged", rle);
  QVERIFY(patchFile(QDir(copy).filePath("pet2.dcm"), QByteArray::fromHex("0200000040000000"), QByteArray::fromHex("0300000040000000")));
  CDicomFile damaged(copy);
  QVERIFY2(damaged.open(QIODevice::ReadOnly), qPrintable(damaged.openError()));
  QVERIFY(damaged.readVolume(volume, 1) == false);
  QByteArray* matrix = NULL;
  CDicomFrameHeader* frameHeader = NULL;
  QVERIFY(damaged.readMatrix(matrix, frameHeader, 1) == false && matrix == NULL && frameHeader == NULL);

  // a JPEG image whose scan ends after a few bytes
  const QString jpeg = fixture("series/jpeg-lossless");
  CDicomFile images(jpeg);
  QVERIFY2(images.open(QIODevice::ReadOnly), qPrintable(images.openError()));
  QVERIFY(images.readVolume(volume, 1));
  copy = copyOf(m_tmp, "jpeg-damaged", jpeg);
  QFile image(QDir(copy).filePath("mr3.dcm"));
  QVERIFY(image.open(QIODevice::ReadWrite));
  QByteArray bytes = image.readAll();
  const int scan = bytes.indexOf(QByteArray::fromHex("ffda0008"));
  QVERIFY(scan > 0 && scan + 20 < bytes.size());
  bytes.replace(scan + 14, 2, QByteArray::fromHex("ffd9"));
  QVERIFY(image.seek(0) && image.write(bytes) == bytes.size());
  image.close();
  CDicomFile second(copy);
  QVERIFY2(second.open(QIODevice::ReadOnly), qPrintable(second.openError()));
  QVERIFY(second.readVolume(volume, 1) == false);
  QVERIFY(second.readMatrix(matrix, frameHeader, 1) == false && matrix == NULL && frameHeader == NULL);
}

void TestDicomFile::fileNames()
{
  const QString directory = fixture("series/two-series");
  CDicomFile file(QDir(directory).filePath("ct2.dcm"));
  QCOMPARE(file.fileNames(), QStringList() << QDir(directory).filePath("ct2.dcm"));

  QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.openError()));
  QStringList names = file.fileNames();
  QCOMPARE(names, file.seriesFileNames());
  QCOMPARE(names.size(), 2);
  QCOMPARE(QFileInfo(names[0]).fileName(), QString("ct1.dcm"));
  QCOMPARE(QFileInfo(names[1]).fileName(), QString("ct2.dcm"));
  foreach(const QString& name, names)
    QVERIFY2(QFileInfo(name).isFile(), qPrintable(name));

  // the files of a series that was read are not removed
  file.close();
  QCOMPARE(file.fileNames(), QStringList() << QDir(directory).filePath("ct2.dcm"));
}

// series that cannot be read as volumes, with the reason
void TestDicomFile::notReadable_data()
{
  QTest::addColumn<QString>("path");
  QTest::addColumn<QString>("reason");

  const QString oblique = fixture("series/pet-oblique");
  const QString tilted = fixture("series/ct-tilted");

  // a slice of one frame is missing, a slice of all frames is missing
  QTest::newRow("image missing") << copyOf(m_tmp, "image-missing", oblique, QStringList() << "IM0003.dcm")
                                 << "images are missing";
  QTest::newRow("slice missing") << copyOf(m_tmp, "slice-missing", tilted, QStringList() << "slice3.dcm")
                                 << "not equidistant";

  // the same image twice
  QString twice = copyOf(m_tmp, "twice", tilted);
  QFile::copy(QDir(tilted).filePath("slice2.dcm"), QDir(twice).filePath("copy.dcm"));
  QTest::newRow("image twice") << twice << "images are missing";
  twice = copyOf(m_tmp, "all-twice", fixture("series/single-slice"));
  QFile::copy(fixture("series/single-slice/image.dcm"), QDir(twice).filePath("copy.dcm"));
  QTest::newRow("volume twice") << twice << "cannot be put in order";

  // compressed pixel data of a transfer syntax that is not decoded
  QString compressed = copyOf(m_tmp, "compressed", fixture("series/single-slice"), QStringList() << "image.dcm");
  QFile::copy(fixture("jpeg2000.dcm"), QDir(compressed).filePath("jpeg2000.dcm"));
  QTest::newRow("compressed") << compressed
                              << "the pixel data of jpeg2000.dcm is compressed (JPEG 2000 Image Compression (Lossless Only)), "
                                 "which is not supported";

  // compressed pixel data that ends within a fragment
  compressed = copyOf(m_tmp, "fragment-truncated", fixture("series/rle"));
  QFile fragment(QDir(compressed).filePath("pet2.dcm"));
  if(fragment.open(QIODevice::ReadWrite))
    fragment.resize(fragment.size() - 10);
  fragment.close();
  QTest::newRow("truncated fragment") << compressed << "pet2.dcm ends within its pixel data";

  // fewer fragments than frames (the image has 3 frames in 3 fragments: Number of Frames 5)
  compressed = copyOf(m_tmp, "fragments-missing", fixture("series/rle-frames"));
  if(patchFile(QDir(compressed).filePath("dose.dcm"), QByteArray::fromHex("280008004953020033"), QByteArray::fromHex("280008004953020035")) == false)
    compressed.clear();
  QTest::newRow("fragments missing") << compressed << "dose.dcm has compressed pixel data of 3 fragments, too few for its 5 frames";

  // two frames in four fragments without offset table: the end of the first JPEG image is
  // not found (its marker EOI is replaced)
  compressed = copyOf(m_tmp, "frames-not-found", fixture("series/jpeg-lossless-frames"), QStringList() << "a.dcm" << "b.dcm");
  if(patchFile(QDir(compressed).filePath("c.dcm"), QByteArray::fromHex("ffd9"), QByteArray::fromHex("ffd8")) == false)
    compressed.clear();
  QTest::newRow("frames not found") << compressed
                                    << "c.dcm has compressed pixel data of 4 fragments that cannot be assigned to its 2 frames";

  // images of different sizes in one series (the files of the data set tests)
  QString mixed = copyOf(m_tmp, "mixed", fixture("series/single-slice"), QStringList() << "image.dcm");
  QFile::copy(fixture("explicit-le.dcm"), QDir(mixed).filePath("a.dcm"));
  QFile::copy(fixture("utf8.dcm"), QDir(mixed).filePath("b.dcm"));
  QTest::newRow("no image") << QDir(mixed).filePath("b.dcm") << "holds no image";

  // a file that ends within its pixel data, and one that ends within its data set
  QString truncated = copyOf(m_tmp, "truncated", fixture("series/single-slice"));
  QFile image(QDir(truncated).filePath("image.dcm"));
  if(image.open(QIODevice::ReadWrite))
    image.resize(image.size() - 10);
  image.close();
  QTest::newRow("truncated pixel data") << truncated << "ends within its pixel data";
  truncated = copyOf(m_tmp, "truncated-data-set", fixture("series/single-slice"));
  QFile second(QDir(truncated).filePath("image.dcm"));
  if(second.open(QIODevice::ReadWrite))
    second.resize(second.readAll().indexOf("Single slice") + 6);    // within its Series Description
  second.close();
  QTest::newRow("truncated data set") << truncated << "image.dcm";

  // multi-frame images whose frames are no slices of a volume, or cannot be told to be
  const QString other = fixture("series/no-volumes");
  QTest::newRow("planar NM image") << QDir(other).filePath("nm-planar.dcm")
                                   << "is an NM image of the type STATIC, whose frames are no slices of a volume";
  QTest::newRow("functional groups missing") << QDir(other).filePath("groups-missing.dcm")
                                             << "has the functional groups of 1 of its 2 frames";
  QTest::newRow("secondary capture") << QDir(other).filePath("secondary-capture.dcm")
                                     << "is a multi-frame image (2 frames) whose frames have no positions";
  QTest::newRow("oblique dose at z coordinates") << QDir(other).filePath("rt-dose-oblique.dcm")
                                                 << "it gives the z coordinates of axial planes";

  // a multi-frame image without the pixels of its last frame, and one that ends within them
  const QString petFile = fixture("series/enhanced-pet/enhanced-pet.dcm");
  QString frames = copyOf(m_tmp, "frames-truncated", fixture("series/enhanced-pet"));
  QFile fourth(QDir(frames).filePath("enhanced-pet.dcm"));
  if(fourth.open(QIODevice::ReadWrite))
    fourth.resize(fourth.size() - 10);
  fourth.close();
  QTest::newRow("truncated frames") << frames << "ends within its pixel data";
  frames = copyOf(m_tmp, "frames-missing", fixture("series/enhanced-pet"), QStringList() << "enhanced-pet.dcm");
  QFile fifth(petFile);
  QFile shorter(QDir(frames).filePath("short.dcm"));
  if(fifth.open(QIODevice::ReadOnly) && shorter.open(QIODevice::WriteOnly)) {
    // (the pixel data is the last element: 6 frames of 5 x 6 values of 16 bits; one frame less)
    QByteArray data = fifth.readAll();
    const int length = 6 * 5 * 6 * 2;
    data.chop(5 * 6 * 2);
    const quint32 less = length - 5 * 6 * 2;
    const char bytes[4] = { char(less & 0xFF), char((less >> 8) & 0xFF), 0, 0 };
    data.replace(data.size() - int(less) - 4, 4, QByteArray(bytes, 4));
    shorter.write(data);
  }
  shorter.close();
  QTest::newRow("frames missing") << frames << "has pixel data of 300 bytes instead of 360";

  // a damaged file among the images of a series: the series is not read without it
  QString damaged = copyOf(m_tmp, "damaged", tilted);
  QFile third(QDir(damaged).filePath("slice1.dcm"));
  if(third.open(QIODevice::ReadWrite))
    third.resize(500);
  third.close();
  QTest::newRow("damaged file") << damaged << "slice1.dcm";
}

void TestDicomFile::notReadable()
{
  QFETCH(QString, path);
  QFETCH(QString, reason);
  QVERIFY(path.isEmpty() == false);

  QScopedPointer<CMedIOData> created(CMedIODataFactory::create(path));
  QVERIFY(created.isNull() == false);
  CDicomFile* file = dynamic_cast<CDicomFile*>(created.data());
  QVERIFY(file != NULL);
  QVERIFY(file->open(QIODevice::ReadOnly) == false);
  QVERIFY(file->isOpen() == false);
  QVERIFY2(file->openError().contains(reason), qPrintable(file->openError()));
  QCOMPARE(file->numFrames(), 0);
  QVERIFY(file->frameNumbers().isEmpty());

  CMedIOVolume volume;
  QVERIFY(file->readVolume(volume, 1) == false);
  CDicomMainHeader* mainHeader = NULL;
  QVERIFY(file->readMainHeader(mainHeader) == false && mainHeader == NULL);
}

// a series that is not open, and modes it cannot be opened with
void TestDicomFile::notOpen()
{
  CDicomFile file(fixture("series/single-slice"));
  QCOMPARE(file.dataFormat(), CMedIOData::DICOM);
  QCOMPARE(file.numFrames(), 0);
  QVERIFY(file.seriesFileNames().isEmpty());
  QVERIFY(file.seriesInstanceUID().isEmpty());
  QVERIFY(file.openError().isEmpty());

  CMedIOVolume volume;
  QVERIFY(file.readVolume(volume, 1) == false);
  CDicomMainHeader* mainHeader = NULL;
  QVERIFY(file.readMainHeader(mainHeader) == false && mainHeader == NULL);
  CDicomFrameHeader* frameHeader = NULL;
  QVERIFY(file.readSubHeader(frameHeader, 1) == false && frameHeader == NULL);
  QJsonObject attributes;
  QVERIFY(file.readAttributes(attributes) == false);

  // (a series is read, or written as a new one, see testDicomWriter)
  QVERIFY(file.open(QIODevice::ReadWrite) == false);
  QVERIFY(file.isOpen() == false);
  QVERIFY(file.openError().isEmpty() == false);
  QVERIFY(file.open(QIODevice::Append) == false);
  QVERIFY(QFileInfo(fixture("series/single-slice/image.dcm")).size() > 0);

  QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.openError()));
  QVERIFY(file.openError().isEmpty());
  QCOMPARE(file.numFrames(), 1);

  // a directory that does not exist, an empty one
  CDicomFile missing(m_tmp.filePath("missing"));
  QVERIFY(missing.open(QIODevice::ReadOnly) == false);
  QVERIFY(missing.openError().isEmpty() == false);
  QVERIFY(QDir().mkpath(m_tmp.filePath("empty")));
  CDicomFile empty(m_tmp.filePath("empty"));
  QVERIFY(empty.open(QIODevice::ReadOnly) == false);
  QVERIFY2(empty.openError().contains("no DICOM images"), qPrintable(empty.openError()));
  QVERIFY(CMedIODataFactory::create(m_tmp.filePath("empty")) == NULL);
}

QTEST_GUILESS_MAIN(TestDicomFile)
#include "testDicomFile.moc"
