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

// Reading Interfile files (CInterfileFile) with the Interfile test datasets. The
// expected values come from independent sources: the own parser of
// testsuite/data/tools/make_expected.py, the ECAT7 file of the same dataset (PMOD
// converted it into Interfile), the DICOM series of the same reconstruction
// (Siemens) and the landmarks of testsuite/data/datasets.json.

#include <QtTest/QtTest>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopedPointer>
#include <QTemporaryDir>
#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <cstring>

#include "CMedIOData.h"
#include "CMedIODataFactory.h"
#include "CMedIOHeader.h"
#include "CMedIOVolume.h"
#include "CInterfileFile.h"
#include "CNIFTIConverter.h"
#include "CInterfileFrameHeader.h"
#include "CInterfileHeaderMapping.h"
#include "CInterfileKeys.h"
#include "CInterfileMainHeader.h"

#include "MedIOTestData.h"

Q_DECLARE_METATYPE(MedIOTestFile)

namespace {

// the file to open: the file itself, the main header (.mhdr) or the header (.hdr, STIR:
// .hv) of a directory
QString fileToOpen(const MedIOTestFile& file)
{
  if(QFileInfo(file.path).isDir() == false)
    return file.path;

  const QDir dir(file.path);
  QStringList names = dir.entryList(QStringList() << "*.mhdr", QDir::Files);
  if(names.isEmpty())
    names = dir.entryList(QStringList() << "*.hdr" << "*.hv", QDir::Files);
  return names.size() == 1 ? dir.filePath(names.first()) : QString();
}

// the test file of another format of the same dataset (NULL if there is none)
const MedIOTestFile* sameDataset(const MedIOTestData& data, const QString& relativePath)
{
  foreach(const MedIOTestFile& file, data.files)
  {
    if(file.relativePath == relativePath)
      return &file;
  }
  return NULL;
}

// a file opened for reading by the factory
CMedIOData* openFile(const QString& fileName)
{
  CMedIOData* file = CMedIODataFactory::create(fileName);
  if(file != NULL && file->open(QIODevice::ReadOnly) == false)
  {
    delete file;
    file = NULL;
  }
  return file;
}

// A Siemens image as e7_tools write it (main header <name>.mhdr, image header
// <name>_000_000.v.hdr and data file) of 2 x 3 x 4 voxels with the values 1 ... 24 and a
// frame of 900 s: the keys of the radiopharmaceutical and of the decay correction as
// given (also other keys of the image header, e.g. the method of reconstruction), "%image
// info[n]" with the given text as decay correction factor of the planes (no factors: no
// image info; "-": an entry that ends before the factor), the values in the given units.
// A factor with commas gives the decay correction factor, the scatter fraction, the start
// and the duration (s) of its plane ("1.02,26.9,0.0,900"). zStep: the distance of the z
// positions of the image info from entry to entry (negative: scan direction "in").
// An entry describes the plane at its z position, as in the headers of e7_tools: it has
// the minimum, mean and maximum of that plane of the data file, whose planes are from the
// highest to the lowest z (plane p has the values 6 p + 1 ... 6 p + 6).
// Returns the name of the main header, empty if a file cannot be written.
QString writeSiemensImage(const QString& directory, const QString& name, const QByteArray& radiopharmaceutical,
                          const QByteArray& decayCorrection, const QStringList& factors,
                          const QByteArray& units = "Bq/ml", double zStep = -2.027)
{
  const QString base = name + "_000_000.v";
  QByteArray main = "!INTERFILE:=\r\n!originating system:=1104\r\n%SMS-MI header name space:=image main header\r\n"
                    "%SMS-MI version number:=3.4\r\n\r\n!GENERAL DATA:=\r\ndata description:=image\r\n"
                    "%study date (yyyy:mm:dd):=2026:03:10\r\n%study time (hh:mm:ss GMT+00:00):=17:13:23\r\n\r\n"
                    "%DATA MATRIX DESCRIPTION:=\r\nnumber of time frames:=1\r\n\r\n%DATA SET DESCRIPTION:=\r\n"
                    "!total number of data sets:=1\r\n";
  main += "%data set[1]:={0," + base.toLatin1() + ".hdr," + base.toLatin1() + "}\r\n";

  QByteArray text = "!INTERFILE:=\r\n!originating system:=1104\r\n%SMS-MI header name space:=image subheader\r\n"
                    "%SMS-MI version number:=3.4\r\n\r\n!GENERAL DATA:=\r\n\r\n!GENERAL IMAGE DATA:=\r\n"
                    "image data byte order:=LITTLEENDIAN\r\n%study date (yyyy:mm:dd):=2026:03:10\r\n"
                    "%study time (hh:mm:ss GMT+00:00):=17:13:23\r\n";
  text += radiopharmaceutical;
  text += "!PET data type:=image\r\nnumber format:=float\r\n!number of bytes per pixel:=4\r\nnumber of dimensions:=3\r\n"
          "matrix size[1]:=2\r\nmatrix size[2]:=3\r\nmatrix size[3]:=4\r\n"
          "scale factor (mm/pixel) [1]:=4.07283\r\nscale factor (mm/pixel) [2]:=4.07283\r\n"
          "scale factor (mm/pixel) [3]:=2.027\r\nstart horizontal bed position (mm):=-844.986\r\n"
          "end horizontal bed position (mm):=-851.067\r\nstart vertical bed position (mm):=178\r\n\r\n"
          "!IMAGE DATA DESCRIPTION:=\r\n!image relative start time (sec):=0.0\r\n!image duration (sec):=900\r\n"
          "quantification units:=";
  text += units + "\r\n";
  text += "!name of data file:=" + base.toLatin1() + "\r\n";
  text += decayCorrection;
  text += "%image orientation:={1,0,0,0,1,0}\r\n%patient orientation:=HFS\r\n";
  for(int n = 1; n <= factors.size(); n++)
  {
    if(factors.at(n - 1) == "-")
      text += QString("%image info[%1]:={%2,%3,-362.166,-546.248,0.0}\r\n")
                  .arg(n).arg(n - 1).arg(-844.986 + (n - 1) * zStep, 0, 'g', 10).toLatin1();
    else
    {
      const int plane = (zStep < 0.0) ? n - 1 : factors.size() - n;
      text += QString("%image info[%1]:={%2,%3,-362.166,-546.248,%5,%6,%7,1,0.0,%4,1.07825e+009,no slice}\r\n")
                  .arg(n).arg(n - 1).arg(-844.986 + (n - 1) * zStep, 0, 'g', 10)
                  .arg(factors.at(n - 1).contains(',') ? factors.at(n - 1) : factors.at(n - 1) + ", 26.9159,0.0,900")
                  .arg(6 * plane + 1).arg(6 * plane + 3.5).arg(6 * plane + 6).toLatin1();
    }
  }

  QByteArray values(2 * 3 * 4 * 4, '\0');
  for(int i = 0; i < 24; i++)
  {
    const float value = float(i + 1);
    quint32 bits = 0;
    memcpy(&bits, &value, 4);
    qToLittleEndian(bits, values.data() + i * 4);
  }

  const QDir dir(directory);
  const QString names[] = { name + ".mhdr", base + ".hdr", base };
  const QByteArray contents[] = { main, text, values };
  for(int i = 0; i < 3; i++)
  {
    QFile file(dir.filePath(names[i]));
    if(file.open(QIODevice::WriteOnly) == false || file.write(contents[i]) != contents[i].size())
      return QString();
  }
  return dir.filePath(names[0]);
}

// the keys of the La-133 image of e7_tools the decay correction factor was checked with
const char* const LanthanumKeys = "isotope name:=La-133\r\nisotope gamma halflife (sec):=14083.2\r\n"
                                  "isotope branching factor:=0.072\r\nradiopharmaceutical:=Lanthanum\r\n";
const char* const ReferenceTimeKeys = "%decay correction:=reftime\r\n"
                                      "%decay correction reference time (hh:mm:ss GMT+00:00):=17:13:23\r\n"
                                      "%decay correction reference date (yyyy:mm:dd):=2026:03:10\r\n";

} // namespace

// converts a file with the format independent API (see below)
static bool convertFile(const QString& sourceName, const QString& targetName, CMedIOData::Format format);

class TestInterfileFile : public QObject
{
  Q_OBJECT

  private:
    MedIOTestData m_data;
    QTemporaryDir m_tmp;

  private slots:
    void initTestCase();

    void datasets_data();
    void datasets();
    void identify_data();
    void identify();
    void sameAsSource_data();
    void sameAsSource();
    void landmarks_data();
    void landmarks();
    void attributes_data();
    void attributes();
    void toNifti_data();
    void toNifti();

    void openModes();
    void siemensPlaneOrder_data();
    void siemensPlaneOrder();
    void siemensRadionuclide_data();
    void siemensRadionuclide();
    void siemensCorrections_data();
    void siemensCorrections();
    void siemensUnits_data();
    void siemensUnits();
    void siemensSeriesType_data();
    void siemensSeriesType();
    void siemensBedMotion_data();
    void siemensBedMotion();
    void siemensBedMotionFrame_data();
    void siemensBedMotionFrame();
    void siemensImageInfoNotUsable_data();
    void siemensImageInfoNotUsable();
    void radionuclideToOtherFormats_data();
    void radionuclideToOtherFormats();
    void ecatFields_data();
    void ecatFields();
    void metadataChains_data();
    void metadataChains();
    void write_data();
    void write();
    void writePatientPositions_data();
    void writePatientPositions();
    void writeErrors();
    void notInterfile();
    void compressedSinogram();
    void sinogram();
};

void TestInterfileFile::initTestCase()
{
  m_data = medioTestData();
  QVERIFY(m_tmp.isValid());
}

static void addInterfileRows(const MedIOTestData& data)
{
  QTest::addColumn<MedIOTestFile>("file");

  bool any = false;
  foreach(const MedIOTestFile& file, data.files)
  {
    if(file.format != "interfile")
      continue;
    QTest::newRow(qPrintable(file.relativePath)) << file;
    any = true;
  }

  if(any == false)
    QTest::newRow("no files") << MedIOTestFile();
}

//-----------------------------------------------------------------------------------------
// the frames of the datasets with the expected values of make_expected.py

void TestInterfileFile::datasets_data()
{
  addInterfileRows(m_data);
}

void TestInterfileFile::datasets()
{
  QFETCH(MedIOTestFile, file);
  if(file.path.isEmpty())
    QSKIP("no Interfile test datasets");

  const QString name = fileToOpen(file);
  QCOMPARE(CMedIODataFactory::identify(name), CMedIOData::Interfile);
  QScopedPointer<CMedIOData> data(openFile(name));
  QVERIFY(data.isNull() == false);
  QCOMPARE(data->dataFormat(), CMedIOData::Interfile);

  const QJsonArray frames = file.expected.value("frames").toArray();
  const QList<short> numbers = data->frameNumbers();
  QCOMPARE(numbers.size(), frames.size());

  CMedIOHeader* header = NULL;
  QVERIFY(data->readMainHeader(header));
  QScopedPointer<CMedIOHeader> mainHeader(header);
  QCOMPARE(mainHeader->headerFormat(), CMedIOHeader::InterfileMainHeader);
  QCOMPARE(static_cast<CInterfileMainHeader*>(header)->numFrames(), frames.size());

  for(int f = 0; f < frames.size(); f++)
  {
    const QJsonObject expected = frames.at(f).toObject();
    QCOMPARE(numbers.at(f), short(f + 1));

    CMedIOVolume v;
    QVERIFY(data->readVolume(v, numbers.at(f)));
    const QJsonArray dims = expected.value("dims").toArray();
    for(int i = 0; i < 3; i++)
    {
      QCOMPARE(v.dimension(i), dims.at(i).toInt());
      QVERIFY(std::fabs(v.voxelSize(i) - expected.value("pixel_size_mm").toArray().at(i).toDouble()) < 1e-6);
    }

    // stored values in the order of the file and their scaling
    double minimum = HUGE_VAL;
    double maximum = -HUGE_VAL;
    double sum = 0.0;
    for(qint64 i = 0; i < v.voxelCount(); i++)
    {
      const double value = v.storedValue(i);
      minimum = qMin(minimum, value);
      maximum = qMax(maximum, value);
      sum += value;
    }
    QCOMPARE(minimum, expected.value("raw_min").toDouble());
    QCOMPARE(maximum, expected.value("raw_max").toDouble());
    QCOMPARE(sum, expected.value("raw_sum").toDouble());

    QCOMPARE(v.scaleFactor(), expected.value("rescale_slope").toDouble());
    QCOMPARE(v.intercept() + 0.0, expected.value("rescale_offset").toDouble() + 0.0);

    QCOMPARE(v.frameDuration(), expected.value("duration_s").toDouble());
    if(expected.contains("start_s"))
      QCOMPARE(v.frameStart(), expected.value("start_s").toDouble());

    // the native matrix and its description
    QByteArray* matrix = NULL;
    CMedIOHeader* subHeader = NULL;
    QVERIFY(data->readMatrix(matrix, subHeader, numbers.at(f)));
    QScopedPointer<QByteArray> matrixData(matrix);
    QScopedPointer<CMedIOHeader> frameHeader(subHeader);
    QCOMPARE(subHeader->headerFormat(), CMedIOHeader::InterfileFrameHeader);
    QVERIFY(*matrix == v.data());
    QCOMPARE(static_cast<CInterfileFrameHeader*>(subHeader)->frame(), numbers.at(f));
  }
}

//-----------------------------------------------------------------------------------------
// the factory identifies every file of a dataset: headers, main header and data files

void TestInterfileFile::identify_data()
{
  QTest::addColumn<QString>("path");
  QTest::addColumn<int>("frames");

  bool any = false;
  foreach(const MedIOTestFile& file, m_data.files)
  {
    if(file.format != "interfile")
      continue;
    // the image header and data file of a data set of a Siemens main header are one
    // frame of it (one image header per frame)
    const int frames = file.expected.value("frames").toArray().size();
    const int dataSets = file.expected.value("header").toObject().value("data_sets").toArray().size();
    QStringList paths;
    if(QFileInfo(file.path).isDir())
    {
      foreach(const QString& name, QDir(file.path).entryList(QDir::Files))
        paths << QDir(file.path).filePath(name);
    }
    else
      paths << file.path;
    foreach(const QString& path, paths)
    {
      const int pathFrames = (dataSets > 0 && path.endsWith(".mhdr") == false) ? frames / dataSets : frames;
      QTest::newRow(qPrintable(QDir(medioTestDataDir()).relativeFilePath(path))) << path << pathFrames;
      any = true;
    }
  }

  if(any == false)
    QTest::newRow("no files") << QString() << 0;
}

void TestInterfileFile::identify()
{
  QFETCH(QString, path);
  QFETCH(int, frames);
  if(path.isEmpty())
    QSKIP("no Interfile test datasets");

  QCOMPARE(CMedIODataFactory::identify(path), CMedIOData::Interfile);
  QVERIFY(CInterfileFile::isOfType(path));

  CInterfileFile file(path);
  QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.openError()));
  // an image header of a Siemens data set is opened on its own: its frames
  QCOMPARE(file.numFrames(), frames);
  QVERIFY(file.fileNames().contains(path));
  foreach(const QString& name, file.allFileNames())
    QVERIFY2(QFileInfo(name).isFile(), qPrintable(name));
}

//-----------------------------------------------------------------------------------------
// the files converted from a file of another format (datasets.json "source"): the same
// physical values at the same positions. PMOD converted the ECAT7 files (identical stored
// values; ECAT7 stores no absolute position), STIR the NIfTI file (physical values as
// float32, the positions of the NIfTI file)

void TestInterfileFile::sameAsSource_data()
{
  addInterfileRows(m_data);
}

void TestInterfileFile::sameAsSource()
{
  QFETCH(MedIOTestFile, file);
  if(file.path.isEmpty())
    QSKIP("no Interfile test datasets");

  const QString sourcePath = file.fileInfo.value("source").toString().section(' ', 0, 0);
  const MedIOTestFile* source = sameDataset(m_data, sourcePath);
  if(source == NULL)
    QSKIP("not converted from a test file of another format");
  const bool ecat = (source->format == "ecat");

  QScopedPointer<CMedIOData> interfile(openFile(fileToOpen(file)));
  QScopedPointer<CMedIOData> reference(openFile(QFileInfo(source->path).isDir() ? fileToOpen(*source) : source->path));
  QVERIFY(interfile.isNull() == false && reference.isNull() == false);

  const QList<short> numbers = interfile->frameNumbers();
  QVERIFY(numbers.size() <= reference->frameNumbers().size());

  // PMOD wrote pet-dynamic in kBq/cc, the ECAT7 file (calibration factor 1000) gives Bq/cc
  QJsonObject attributes;
  QJsonObject referenceAttributes;
  QVERIFY(interfile->readAttributes(attributes) && reference->readAttributes(referenceAttributes));
  const double factor = (attributes.value("Units").toString() == "KBQCC" &&
                         referenceAttributes.value("Units").toString() == "BQML") ? 1000.0 : 1.0;

  for(int f = 0; f < numbers.size(); f++)
  {
    CMedIOVolume v;
    CMedIOVolume e;
    QVERIFY(interfile->readVolume(v, numbers.at(f)));
    QVERIFY(reference->readVolume(e, reference->frameNumbers().at(f)));

    QVERIFY(v.reorient(e.orientation()));
    for(int i = 0; i < 3; i++)
    {
      QCOMPARE(v.dimension(i), e.dimension(i));
      QVERIFY(std::fabs(v.voxelSize(i) - e.voxelSize(i)) < 1e-4);
    }
    if(ecat)
    {
      QCOMPARE(v.frameStart(), e.frameStart());
      QCOMPARE(v.frameDuration(), e.frameDuration());
    }
    else
      QVERIFY2(v.hasSameGeometry(e), "the positions of the voxels differ from the source");

    double maxDifference = 0.0;
    double maxValue = 0.0;
    for(qint64 i = 0; i < v.voxelCount(); i++)
    {
      if(ecat)
        QCOMPARE(v.storedValue(i), e.storedValue(i));
      maxDifference = qMax(maxDifference, std::fabs(v.value(i) * factor - e.value(i)));
      maxValue = qMax(maxValue, std::fabs(e.value(i)));
    }
    QVERIFY2(maxDifference <= 1e-6 * maxValue, qPrintable(QString("max. difference %1").arg(maxDifference)));
  }
}

//-----------------------------------------------------------------------------------------
// positions of the landmarks of datasets.json: absolute (Siemens, compared with the
// DICOM series), otherwise their distances (the files of PMOD store no position)

void TestInterfileFile::landmarks_data()
{
  addInterfileRows(m_data);
}

void TestInterfileFile::landmarks()
{
  QFETCH(MedIOTestFile, file);
  if(file.path.isEmpty())
    QSKIP("no Interfile test datasets");

  QList<QVector<double> > voxels;
  QList<QVector<double> > worlds;
  foreach(const QJsonValue& value, file.datasetInfo.value("landmarks").toArray())
  {
    const QJsonObject landmark = value.toObject();
    const QJsonArray voxel = landmark.value("voxel").toObject().value(file.relativePath).toArray();
    const QJsonArray world = landmark.value("world_mm").toArray();
    if(voxel.size() != 3 || world.size() != 3)
      continue;
    voxels << (QVector<double>() << voxel.at(0).toDouble() << voxel.at(1).toDouble() << voxel.at(2).toDouble());
    worlds << (QVector<double>() << world.at(0).toDouble() << world.at(1).toDouble() << world.at(2).toDouble());
  }
  if(voxels.size() < 2)
    QSKIP("no landmarks of the file");

  QScopedPointer<CMedIOData> data(openFile(fileToOpen(file)));
  QVERIFY(data.isNull() == false);
  CMedIOVolume v;
  QVERIFY(data->readVolume(v, -1));

  // the first voxel of STIR files: the position given by the expected values
  const QJsonObject expected = file.expected.value("frames").toArray().at(0).toObject();
  if(expected.contains("first_voxel_lps_mm"))
  {
    double p[3];
    v.position(0, 0, 0, p);
    for(int i = 0; i < 3; i++)
      QVERIFY(std::fabs(p[i] - expected.value("first_voxel_lps_mm").toArray().at(i).toDouble()) < 1e-3);
  }

  const bool absolute = file.fileInfo.value("origin").toString() == "original";
  for(int a = 0; a < voxels.size(); a++)
  {
    double pa[3];
    v.position(voxels[a][0], voxels[a][1], voxels[a][2], pa);
    for(int i = 0; absolute && i < 3; i++)
      QVERIFY2(std::fabs(pa[i] - worlds[a][i]) < 0.01,
               qPrintable(QString("landmark %1 axis %2: %3 mm, expected %4 mm").arg(a).arg(i).arg(pa[i]).arg(worlds[a][i])));

    for(int b = a + 1; b < voxels.size(); b++)
    {
      double pb[3];
      v.position(voxels[b][0], voxels[b][1], voxels[b][2], pb);
      for(int i = 0; i < 3; i++)
        QVERIFY2(std::fabs((pb[i] - pa[i]) - (worlds[b][i] - worlds[a][i])) < 0.1,
                 qPrintable(QString("distance of landmarks %1 and %2, axis %3").arg(a).arg(b).arg(i)));
    }
  }
}

//-----------------------------------------------------------------------------------------
// attributes compared with the ECAT7 file (PMOD) or the DICOM series (Siemens) of the
// same dataset

void TestInterfileFile::attributes_data()
{
  addInterfileRows(m_data);
}

void TestInterfileFile::attributes()
{
  QFETCH(MedIOTestFile, file);
  if(file.path.isEmpty())
    QSKIP("no Interfile test datasets");

  QScopedPointer<CMedIOData> data(openFile(fileToOpen(file)));
  QVERIFY(data.isNull() == false);
  QJsonObject attributes;
  QVERIFY(data->readAttributes(attributes));
  QVERIFY(attributes.value("Interfile").toObject().isEmpty() == false);
  if(file.fileInfo.value("source").toString().startsWith("nifti/"))
    QSKIP("STIR writes no attributes of the NIfTI file");

  // the keys the reference stores the same way
  QStringList keys = QStringList() << "Radiopharmaceutical" << "RadionuclideHalfLife" << "RadionuclideTotalDose"
                                   << "EnergyWindowLowerLimit" << "EnergyWindowUpperLimit" << "Units";
  QJsonObject reference;
  QJsonArray referenceFrames;
  bool siemens = false;
  if(const MedIOTestFile* ecat = sameDataset(m_data, QString("ecat/%1.v").arg(file.dataset)))
  {
    reference = ecat->expected.value("attributes").toObject().value("main").toObject();
    referenceFrames = ecat->expected.value("attributes").toObject().value("frames").toArray();
    keys << "PatientName" << "PatientID" << "PatientBirthDate" << "PatientSize" << "PatientWeight"
         << "AcquisitionDateTime" << "RadiopharmaceuticalStartDateTime";
  }
  else if(const MedIOTestFile* dicom = sameDataset(m_data, QString("dicom/%1").arg(file.dataset)))
  {
    reference = dicom->expected.value("attributes").toObject().value("main").toObject();
    referenceFrames = dicom->expected.value("attributes").toObject().value("frames").toArray();
    keys << "Manufacturer" << "ManufacturerModelName" << "PatientPosition" << "ReconstructionMethod"
         << "RadionuclidePositronFraction"
         // the corrections ("applied corrections", "%decay correction", "%method of random
         // correction"), the filter ("filter name", "%xy-filter (mm)", "%z-filter (mm)") and
         // "%maximum ring difference", as IF2Dicom writes them into the DICOM series
         << "CorrectedImage" << "DecayCorrection" << "RandomsCorrectionMethod" << "ConvolutionKernel"
         << "AxialAcceptance"
         // a whole body acquisition ("exam type") or, with several time frames, a dynamic one
         << "SeriesType";
    foreach(const QString& key, QStringList() << "CorrectedImage" << "DecayCorrection" << "RandomsCorrectionMethod"
                                              << "ConvolutionKernel" << "AxialAcceptance" << "SeriesType")
      QVERIFY2(reference.contains(key), qPrintable(key));
    siemens = true;

    // the Siemens headers give the times in UTC, the DICOM series in the local time of the
    // scanner: the acquisition gives the offset of the local time (in steps of 15 minutes),
    // the injection has to have the same
    const auto msecs = [](const QJsonObject& json, const char* key, bool utc) -> qint64 {
      QDateTime time = QDateTime::fromString(json.value(key).toString(), Qt::ISODateWithMs);
      if(utc == false)
        time = QDateTime(time.date(), time.time(), Qt::UTC);
      return time.isValid() ? time.toMSecsSinceEpoch() : 0;
    };
    const qint64 quarter = 15 * 60 * 1000;
    const qint64 offset = qRound64(double(msecs(reference, "AcquisitionDateTime", false) -
                                          msecs(attributes, "AcquisitionDateTime", true)) / quarter) * quarter;
    QVERIFY(msecs(attributes, "AcquisitionDateTime", true) != 0 && qAbs(offset) <= 14 * 3600 * 1000);
    QVERIFY(attributes.value("RadiopharmaceuticalStartDateTime").toString().endsWith('Z'));
    QCOMPARE(msecs(reference, "RadiopharmaceuticalStartDateTime", false) -
             msecs(attributes, "RadiopharmaceuticalStartDateTime", true), offset);

    // the time the values are decay corrected to ("%decay correction reference date/time"):
    // the DICOM series is corrected to its start (DecayCorrection START)
    QCOMPARE(reference.value("DecayCorrection").toString(), QString("START"));
    QVERIFY(attributes.value("DecayCorrectionDateTime").toString().endsWith('Z'));
    QCOMPARE(attributes.value("DecayCorrectionDateTime"), attributes.value("AcquisitionDateTime"));
  }
  else
    QSKIP("no reference of the dataset");

  // the name of the isotope ("F-18") as code meaning: the DICOM series of Siemens has
  // "F^18^[^18^Fluorine]"
  if(siemens)
  {
    const QString meaning = attributes.value("RadionuclideCodeSequence").toObject().value("CodeMeaning").toString();
    QCOMPARE(meaning, QString("^18^Fluorine"));
    QVERIFY(reference.value("RadionuclideCodeSequence").toObject().value("CodeMeaning").toString().contains(meaning));
  }

  // the units as given (PMOD: kBq/cc for pet-dynamic, whose ECAT7 file gives Bq/cc)
  if(attributes.value("Units").toString() == "KBQCC")
  {
    QCOMPARE(reference.value("Units").toString(), QString("BQML"));
    keys.removeAll("Units");
  }

  int compared = 0;
  foreach(const QString& key, keys)
  {
    if(reference.contains(key) == false)
      continue;
    QVERIFY2(attributes.value(key) == reference.value(key),
             qPrintable(QString("%1: %2 instead of %3").arg(key, QString(QJsonDocument(QJsonObject{{"v", attributes.value(key)}}).toJson(QJsonDocument::Compact)),
                                                      QString(QJsonDocument(QJsonObject{{"v", reference.value(key)}}).toJson(QJsonDocument::Compact)))));
    compared++;
  }
  QVERIFY(compared >= 5);

  // the frames
  const QJsonArray frames = attributes.value("Frames").toArray();
  QCOMPARE(frames.size(), data->frameNumbers().size());
  for(int f = 0; f < referenceFrames.size() && f < frames.size(); f++)
    QCOMPARE(frames.at(f).toObject().value("ActualFrameDuration").toDouble(),
             referenceFrames.at(f).toObject().value("ActualFrameDuration").toDouble());

  // Siemens: the decay correction factor of the planes ("%image info[n]") is the
  // DecayFactor of the DICOM series, also of the frames that start after the reference time
  if(siemens)
  {
    QCOMPARE(frames.size(), referenceFrames.size());
    for(int f = 0; f < frames.size(); f++)
    {
      QVERIFY(referenceFrames.at(f).toObject().value("DecayFactor").toDouble() > 1.0);
      QCOMPARE(frames.at(f).toObject().value("DecayFactor").toDouble(),
               referenceFrames.at(f).toObject().value("DecayFactor").toDouble());
      // and their scatter fraction (11th value) its ScatterFractionFactor
      const double scatter = referenceFrames.at(f).toObject().value("ScatterFractionFactor").toDouble();
      QVERIFY(scatter > 0.0);
      QVERIFY(std::fabs(frames.at(f).toObject().value("ScatterFractionFactor").toDouble() - scatter) < 1e-9 * scatter);
    }
  }
}

//-----------------------------------------------------------------------------------------
// conversion into NIfTI with the format independent API: the same values at the same positions

void TestInterfileFile::toNifti_data()
{
  addInterfileRows(m_data);
}

void TestInterfileFile::toNifti()
{
  QFETCH(MedIOTestFile, file);
  if(file.path.isEmpty())
    QSKIP("no Interfile test datasets");

  QScopedPointer<CMedIOData> source(openFile(fileToOpen(file)));
  QVERIFY(source.isNull() == false);

  const QString target = m_tmp.filePath(file.dataset + "-" + QFileInfo(file.path).fileName() + ".nii");
  QScopedPointer<CMedIOData> nifti(CMedIODataFactory::createForWriting(target, CMedIOData::NIFTI));
  QVERIFY(nifti.isNull() == false);

  CMedIOHeader* header = NULL;
  QVERIFY(source->readMainHeader(header, CMedIOData::NIFTI));
  QScopedPointer<CMedIOHeader> mainHeader(header);
  QVERIFY(nifti->open(QIODevice::WriteOnly));
  QVERIFY(nifti->writeMainHeader(*mainHeader));
  const QList<short> numbers = source->frameNumbers();
  foreach(short frame, numbers)
  {
    CMedIOVolume v;
    QVERIFY(source->readVolume(v, frame));
    QVERIFY(v.convertToPhysicalValues());
    QVERIFY(nifti->writeVolume(v, frame));
  }
  nifti->close();

  QScopedPointer<CMedIOData> written(openFile(target));
  QVERIFY(written.isNull() == false);
  QCOMPARE(written->frameNumbers().size(), numbers.size());
  for(int f = 0; f < numbers.size(); f++)
  {
    CMedIOVolume v;
    CMedIOVolume n;
    QVERIFY(source->readVolume(v, numbers.at(f)));
    QVERIFY(written->readVolume(n, written->frameNumbers().at(f)));
    QVERIFY(n.reorient(v.orientation()));
    QVERIFY(v.hasSameGeometry(n));
    for(qint64 i = 0; i < v.voxelCount(); i += 97)
      QVERIFY(std::fabs(v.value(i) - n.value(i)) <= 1e-5 * std::fabs(v.value(i)) + 1e-6);
    QVERIFY(std::fabs(n.frameStart() - v.frameStart()) < 1e-3);
    QVERIFY(std::fabs(n.frameDuration() - v.frameDuration()) < 1e-3);
  }

  // the attributes go with the image
  QJsonObject sourceAttributes;
  QJsonObject writtenAttributes;
  QVERIFY(source->readAttributes(sourceAttributes));
  QVERIFY(written->readAttributes(writtenAttributes));
  foreach(const QString& key, QStringList() << "Radiopharmaceutical" << "RadionuclideHalfLife" << "Units")
    QCOMPARE(writtenAttributes.value(key), sourceAttributes.value(key));
}

//-----------------------------------------------------------------------------------------

//-----------------------------------------------------------------------------------------
// Siemens: the planes of the data file are from the highest to the lowest z, "%image
// info[n]" lists them in the order of the scan; without "%image info" the bed positions
// give z. The values of the samples of docs/interfile.md: continuous bed motion towards
// higher z (scan direction "out"), step and shoot towards lower z ("in").

void TestInterfileFile::siemensPlaneOrder_data()
{
  QTest::addColumn<bool>("imageInfo");
  QTest::addColumn<double>("start");
  QTest::addColumn<double>("end");
  QTest::addColumn<double>("firstZ");

  // 4 planes of 1.64557 mm
  QTest::newRow("image info, z rising with n") << true << -718.542 << 239.003 << -718.542 + 3 * 1.64557;
  QTest::newRow("image info, z falling with n") << true << -766.002 << -1026.0 << -766.002;
  QTest::newRow("bed positions, rising") << false << -718.542 << 239.003 << -718.542 + 3 * 1.64557;
  QTest::newRow("bed positions, falling") << false << -766.002 << -1026.0 << -766.002;
}

void TestInterfileFile::siemensPlaneOrder()
{
  QFETCH(bool, imageInfo);
  QFETCH(double, start);
  QFETCH(double, end);
  QFETCH(double, firstZ);

  const int planes = 4;
  const double dz = 1.64557;
  const QString name = m_tmp.filePath(QString("order-%1.v.hdr").arg(QTest::currentDataTag()).replace(' ', '_').replace(',', ""));
  QByteArray text = "!INTERFILE:=\r\n%SMS-MI header name space:=image subheader\r\nimage data byte order:=LITTLEENDIAN\r\n"
                    "number format:=float\r\n!number of bytes per pixel:=4\r\nnumber of dimensions:=3\r\n"
                    "matrix size[1]:=2\r\nmatrix size[2]:=3\r\nmatrix size[3]:=4\r\n"
                    "scale factor (mm/pixel) [1]:=22.6875\r\nscale factor (mm/pixel) [2]:=22.6875\r\n"
                    "scale factor (mm/pixel) [3]:=1.64557\r\n%gantry offset (mm) [1]:=-0.858\r\n"
                    "%gantry offset (mm) [2]:=0.255\r\nstart vertical bed position (mm):=178\r\n";
  text += QString("start horizontal bed position (mm):=%1\r\nend horizontal bed position (mm):=%2\r\n")
              .arg(start, 0, 'g', 10).arg(end, 0, 'g', 10).toLatin1();
  text += "!name of data file:=" + QFileInfo(name).completeBaseName().toLatin1() + "\r\n%image orientation:={1,0,0,0,1,0}\r\n";
  // the entries in the order of the scan: from the start position towards the end
  const double step = (end > start) ? dz : -dz;
  for(int n = 1; imageInfo && n <= planes; n++)
    text += QString("%image info[%1]:={%2,%3,-0.858,-541.255,0,0,0,1,0.0,1,0,0.0,60,1,no slice}\r\n")
                .arg(n).arg(n - 1).arg(start + (n - 1) * step, 0, 'g', 10).toLatin1();
  QFile header(name);
  QVERIFY(header.open(QIODevice::WriteOnly));
  header.write(text);
  header.close();
  QFile data(QFileInfo(name).dir().filePath(QFileInfo(name).completeBaseName()));
  QVERIFY(data.open(QIODevice::WriteOnly));
  data.write(QByteArray(2 * 3 * planes * 4, '\0'));
  data.close();

  QScopedPointer<CMedIOData> file(openFile(name));
  QVERIFY(file.isNull() == false);
  CMedIOVolume v;
  QVERIFY(file->readVolume(v, 1));
  QCOMPARE(v.orientation(), QString("LPI"));
  double p[3];
  v.position(0, 0, 0, p);
  QVERIFY2(std::fabs(p[2] - firstZ) < 1e-3, qPrintable(QString("z of the first plane %1").arg(p[2])));
  v.position(0, 0, planes - 1, p);
  QVERIFY(std::fabs(p[2] - (firstZ - (planes - 1) * dz)) < 1e-3);
  if(imageInfo)
    QVERIFY(std::fabs(p[0] + 0.858) < 1e-6 && std::fabs(p[1] + 541.255) < 1e-6);
  else
  {
    // x: -nx / 2 * dx - gantry offset x, y: -ny / 2 * dy - vertical bed - gantry offset y
    QVERIFY(std::fabs(p[0] - (-1.0 * 22.6875 + 0.858)) < 1e-6);
    QVERIFY(std::fabs(p[1] - (-1.5 * 22.6875 - 178.0 - 0.255)) < 1e-6);
  }
}

//-----------------------------------------------------------------------------------------
// Siemens (e7_tools): the name of the isotope as RadionuclideCodeSequence (code meaning)
// and the decay correction factor of the planes ("%image info[n]", 10th value) as
// DecayFactor of the frame.
// The header of the La-133 row has the values of a reconstruction of e7_tools: a frame
// of 900 s that starts at the reference time, half-life 14083.2 s. Its factor 1.02231 is
// the DecayFactor of the DICOM series IF2Dicom makes of the image, and the decay within
// the frame: lambda * T / (1 - exp(-lambda * T)), lambda = ln(2) / 14083.2 s, T = 900 s.
// (The frames of the test datasets, with their DICOM series, are checked in attributes().)

void TestInterfileFile::siemensRadionuclide_data()
{
  QTest::addColumn<QByteArray>("radiopharmaceutical");
  QTest::addColumn<QByteArray>("decayCorrection");
  QTest::addColumn<QStringList>("factors");
  QTest::addColumn<QString>("meaning");
  QTest::addColumn<double>("decayFactor");   // 0: no attribute

  const QByteArray lanthanum(LanthanumKeys);
  const QByteArray reference(ReferenceTimeKeys);
  const QStringList same = QStringList() << "1.02231" << "1.02231" << "1.02231" << "1.02231";
  const QStringList one = QStringList() << "1" << "1" << "1" << "1";

  QTest::newRow("La-133") << lanthanum << reference << same << "^133^Lanthanum" << 1.02231;
  QTest::newRow("radionuclide name") << QByteArray("radionuclide name:=Tc-99m\r\n") << reference << same
                                     << "^99m^Technetium" << 1.02231;
  QTest::newRow("applied corrections")
      << lanthanum << QByteArray("applied corrections:={normalization,decay correction,xy-smoothing}\r\n") << same
      << "^133^Lanthanum" << 1.02231;
  // an attenuation map: no isotope, no decay correction, 1 as factor of the planes
  QTest::newRow("umap") << QByteArray("isotope name:=\r\nisotope gamma halflife (sec):=\r\n") << QByteArray() << one
                        << "" << 0.0;
  QTest::newRow("no decay correction") << lanthanum << QByteArray("%decay correction:=none\r\n") << one
                                       << "^133^Lanthanum" << 0.0;
  QTest::newRow("unknown isotope") << QByteArray("isotope name:=N/A\r\n") << reference << same << "" << 1.02231;
  QTest::newRow("no image info") << lanthanum << reference << QStringList() << "^133^Lanthanum" << 0.0;
  QTest::newRow("short image info") << lanthanum << reference << (QStringList() << "-" << "-" << "-" << "-")
                                    << "^133^Lanthanum" << 0.0;
  QTest::newRow("one short image info") << lanthanum << reference
                                        << (QStringList() << "1.02231" << "-" << "1.02231" << "1.02231")
                                        << "^133^Lanthanum" << 0.0;
  QTest::newRow("factor is no number") << lanthanum << reference
                                       << (QStringList() << "abc" << "abc" << "abc" << "abc")
                                       << "^133^Lanthanum" << 0.0;
  QTest::newRow("factor is not positive") << lanthanum << reference << (QStringList() << "0.0" << "0.0" << "0.0" << "0.0")
                                          << "^133^Lanthanum" << 0.0;
  QTest::newRow("factors differ") << lanthanum << reference
                                  << (QStringList() << "1.02231" << "1.02231" << "1.5" << "1.02231")
                                  << "^133^Lanthanum" << 0.0;
}

void TestInterfileFile::siemensRadionuclide()
{
  QFETCH(QByteArray, radiopharmaceutical);
  QFETCH(QByteArray, decayCorrection);
  QFETCH(QStringList, factors);
  QFETCH(QString, meaning);
  QFETCH(double, decayFactor);

  const QString name = writeSiemensImage(m_tmp.path(), QString("radionuclide-%1").arg(QTest::currentDataTag()).replace(' ', '_'),
                                         radiopharmaceutical, decayCorrection, factors);
  QVERIFY(name.isEmpty() == false);

  // the image is read in any case
  QScopedPointer<CMedIOData> file(openFile(name));
  QVERIFY(file.isNull() == false);
  QCOMPARE(file->frameNumbers().size(), 1);
  CMedIOVolume v;
  QVERIFY(file->readVolume(v, 1));
  QCOMPARE(v.voxelCount(), qint64(24));
  QCOMPARE(v.frameDuration(), 900.0);

  QJsonObject attributes;
  QVERIFY(file->readAttributes(attributes));
  if(meaning.isEmpty())
    QVERIFY(attributes.contains("RadionuclideCodeSequence") == false);
  else
    QCOMPARE(attributes.value("RadionuclideCodeSequence").toObject(), (QJsonObject{{"CodeMeaning", meaning}}));

  const QJsonObject frame = attributes.value("Frames").toArray().at(0).toObject();
  QCOMPARE(frame.value("ActualFrameDuration").toDouble(), 900000.0);
  if(decayFactor == 0.0)
    QVERIFY(frame.contains("DecayFactor") == false);
  else
    QCOMPARE(frame.value("DecayFactor").toDouble(), decayFactor);
  QCOMPARE(v.attributes().value("DecayFactor"), frame.value("DecayFactor"));

  // the decay within the frame (6 digits in the header)
  if(QByteArray(QTest::currentDataTag()) == "La-133")
  {
    const double lambdaT = std::log(2.0) / 14083.2 * 900.0;
    QVERIFY(std::fabs(decayFactor - lambdaT / (1.0 - std::exp(-lambdaT))) < 5e-6);
  }
}

//-----------------------------------------------------------------------------------------
// Siemens (e7_tools): the corrections of an image as CorrectedImage, DecayCorrection and
// RandomsCorrectionMethod, the filter as ConvolutionKernel, the largest ring difference
// as AxialAcceptance and the scatter fraction of the planes ("%image info[n]", 11th value,
// 26.9159 in these images) as ScatterFractionFactor of the frame.
// Expected values: the terms of DICOM Corrected Image (PS3.3 C.8.9.1) for the entries of
// "applied corrections", and what IF2Dicom writes for the headers of the test datasets
// (see attributes()): NORM\DTIM\ATTN\SCAT\DECY\RAN, START, DLYD, "GAUSSIAN 2 2", 79.
// The images are also written as DICOM series, as Interfile and as NIfTI, and have to
// keep what they say.

void TestInterfileFile::siemensCorrections_data()
{
  QTest::addColumn<QByteArray>("injection");
  QTest::addColumn<QByteArray>("keys");
  QTest::addColumn<QStringList>("corrected");
  QTest::addColumn<QString>("decayCorrection");   // empty: no attribute
  QTest::addColumn<QString>("randoms");
  QTest::addColumn<QString>("kernel");
  QTest::addColumn<double>("ringDifference");

  const QByteArray lanthanum(LanthanumKeys);
  const QByteArray reference(ReferenceTimeKeys);
  const QByteArray injected = lanthanum + "%tracer injection date (yyyy:mm:dd):=2026:03:10\r\n"
                                          "%tracer injection time (hh:mm:ss GMT+00:00):=16:01:30\r\n";
  // the list of an image with all corrections, as in the headers of the test datasets
  const QByteArray all = "applied corrections:={normalization,deadtime,measured attenuation correction,"
                         "3d scatter correction,relative scatter scaling,decay correction,frame-length correction,"
                         "randoms smoothing,xy-smoothing,z-smoothing,bed removal}\r\n";
  const QStringList none;

  QTest::newRow("all corrections")
      << injected << (reference + "%method of random correction:=dlyd\r\n" + all + "filter name:=GAUSSIAN\r\n"
                      "%xy-filter (mm):=2\r\n%z-filter (mm):=2\r\n%maximum ring difference:=79\r\n")
      << (QStringList() << "NORM" << "DTIM" << "ATTN" << "SCAT" << "DECY" << "RAN") << "START" << "DLYD"
      << "GAUSSIAN 2 2" << 79.0;
  // an image without attenuation and scatter correction says only what was done
  QTest::newRow("no attenuation correction")
      << injected << (reference + "%method of random correction:=dlyd\r\napplied corrections:={normalization,deadtime,"
                      "decay correction,frame-length correction,randoms smoothing}\r\nfilter name:=ALL-PASS\r\n")
      << (QStringList() << "NORM" << "DTIM" << "DECY" << "RAN") << "START" << "DLYD" << "ALL-PASS" << 0.0;
  // smoothing the randoms is no randoms correction
  QTest::newRow("no randoms correction")
      << injected << (reference + "%method of random correction:=none\r\napplied corrections:={normalization,"
                      "randoms smoothing,decay correction}\r\n%xy-filter (mm):=2\r\n")
      << (QStringList() << "NORM" << "DECY") << "START" << "NONE" << "" << 0.0;
  QTest::newRow("no decay correction")
      << injected << QByteArray("%decay correction:=none\r\n%method of random correction:=sing\r\n"
                                "applied corrections:={normalization,deadtime,CT-based attenuation correction,"
                                "2d scatter correction}\r\nfilter name:=HANN\r\n%xy-filter (mm):=4.0\r\n"
                                "%z-filter (mm):=2.50\r\n")
      << (QStringList() << "NORM" << "DTIM" << "ATTN" << "SCAT" << "RAN") << "NONE" << "SING" << "HANN 4 2.5" << 0.0;
  // the list of the corrections without decay correction
  QTest::newRow("corrections without decay correction")
      << injected << QByteArray("applied corrections:={normalization}\r\n") << (QStringList() << "NORM") << "NONE"
      << "" << "" << 0.0;
  // the values are corrected to the start of the administration
  QTest::newRow("decay corrected to the administration")
      << injected << QByteArray("%decay correction:=reftime\r\n"
                                "%decay correction reference time (hh:mm:ss GMT+00:00):=16:01:30\r\n"
                                "%decay correction reference date (yyyy:mm:dd):=2026:03:10\r\n" + all)
      << (QStringList() << "NORM" << "DTIM" << "ATTN" << "SCAT" << "DECY") << "ADMIN" << "" << "" << 0.0;
  // ... or to another time, which DICOM has no term for
  QTest::newRow("decay corrected to another time")
      << injected << QByteArray("%decay correction:=reftime\r\n"
                                "%decay correction reference time (hh:mm:ss GMT+00:00):=17:00:00\r\n"
                                "%decay correction reference date (yyyy:mm:dd):=2026:03:10\r\n" + all)
      << (QStringList() << "NORM" << "DTIM" << "ATTN" << "SCAT" << "DECY") << "" << "" << "" << 0.0;
  // only the list says that the values are decay corrected: no time they are corrected to
  QTest::newRow("no reference time") << lanthanum << all << (QStringList() << "NORM" << "DTIM" << "ATTN" << "SCAT" << "DECY")
                                     << "" << "" << "" << 0.0;
  // an attenuation map says nothing about corrections
  QTest::newRow("no corrections") << QByteArray("isotope name:=\r\n") << QByteArray() << none << "" << "" << "" << 0.0;
}

void TestInterfileFile::siemensCorrections()
{
  QFETCH(QByteArray, injection);
  QFETCH(QByteArray, keys);
  QFETCH(QStringList, corrected);
  QFETCH(QString, decayCorrection);
  QFETCH(QString, randoms);
  QFETCH(QString, kernel);
  QFETCH(double, ringDifference);

  const QString tag = QString(QTest::currentDataTag()).replace(' ', '_');
  const QStringList scatter = QStringList() << "1.02231" << "1.02231" << "1.02231" << "1.02231";
  const QString source = writeSiemensImage(m_tmp.path(), "corrections-" + tag, injection, keys, scatter);
  QVERIFY(source.isEmpty() == false);
  const bool decayCorrected = corrected.contains("DECY");

  // what a file says about its corrections; frames: the format stores the scatter fraction
  const auto check = [&](const QString& name, bool frames, bool ring) {
    QScopedPointer<CMedIOData> file(openFile(name));
    QVERIFY2(file.isNull() == false, qPrintable(name));
    QJsonObject attributes;
    QVERIFY(file->readAttributes(attributes));

    QCOMPARE(attributes.contains("CorrectedImage"), corrected.isEmpty() == false);
    QStringList terms;
    foreach(const QJsonValue& term, attributes.value("CorrectedImage").toArray())
      terms << term.toString();
    QCOMPARE(terms, corrected);
    QCOMPARE(attributes.contains("DecayCorrection"), decayCorrection.isEmpty() == false);
    QCOMPARE(attributes.value("DecayCorrection").toString(), decayCorrection);
    QCOMPARE(attributes.contains("RandomsCorrectionMethod"), randoms.isEmpty() == false);
    QCOMPARE(attributes.value("RandomsCorrectionMethod").toString(), randoms);
    QCOMPARE(attributes.contains("ConvolutionKernel"), kernel.isEmpty() == false);
    if(kernel.isEmpty() == false)
      QCOMPARE(attributes.value("ConvolutionKernel").toArray(), QJsonArray() << kernel);
    if(ring)
    {
      QCOMPARE(attributes.contains("AxialAcceptance"), ringDifference != 0.0);
      QCOMPARE(attributes.value("AxialAcceptance").toDouble(), ringDifference);
    }

    const QJsonObject frame = attributes.value("Frames").toArray().at(0).toObject();
    if(frames)
      QCOMPARE(frame.value("ScatterFractionFactor").toDouble(), 26.9159);
    // the decay correction factor belongs to decay corrected values only
    QCOMPARE(frame.contains("DecayFactor"), decayCorrected);
  };

  check(source, true, true);
  if(QTest::currentTestFailed())
    return;

  // Interfile and NIfTI keep the attributes
  const QString interfileName = m_tmp.filePath("corrections-" + tag + ".hv");
  QVERIFY(convertFile(source, interfileName, CMedIOData::Interfile));
  check(interfileName, true, true);
  if(QTest::currentTestFailed())
    return;
  const QString niftiName = m_tmp.filePath("corrections-" + tag + ".nii");
  QVERIFY(convertFile(source, niftiName, CMedIOData::NIFTI));
  check(niftiName, true, true);
  if(QTest::currentTestFailed())
    return;
  // ... and so does the Interfile file written from the Interfile file libmedio wrote
  const QString againName = m_tmp.filePath("corrections-" + tag + "-again.hv");
  QVERIFY(convertFile(interfileName, againName, CMedIOData::Interfile));
  check(againName, true, true);
  if(QTest::currentTestFailed())
    return;

  // A DICOM series: an attenuation map is no PET image with a radiopharmaceutical, but
  // it is written as one. Decay Correction is an element every PET image has: without
  // attribute it is START for decay corrected values, otherwise NONE. DICOM has no term
  // for values that are "decay corrected to another time": they are written corrected to
  // the start of the series (the study time 17:13:23, 803 s after the reference time
  // 17:00:00), which is the factor 2^(-803 / 14083.2) = 0.96124874 of the values and of
  // their decay factor for the half life of 14083.2 s; DecayCorrectionDateTime is that
  // start then.
  const QString seriesName = m_tmp.filePath("corrections-" + tag + "-dicom");
  QVERIFY(convertFile(source, seriesName, CMedIOData::DICOM));
  {
    QScopedPointer<CMedIOData> series(openFile(seriesName));
    QVERIFY(series.isNull() == false);
    QJsonObject attributes;
    QVERIFY(series->readAttributes(attributes));
    QStringList terms;
    foreach(const QJsonValue& term, attributes.value("CorrectedImage").toArray())
      terms << term.toString();
    QCOMPARE(terms, corrected);
    QCOMPARE(attributes.value("DecayCorrection").toString(),
             decayCorrection.isEmpty() ? QString(decayCorrected ? "START" : "NONE") : decayCorrection);
    QCOMPARE(attributes.value("RandomsCorrectionMethod").toString(), randoms);
    QCOMPARE(attributes.contains("ConvolutionKernel"), kernel.isEmpty() == false);
    if(kernel.isEmpty() == false)
      QCOMPARE(attributes.value("ConvolutionKernel").toArray(), QJsonArray() << kernel);
    QCOMPARE(attributes.value("AxialAcceptance").toDouble(), ringDifference);
    const QJsonObject frame = attributes.value("Frames").toArray().at(0).toObject();
    QCOMPARE(frame.value("ScatterFractionFactor").toDouble(), 26.9159);
    // the factor of the image info, the decay within the frame of 900 s
    const bool otherTime = (QByteArray(QTest::currentDataTag()) == "decay corrected to another time");
    const double scale = otherTime ? std::pow(2.0, -803.0 / 14083.2) : 1.0;
    if(otherTime)
      QVERIFY(std::fabs(scale - 0.96124874) < 1e-8);
    QCOMPARE(frame.contains("DecayFactor"), decayCorrected);
    if(decayCorrected)
      QCOMPARE(frame.value("DecayFactor").toDouble(), 1.02231 * scale);
    if(otherTime)
      QCOMPARE(attributes.value("DecayCorrectionDateTime").toString(), QString("2026-03-10T17:13:23Z"));

    // the values of the series: those of the image (times that factor), rounded to the
    // 16 bit integers of the images of the series. The slices of a series are in another
    // order than the planes of the image: the values are compared in ascending order.
    QScopedPointer<CMedIOData> image(openFile(source));
    QVERIFY(image.isNull() == false);
    CMedIOVolume v, w;
    QVERIFY(image->readVolume(v, 1) && series->readVolume(w, 1));
    QCOMPARE(w.voxelCount(), v.voxelCount());
    QVector<double> expected, actual;
    for(qint64 i = 0; i < v.voxelCount(); i++)
    {
      expected << v.value(i) * scale;
      actual << w.value(i);
    }
    std::sort(expected.begin(), expected.end());
    std::sort(actual.begin(), actual.end());
    QVERIFY(expected.last() > expected.first());
    for(int i = 0; i < expected.size(); i++)
      QVERIFY2(std::fabs(actual[i] - expected[i]) <= 1.6e-5 * expected.last(),
               qPrintable(QString("value %1: %2 instead of %3").arg(i).arg(actual[i]).arg(expected[i])));
  }
}

//-----------------------------------------------------------------------------------------
// Siemens (e7_tools): the units of the values. "quantification units" of an image
// reconstructed without attenuation correction is PROPCPS, which is one of the terms of
// DICOM for the units of PET images (Units (0054,1001), PS3.3 C.8.9.1.1.3: values
// proportional to counts per second); IF2Dicom writes it as Units of the series of such
// an image. These terms are the attribute Units, whatever their case; Bq/ml is BQML as
// before, and other texts are no units. The other formats keep the attribute: a DICOM
// series has it as Units (NONE without one, as every PET image has the element), an
// Interfile header as "units", a NIfTI file with its attributes, also for the series
// written of that file.

void TestInterfileFile::siemensUnits_data()
{
  QTest::addColumn<QByteArray>("text");    // quantification units
  QTest::addColumn<QString>("units");      // the attribute, empty: none
  QTest::addColumn<QByteArray>("written"); // "units" of an Interfile header written of the image

  QTest::newRow("PROPCPS") << QByteArray("PROPCPS") << "PROPCPS" << QByteArray("PROPCPS");
  QTest::newRow("propcps") << QByteArray("propcps") << "PROPCPS" << QByteArray("PROPCPS");
  QTest::newRow("PROPCNTS") << QByteArray("PropCnts") << "PROPCNTS" << QByteArray("PROPCNTS");
  QTest::newRow("CNTS") << QByteArray("CNTS") << "CNTS" << QByteArray("CNTS");
  QTest::newRow("CPS") << QByteArray("cps") << "CPS" << QByteArray("CPS");
  QTest::newRow("GML") << QByteArray("GML") << "GML" << QByteArray("GML");
  QTest::newRow("NONE") << QByteArray("none") << "NONE" << QByteArray("NONE");
  QTest::newRow("Bq/ml") << QByteArray("Bq/ml") << "BQML" << QByteArray("Bq/ml");
  QTest::newRow("BQML") << QByteArray("bqml") << "BQML" << QByteArray("Bq/ml");
  QTest::newRow("1/cm") << QByteArray("1/cm") << "1CM" << QByteArray("1/cm");
  QTest::newRow("unknown text") << QByteArray("arbitrary units") << "" << QByteArray();
  QTest::newRow("nearly a term") << QByteArray("PROPCPS/s") << "" << QByteArray();
  QTest::newRow("no units") << QByteArray() << "" << QByteArray();
}

void TestInterfileFile::siemensUnits()
{
  QFETCH(QByteArray, text);
  QFETCH(QString, units);
  QFETCH(QByteArray, written);

  const QString tag = QString(QTest::currentDataTag()).replace(' ', '_').replace('/', '_');
  const QString source = writeSiemensImage(m_tmp.path(), "units-" + tag, QByteArray(LanthanumKeys), QByteArray(), QStringList(),
                                           text);
  QVERIFY(source.isEmpty() == false);

  // the attribute Units of a file: the units, or none
  const auto unitsOf = [](const QString& name, QJsonValue& value) {
    QScopedPointer<CMedIOData> file(openFile(name));
    QVERIFY2(file.isNull() == false, qPrintable(name));
    QJsonObject attributes;
    QVERIFY(file->readAttributes(attributes));
    value = attributes.value("Units");
  };
  const QJsonValue expected = units.isEmpty() ? QJsonValue(QJsonValue::Undefined) : QJsonValue(units);
  QJsonValue value;
  unitsOf(source, value);
  QCOMPARE(value, expected);

  // the units of the frame header
  {
    CInterfileFile file(source);
    QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.openError()));
    CInterfileFrameHeader* header = NULL;
    QVERIFY(file.readSubHeader(header, 1) && header != NULL);
    QScopedPointer<CInterfileFrameHeader> frame(header);
    QCOMPARE(frame->units(), units.isEmpty() ? QString::fromLatin1(text) : units);
  }

  // Interfile: the term as "units" of the header, read as the attribute again
  const QString interfileName = m_tmp.filePath("units-" + tag + ".hv");
  QVERIFY(convertFile(source, interfileName, CMedIOData::Interfile));
  unitsOf(interfileName, value);
  QCOMPARE(value, expected);
  {
    QFile header(interfileName);
    QVERIFY(header.open(QIODevice::ReadOnly));
    QList<QByteArray> lines;
    foreach(const QByteArray& line, header.readAll().split('\n'))
    {
      if(line.trimmed().startsWith("units"))
        lines << line.trimmed();
    }
    QCOMPARE(lines, written.isEmpty() ? QList<QByteArray>() : (QList<QByteArray>() << "units := " + written));
  }
  const QString againName = m_tmp.filePath("units-" + tag + "-again.hv");
  QVERIFY(convertFile(interfileName, againName, CMedIOData::Interfile));
  unitsOf(againName, value);
  QCOMPARE(value, expected);

  // NIfTI
  const QString niftiName = m_tmp.filePath("units-" + tag + ".nii");
  QVERIFY(convertFile(source, niftiName, CMedIOData::NIFTI));
  unitsOf(niftiName, value);
  QCOMPARE(value, expected);

  // DICOM series, of the image and of the NIfTI file written of it: every PET image has
  // Units, NONE if the units are not known
  const QJsonValue element = units.isEmpty() ? QJsonValue(QString("NONE")) : QJsonValue(units);
  const QString seriesName = m_tmp.filePath("units-" + tag + "-dicom");
  QVERIFY(convertFile(source, seriesName, CMedIOData::DICOM));
  unitsOf(seriesName, value);
  QCOMPARE(value, element);
  const QString niftiSeriesName = m_tmp.filePath("units-" + tag + "-nifti-dicom");
  QVERIFY(convertFile(niftiName, niftiSeriesName, CMedIOData::DICOM));
  unitsOf(niftiSeriesName, value);
  QCOMPARE(value, element);
}

//-----------------------------------------------------------------------------------------
// Siemens (e7_tools): the kind of the series as SeriesType. The DICOM series of the
// reconstructions of a whole body acquisition say WHOLE BODY, also for one bed position
// (the test datasets: "exam type:=wholebody", see attributes()); an acquisition with
// continuous bed motion or several bed positions is one as well. Other images get no
// SeriesType.

void TestInterfileFile::siemensSeriesType_data()
{
  QTest::addColumn<QByteArray>("keys");
  QTest::addColumn<QString>("type");   // empty: no attribute

  QTest::newRow("whole body") << QByteArray("exam type:=wholebody\r\nhorizontal bed translation:=stepped\r\n") << "WHOLE BODY";
  QTest::newRow("continuous bed motion") << QByteArray("horizontal bed translation:=continuous\r\n") << "WHOLE BODY";
  QTest::newRow("several bed positions") << QByteArray("%number of horizontal bed offsets:=3\r\n") << "WHOLE BODY";
  QTest::newRow("one bed position") << QByteArray("horizontal bed translation:=stepped\r\n"
                                                  "%number of horizontal bed offsets:=1\r\n") << "";
  QTest::newRow("other exam") << QByteArray("exam type:=brain\r\n") << "";
  QTest::newRow("nothing") << QByteArray() << "";
}

void TestInterfileFile::siemensSeriesType()
{
  QFETCH(QByteArray, keys);
  QFETCH(QString, type);

  const QString tag = QString(QTest::currentDataTag()).replace(' ', '_');
  const QString source = writeSiemensImage(m_tmp.path(), "type-" + tag, QByteArray(LanthanumKeys), keys,
                                           QStringList() << "1" << "1" << "1" << "1");
  QVERIFY(source.isEmpty() == false);

  QScopedPointer<CMedIOData> file(openFile(source));
  QVERIFY(file.isNull() == false);
  QJsonObject attributes;
  QVERIFY(file->readAttributes(attributes));
  QCOMPARE(attributes.contains("SeriesType"), type.isEmpty() == false);
  if(type.isEmpty() == false)
    QCOMPARE(attributes.value("SeriesType").toArray(), QJsonArray() << type << "IMAGE");

  // the DICOM series written of the image: a static series without the attribute
  const QString seriesName = m_tmp.filePath("type-" + tag + "-dicom");
  QVERIFY(convertFile(source, seriesName, CMedIOData::DICOM));
  QScopedPointer<CMedIOData> series(openFile(seriesName));
  QVERIFY(series.isNull() == false);
  QVERIFY(series->readAttributes(attributes));
  QCOMPARE(attributes.value("SeriesType").toArray(), QJsonArray() << (type.isEmpty() ? QString("STATIC") : type) << "IMAGE");
}

//-----------------------------------------------------------------------------------------
// Siemens (e7_tools), continuous bed motion: every plane has its own decay correction
// factor, scatter fraction, start and duration in its "%image info[n]" (values 10 to
// 13). They are the values of the slices of the frame ("Slices" of its attributes).
// An entry describes the plane at its z position (its 2nd value): its minimum and maximum
// (5th and 7th value) are those of that plane of the data file. The entries are in the
// order of the scan and the planes of the data file from the highest to the lowest z, so
// that plane k is "%image info[k + 1]" for the scan direction "in" and "%image
// info[planes - k]" for "out" (found with a scan of 583 planes, see docs/interfile.md;
// the DICOM series IF2Dicom makes of a scan "out" give plane k the times and factors of
// "%image info[k + 1]", which are those of another plane).
// The test tells the entry of a plane by its minimum and maximum in the data file, not by
// the z positions libmedio reads. The Frame Reference Time of a slice is the middle of
// its acquisition, and a DICOM series written of the image has the slices with their
// times and factors at their positions.

void TestInterfileFile::siemensBedMotion_data()
{
  QTest::addColumn<double>("zStep");      // of the z of the image info from entry to entry
  QTest::addColumn<bool>("assignable");   // every plane has the one entry at its position
  QTest::newRow("scan direction in") << -2.027 << true;
  QTest::newRow("scan direction out") << 2.027 << true;
  // two entries at the same position, none at another one: the slices are not given
  QTest::newRow("entries not at the planes") << 2.027 << false;
}

void TestInterfileFile::siemensBedMotion()
{
  QFETCH(double, zStep);
  QFETCH(bool, assignable);

  // decay correction factor, scatter fraction, start (s) and duration (s) of the entries
  // 1 to 4: in the order of the scan, which lasts 435 s
  const double decay[4] = { 1.00311, 1.00523, 1.01911, 1.04359 };
  const double scatter[4] = { 25.6481, 25.6481, 27.1054, 24.9 };
  const double start[4] = { 0.0, 0.0, 120.5, 375.915 };
  const double duration[4] = { 59.085, 99.145, 118.935, 59.085 };
  QStringList info;
  for(int n = 0; n < 4; n++)
    info << QString("%1,%2,%3,%4").arg(decay[n], 0, 'g', 10).arg(scatter[n], 0, 'g', 10).arg(start[n], 0, 'g', 10)
                                  .arg(duration[n], 0, 'g', 10);

  const QString tag = QString(QTest::currentDataTag()).replace(' ', '_');
  const QString source = writeSiemensImage(m_tmp.path(), "bed-motion-" + tag, QByteArray(LanthanumKeys),
                                           QByteArray(ReferenceTimeKeys) + "horizontal bed translation:=continuous\r\n",
                                           info, "Bq/ml", zStep);
  QVERIFY(source.isEmpty() == false);

  // the entries of the header: minimum and maximum of their plane
  const QString headerName = QString(source).replace(".mhdr", "_000_000.v.hdr");
  QFile header(headerName);
  QVERIFY(header.open(QIODevice::ReadOnly));
  QByteArray text = header.readAll();
  header.close();
  double entryMinimum[4], entryMaximum[4];
  int entries = 0;
  foreach(const QByteArray& line, text.split('\n'))
  {
    if(line.startsWith("%image info[") == false)
      continue;
    const QList<QByteArray> values = line.mid(line.indexOf('{') + 1).split(',');
    QVERIFY(values.size() == 15 && entries < 4);
    entryMinimum[entries] = values.at(4).toDouble();
    entryMaximum[entries] = values.at(6).toDouble();
    QCOMPARE(values.at(9).toDouble(), decay[entries]);
    entries++;
  }
  QCOMPARE(entries, 4);
  if(assignable == false)
  {
    // the 2nd entry gets the z of the 3rd one
    const QByteArray second = "%image info[2]:={1," + QByteArray::number(-844.986 + zStep, 'g', 10) + ",";
    const QByteArray moved = "%image info[2]:={1," + QByteArray::number(-844.986 + 2 * zStep, 'g', 10) + ",";
    QVERIFY(text.contains(second));
    text.replace(second, moved);
    QVERIFY(header.open(QIODevice::WriteOnly) && header.write(text) == text.size());
    header.close();
  }

  QScopedPointer<CMedIOData> file(openFile(source));
  QVERIFY(file.isNull() == false);
  CMedIOVolume v;
  QVERIFY(file->readVolume(v, 1));
  QCOMPARE(v.dimension(2), 4);
  QCOMPARE(v.frameDuration(), 900.0);
  // (the planes are from the highest to the lowest z)
  const double highest = (zStep < 0.0) ? -844.986 : -844.986 + 3 * 2.027;
  QVERIFY(std::fabs(v.affine(2, 3) - highest) < 1e-6 && v.affine(2, 2) < 0.0);

  // the frame has none of the values its planes differ in
  QVERIFY(v.attributes().contains("DecayFactor") == false);
  QVERIFY(v.attributes().contains("ScatterFractionFactor") == false);
  QCOMPARE(v.attributes().value("ActualFrameDuration").toDouble(), 900000.0);
  const QJsonArray slices = v.attributes().value("Slices").toArray();
  if(assignable == false)
  {
    QVERIFY(v.attributes().contains("Slices") == false);
    return;
  }

  // the entry of every plane: the one with its minimum and maximum
  int entryOf[4];
  for(int k = 0; k < 4; k++)
  {
    double minimum = v.value(k * 6), maximum = v.value(k * 6);
    for(int i = 0; i < 6; i++)
    {
      minimum = qMin(minimum, v.value(k * 6 + i));
      maximum = qMax(maximum, v.value(k * 6 + i));
    }
    entryOf[k] = -1;
    for(int n = 0; n < 4; n++)
    {
      if(entryMinimum[n] == minimum && entryMaximum[n] == maximum)
      {
        QCOMPARE(entryOf[k], -1);
        entryOf[k] = n;
      }
    }
    QVERIFY(entryOf[k] >= 0);
    // ("%image info[k + 1]" or "%image info[planes - k]")
    QCOMPARE(entryOf[k], zStep < 0.0 ? k : 3 - k);
  }

  QCOMPARE(slices.size(), 4);
  for(int k = 0; k < 4; k++)
  {
    const int n = entryOf[k];
    const QJsonObject slice = slices.at(k).toObject();
    const QJsonArray position = slice.value("ImagePositionPatient").toArray();
    QCOMPARE(position.size(), 3);
    QCOMPARE(position.at(0).toDouble(), -362.166);
    QCOMPARE(position.at(1).toDouble(), -546.248);
    QVERIFY(std::fabs(position.at(2).toDouble() - (highest - k * 2.027)) < 1e-6);
    QCOMPARE(slice.value("ActualFrameDuration").toDouble(), std::floor(duration[n] * 1000.0 + 0.5));
    QVERIFY(std::fabs(slice.value("FrameReferenceTime").toDouble() - (start[n] + duration[n] / 2.0) * 1000.0) < 1e-6);
    QCOMPARE(slice.value("DecayFactor").toDouble(), decay[n]);
    QCOMPARE(slice.value("ScatterFractionFactor").toDouble(), scatter[n]);
  }
  QJsonObject attributes;
  QVERIFY(file->readAttributes(attributes));
  QCOMPARE(attributes.value("SeriesType").toArray(), QJsonArray() << "WHOLE BODY" << "IMAGE");
  QCOMPARE(attributes.value("Frames").toArray().at(0).toObject().value("Slices").toArray(), slices);

  // a DICOM series of the image: every image with the values of its slice and the start
  // of its acquisition, 17:13:23 UTC and the start of the slice
  const QString seriesName = m_tmp.filePath("bed-motion-" + tag + "-dicom");
  QVERIFY(convertFile(source, seriesName, CMedIOData::DICOM));
  QScopedPointer<CMedIOData> series(openFile(seriesName));
  QVERIFY(series.isNull() == false);
  CMedIOVolume w;
  QVERIFY(series->readVolume(w, 1));
  // (from the first start to the last end of the slices)
  QCOMPARE(w.frameStart(), 0.0);
  QCOMPARE(w.frameDuration(), 435.0);
  QVERIFY(w.attributes().contains("DecayFactor") == false);
  const QJsonArray written = w.attributes().value("Slices").toArray();
  QCOMPARE(written.size(), 4);
  // (the slices of a series are in the order of their positions along the normal of the
  // images: from the lowest z)
  const QStringList times = QStringList() << "171323" << "171323" << "171523.5" << "171938.915";
  for(int k = 0; k < 4; k++)
  {
    const int n = entryOf[k];
    const QJsonObject slice = written.at(3 - k).toObject();
    QVERIFY(std::fabs(slice.value("ImagePositionPatient").toArray().at(2).toDouble() - (highest - k * 2.027)) < 1e-6);
    QCOMPARE(slice.value("ActualFrameDuration").toDouble(), std::floor(duration[n] * 1000.0 + 0.5));
    QVERIFY(std::fabs(slice.value("FrameReferenceTime").toDouble() - (start[n] + duration[n] / 2.0) * 1000.0) < 1e-6);
    QCOMPARE(slice.value("DecayFactor").toDouble(), decay[n]);
    QCOMPARE(slice.value("ScatterFractionFactor").toDouble(), scatter[n]);
    QCOMPARE(slice.value("DICOM").toObject().value("AcquisitionTime").toString(), times.at(n));
  }
  // scan direction "out": the plane with the highest z was acquired last
  if(zStep > 0.0)
  {
    QCOMPARE(written.at(3).toObject().value("DecayFactor").toDouble(), 1.04359);
    QCOMPARE(written.at(3).toObject().value("DICOM").toObject().value("AcquisitionTime").toString(), QString("171938.915"));
    QCOMPARE(written.at(0).toObject().value("DecayFactor").toDouble(), 1.00311);
    QCOMPARE(written.at(0).toObject().value("DICOM").toObject().value("AcquisitionTime").toString(), QString("171323"));
  }
  QVERIFY(series->readAttributes(attributes));
  QCOMPARE(attributes.value("AcquisitionDateTime").toString(), QString("2026-03-10T17:13:23Z"));
  QCOMPARE(attributes.value("DecayCorrection").toString(), QString("START"));
}

//-----------------------------------------------------------------------------------------
// Siemens (e7_tools), a frame of an acquisition with continuous bed motion during which
// only a part of the planes was in the field of view: the entries of the other planes
// have the duration 0, and values that are not those of a plane (decay correction factor
// 1, start at the end of the frame, a scatter fraction of 0 or another value). Found with
// a frame of 30 s of a scan of 583 planes, 121 of which were acquired in it.
// The planes that were acquired have their values as in siemensBedMotion(); the other
// ones have the position only in their slice object, and the values of the frame in a
// DICOM series written of the image (docs/interfile.md). The frame has a DecayFactor and
// a ScatterFractionFactor if all planes that were acquired have the same.
// A slice that starts with the frame has the Acquisition Time of the series, also if its
// duration has more digits than milliseconds (59.0858 s).

void TestInterfileFile::siemensBedMotionFrame_data()
{
  QTest::addColumn<double>("zStep");         // of the z of the image info from entry to entry
  QTest::addColumn<bool>("sameFactors");     // the planes that were acquired have the same factors
  QTest::newRow("scan direction in") << -2.027 << false;
  QTest::newRow("scan direction out") << 2.027 << false;
  QTest::newRow("same factors") << 2.027 << true;
}

void TestInterfileFile::siemensBedMotionFrame()
{
  QFETCH(double, zStep);
  QFETCH(bool, sameFactors);

  // decay correction factor, scatter fraction, start (s) and duration (s) of the entries
  // 1 to 4: the planes of the last two entries were not acquired
  const double decay[4] = { 1.00311, sameFactors ? 1.00311 : 1.00523, 1.0, 1.0 };
  const double scatter[4] = { 25.6481, sameFactors ? 25.6481 : 27.1054, 41.581, 0.0 };
  const double start[4] = { 0.0, 12.25, 29.998, 29.998 };
  const double duration[4] = { 59.0858, 17.75, 0.0, 0.0 };
  const double milliseconds[2] = { 59086.0, 17750.0 };
  const QStringList times = QStringList() << "171323" << "171335.25";
  QStringList info;
  for(int n = 0; n < 4; n++)
    info << QString("%1,%2,%3,%4").arg(decay[n], 0, 'g', 10).arg(scatter[n], 0, 'g', 10).arg(start[n], 0, 'g', 10)
                                  .arg(duration[n], 0, 'g', 10);

  const QString tag = QString(QTest::currentDataTag()).replace(' ', '_');
  const QString source = writeSiemensImage(m_tmp.path(), "bed-motion-frame-" + tag, QByteArray(LanthanumKeys),
                                           QByteArray(ReferenceTimeKeys) + "horizontal bed translation:=continuous\r\n",
                                           info, "Bq/ml", zStep);
  QVERIFY(source.isEmpty() == false);

  QScopedPointer<CMedIOData> file(openFile(source));
  QVERIFY(file.isNull() == false);
  CMedIOVolume v;
  QVERIFY(file->readVolume(v, 1));
  QCOMPARE(v.dimension(2), 4);

  // the entry of every plane: the one with its minimum (6 p + 1 for the entry of plane p,
  // see writeSiemensImage(); the planes are from the highest to the lowest z)
  int entryOf[4];
  for(int k = 0; k < 4; k++)
  {
    double minimum = v.value(k * 6);
    for(int i = 0; i < 6; i++)
      minimum = qMin(minimum, v.value(k * 6 + i));
    QCOMPARE(minimum, 6.0 * k + 1.0);
    entryOf[k] = (zStep < 0.0) ? k : 3 - k;
  }

  // the frame: its own duration, and the factors all planes have that were acquired
  QCOMPARE(v.frameDuration(), 900.0);
  QCOMPARE(v.attributes().value("ActualFrameDuration").toDouble(), 900000.0);
  QCOMPARE(v.attributes().contains("DecayFactor"), sameFactors);
  QCOMPARE(v.attributes().contains("ScatterFractionFactor"), sameFactors);
  if(sameFactors)
  {
    QCOMPARE(v.attributes().value("DecayFactor").toDouble(), 1.00311);
    QCOMPARE(v.attributes().value("ScatterFractionFactor").toDouble(), 25.6481);
  }

  const QJsonArray slices = v.attributes().value("Slices").toArray();
  QCOMPARE(slices.size(), 4);
  const double highest = (zStep < 0.0) ? -844.986 : -844.986 + 3 * 2.027;
  for(int k = 0; k < 4; k++)
  {
    const int n = entryOf[k];
    const QJsonObject slice = slices.at(k).toObject();
    QVERIFY(std::fabs(slice.value("ImagePositionPatient").toArray().at(2).toDouble() - (highest - k * 2.027)) < 1e-6);
    if(n >= 2)
    {
      // not acquired: the position only (not the factor 1 or the scatter fraction of its entry)
      QCOMPARE(slice.keys(), QStringList() << "ImagePositionPatient");
      continue;
    }
    QCOMPARE(slice.value("ActualFrameDuration").toDouble(), milliseconds[n]);
    QCOMPARE(slice.value("FrameReferenceTime").toDouble(), start[n] * 1000.0 + milliseconds[n] / 2.0);
    QCOMPARE(slice.contains("DecayFactor"), sameFactors == false);
    QCOMPARE(slice.contains("ScatterFractionFactor"), sameFactors == false);
    if(sameFactors == false)
    {
      QCOMPARE(slice.value("DecayFactor").toDouble(), decay[n]);
      QCOMPARE(slice.value("ScatterFractionFactor").toDouble(), scatter[n]);
    }
  }

  // A DICOM series of the image, also from the series and from a NIfTI file of it: the
  // slices that were acquired with their values, the other ones with those of the frame
  // (its duration, the start of the series, and the Decay Factor of the frame: the one
  // of the planes, or the one of a decay correction to the start of the series)
  const double x = std::log(2.0) / 14083.2 * 900.0;
  const double frameDecay = sameFactors ? 1.00311 : x / (1.0 - std::exp(-x));
  const QString seriesName = m_tmp.filePath("bed-motion-frame-" + tag + "-dicom");
  const QString againName = m_tmp.filePath("bed-motion-frame-" + tag + "-dicom-again");
  const QString niftiName = m_tmp.filePath("bed-motion-frame-" + tag + ".nii");
  const QString throughName = m_tmp.filePath("bed-motion-frame-" + tag + "-dicom-nifti");
  QVERIFY(convertFile(source, seriesName, CMedIOData::DICOM));
  QVERIFY(convertFile(seriesName, againName, CMedIOData::DICOM));
  QVERIFY(convertFile(seriesName, niftiName, CMedIOData::NIFTI));
  QVERIFY(convertFile(niftiName, throughName, CMedIOData::DICOM));
  foreach(const QString& name, QStringList() << seriesName << againName << throughName)
  {
    QScopedPointer<CMedIOData> series(openFile(name));
    QVERIFY2(series.isNull() == false, qPrintable(name));
    CMedIOVolume w;
    QVERIFY(series->readVolume(w, 1));
    QCOMPARE(w.frameStart(), 0.0);
    QCOMPARE(w.frameDuration(), 900.0);
    const QJsonArray written = w.attributes().value("Slices").toArray();
    QCOMPARE(written.size(), 4);
    for(int k = 0; k < 4; k++)
    {
      // (the slices of a series are from the lowest z)
      const int n = entryOf[k];
      const QJsonObject slice = written.at(3 - k).toObject();
      const bool acquired = (n < 2);
      QVERIFY2(std::fabs(slice.value("ImagePositionPatient").toArray().at(2).toDouble() - (highest - k * 2.027)) < 1e-4,
               qPrintable(name));
      QCOMPARE(slice.value("ActualFrameDuration").toDouble(), acquired ? milliseconds[n] : 900000.0);
      QCOMPARE(slice.value("DICOM").toObject().value("AcquisitionTime").toString(), acquired ? times.at(n) : QString("171323"));
      if(acquired)
        QCOMPARE(slice.value("FrameReferenceTime").toDouble(), start[n] * 1000.0 + milliseconds[n] / 2.0);
      // the factors: of the slice, or of all slices (then they are those of the frame)
      const QJsonValue decayFactor = sameFactors ? w.attributes().value("DecayFactor") : slice.value("DecayFactor");
      QVERIFY2(std::fabs(decayFactor.toDouble() - (acquired ? decay[n] : frameDecay)) < 1e-9, qPrintable(name));
      if(sameFactors)
        QCOMPARE(w.attributes().value("ScatterFractionFactor").toDouble(), 25.6481);
      else
      {
        QCOMPARE(slice.contains("ScatterFractionFactor"), acquired);
        if(acquired)
          QCOMPARE(slice.value("ScatterFractionFactor").toDouble(), scatter[n]);
      }
    }
  }
}

//-----------------------------------------------------------------------------------------
// Siemens (e7_tools): image info the slices cannot be made of. The slices are not given
// then, and InterfileMapping::sliceAttributes() says so (CInterfileFile logs a warning)
// if the header has image info: an entry that is missing or cannot be read. Planes that
// do not differ are no such case.

void TestInterfileFile::siemensImageInfoNotUsable_data()
{
  QTest::addColumn<QStringList>("info");
  QTest::addColumn<bool>("remove");       // the last entry is removed from the header
  QTest::addColumn<bool>("unusable");

  const QStringList differing = QStringList() << "1.00311,25.6481,0.0,59.085" << "1.00523,25.6481,0.0,99.145"
                                              << "1.01911,27.1054,120.5,118.935" << "1.04359,24.9,375.915,59.085";
  QStringList broken = differing;
  QTest::newRow("planes with values of their own") << differing << false << false;
  broken[2] = "-";                                         // (an entry that ends before these values)
  QTest::newRow("short entry") << broken << false << true;
  broken[2] = "1.01911,27.1054,start,118.935";
  QTest::newRow("start is no number") << broken << false << true;
  broken[2] = "1.01911,27.1054,120.5,-1";
  QTest::newRow("negative duration") << broken << false << true;
  QTest::newRow("entry missing") << differing << true << true;
  const QStringList same = QStringList() << "1.02231" << "1.02231" << "1.02231" << "1.02231";
  QTest::newRow("planes that do not differ") << same << false << false;
  QTest::newRow("no image info") << QStringList() << false << false;
}

void TestInterfileFile::siemensImageInfoNotUsable()
{
  QFETCH(QStringList, info);
  QFETCH(bool, remove);
  QFETCH(bool, unusable);

  const QString tag = QString(QTest::currentDataTag()).replace(' ', '_');
  const QString source = writeSiemensImage(m_tmp.path(), "info-" + tag, QByteArray(LanthanumKeys), QByteArray(ReferenceTimeKeys),
                                           info, "Bq/ml", 2.027);
  QVERIFY(source.isEmpty() == false);
  const QString headerName = QString(source).replace(".mhdr", "_000_000.v.hdr");
  if(remove)
  {
    QFile header(headerName);
    QVERIFY(header.open(QIODevice::ReadOnly));
    QByteArray text = header.readAll();
    header.close();
    const int entry = text.indexOf("%image info[4]");
    QVERIFY(entry > 0);
    text.truncate(entry);
    QVERIFY(header.open(QIODevice::WriteOnly) && header.write(text) == text.size());
  }

  // what the mapping says about the header, for planes of 2.027 mm from the highest z
  CInterfileKeys keys;
  QVERIFY(keys.read(headerName));
  const double affine[3][4] = { { 4.07283, 0.0, 0.0, -362.166 }, { 0.0, 4.07283, 0.0, -546.248 },
                                { 0.0, 0.0, -2.027, -844.986 + 3 * 2.027 } };
  bool unassigned = false;
  const QJsonArray slices = InterfileMapping::sliceAttributes(keys, 0, keys.count(), 0.0, affine, 4, &unassigned);
  QCOMPARE(unassigned, unusable);
  const bool given = (QByteArray(QTest::currentDataTag()) == "planes with values of their own");
  QCOMPARE(slices.size(), given ? 4 : 0);

  // the image is read without them
  QScopedPointer<CMedIOData> file(openFile(source));
  if(file.isNull())
  {
    // (the geometry of the planes needs the entries as well)
    QVERIFY(unusable);
    return;
  }
  CMedIOVolume v;
  QVERIFY(file->readVolume(v, 1));
  QCOMPARE(v.attributes().contains("Slices"), given);
}

//-----------------------------------------------------------------------------------------
// the radionuclide and the decay correction factor of a Siemens image in the other
// formats: ECAT7 (isotope name of the main header, decay correction factor of the sub
// headers), NIfTI (JSON header extension: TracerRadionuclide of BIDS, DecayFactor of the
// frames) and Interfile ("radionuclide name[1]" as STIR writes it); from ECAT7 on into
// Interfile and NIfTI.
// Expected values: the La-133 image of siemensRadionuclide() and the DICOM series of the
// test dataset (DecayFactor 1.00316 and 1.00952, see attributes()).

void TestInterfileFile::radionuclideToOtherFormats_data()
{
  QTest::addColumn<QString>("source");
  QTest::addColumn<QString>("isotope");
  QTest::addColumn<QString>("meaning");
  QTest::addColumn<QString>("tracerRadionuclide");
  QTest::addColumn<QList<double> >("decayFactors");

  QTest::newRow("La-133") << QString() << "La-133" << "^133^Lanthanum" << "La133" << (QList<double>() << 1.02231);
  QTest::newRow("no isotope, no decay correction") << QString() << "" << "" << "" << (QList<double>() << 0.0);
  const QString dynamic = medioTestDataDir() + "/interfile/pet-bladder-dynamic.siemens/pet-bladder-dynamic.mhdr";
  if(QFileInfo::exists(dynamic))
    QTest::newRow("pet-bladder-dynamic") << dynamic << "F-18" << "^18^Fluorine" << "F18"
                                         << (QList<double>() << 1.00316 << 1.00952);
}

// converts a file with the format independent API (main header, volumes with their attributes)
static bool convertFile(const QString& sourceName, const QString& targetName, CMedIOData::Format format)
{
  QScopedPointer<CMedIOData> source(CMedIODataFactory::create(sourceName));
  QScopedPointer<CMedIOData> target(CMedIODataFactory::createForWriting(targetName, format));
  if(source.isNull() || target.isNull() || source->open(QIODevice::ReadOnly) == false)
    return false;

  CMedIOHeader* header = NULL;
  if(source->readMainHeader(header, format) == false)
    return false;
  QScopedPointer<CMedIOHeader> mainHeader(header);
  if(target->open(QIODevice::WriteOnly) == false || target->writeMainHeader(*mainHeader) == false)
    return false;

  const QList<short> numbers = source->frameNumbers();
  for(int f = 0; f < numbers.size(); f++)
  {
    CMedIOVolume v;
    if(source->readVolume(v, numbers.at(f)) == false || target->writeVolume(v, short(f + 1)) == false)
      return false;
  }
  target->close();
  return true;
}

void TestInterfileFile::radionuclideToOtherFormats()
{
  QFETCH(QString, source);
  QFETCH(QString, isotope);
  QFETCH(QString, meaning);
  QFETCH(QString, tracerRadionuclide);
  QFETCH(QList<double>, decayFactors);

  const QString tag = QString(QTest::currentDataTag()).replace(' ', '_').replace(',', "");
  if(source.isEmpty())
  {
    const bool none = isotope.isEmpty();
    source = writeSiemensImage(m_tmp.path(), "formats-" + tag, none ? QByteArray("isotope name:=\r\n") : QByteArray(LanthanumKeys),
                               none ? QByteArray() : QByteArray(ReferenceTimeKeys),
                               QStringList() << (none ? "1" : "1.02231") << (none ? "1" : "1.02231")
                                             << (none ? "1" : "1.02231") << (none ? "1" : "1.02231"));
    QVERIFY(source.isEmpty() == false);
  }
  const QJsonValue code = meaning.isEmpty() ? QJsonValue(QJsonValue::Undefined)
                                            : QJsonValue(QJsonObject{{"CodeMeaning", meaning}});

  // the radionuclide and the decay correction factors of a file
  const auto check = [&](const QString& name, bool frameAttributes) {
    QScopedPointer<CMedIOData> file(openFile(name));
    QVERIFY2(file.isNull() == false, qPrintable(name));
    QJsonObject attributes;
    QVERIFY(file->readAttributes(attributes));
    QVERIFY2(attributes.value("RadionuclideCodeSequence") == code, qPrintable(name));
    QCOMPARE(file->frameNumbers().size(), decayFactors.size());
    const QJsonArray frames = attributes.value("Frames").toArray();
    for(int f = 0; frameAttributes && f < decayFactors.size(); f++)
    {
      const QJsonObject frame = frames.at(f).toObject();
      if(decayFactors.at(f) == 0.0)
        QVERIFY2(frame.contains("DecayFactor") == false, qPrintable(name));
      else   // ECAT7 stores a float
        QVERIFY2(std::fabs(frame.value("DecayFactor").toDouble() - decayFactors.at(f)) < 1e-6, qPrintable(name));
    }
  };

  // ECAT7
  const QString ecatName = m_tmp.filePath("formats-" + tag + ".v");
  QVERIFY(convertFile(source, ecatName, CMedIOData::ECAT));
  check(ecatName, true);
  if(QTest::currentTestFailed())
    return;
  {
    QScopedPointer<CMedIOData> ecat(openFile(ecatName));
    QVERIFY(ecat.isNull() == false);
    QJsonObject attributes;
    QVERIFY(ecat->readAttributes(attributes));
    QCOMPARE(attributes.value("ECAT7").toObject().value("Isotope_Name").toString(), isotope);
    const QJsonArray frames = attributes.value("Frames").toArray();
    QCOMPARE(frames.size(), decayFactors.size());
    for(int f = 0; f < decayFactors.size(); f++)
      QCOMPARE(float(frames.at(f).toObject().value("ECAT7").toObject().value("Decay_Corr_Fctr").toDouble()),
               float(decayFactors.at(f)));
  }

  // NIfTI, from the Interfile image and from the ECAT7 file: the attributes and the keys of BIDS
  foreach(const QString& from, QStringList() << source << ecatName)
  {
    const QString niftiName = m_tmp.filePath("formats-" + tag + (from == source ? "-interfile.nii" : "-ecat.nii"));
    QVERIFY(convertFile(from, niftiName, CMedIOData::NIFTI));
    check(niftiName, true);
    if(QTest::currentTestFailed())
      return;

    // the JSON header extension follows the header of 348 bytes: 4 bytes, size, code (6)
    QFile nifti(niftiName);
    QVERIFY(nifti.open(QIODevice::ReadOnly));
    const QByteArray bytes = nifti.readAll();
    QVERIFY(bytes.size() > 360);
    const qint32 size = qFromLittleEndian<qint32>(bytes.constData() + 352);
    const qint32 extensionCode = qFromLittleEndian<qint32>(bytes.constData() + 356);
    QCOMPARE(extensionCode, 6);
    QByteArray text = bytes.mid(360, size - 8);
    while(text.endsWith('\0'))
      text.chop(1);
    const QJsonObject json = QJsonDocument::fromJson(text).object();
    QVERIFY(json.isEmpty() == false);
    QCOMPARE(json.contains("TracerRadionuclide"), tracerRadionuclide.isEmpty() == false);
    QCOMPARE(json.value("TracerRadionuclide").toString(), tracerRadionuclide);
  }

  // Interfile, from the Interfile image and from the ECAT7 file: the name of the isotope;
  // the header of all frames has no key for the decay correction factors
  foreach(const QString& from, QStringList() << source << ecatName)
  {
    const QString interfileName = m_tmp.filePath("formats-" + tag + (from == source ? "-interfile.hv" : "-ecat.hv"));
    QVERIFY(convertFile(from, interfileName, CMedIOData::Interfile));
    check(interfileName, false);
    if(QTest::currentTestFailed())
      return;

    QFile header(interfileName);
    QVERIFY(header.open(QIODevice::ReadOnly));
    const QList<QByteArray> lines = header.readAll().split('\n');
    QStringList names;
    foreach(const QByteArray& line, lines)
    {
      if(line.trimmed().startsWith("radionuclide name") || line.trimmed().startsWith("isotope name"))
        names << QString::fromLatin1(line.trimmed());
    }
    QCOMPARE(names, isotope.isEmpty() ? QStringList() : (QStringList() << "radionuclide name[1] := " + isotope));
  }
}

//-----------------------------------------------------------------------------------------
// ECAT7 files of Interfile images: the fields the attributes and the volume give.
// - Distance_Scanned (main header, cm) is the axial length of the image: planes x
//   distance of the planes,
// - Calibration_Units (main header) is 1 (calibrated) for an activity concentration and
//   0 for other units, e.g. the 1/cm of an attenuation map,
// - Recon_Type (image sub header) is the type the method of reconstruction names:
//   7 (BasicOsem) for the iterative methods of e7_tools. The header of an attenuation
//   map of e7_tools names "UW-OSEM" as well, although it is made from the CT.
// Expected values: by hand from the values of the headers (4 planes of 2.027 mm; the
// test dataset has 159 planes of 1.64557 mm, Bq/ml and TOF-PSF-OP-OSEM).

void TestInterfileFile::ecatFields_data()
{
  QTest::addColumn<QString>("source");
  QTest::addColumn<QByteArray>("units");
  QTest::addColumn<QByteArray>("method");
  QTest::addColumn<double>("distanceScanned");
  QTest::addColumn<int>("calibrationUnits");
  QTest::addColumn<int>("reconType");
  QTest::addColumn<int>("acquisitionType");

  // (one frame: a static emission image, the attenuation map a transmission image)
  QTest::newRow("OSEM image") << QString() << QByteArray("Bq/ml") << QByteArray("TOF-PSF-OP-OSEM") << 0.8108 << 1 << 7 << 3;
  QTest::newRow("attenuation map") << QString() << QByteArray("1/cm") << QByteArray("UW-OSEM") << 0.8108 << 0 << 7 << 2;
  // (an image without attenuation correction, in values proportional to counts per second, and counts)
  QTest::newRow("PROPCPS") << QString() << QByteArray("PROPCPS") << QByteArray("TOF-PSF-OP-OSEM") << 0.8108 << 0 << 7 << 3;
  QTest::newRow("CNTS") << QString() << QByteArray("CNTS") << QByteArray("TOF-PSF-OP-OSEM") << 0.8108 << 0 << 7 << 3;
  QTest::newRow("FORE+FBP") << QString() << QByteArray("Bq/ml") << QByteArray("FORE+FBP") << 0.8108 << 1 << 6 << 3;
  QTest::newRow("no method, no units") << QString() << QByteArray() << QByteArray() << 0.8108 << 0 << 0 << 3;
  QTest::newRow("unknown method") << QString() << QByteArray("Bq/ml") << QByteArray("SYSTEM-DEMO") << 0.8108 << 1 << 0 << 3;
  const QString dynamic = medioTestDataDir() + "/interfile/pet-bladder-dynamic.siemens/pet-bladder-dynamic.mhdr";
  if(QFileInfo::exists(dynamic))
    QTest::newRow("pet-bladder-dynamic") << dynamic << QByteArray() << QByteArray() << 159 * 0.164557 << 1 << 7 << 4;
}

void TestInterfileFile::ecatFields()
{
  QFETCH(QString, source);
  QFETCH(QByteArray, units);
  QFETCH(QByteArray, method);
  QFETCH(double, distanceScanned);
  QFETCH(int, calibrationUnits);
  QFETCH(int, reconType);
  QFETCH(int, acquisitionType);

  const QString tag = QString(QTest::currentDataTag()).replace(' ', '_').replace(',', "").replace('+', '_');
  if(source.isEmpty())
  {
    source = writeSiemensImage(m_tmp.path(), "ecat-" + tag, QByteArray(LanthanumKeys),
                               method.isEmpty() ? QByteArray() : "method of reconstruction:=" + method + "\r\n",
                               QStringList(), units);
    QVERIFY(source.isEmpty() == false);
  }

  const QString ecatName = m_tmp.filePath("ecat-" + tag + ".v");
  QVERIFY(convertFile(source, ecatName, CMedIOData::ECAT));

  QScopedPointer<CMedIOData> ecat(openFile(ecatName));
  QVERIFY(ecat.isNull() == false);
  QJsonObject attributes;
  QVERIFY(ecat->readAttributes(attributes));
  const QJsonObject main = attributes.value("ECAT7").toObject();
  QVERIFY2(std::fabs(main.value("Distance_Scanned").toDouble() - distanceScanned) < 1e-5,
           qPrintable(QString::number(main.value("Distance_Scanned").toDouble())));
  QCOMPARE(main.value("Calibration_Units").toInt(-1), calibrationUnits);
  QCOMPARE(main.value("Acquisition_Type").toInt(-1), acquisitionType);
  const QJsonArray frames = attributes.value("Frames").toArray();
  QVERIFY(frames.isEmpty() == false);
  for(int f = 0; f < frames.size(); f++)
    QCOMPARE(frames.at(f).toObject().value("ECAT7").toObject().value("Recon_Type").toInt(-1), reconType);

  // the units of the file are those of the image
  QJsonObject sourceAttributes;
  QScopedPointer<CMedIOData> image(openFile(source));
  QVERIFY(image.isNull() == false);
  QVERIFY(image->readAttributes(sourceAttributes));
  QCOMPARE(attributes.value("Units"), sourceAttributes.value("Units"));
  if(units == "1/cm" || units == "Bq/ml")
    QCOMPARE(sourceAttributes.value("Units").toString(), QString(units == "1/cm" ? "1CM" : "BQML"));
  if(units == "PROPCPS" || units == "CNTS")
    QCOMPARE(sourceAttributes.value("Units").toString(), QString::fromLatin1(units));

  // ... and those of an Interfile image written from the file
  const QString interfileName = m_tmp.filePath("ecat-" + tag + "-interfile.hv");
  QVERIFY(convertFile(ecatName, interfileName, CMedIOData::Interfile));
  QScopedPointer<CMedIOData> interfile(openFile(interfileName));
  QVERIFY(interfile.isNull() == false);
  QJsonObject interfileAttributes;
  QVERIFY(interfile->readAttributes(interfileAttributes));
  QCOMPARE(interfileAttributes.value("Units"), sourceAttributes.value("Units"));
  if(units == "1/cm") {
    QFile written(interfileName);
    QVERIFY(written.open(QIODevice::ReadOnly));
    QVERIFY(written.readAll().contains("1/cm"));
  }

  // through a NIfTI file, with CNIFTIConverter: the same fields
  const QString niftiName = m_tmp.filePath("ecat-" + tag + ".nii");
  const QString convertedName = m_tmp.filePath("ecat-" + tag + "-nifti.v");
  QVERIFY(convertFile(source, niftiName, CMedIOData::NIFTI));
  QString error;
  QVERIFY2(CNIFTIConverter::niftiToEcat(niftiName, convertedName, &error), qPrintable(error));
  QScopedPointer<CMedIOData> converted(openFile(convertedName));
  QVERIFY(converted.isNull() == false);
  QJsonObject convertedAttributes;
  QVERIFY(converted->readAttributes(convertedAttributes));
  const QJsonObject convertedMain = convertedAttributes.value("ECAT7").toObject();
  QVERIFY(std::fabs(convertedMain.value("Distance_Scanned").toDouble() - distanceScanned) < 1e-5);
  QCOMPARE(convertedMain.value("Calibration_Units").toInt(-1), calibrationUnits);
  QCOMPARE(convertedMain.value("Acquisition_Type").toInt(-1), acquisitionType);
  const QJsonArray convertedFrames = convertedAttributes.value("Frames").toArray();
  QCOMPARE(convertedFrames.size(), frames.size());
  for(int f = 0; f < convertedFrames.size(); f++)
    QCOMPARE(convertedFrames.at(f).toObject().value("ECAT7").toObject().value("Recon_Type").toInt(-1), reconType);

  // ECAT7 -> ECAT7: the fields of the file are kept
  const QString copyName = m_tmp.filePath("ecat-" + tag + "-copy.v");
  QVERIFY(convertFile(ecatName, copyName, CMedIOData::ECAT));
  QScopedPointer<CMedIOData> copy(openFile(copyName));
  QVERIFY(copy.isNull() == false);
  QJsonObject copied;
  QVERIFY(copy->readAttributes(copied));
  QCOMPARE(copied.value("ECAT7").toObject(), main);
  QCOMPARE(copied.value("Frames").toArray(), frames);
}

//-----------------------------------------------------------------------------------------
// Chains of conversions between ECAT7, NIfTI and Interfile (.hv as libmedio writes it),
// frame by frame: a Siemens image into each of the three, then each of them into each
// other format and back. The attributes of the frames survive (the .hv headers have
// keys for them), the ECAT7 files keep their fields, and no file gets values nobody
// gave: no serial number, study description, energy window or scanner model of the
// defaults of a new ECAT7 header.

void TestInterfileFile::metadataChains_data()
{
  QTest::addColumn<QString>("source");
  QTest::addColumn<QByteArray>("units");
  QTest::addColumn<QList<double> >("decayFactors");
  QTest::addColumn<int>("reconType");
  QTest::addColumn<double>("diameter");   // mm, 0: none ("%reconstruction diameter (mm):=0.0"), < 0: the one of the dataset
  QTest::addColumn<double>("width");      // of the image, mm

  QTest::newRow("static") << QString() << QByteArray("Bq/ml") << (QList<double>() << 1.02231) << 7 << 7.5 << 2 * 4.07283;
  QTest::newRow("attenuation map") << QString() << QByteArray("1/cm") << QList<double>() << 7 << 0.0 << 2 * 4.07283;
  const QString dynamic = medioTestDataDir() + "/interfile/pet-bladder-dynamic.siemens/pet-bladder-dynamic.mhdr";
  if(QFileInfo::exists(dynamic))
    QTest::newRow("pet-bladder-dynamic") << dynamic << QByteArray() << (QList<double>() << 1.00316 << 1.00952) << 7
                                         << -1.0 << -1.0;
}

static QJsonObject attributesOfFile(const QString& name)
{
  QJsonObject attributes;
  QScopedPointer<CMedIOData> file(openFile(name));
  if(file.isNull() || file->readAttributes(attributes) == false)
    return QJsonObject();
  return attributes;
}

void TestInterfileFile::metadataChains()
{
  QFETCH(QString, source);
  QFETCH(QByteArray, units);
  QFETCH(QList<double>, decayFactors);
  QFETCH(int, reconType);
  QFETCH(double, diameter);
  QFETCH(double, width);

  const QString tag = QString(QTest::currentDataTag()).replace(' ', '_');
  if(source.isEmpty())
  {
    const bool map = (units == "1/cm");
    QByteArray keys = map ? QByteArray("method of reconstruction:=UW-OSEM\r\n")
                          : QByteArray(ReferenceTimeKeys) + "method of reconstruction:=TOF-PSF-OP-OSEM\r\n";
    // (an attenuation map has the diameter 0, which is none)
    keys += "%reconstruction diameter (mm):=" + QByteArray::number(diameter, 'f', 1) + "\r\n";
    source = writeSiemensImage(m_tmp.path(), "chain-" + tag, map ? QByteArray("isotope name:=\r\n") : QByteArray(LanthanumKeys),
                               keys, map ? (QStringList() << "1" << "1" << "1" << "1")
                                         : (QStringList() << "1.02231" << "1.02231" << "1.02231" << "1.02231"), units);
    QVERIFY(source.isEmpty() == false);
  }

  const QJsonObject original = attributesOfFile(source);
  QVERIFY(original.isEmpty() == false);
  const int frameCount = original.value("Frames").toArray().size();
  QVERIFY(frameCount > 0);
  QCOMPARE(original.contains("DecayCorrectionDateTime"), decayFactors.isEmpty() == false);
  if(diameter > 0.0)
    QCOMPARE(original.value("ReconstructionDiameter").toDouble(), diameter);
  else if(diameter < 0.0)
    diameter = original.value("ReconstructionDiameter").toDouble();
  else
    QVERIFY(original.contains("ReconstructionDiameter") == false);
  QVERIFY(original.contains("DeviceSerialNumber") == false && original.contains("StudyDescription") == false);

  static const struct { const char* name; const char* suffix; CMedIOData::Format format; } formats[] = {
    { "ecat", ".v", CMedIOData::ECAT }, { "nifti", ".nii", CMedIOData::NIFTI }, { "hv", ".hv", CMedIOData::Interfile },
  };

  // every file of the chains: name, format, how it was made, whether its format was
  // an Interfile header (.hv) somewhere on the way
  struct Made { QString name; int format; QString chain; };
  QList<Made> files;
  QString first[3];
  for(int a = 0; a < 3; a++)
  {
    first[a] = m_tmp.filePath(QString("chain-%1-%2%3").arg(tag, formats[a].name, formats[a].suffix));
    QVERIFY2(convertFile(source, first[a], formats[a].format), formats[a].name);
    const Made made = { first[a], a, QString("source -> %1").arg(formats[a].name) };
    files << made;
  }
  for(int a = 0; a < 3; a++)
  {
    for(int b = 0; b < 3; b++)
    {
      if(a == b)
        continue;
      const QString chain = QString("%1 -> %2").arg(formats[a].name, formats[b].name);
      const QString there = m_tmp.filePath(QString("chain-%1-%2-%3%4").arg(tag, formats[a].name, formats[b].name, formats[b].suffix));
      const QString back = m_tmp.filePath(QString("chain-%1-%2-%3-back%4").arg(tag, formats[a].name, formats[b].name, formats[a].suffix));
      QVERIFY2(convertFile(first[a], there, formats[b].format), qPrintable(chain));
      QVERIFY2(convertFile(there, back, formats[a].format), qPrintable(chain));
      const Made madeThere = { there, b, chain };
      const Made madeBack = { back, a, chain + " -> " + formats[a].name };
      files << madeThere << madeBack;
    }
  }

  const QJsonObject firstEcat = attributesOfFile(first[0]);
  foreach(const Made& made, files)
  {
    const QByteArray chain = made.chain.toLatin1();
    const QJsonObject attributes = attributesOfFile(made.name);
    QVERIFY2(attributes.isEmpty() == false, chain.constData());

    // the decay correction factors of the frames
    const QJsonArray frames = attributes.value("Frames").toArray();
    QVERIFY2(frames.size() == frameCount, chain.constData());
    for(int f = 0; f < frameCount; f++)
    {
      const QJsonObject frame = frames.at(f).toObject();
      if(decayFactors.isEmpty())
        QVERIFY2(frame.contains("DecayFactor") == false, chain.constData());
      else
        QVERIFY2(std::fabs(frame.value("DecayFactor").toDouble() - decayFactors.at(f)) < 1e-6, chain.constData());
      QVERIFY2(frame.value("ActualFrameDuration") == original.value("Frames").toArray().at(f).toObject().value("ActualFrameDuration"),
               chain.constData());
    }

    // nothing the source does not give
    QVERIFY2(attributes.contains("DeviceSerialNumber") == false, chain.constData());
    QVERIFY2(attributes.contains("StudyDescription") == false, chain.constData());
    foreach(const QString& key, QStringList() << "EnergyWindowLowerLimit" << "EnergyWindowUpperLimit" << "ManufacturerModelName"
                                              << "RadionuclidePositronFraction" << "Radiopharmaceutical" << "Units"
                                              << "RadionuclideCodeSequence" << "RadionuclideHalfLife")
    {
      if(original.contains(key) == false)
        QVERIFY2(attributes.contains(key) == false, (chain + ": " + key.toLatin1()).constData());
      else if(original.value(key).isDouble())
        QVERIFY2(std::fabs(attributes.value(key).toDouble() - original.value(key).toDouble()) <=
                 1e-6 * std::fabs(original.value(key).toDouble()), (chain + ": " + key.toLatin1()).constData());
      else
        QVERIFY2(attributes.value(key) == original.value(key), (chain + ": " + key.toLatin1()).constData());
    }

    // the diameter of the reconstruction, in every format (ECAT7: the transaxial field of
    // view divided by the zoom of the frames)
    if(diameter > 0.0)
      QVERIFY2(std::fabs(attributes.value("ReconstructionDiameter").toDouble() - diameter) <= 1e-5 * diameter, chain.constData());
    else
      QVERIFY2(attributes.contains("ReconstructionDiameter") == false, chain.constData());

    // the reference time of the decay correction: kept by NIfTI and .hv files (ECAT7
    // files have no field for it)
    if(made.chain.contains("ecat") == false)
      QVERIFY2(attributes.value("DecayCorrectionDateTime") == original.value("DecayCorrectionDateTime"), chain.constData());

    if(made.format == 0)
    {
      // ECAT7: the fields of the first file, whatever the way was
      const QJsonObject main = attributes.value("ECAT7").toObject();
      const QJsonObject expected = firstEcat.value("ECAT7").toObject();
      foreach(const QString& key, main.keys())
      {
        // (numbers: the float32 values of a NIfTI header on the way)
        if(main.value(key).isDouble() && expected.value(key).isDouble())
          QVERIFY2(std::fabs(main.value(key).toDouble() - expected.value(key).toDouble()) <=
                   1e-5 * std::fabs(expected.value(key).toDouble()), (chain + ": " + key.toLatin1()).constData());
        else
          QVERIFY2(main.value(key) == expected.value(key), (chain + ": " + key.toLatin1()).constData());
      }
      QVERIFY2(main.value("Serial_Number").toString().isEmpty(), chain.constData());
      QVERIFY2(main.value("Study_Description").toString().isEmpty(), chain.constData());
      QVERIFY2(main.value("Original_File_Name").toString().isEmpty(), chain.constData());
      if(original.contains("EnergyWindowLowerLimit") == false)
        QVERIFY2(main.value("Lwr_True_Thres").toInt(-1) == 0 && main.value("Upr_True_Thres").toInt(-1) == 0, chain.constData());

      // the transaxial field of view: the diameter of the reconstruction (the zoom of
      // the frames is 1), on every way, or the width of the image if there is none
      const double fov = main.value("Transaxial_FOV").toDouble() * 10.0;
      if(diameter > 0.0)
        QVERIFY2(std::fabs(fov - diameter) < 1e-5 * diameter, chain.constData());
      else if(width > 0.0)
        QVERIFY2(std::fabs(fov - width) < 1e-5 * width, chain.constData());
      QVERIFY2(fov > 0.0 && std::fabs(fov - 583.0) > 1.0 && std::fabs(fov - 600.0) > 1.0, chain.constData());

      for(int f = 0; f < frameCount; f++)
      {
        const QJsonObject native = frames.at(f).toObject().value("ECAT7").toObject();
        QVERIFY2(native.value("Recon_Type").toInt(-1) == reconType, chain.constData());
        QVERIFY2(std::fabs(native.value("Decay_Corr_Fctr").toDouble() - (decayFactors.isEmpty() ? 0.0 : decayFactors.at(f))) < 1e-6,
                 chain.constData());
      }
    }
    else if(made.format == 2)
    {
      // .hv: the keys of the frames, of the reference time and of the method
      QFile header(made.name);
      QVERIFY(header.open(QIODevice::ReadOnly));
      const QByteArray text = header.readAll();
      for(int f = 0; f < frameCount; f++)
        QVERIFY2(text.contains(QString("decay correction factor[%1]").arg(f + 1).toLatin1()) == (decayFactors.isEmpty() == false),
                 chain.constData());
      QVERIFY2(text.contains("%decay correction reference date") ==
               (decayFactors.isEmpty() == false && made.chain.contains("ecat") == false), chain.constData());
      QVERIFY2(text.contains("method of reconstruction"), chain.constData());
      QVERIFY2(attributes.value("ReconstructionMethod").toString().contains("OSEM"), chain.constData());
    }
  }
}

void TestInterfileFile::openModes()
{
  QCOMPARE(CMedIODataFactory::formatName(CMedIOData::Interfile), "interfile");
  CMedIOData::Format format = CMedIOData::Unknown;
  QVERIFY(CMedIODataFactory::formatFromName("Interfile", format));
  QCOMPARE(format, CMedIOData::Interfile);
  QCOMPARE(CMedIODataFactory::formatOfFileName("image.HV"), CMedIOData::Interfile);

  const QString header = m_tmp.filePath("image.hv");
  QFile file(header);
  QVERIFY(file.open(QIODevice::WriteOnly));
  file.write("!INTERFILE :=\n!name of data file := image.v\n!matrix size [1] := 2\n!matrix size [2] := 2\n"
             "!matrix size [3] := 1\n!number format := float\n!number of bytes per pixel := 4\n"
             "!END OF INTERFILE :=\n");
  file.close();
  QFile dataFile(m_tmp.filePath("image.v"));
  QVERIFY(dataFile.open(QIODevice::WriteOnly));
  dataFile.write(QByteArray(16, '\0'));
  dataFile.close();

  // existing files are read, or replaced as new files: they cannot be changed
  CInterfileFile interfile(header);
  QVERIFY(interfile.open(QIODevice::ReadWrite) == false);
  QVERIFY(interfile.open(QIODevice::Append) == false);
  QVERIFY2(interfile.open(QIODevice::ReadOnly), qPrintable(interfile.openError()));
  QCOMPARE(interfile.numFrames(), 1);
  QCOMPARE(interfile.fileNames(), QStringList() << header << m_tmp.filePath("image.v"));
  interfile.close();

  // the data file is found from the data file name, big endian by default
  QCOMPARE(CMedIODataFactory::identify(m_tmp.filePath("image.v")), CMedIOData::Interfile);
  CInterfileFile byData(m_tmp.filePath("image.v"));
  QVERIFY(byData.open(QIODevice::ReadOnly));
  QCOMPARE(byData.headerFileName(), header);

  // a header read from a file cannot be written into it
  CInterfileMainHeader* mainHeader = NULL;
  QVERIFY(byData.readMainHeader(mainHeader));
  QVERIFY(mainHeader->save() == false);
  QVERIFY(byData.writeMainHeader(*mainHeader) == false);
  delete mainHeader;

  // the names of new files: the data file of STIR
  QCOMPARE(CInterfileFile::dataFileNameOf("/a/image.hv"), QString("/a/image.v"));
  QCOMPARE(CInterfileFile::dataFileNameOf("/a/image.stir.hv"), QString("/a/image.stir.v"));
  QCOMPARE(CInterfileFile::dataFileNameOf("/a/image"), QString("/a/image.v"));
  QCOMPARE(CInterfileFile::dataFileNameOf("/a/image.v"), QString("/a/image.v.v"));
  QScopedPointer<CMedIOData> created(CMedIODataFactory::createForWriting(m_tmp.filePath("new.hv")));
  QVERIFY(created.isNull() == false);
  QCOMPARE(created->dataFormat(), CMedIOData::Interfile);
  QCOMPARE(created->fileNames(), QStringList() << m_tmp.filePath("new.hv") << m_tmp.filePath("new.v"));
}

//-----------------------------------------------------------------------------------------
// writing: every image test file written as Interfile and read again

void TestInterfileFile::write_data()
{
  QTest::addColumn<MedIOTestFile>("file");

  bool any = false;
  foreach(const MedIOTestFile& file, m_data.files)
  {
    // one file per format and dataset (the other files hold the same images)
    if(file.format == "dicom" || file.format == "raw" || file.relativePath.endsWith(".pair") ||
       file.relativePath.endsWith(".syn"))
      continue;
    QTest::newRow(qPrintable(file.relativePath)) << file;
    any = true;
  }

  if(any == false)
    QTest::newRow("no files") << MedIOTestFile();
}

void TestInterfileFile::write()
{
  QFETCH(MedIOTestFile, file);
  if(file.path.isEmpty())
    QSKIP("no test data");

  QScopedPointer<CMedIOData> source(openFile(fileToOpen(file)));
  QVERIFY(source.isNull() == false);
  const QList<short> numbers = source->frameNumbers();

  const QString name = m_tmp.filePath(QString(file.relativePath).replace('/', '_') + ".hv");
  QScopedPointer<CMedIOData> target(CMedIODataFactory::createForWriting(name));
  QVERIFY(target.isNull() == false);
  QCOMPARE(target->dataFormat(), CMedIOData::Interfile);

  CMedIOHeader* header = NULL;
  QVERIFY(source->readMainHeader(header, CMedIOData::Interfile));
  QScopedPointer<CMedIOHeader> mainHeader(header);
  QCOMPARE(header->headerFormat(), CMedIOHeader::InterfileMainHeader);
  QCOMPARE(CMedIOData::requiredFrames(*header), numbers.size());

  QVERIFY(target->open(QIODevice::WriteOnly));
  QVERIFY(target->writeMainHeader(*mainHeader));
  for(int f = 0; f < numbers.size(); f++)
  {
    CMedIOVolume v;
    QVERIFY(source->readVolume(v, numbers.at(f)));
    QVERIFY(target->writeVolume(v, short(f + 1)));
  }
  target->close();

  // read again: the same values at the same positions, the same timing and attributes
  QJsonObject sourceAttributes;
  QVERIFY(source->readAttributes(sourceAttributes));
  QCOMPARE(CMedIODataFactory::identify(name), CMedIOData::Interfile);
  QScopedPointer<CMedIOData> written(openFile(name));
  QVERIFY(written.isNull() == false);
  QCOMPARE(written->frameNumbers().size(), numbers.size());
  for(int f = 0; f < numbers.size(); f++)
  {
    CMedIOVolume v;
    CMedIOVolume w;
    QVERIFY(source->readVolume(v, numbers.at(f)));
    QVERIFY(written->readVolume(w, short(f + 1)));
    // HFS (or no patient position): the axes of STIR are "LPI"
    QCOMPARE(w.orientation(), QString("LPI"));
    QVERIFY(v.reorient(w.orientation()));
    QVERIFY2(v.hasSameGeometry(w), "the positions of the voxels differ");
    double maxDifference = 0.0;
    double maxValue = 0.0;
    for(qint64 i = 0; i < v.voxelCount(); i++)
    {
      maxDifference = qMax(maxDifference, std::fabs(v.value(i) - w.value(i)));
      maxValue = qMax(maxValue, std::fabs(v.value(i)));
    }
    QVERIFY2(maxDifference <= 1e-6 * maxValue, qPrintable(QString("max. difference %1").arg(maxDifference)));
    // integers are kept as integers with their scale factor
    if(v.dataType() == CMedIOVolume::Int16 && v.hasUniformScaleFactor() && v.intercept() == 0.0)
    {
      QCOMPARE(w.dataType(), CMedIOVolume::Int16);
      QCOMPARE(w.scaleFactor(), v.scaleFactor());
    }
    QVERIFY(std::fabs(w.frameStart() - v.frameStart()) < 1e-6);
    QVERIFY(std::fabs(w.frameDuration() - v.frameDuration()) < 1e-6);
  }

  QJsonObject writtenAttributes;
  QVERIFY(written->readAttributes(writtenAttributes));
  foreach(const QString& key, QStringList() << "PatientName" << "PatientID" << "PatientBirthDate" << "PatientSex"
                                            << "PatientWeight" << "PatientSize" << "PatientPosition"
                                            << "AcquisitionDateTime" << "ManufacturerModelName"
                                            << "Radiopharmaceutical" << "RadiopharmaceuticalStartDateTime"
                                            << "RadionuclideTotalDose" << "RadionuclideHalfLife"
                                            << "RadionuclidePositronFraction" << "RadionuclideCodeSequence"
                                            << "EnergyWindowLowerLimit"
                                            << "EnergyWindowUpperLimit" << "Units" << "AttenuationCorrectionMethod"
                                            << "ScatterCorrectionMethod")
  {
    const QJsonValue value = sourceAttributes.value(key);
    if(value.isUndefined() || (key == "PatientPosition" && value.toString() != "HFS"))
      continue;
    if(key == "AcquisitionDateTime" || key == "RadiopharmaceuticalStartDateTime")
    {
      // the same time, in UTC if it has a zone
      const QDateTime expected = QDateTime::fromString(value.toString(), Qt::ISODateWithMs);
      const QDateTime actual = QDateTime::fromString(writtenAttributes.value(key).toString(), Qt::ISODateWithMs);
      QVERIFY2(actual.isValid() && actual == expected, qPrintable(key + ": " + writtenAttributes.value(key).toString()));
      continue;
    }
    QVERIFY2(writtenAttributes.value(key) == value, qPrintable(key));
  }
}

// the patient positions of STIR: the voxel axes and keys of the header
void TestInterfileFile::writePatientPositions_data()
{
  QTest::addColumn<QString>("position");
  QTest::addColumn<QString>("orientation");
  QTest::addColumn<QString>("patientOrientation");
  QTest::addColumn<QString>("patientRotation");

  QTest::newRow("HFS") << "HFS" << "LPI" << "head_in" << "supine";
  QTest::newRow("FFS") << "FFS" << "RPS" << "feet_in" << "supine";
  QTest::newRow("HFP") << "HFP" << "RAI" << "head_in" << "prone";
  QTest::newRow("FFP") << "FFP" << "LAS" << "feet_in" << "prone";
  QTest::newRow("none") << "" << "LPI" << "head_in" << "supine";
}

void TestInterfileFile::writePatientPositions()
{
  QFETCH(QString, position);
  QFETCH(QString, orientation);
  QFETCH(QString, patientOrientation);
  QFETCH(QString, patientRotation);

  // a volume with distinct values in "RAS" order, not axis aligned with all formats
  const int nx = 4, ny = 3, nz = 5;
  QVector<float> values(nx * ny * nz);
  for(int i = 0; i < values.size(); i++)
    values[i] = 0.5f * float(i) - 3.0f;
  CMedIOVolume v;
  QVERIFY(v.setData(nx, ny, nz, CMedIOVolume::Float32,
                    QByteArray(reinterpret_cast<const char*>(values.constData()), int(values.size() * sizeof(float)))));
  const double m[3][4] = { { -2.0, 0.0, 0.0, 10.5 }, { 0.0, -3.0, 0.0, -20.25 }, { 0.0, 0.0, 4.0, 37.0 } };
  v.setAffine(m);
  v.setFrameStart(12.0);
  v.setFrameDuration(30.0);

  CMedIOHeader* header = NULL;
  QVERIFY(CMedIOData::mainHeaderFromVolume(v, CMedIOData::Interfile, 2, header));
  QScopedPointer<CMedIOHeader> mainHeader(header);
  if(position.isEmpty() == false)
    QVERIFY(mainHeader->updateAttributes(QJsonObject{{"PatientPosition", position}, {"PatientName", "Test^Name"}}));

  const QString name = m_tmp.filePath("position-" + QString(QTest::currentDataTag()) + ".hv");
  QScopedPointer<CMedIOData> target(CMedIODataFactory::createForWriting(name));
  QVERIFY(target->open(QIODevice::WriteOnly));
  QVERIFY(target->writeMainHeader(*mainHeader));
  QVERIFY(target->writeVolume(v, 2));
  v.setFrameStart(42.0);
  QVERIFY(target->writeVolume(v, 1));
  target->close();

  CInterfileKeys keys;
  QVERIFY(keys.read(name));
  QCOMPARE(keys.value("patient orientation"), patientOrientation);
  QCOMPARE(keys.value("patient rotation"), patientRotation);
  QCOMPARE(keys.value("number of time frames"), QString("2"));
  QCOMPARE(keys.value("!number format"), QString("float"));
  QCOMPARE(keys.value("name of data file"), QString("position-%1.v").arg(QTest::currentDataTag()));
  QCOMPARE(keys.value("data offset in bytes[2]"), QString::number(nx * ny * nz * 4));

  QScopedPointer<CMedIOData> written(openFile(name));
  QVERIFY(written.isNull() == false);
  CMedIOVolume w;
  QVERIFY(written->readVolume(w, 2));
  QCOMPARE(w.orientation(), orientation);
  QCOMPARE(w.frameStart(), 12.0);
  QVERIFY(written->readVolume(w, 1));
  QCOMPARE(w.frameStart(), 42.0);
  QCOMPARE(w.frameDuration(), 30.0);
  QVERIFY(w.reorient(v.orientation()));
  QVERIFY(v.hasSameGeometry(w));
  QVERIFY(w.data() == v.data());

  QJsonObject attributes;
  QVERIFY(written->readAttributes(attributes));
  if(position.isEmpty() == false)
  {
    QCOMPARE(attributes.value("PatientPosition").toString(), position);
    QCOMPARE(attributes.value("PatientName").toString(), QString("Test^Name"));
  }
}

void TestInterfileFile::writeErrors()
{
  const int nx = 3, ny = 2, nz = 2;
  CMedIOVolume v;
  QVERIFY(v.setData(nx, ny, nz, CMedIOVolume::Int16, QByteArray(nx * ny * nz * 2, '\1')));
  v.setScaleFactor(0.5);
  CMedIOVolume f;
  QVERIFY(f.setData(nx, ny, nz, CMedIOVolume::Float32, QByteArray(nx * ny * nz * 4, '\0')));
  CMedIOVolume larger;
  QVERIFY(larger.setData(nx + 1, ny, nz, CMedIOVolume::Int16, QByteArray((nx + 1) * ny * nz * 2, '\0')));

  CMedIOHeader* header = NULL;
  QVERIFY(CMedIOData::mainHeaderFromVolume(v, CMedIOData::Interfile, 2, header));
  QScopedPointer<CMedIOHeader> mainHeader(header);

  const QString name = m_tmp.filePath("errors.hv");
  QScopedPointer<CMedIOData> target(CMedIODataFactory::createForWriting(name));
  QVERIFY(target->open(QIODevice::WriteOnly));
  QVERIFY(target->writeVolume(v, 1) == false);           // no main header yet
  QVERIFY(target->writeMainHeader(*mainHeader));
  QVERIFY(target->writeMainHeader(*mainHeader) == false); // only once
  QVERIFY(target->writeVolume(v, 3) == false);           // 2 frames
  QVERIFY(target->writeVolume(v, 1));
  QVERIFY(target->writeVolume(f, 2) == false);           // float32 values in a file of integers
  QVERIFY(target->writeVolume(larger, 2) == false);      // another matrix
  target->close();

  // the file without its second frame is incomplete
  QCOMPARE(CMedIODataFactory::identify(name), CMedIOData::Unknown);
  QVERIFY(target->removeFiles());
  QVERIFY(QFile::exists(name) == false && QFile::exists(m_tmp.filePath("errors.v")) == false);
}

void TestInterfileFile::notInterfile()
{
  // files of the other formats are not Interfile
  foreach(const MedIOTestFile& file, m_data.files)
  {
    if(file.format == "interfile")
      continue;
    QString path = file.path;
    if(QFileInfo(path).isDir())
    {
      const QStringList names = QDir(path).entryList(QDir::Files);
      if(names.isEmpty())
        continue;
      path = QDir(path).filePath(names.first());
    }
    QVERIFY2(CInterfileFile::isOfType(path) == false, qPrintable(file.relativePath));
  }

  // a data file of the size described, but too short
  const QString header = m_tmp.filePath("short.hv");
  QFile file(header);
  QVERIFY(file.open(QIODevice::WriteOnly));
  file.write("!INTERFILE :=\n!name of data file := short.v\n!matrix size [1] := 4\n!matrix size [2] := 4\n"
             "!matrix size [3] := 1\n!number format := float\n!number of bytes per pixel := 4\n"
             "!END OF INTERFILE :=\n");
  file.close();
  QFile dataFile(m_tmp.filePath("short.v"));
  QVERIFY(dataFile.open(QIODevice::WriteOnly));
  dataFile.write(QByteArray(60, '\0'));
  dataFile.close();

  CInterfileFile interfile(header);
  QVERIFY(interfile.open(QIODevice::ReadOnly) == false);
  QVERIFY2(interfile.openError().contains("60 bytes"), qPrintable(interfile.openError()));
  QCOMPARE(CMedIODataFactory::identify(header), CMedIOData::Unknown);
}

// the header of an ECAT8 sinogram
// (shortened, small matrix): prompts per TOF bin and randoms as data sets of one file
static QByteArray sinogramHeader(const QByteArray& compression)
{
  return "!INTERFILE:=\r\n%comment:=Sinogram SubHeader for \r\n!originating system:=1208\r\n"
         "%SMS-MI header name space:=sinogram subheader\r\n%SMS-MI version number:=3.9\r\n\r\n"
         "!GENERAL DATA:=\r\n!name of data file:=sino-0.s\r\n" + compression + "\r\n"
         "!GENERAL IMAGE DATA:=\r\nimage data byte order:=LITTLEENDIAN\r\n!PET data type:=emission\r\n"
         "data format:=sinogram\r\nnumber format:=signed integer\r\n!number of bytes per pixel:=2\r\n"
         "number of dimensions:=4\r\nmatrix axis label[1]:=sinogram projections\r\n"
         "matrix axis label[2]:=sinogram views\r\nmatrix axis label[3]:=number of sinograms\r\n"
         "matrix axis label[4]:=TOF bin\r\nmatrix size[1]:=4\r\nmatrix size[2]:=2\r\nmatrix size[3]:=5\r\n"
         "matrix size[4]:=3\r\n%number of TOF time bins:=3\r\n%axial compression:=1\r\n"
         "%number of segments:=3\r\n%segment table:={3,1,1}\r\n%total number of sinograms:=5\r\n"
         "number of scan data types:=4\r\nscan data type description[1]:=prompts\r\n"
         "scan data type description[2]:=prompts\r\nscan data type description[3]:=prompts\r\n"
         "scan data type description[4]:=randoms\r\ndata offset in bytes[1]:=16\r\n"
         "data offset in bytes[2]:=100\r\ndata offset in bytes[3]:=190\r\ndata offset in bytes[4]:=280\r\n"
         "\r\n!IMAGE DATA DESCRIPTION:=\r\n!image duration (sec):=60\r\n!image relative start time (sec):=5\r\n"
         "scale factor (mm/pixel) [1]:=1.6\r\nscale factor (degree/pixel) [2]:=3.6\r\n"
         "scale factor (mm/pixel) [3]:=1.64557\r\n";
}

static bool writeFile(const QString& name, const QByteArray& content)
{
  QFile file(name);
  return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
}

// compressed data that cannot be read (here: sinograms of another compressor version)
// are identified as Interfile and rejected with the reason
void TestInterfileFile::compressedSinogram()
{
  QVERIFY(QDir(m_tmp.path()).mkdir("sinogram"));
  const QDir dir(m_tmp.filePath("sinogram"));
  const QString main = dir.filePath("sino.mhdr");
  const QString header = dir.filePath("sino-0.s.hdr");
  const QString data = dir.filePath("sino-0.s");

  QVERIFY(writeFile(main, "!INTERFILE:=\r\n%comment:=SMS-MI sinogram common attributes\r\n"
                          "!originating system:=1208\r\n%SMS-MI header name space:=sinogram main header\r\n"
                          "%SMS-MI version number:=3.9\r\n\r\n!GENERAL DATA:=\r\ndata description:=sinogram\r\n"
                          "\r\n%DATA SET DESCRIPTION:=\r\n!total number of data sets:=1\r\n"
                          "%data set [1]:={30,sino-0.s.hdr,sino-0.s}\r\n"));
  QVERIFY(writeFile(header, sinogramHeader("%compression:=on\r\n%compressor version:=2.000000\r\n")));
  QVERIFY(writeFile(data, QByteArray(100, '\x55')));

  // the main header, the header of the sinogram and its data file
  foreach(const QString& name, QStringList() << main << header << data)
  {
    CInterfileFile file(name);
    QVERIFY2(file.open(QIODevice::ReadOnly) == false, qPrintable(name));
    QVERIFY2(file.isOpen() == false, qPrintable(name));
    QVERIFY2(file.openError().contains("sino-0.s.hdr") && file.openError().contains("compressed") &&
             file.openError().contains("compressor version 2.000000"), qPrintable(file.openError()));
    QCOMPARE(file.numFrames(), 0);

    QVERIFY2(CInterfileFile::isOfType(name), qPrintable(name));
    QCOMPARE(CMedIODataFactory::identify(name), CMedIOData::Interfile);
    QScopedPointer<CMedIOData> created(CMedIODataFactory::create(name));
    QVERIFY2(created.isNull() == false, qPrintable(name));
    QCOMPARE(created->dataFormat(), CMedIOData::Interfile);
    QVERIFY2(created->open(QIODevice::ReadOnly) == false, qPrintable(name));
    QVERIFY(static_cast<CInterfileFile*>(created.data())->openError().contains("compressed"));
  }

  // the reason is the one of the last open()
  CInterfileFile again(header);
  QVERIFY(again.open(QIODevice::ReadOnly) == false);
  QVERIFY(again.openError().contains("compressed"));
  again.setFileName(dir.filePath("missing.hdr"));
  QVERIFY(again.open(QIODevice::ReadOnly) == false);
  QVERIFY2(again.openError().contains("compressed") == false, qPrintable(again.openError()));
  QVERIFY(CInterfileFile::isOfType(dir.filePath("missing.hdr")) == false);

  // nothing but the three files
  QCOMPARE(dir.entryList(QDir::Files, QDir::Name), QStringList() << "sino-0.s" << "sino-0.s.hdr" << "sino.mhdr");

  // an image that is not compressed is read, a compressed one is rejected
  const QString image = dir.filePath("image.hv");
  const QByteArray imageHeader = "!INTERFILE :=\n!name of data file := image.v\n!matrix size [1] := 2\n"
                                 "!matrix size [2] := 2\n!matrix size [3] := 1\n!number format := float\n"
                                 "!number of bytes per pixel := 4\nimagedata byte order := LITTLEENDIAN\n";
  QVERIFY(writeFile(dir.filePath("image.v"), QByteArray(16, '\0')));
  foreach(const QByteArray& value, QList<QByteArray>() << "off" << "OFF" << "none")
  {
    QVERIFY(writeFile(image, imageHeader + "%compression := " + value + "\n!END OF INTERFILE :=\n"));
    CInterfileFile file(image);
    QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.openError()));
    QCOMPARE(file.numFrames(), 1);
    QCOMPARE(CMedIODataFactory::identify(image), CMedIOData::Interfile);
  }
  QVERIFY(writeFile(image, imageHeader + "%compression := ON\n!END OF INTERFILE :=\n"));
  CInterfileFile compressed(image);
  QVERIFY(compressed.open(QIODevice::ReadOnly) == false);
  QVERIFY2(compressed.openError().contains("compressed") &&
           compressed.openError().contains("compressor version") == false, qPrintable(compressed.openError()));
}

// the sinograms that are not compressed: every data set (the prompts of a TOF
// bin, randoms) is a frame of projections x views x sinograms, with its type as attribute
void TestInterfileFile::sinogram()
{
  QVERIFY(QDir(m_tmp.path()).mkdir("uncompressed"));
  const QDir dir(m_tmp.filePath("uncompressed"));
  const QString main = dir.filePath("sino.mhdr");
  const QString header = dir.filePath("sino-0.s.hdr");
  const QString data = dir.filePath("sino-0.s");

  QVERIFY(writeFile(main, "!INTERFILE:=\r\n%SMS-MI header name space:=sinogram main header\r\n"
                          "%SMS-MI version number:=3.9\r\n!total number of data sets:=1\r\n"
                          "%data set [1]:={30,sino-0.s.hdr,sino-0.s}\r\n"));
  // the data file is named with its path on the machine that wrote it
  QVERIFY(writeFile(header, sinogramHeader("%compression:=off\r\n%compressor version:=1.1\r\n")
                                .replace("!name of data file:=sino-0.s", "!name of data file:=D:\\e7\\LM-00\\sino-0.s")));
  // 4 data sets of 4 x 2 x 5 values at their offsets: the values are their position in the file
  QByteArray content(360, '\0');
  for(int i = 0; i < content.size() / 2; i++)
  {
    content[2 * i] = char(i & 0xff);
    content[2 * i + 1] = char(i >> 8);
  }
  QVERIFY(writeFile(data, content));

  const int offsets[4] = { 16, 100, 190, 280 };
  const char* const types[4] = { "prompts", "prompts", "prompts", "randoms" };
  foreach(const QString& name, QStringList() << main << header << data)
  {
    QCOMPARE(CMedIODataFactory::identify(name), CMedIOData::Interfile);
    CInterfileFile file(name);
    QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.openError()));
    QCOMPARE(file.numFrames(), 4);

    for(int f = 1; f <= 4; f++)
    {
      QByteArray* matrix = NULL;
      CInterfileFrameHeader* subHeader = NULL;
      QVERIFY(file.readMatrix(matrix, subHeader, short(f)));
      QScopedPointer<QByteArray> matrixGuard(matrix);
      QScopedPointer<CInterfileFrameHeader> headerGuard(subHeader);

      QCOMPARE(subHeader->dimension(0), 4);
      QCOMPARE(subHeader->dimension(1), 2);
      QCOMPARE(subHeader->dimension(2), 5);
      QCOMPARE(subHeader->dataType(), CMedIOVolume::Int16);
      QCOMPARE(matrix->size(), 80);
      const qint16* values = reinterpret_cast<const qint16*>(matrix->constData());
      for(int i = 0; i < 40; i++)
        QCOMPARE(int(values[i]), offsets[f - 1] / 2 + i);

      // all data sets are of the same time
      QCOMPARE(subHeader->frameStart(), 5.0);
      QCOMPARE(subHeader->frameDuration(), 60.0);
      QCOMPARE(subHeader->slope(), 1.0);
      QCOMPARE(subHeader->intercept(), 0.0);

      // no position in patient coordinates: the size of the bins
      double m[3][4];
      subHeader->affine(m);
      const double expected[3][4] = { { 1.6, 0.0, 0.0, 0.0 }, { 0.0, 1.0, 0.0, 0.0 }, { 0.0, 0.0, 1.64557, 0.0 } };
      for(int i = 0; i < 3; i++)
        for(int j = 0; j < 4; j++)
          QCOMPARE(m[i][j], expected[i][j]);

      const QJsonObject section = subHeader->attributes().value("Interfile").toObject();
      QCOMPARE(section.value("scan data type").toString(), QString(types[f - 1]));
      QCOMPARE(section.contains("TOF bin"), f <= 3);
      if(f <= 3)
        QCOMPARE(section.value("TOF bin").toInt(), f);
      QCOMPARE(subHeader->attributes().value("ActualFrameDuration").toDouble(), 60000.0);
    }

    QByteArray* matrix = NULL;
    CInterfileFrameHeader* subHeader = NULL;
    QVERIFY(file.readMatrix(matrix, subHeader, 5) == false);
    QVERIFY(matrix == NULL);
    delete subHeader;
    file.close();
  }

  // the data file has to hold all data sets
  QVERIFY(writeFile(data, content.left(358)));
  CInterfileFile shortFile(header);
  QVERIFY(shortFile.open(QIODevice::ReadOnly) == false);
  QVERIFY2(shortFile.openError().contains("358 bytes"), qPrintable(shortFile.openError()));
  QCOMPARE(CMedIODataFactory::identify(header), CMedIOData::Unknown);
  QVERIFY(writeFile(data, content));

  // the TOF bins are data sets
  QVERIFY(writeFile(header, sinogramHeader("").replace("matrix size[4]:=3", "matrix size[4]:=5")));
  CInterfileFile bins(header);
  QVERIFY(bins.open(QIODevice::ReadOnly) == false);
  QVERIFY2(bins.openError().contains("TOF bins"), qPrintable(bins.openError()));

  // 4 dimensions of other data are not read
  QVERIFY(writeFile(header, sinogramHeader("").replace("data format:=sinogram", "data format:=image")));
  CInterfileFile other(header);
  QVERIFY(other.open(QIODevice::ReadOnly) == false);
  QVERIFY2(other.openError().contains("more than 3 dimensions"), qPrintable(other.openError()));
  QCOMPARE(CMedIODataFactory::identify(header), CMedIOData::Unknown);

  // a sinogram without TOF bins: prompts and randoms
  QVERIFY(writeFile(header, sinogramHeader("").replace("matrix size[4]:=3\r\n", "")
                                .replace("number of scan data types:=4", "number of scan data types:=2")
                                .replace("scan data type description[2]:=prompts", "scan data type description[2]:=randoms")));
  CInterfileFile noTof(header);
  QVERIFY2(noTof.open(QIODevice::ReadOnly), qPrintable(noTof.openError()));
  QCOMPARE(noTof.numFrames(), 2);
  for(int f = 1; f <= 2; f++)
  {
    CInterfileFrameHeader* subHeader = NULL;
    QVERIFY(noTof.readSubHeader(subHeader, short(f)));
    const QJsonObject section = subHeader->attributes().value("Interfile").toObject();
    QCOMPARE(section.value("scan data type").toString(), QString(f == 1 ? "prompts" : "randoms"));
    QVERIFY(section.contains("TOF bin") == false);
    delete subHeader;
  }
}

QTEST_GUILESS_MAIN(TestInterfileFile)
#include "testInterfileFile.moc"
