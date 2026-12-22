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

// Conversions between all writable formats with the format independent interface:
// every image test file is written into every other writable format (ECAT7, NIfTI,
// Philips, Interfile, HDF5, DICOM) and read again, with readVolume()/writeVolume() and
// with readMatrix()/writeMatrix(). The physical values, the positions of the voxels,
// the frame timing, the stored data type and the attributes have to be those of the
// source, except where a format cannot store them (see the exceptions below). Chains
// of conversions through all formats keep them as well. A volume with oblique voxel
// axes keeps its affine in the formats that store one (NIfTI, HDF5, DICOM) and is
// brought onto the patient axes for the others (ECAT7, Philips, Interfile), as the
// settings say.

#include <QtTest/QtTest>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopedPointer>
#include <QTemporaryDir>

#include <cmath>

#include "CMedIOData.h"
#include "CHDF5File.h"
#include "CMedIODataFactory.h"
#include "CMedIOHeader.h"
#include "CMedIOVolume.h"
#include "CECAT7MainHeader.h"
#include "CECAT7SubHeaderImage.h"
#include "CNIFTI1MainHeader.h"

#include "MedIOTestData.h"

Q_DECLARE_METATYPE(MedIOTestFile)

namespace {

struct Target
{
  const char* name;
  const char* suffix;
  CMedIOData::Format format;
};

const Target Targets[] = {
  { "ECAT7", ".v", CMedIOData::ECAT },
  { "NIfTI", ".nii", CMedIOData::NIFTI },
  { "Philips", ".img", CMedIOData::Philips },
  { "Interfile", ".hv", CMedIOData::Interfile },
  { "HDF5", ".h5", CMedIOData::HDF5 },  // only with HDF5 support
  { "DICOM", ".dicom", CMedIOData::DICOM } // a series: the directory of its images
};

// A DICOM series stores 16 bit integers with a scale factor per image (Rescale Slope).
// 16 bit integers and whole numbers are stored as they are; other values are rounded to
// the 65535 steps of the largest value of their slice, i.e. by at most half a step:
// 0.5 / 32767 = 1.53e-5 of that value.
const double DicomRounding = 1.6e-5;

// the attributes compared, and those a format cannot store (they are not in its files)
const char* const AttributeKeys[] = {
  "PatientName", "PatientID", "PatientBirthDate", "PatientWeight", "PatientSize", "AcquisitionDateTime",
  "ManufacturerModelName", "Radiopharmaceutical", "RadiopharmaceuticalStartDateTime", "RadionuclideTotalDose",
  "RadionuclideHalfLife", "EnergyWindowLowerLimit", "EnergyWindowUpperLimit", "Units", "ReconstructionMethod"
};

bool storable(CMedIOData::Format format, const QString& key)
{
  // Philips files have no field for the units and the reconstruction method, ECAT7 files
  // none for the reconstruction method
  if(format == CMedIOData::Philips && (key == "Units" || key == "ReconstructionMethod"))
    return false;
  if(format == CMedIOData::ECAT && key == "ReconstructionMethod")
    return false;
  return true;
}

// the file to open: the file itself, the directory of a DICOM series, the main header
// (.mhdr) or the header of a directory
QString fileToOpen(const MedIOTestFile& file)
{
  if(QFileInfo(file.path).isDir() == false || file.format == "dicom")
    return file.path;

  const QDir dir(file.path);
  QStringList names = dir.entryList(QStringList() << "*.mhdr", QDir::Files);
  if(names.isEmpty())
    names = dir.entryList(QStringList() << "*.hdr" << "*.hv", QDir::Files);
  return names.size() == 1 ? dir.filePath(names.first()) : QString();
}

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

// how the frames of a file are transferred into the target
enum Transfer
{
  Volumes,  // readVolume()/writeVolume()
  Matrices  // readMatrix() in the representation of the target and writeMatrix()
};

// write all frames of a file into a new file of another format: the main header of the
// source in the representation of the target, every frame as volume or as matrix with
// its sub header in the representation of the target
bool convert(const QString& source, const QString& target, CMedIOData::Format format, QString* error,
             Transfer transfer = Volumes)
{
  QScopedPointer<CMedIOData> in(openFile(source));
  QScopedPointer<CMedIOData> out(CMedIODataFactory::createForWriting(target, format));
  if(in.isNull() || out.isNull())
  {
    *error = "cannot open the source or create the target";
    return false;
  }

  CMedIOHeader* header = NULL;
  if(in->readMainHeader(header, format) == false || header == NULL)
  {
    delete header;
    *error = "cannot convert the main header";
    return false;
  }
  QScopedPointer<CMedIOHeader> mainHeader(header);

  if(out->open(QIODevice::WriteOnly) == false || out->writeMainHeader(*mainHeader) == false)
  {
    *error = "cannot write the main header";
    return false;
  }
  const QList<short> numbers = in->frameNumbers();
  for(int f = 0; f < numbers.size(); f++)
  {
    bool written = false;
    if(transfer == Matrices)
    {
      QByteArray* data = NULL;
      CMedIOHeader* subHeader = NULL;
      written = in->readMatrix(data, subHeader, format, numbers.at(f)) && data != NULL && subHeader != NULL &&
                out->writeMatrix(*data, *subHeader, short(f + 1), mainHeader.data());
      delete data;
      delete subHeader;
    }
    else
    {
      CMedIOVolume v;
      written = in->readVolume(v, numbers.at(f)) && out->writeVolume(v, short(f + 1));
    }
    if(written == false)
    {
      *error = QString("cannot write frame %1").arg(f + 1);
      return false;
    }
  }
  out->close();

  return true;
}

// compare the frames and attributes of a file with those of its source; through: the
// formats the image was written into on its way (an attribute one of them cannot store
// is lost)
void compareFiles(const QString& sourceName, const QString& targetName, CMedIOData::Format format,
                  const QList<CMedIOData::Format>& through)
{
  QScopedPointer<CMedIOData> source(openFile(sourceName));
  QScopedPointer<CMedIOData> target(openFile(targetName));
  QVERIFY(source.isNull() == false && target.isNull() == false);
  QCOMPARE(target->dataFormat(), format);

  const QList<short> numbers = source->frameNumbers();
  QCOMPARE(target->frameNumbers().size(), numbers.size());

  for(int f = 0; f < numbers.size(); f++)
  {
    CMedIOVolume v;
    CMedIOVolume w;
    QVERIFY(source->readVolume(v, numbers.at(f)));
    QVERIFY(target->readVolume(w, target->frameNumbers().at(f)));
    QVERIFY(w.reorient(v.orientation()));
    for(int i = 0; i < 3; i++)
      QCOMPARE(w.dimension(i), v.dimension(i));

    // positions: Philips files store no position within the planes (they are centered),
    // only the axes and the position along z
    if(format == CMedIOData::Philips)
    {
      double a[3][4];
      double b[3][4];
      v.affine(a);
      w.affine(b);
      for(int i = 0; i < 3; i++)
        for(int j = 0; j < 3; j++)
          QVERIFY2(std::fabs(a[i][j] - b[i][j]) < 1e-4, "the voxel axes differ");
      QVERIFY2(std::fabs(a[2][3] - b[2][3]) < 1e-2, "the z position differs");
    }
    else
      QVERIFY2(w.hasSameGeometry(v), "the positions of the voxels differ");

    double maxDifference = 0.0;
    double maxValue = 0.0;
    for(qint64 i = 0; i < v.voxelCount(); i++)
    {
      maxDifference = qMax(maxDifference, std::fabs(v.value(i) - w.value(i)));
      maxValue = qMax(maxValue, std::fabs(v.value(i)));
    }
    const double tolerance = through.contains(CMedIOData::DICOM) ? DicomRounding : 1e-6;
    QVERIFY2(maxDifference <= tolerance * maxValue,
             qPrintable(QString("frame %1: max. difference %2 (max. value %3)").arg(f + 1).arg(maxDifference).arg(maxValue)));

    // 16 bit integers stay integers (NIfTI files of several frames: the physical values);
    // HDF5 files always hold the physical values as float32 (docs/hdf5.md), so an image
    // that was stored as HDF5 on its way has no integers anymore; the images of a DICOM
    // series always hold 16 bit integers
    const bool niftiFrames = (format == CMedIOData::NIFTI && numbers.size() > 1);
    if(format == CMedIOData::HDF5)
    {
      QCOMPARE(w.dataType(), v.dataType() == CMedIOVolume::Float64 ? CMedIOVolume::Float64 : CMedIOVolume::Float32);
      QCOMPARE(w.scaleFactor(), 1.0);
    }
    else if(format == CMedIOData::DICOM)
      QCOMPARE(w.dataType(), CMedIOVolume::Int16);
    else if(v.dataType() == CMedIOVolume::Int16 && niftiFrames == false && through.contains(CMedIOData::HDF5) == false)
      QCOMPARE(w.dataType(), CMedIOVolume::Int16);

    QVERIFY2(std::fabs(w.frameStart() - v.frameStart()) < 1e-3, qPrintable(QString("frame %1: start").arg(f + 1)));
    QVERIFY2(std::fabs(w.frameDuration() - v.frameDuration()) < 1e-3, qPrintable(QString("frame %1: duration").arg(f + 1)));
  }

  QJsonObject expected;
  QJsonObject actual;
  QVERIFY(source->readAttributes(expected));
  QVERIFY(target->readAttributes(actual));
  for(unsigned k = 0; k < sizeof(AttributeKeys) / sizeof(AttributeKeys[0]); k++)
  {
    const QString key = QString::fromLatin1(AttributeKeys[k]);
    bool kept = expected.contains(key);
    foreach(CMedIOData::Format f, through)
      kept = kept && storable(f, key);
    if(kept == false)
      continue;
    // times: the same time, in UTC if they have a zone. ECAT7 and Philips files store
    // whole seconds, so the fraction of a second a DICOM series gives is lost in them.
    if(key.endsWith("DateTime"))
    {
      const QDateTime a = QDateTime::fromString(expected.value(key).toString(), Qt::ISODateWithMs);
      const QDateTime b = QDateTime::fromString(actual.value(key).toString(), Qt::ISODateWithMs);
      const bool seconds = through.contains(CMedIOData::ECAT) || through.contains(CMedIOData::Philips);
      const bool same = seconds ? a.toSecsSinceEpoch() == b.toSecsSinceEpoch() : a == b;
      QVERIFY2(a.isValid() && same, qPrintable(QString("%1: %2 instead of %3").arg(key, actual.value(key).toString(),
                                                                                  expected.value(key).toString())));
      continue;
    }
    const QJsonValue a = expected.value(key);
    const QJsonValue b = actual.value(key);
    const bool same = (a.isDouble() && b.isDouble()) ? std::fabs(a.toDouble() - b.toDouble()) <= 1e-6 * std::fabs(a.toDouble())
                                                      : a == b;
    QVERIFY2(same, qPrintable(QString("%1: %2 instead of %3").arg(key, b.toVariant().toString(), a.toVariant().toString())));
  }
}

} // namespace

class TestConversions : public QObject
{
  Q_OBJECT

  private:
    MedIOTestData m_data;
    QTemporaryDir m_tmp;

  private slots:
    void initTestCase();
    void allFormats_data();
    void allFormats();
    void allFormatsMatrices_data();
    void allFormatsMatrices();
    void hdf5Matrices_data();
    void hdf5Matrices();
    void chains_data();
    void chains();
    void volumeAttributes_data();
    void volumeAttributes();
    void volumeAttributesOfFiles_data();
    void volumeAttributesOfFiles();
    void obliqueVolumes_data();
    void obliqueVolumes();
    void obliqueMatrices_data();
    void obliqueMatrices();
    void obliqueDefaults();
    void obliqueNiftiHeader();
    void mainHeaderFromMatrix_data();
    void mainHeaderFromMatrix();
    void mainHeaderFromMatrixErrors();
    void mainHeaderFromMatrixOblique();
};

void TestConversions::initTestCase()
{
  m_data = medioTestData();
  QVERIFY(m_tmp.isValid());
}

void TestConversions::allFormats_data()
{
  QTest::addColumn<MedIOTestFile>("file");
  QTest::addColumn<int>("target");

  bool any = false;
  foreach(const MedIOTestFile& file, m_data.files)
  {
    // the image files (one per format and dataset: the others hold the same images)
    if(file.format == "raw" || file.relativePath.endsWith(".pair") || file.relativePath.endsWith(".syn"))
      continue;
    for(unsigned t = 0; t < sizeof(Targets) / sizeof(Targets[0]); t++)
    {
      if(file.format == QString(Targets[t].name).toLower().remove(QRegularExpression("[0-9]")))
        continue;
      QTest::newRow(qPrintable(file.relativePath + " -> " + Targets[t].name)) << file << int(t);
      any = true;
    }
  }

  if(any == false)
    QTest::newRow("no files") << MedIOTestFile() << 0;
}

void TestConversions::allFormats()
{
  QFETCH(MedIOTestFile, file);
  QFETCH(int, target);
  if(file.path.isEmpty())
    QSKIP("no test data");

  const Target& t = Targets[target];
  if(t.format == CMedIOData::HDF5 && CHDF5File::hasSupport() == false)
    QSKIP("no HDF5 support");
  const QString source = fileToOpen(file);
  const QString name = m_tmp.filePath(QString(file.relativePath).replace('/', '_') + t.suffix);
  QString error;
  QVERIFY2(convert(source, name, t.format, &error), qPrintable(error));
  compareFiles(source, name, t.format, QList<CMedIOData::Format>() << t.format);
}

// The same conversions with readMatrix()/writeMatrix(): the matrix of every frame is read
// in the representation of the target, with a sub header that is converted from the
// source independently of the main header. The frame timing, the positions and the values
// of the written files have to be those of the source as well.
void TestConversions::allFormatsMatrices_data()
{
  allFormats_data();
}

void TestConversions::allFormatsMatrices()
{
  QFETCH(MedIOTestFile, file);
  QFETCH(int, target);
  if(file.path.isEmpty())
    QSKIP("no test data");

  const Target& t = Targets[target];
  if(t.format == CMedIOData::HDF5 && CHDF5File::hasSupport() == false)
    QSKIP("no HDF5 support");
  const QString source = fileToOpen(file);
  const QString name = m_tmp.filePath("matrix_" + QString(file.relativePath).replace('/', '_') + t.suffix);
  QString error;
  QVERIFY2(convert(source, name, t.format, &error, Matrices), qPrintable(error));
  compareFiles(source, name, t.format, QList<CMedIOData::Format>() << t.format);
}

// The test data holds no HDF5 images: HDF5 files written from other formats are the
// sources of the conversions with readMatrix()/writeMatrix() into every other format
void TestConversions::hdf5Matrices_data()
{
  QTest::addColumn<QString>("source");
  QTest::addColumn<int>("target");

  const char* const sources[] = { "ecat/pet-dynamic.v", "interfile/pet-bladder-dynamic.siemens/pet-bladder-dynamic.mhdr" };
  for(unsigned s = 0; s < sizeof(sources) / sizeof(sources[0]); s++)
  {
    for(unsigned t = 0; t < sizeof(Targets) / sizeof(Targets[0]); t++)
    {
      if(Targets[t].format != CMedIOData::HDF5)
        QTest::newRow(qPrintable(QString("%1 -> HDF5 -> %2").arg(sources[s], Targets[t].name))) << QString(sources[s]) << int(t);
    }
  }
}

void TestConversions::hdf5Matrices()
{
  QFETCH(QString, source);
  QFETCH(int, target);

  const QString first = medioTestDataDir() + "/" + source;
  if(QFileInfo::exists(first) == false)
    QSKIP("no test data");
  if(CHDF5File::hasSupport() == false)
    QSKIP("no HDF5 support");

  const Target& t = Targets[target];
  const QString base = m_tmp.filePath("hdf5_" + QString(source).replace('/', '_'));
  const QString hdf5 = base + ".h5";
  const QString name = base + t.suffix;
  QString error;
  QVERIFY2(convert(first, hdf5, CMedIOData::HDF5, &error), qPrintable(error));
  QVERIFY2(convert(hdf5, name, t.format, &error, Matrices), qPrintable(error));
  compareFiles(first, name, t.format, QList<CMedIOData::Format>() << CMedIOData::HDF5 << t.format);
}

void TestConversions::chains_data()
{
  QTest::addColumn<QString>("source");
  QTest::addColumn<QStringList>("suffixes");

  QTest::newRow("ECAT7 through all formats") << "ecat/pet-static.v"
                                             << (QStringList() << ".hv" << ".nii" << ".img" << ".hv" << ".v");
  QTest::newRow("ECAT7 dynamic and back") << "ecat/pet-dynamic.v" << (QStringList() << ".hv" << ".v");
  QTest::newRow("Siemens Interfile and back")
      << "interfile/pet-bladder-dynamic.siemens/pet-bladder-dynamic.mhdr" << (QStringList() << ".v" << ".hv");
  QTest::newRow("ECAT7 dynamic through HDF5") << "ecat/pet-dynamic.v" << (QStringList() << ".h5" << ".nii" << ".hdf5" << ".v");
  QTest::newRow("Siemens Interfile through HDF5")
      << "interfile/pet-bladder-dynamic.siemens/pet-bladder-dynamic.mhdr" << (QStringList() << ".h5" << ".hv" << ".hdf");
  // (a DICOM series is not known by its name: the suffix of this test stands for it)
  QTest::newRow("ECAT7 dynamic through DICOM") << "ecat/pet-dynamic.v" << (QStringList() << ".dicom" << ".hv" << ".v");
  QTest::newRow("Siemens Interfile through DICOM")
      << "interfile/pet-bladder-dynamic.siemens/pet-bladder-dynamic.mhdr" << (QStringList() << ".dicom" << ".hv");
}

void TestConversions::chains()
{
  QFETCH(QString, source);
  QFETCH(QStringList, suffixes);

  const QString first = medioTestDataDir() + "/" + source;
  if(QFileInfo::exists(first) == false)
    QSKIP("no test data");
  if(suffixes.contains(".h5") && CHDF5File::hasSupport() == false)
    QSKIP("no HDF5 support");

  // every file of the chain has the values, positions and timing of the source
  QString current = first;
  QList<CMedIOData::Format> through;
  for(int s = 0; s < suffixes.size(); s++)
  {
    const QString next = m_tmp.filePath(QString("chain-%1-%2%3").arg(QTest::currentDataTag()).arg(s).arg(suffixes[s])
                                            .replace(' ', '_'));
    const CMedIOData::Format format = next.endsWith(".dicom") ? CMedIOData::DICOM : CMedIODataFactory::formatOfFileName(next);
    QString error;
    QVERIFY2(convert(current, next, format, &error), qPrintable(error));
    through << format;
    compareFiles(first, next, format, through);
    if(QTest::currentTestFailed())
      return;
    current = next;
  }
}

// the attributes of a volume are stored with the frame written, as far as the format has
// a place for them, and the volume itself wins over attributes that describe it
void TestConversions::volumeAttributes_data()
{
  QTest::addColumn<int>("target");
  QTest::addColumn<QStringList>("stored");

  // DecayFactor: ECAT7 image sub header (decay_corr_fctr); DeadTimeFactor: Philips sub
  // header (deadtimefac); HDF5: datasets per volume for both and FrameReferenceTime.
  // Interfile headers have keys of libmedio for the three, as STIR has none, and NIfTI
  // files store all of them in "Frames" of their metadata.
  // The images of a DICOM series have the Dead Time Factor; a Decay Factor only if they
  // are decay corrected (these are not), and as Frame Reference Time the time of the
  // frame (its middle, 20 s and 40 s, without a half life), not another one.
  QTest::newRow("ECAT7") << 0 << (QStringList() << "DecayFactor");
  QTest::newRow("NIfTI") << 1 << (QStringList() << "DecayFactor" << "DeadTimeFactor" << "FrameReferenceTime");
  QTest::newRow("Philips") << 2 << (QStringList() << "DeadTimeFactor");
  QTest::newRow("Interfile") << 3 << (QStringList() << "DecayFactor" << "DeadTimeFactor" << "FrameReferenceTime");
  QTest::newRow("HDF5") << 4 << (QStringList() << "DecayFactor" << "DeadTimeFactor" << "FrameReferenceTime");
  QTest::newRow("DICOM") << 5 << (QStringList() << "DeadTimeFactor");
}

void TestConversions::volumeAttributes()
{
  QFETCH(int, target);
  QFETCH(QStringList, stored);
  const Target& t = Targets[target];
  if(t.format == CMedIOData::HDF5 && CHDF5File::hasSupport() == false)
    QSKIP("no HDF5 support");

  // two frames with different attributes
  const int nx = 4, ny = 3, nz = 2;
  QByteArray data(nx * ny * nz * int(sizeof(float)), '\0');
  float* values = reinterpret_cast<float*>(data.data());
  for(int i = 0; i < nx * ny * nz; i++)
    values[i] = float(i + 1);
  const double affine[3][4] = { { 2.0, 0.0, 0.0, -3.0 }, { 0.0, 2.0, 0.0, -2.0 }, { 0.0, 0.0, -3.0, 30.0 } };

  CMedIOVolume volumes[2];
  for(int f = 0; f < 2; f++)
  {
    CMedIOVolume& v = volumes[f];
    QVERIFY(v.setData(nx, ny, nz, CMedIOVolume::Float32, data));
    v.setAffine(affine);
    v.setFrameStart(10.0 + 20.0 * f);
    v.setFrameDuration(20.0);
    QVERIFY(v.attributes().isEmpty());
    QJsonObject attributes;
    attributes["DecayFactor"] = 1.25 + f;
    attributes["DeadTimeFactor"] = 1.5 + f;
    attributes["FrameReferenceTime"] = 19000.0 + 20000.0 * f;
    // what describes the volume is not taken from the attributes: the frame duration
    // and the native fields of every format
    attributes["ActualFrameDuration"] = 99000;
    attributes["ECAT7"] = QJsonObject{{"X_Dimension", 99}, {"Frame_Duration", 99000}, {"Scale_Factor", 99.0}};
    attributes["Philips"] = QJsonObject{{"xdim", 99}, {"scale_factor", 99.0}};
    attributes["Interfile"] = QJsonObject{{"matrix size [1]", 99}};
    attributes["NIfTI"] = QJsonObject{{"scl_slope", 99.0}};
    v.setAttributes(attributes);
    QCOMPARE(v.attributes(), attributes);

    // copies have the attributes, and changes of the volume keep them
    CMedIOVolume copy(v);
    QCOMPARE(copy.attributes(), attributes);
    CMedIOVolume assigned;
    assigned = v;
    QCOMPARE(assigned.attributes(), attributes);
    QVERIFY(copy.reorient("RAS") && copy.convertToPhysicalValues());
    QCOMPARE(copy.attributes(), attributes);
    copy.clear();
    QVERIFY(copy.attributes().isEmpty());
  }

  const QString name = m_tmp.filePath(QString("attributes-%1%2").arg(t.name, t.suffix));
  {
    QScopedPointer<CMedIOData> out(CMedIODataFactory::createForWriting(name, t.format));
    QVERIFY(out.isNull() == false);
    CMedIOHeader* header = NULL;
    QVERIFY(CMedIOData::mainHeaderFromVolume(volumes[0], t.format, 2, header) && header != NULL);
    QScopedPointer<CMedIOHeader> mainHeader(header);
    QVERIFY(out->open(QIODevice::WriteOnly) && out->writeMainHeader(*mainHeader));
    QVERIFY(out->writeVolume(volumes[0], 1));
    QVERIFY(out->writeVolume(volumes[1], 2));
    out->close();
  }

  QScopedPointer<CMedIOData> in(openFile(name));
  QVERIFY(in.isNull() == false);
  QCOMPARE(in->frameNumbers().size(), 2);
  QJsonObject fileAttributes;
  QVERIFY(in->readAttributes(fileAttributes));
  const QJsonArray frames = fileAttributes.value("Frames").toArray();
  for(int f = 0; f < 2; f++)
  {
    CMedIOVolume v;
    QVERIFY(in->readVolume(v, in->frameNumbers().at(f)));

    // the volume as written
    QCOMPARE(v.dimension(0), nx);
    QCOMPARE(v.dimension(1), ny);
    QCOMPARE(v.dimension(2), nz);
    QVERIFY(v.reorient(volumes[f].orientation()));
    for(int i = 0; i < nx * ny * nz; i++)
      QCOMPARE(v.value(i), double(i + 1));
    QCOMPARE(v.frameStart(), 10.0 + 20.0 * f);
    QCOMPARE(v.frameDuration(), 20.0);

    // its attributes: those of the frame in the file, with the stored ones of the volume
    const QJsonObject attributes = v.attributes();
    QCOMPARE(attributes, frames.at(f).toObject());
    // (NIfTI files give the durations of all frames with their main header: FrameDuration)
    if(t.format != CMedIOData::NIFTI)
      QCOMPARE(attributes.value("ActualFrameDuration").toDouble(), 20000.0);
    const double expected[] = { 1.25 + f, 1.5 + f, 19000.0 + 20000.0 * f };
    const char* const keys[] = { "DecayFactor", "DeadTimeFactor", "FrameReferenceTime" };
    for(int k = 0; k < 3; k++)
    {
      if(stored.contains(keys[k]))
        QVERIFY2(qAbs(attributes.value(keys[k]).toDouble() - expected[k]) < 1e-6 * expected[k], keys[k]);
      else
        QVERIFY2(attributes.contains(keys[k]) == false ||
                 qAbs(attributes.value(keys[k]).toDouble() - expected[k]) > 1e-6 * expected[k], keys[k]);
    }
  }
}

// a frame read as volume has the attributes of its sub header, and keeps those the target
// stores when it is written into a file of another format
void TestConversions::volumeAttributesOfFiles_data()
{
  allFormats_data();
}

void TestConversions::volumeAttributesOfFiles()
{
  QFETCH(MedIOTestFile, file);
  QFETCH(int, target);
  if(file.path.isEmpty())
    QSKIP("no test data");
  const Target& t = Targets[target];
  if(t.format == CMedIOData::HDF5 && CHDF5File::hasSupport() == false)
    QSKIP("no HDF5 support");

  const QString sourceName = fileToOpen(file);
  const QString name = m_tmp.filePath(QString("volume-") + QString(file.relativePath).replace('/', '_') + t.suffix);
  QString error;
  QVERIFY2(convert(sourceName, name, t.format, &error), qPrintable(error));

  QScopedPointer<CMedIOData> source(openFile(sourceName));
  QScopedPointer<CMedIOData> written(openFile(name));
  QVERIFY(source.isNull() == false && written.isNull() == false);
  QJsonObject sourceAttributes;
  QVERIFY(source->readAttributes(sourceAttributes));
  const QJsonArray sourceFrames = sourceAttributes.value("Frames").toArray();
  const QList<short> numbers = source->frameNumbers();
  const QList<short> writtenNumbers = written->frameNumbers();
  QCOMPARE(writtenNumbers.size(), numbers.size());

  for(int f = 0; f < numbers.size(); f++)
  {
    CMedIOVolume v, w;
    QVERIFY(source->readVolume(v, numbers.at(f)) && written->readVolume(w, writtenNumbers.at(f)));
    // the attributes of the frame as readAttributes() gives them
    QCOMPARE(v.attributes(), f < sourceFrames.size() ? sourceFrames.at(f).toObject() : QJsonObject());

    // ECAT7 and HDF5 files store the decay factor, Philips and HDF5 files and DICOM
    // series the dead time factor
    const bool decay = (t.format == CMedIOData::ECAT || t.format == CMedIOData::NIFTI || t.format == CMedIOData::HDF5);
    const bool deadTime = (t.format == CMedIOData::Philips || t.format == CMedIOData::NIFTI || t.format == CMedIOData::HDF5 ||
                           t.format == CMedIOData::DICOM);
    if(decay && v.attributes().contains("DecayFactor"))
      QCOMPARE(w.attributes().value("DecayFactor"), v.attributes().value("DecayFactor"));
    if(deadTime && v.attributes().contains("DeadTimeFactor"))
      QCOMPARE(w.attributes().value("DeadTimeFactor"), v.attributes().value("DeadTimeFactor"));
  }
}

//---------------------------------------------------------------------------------------------
// volumes with oblique voxel axes

namespace {

// 4 x 3 x 2 voxels with the values 1..24 (value = 1 + i + 4 * (j + 3 * k)) and voxel axes
// rotated about z: LPS position (mm) of voxel (i, j, k)
//   x = 1.6 i - 1.5 j - 3,  y = 1.2 i + 2 j - 2.5,  z = -3 k + 10
// (voxel sizes 2 x 2.5 x 3 mm, orthogonal axes; closest patient axes: "LPI")
const int ObliqueDims[3] = { 4, 3, 2 };
const double ObliqueAffine[3][4] = { { 1.6, -1.5, 0.0, -3.0 }, { 1.2, 2.0, 0.0, -2.5 }, { 0.0, 0.0, -3.0, 10.0 } };

// the same voxels without the rotation: what the closest patient axes describe
const double AlignedAffine[3][4] = { { 2.0, 0.0, 0.0, -3.0 }, { 0.0, 2.5, 0.0, -2.5 }, { 0.0, 0.0, -3.0, 10.0 } };

CMedIOVolume testVolume(const double affine[3][4], double start = 10.0)
{
  const int count = ObliqueDims[0] * ObliqueDims[1] * ObliqueDims[2];
  QByteArray data(count * int(sizeof(float)), '\0');
  float* values = reinterpret_cast<float*>(data.data());
  for(int i = 0; i < count; i++)
    values[i] = float(i + 1);

  CMedIOVolume v;
  if(v.setData(ObliqueDims[0], ObliqueDims[1], ObliqueDims[2], CMedIOVolume::Float32, data))
  {
    v.setAffine(affine);
    v.setFrameStart(start);
    v.setFrameDuration(20.0);
  }
  return v;
}

// every voxel of a volume read from a file has the position of the voxel with its value
// in the oblique volume, in whatever order the file stores the voxels. The expected
// positions are computed here from the formulas above, not by libmedio.
void compareObliquePositions(const CMedIOVolume& w)
{
  QCOMPARE(w.voxelCount(), qint64(24));
  QVector<bool> found(24, false);
  for(int k = 0; k < w.dimension(2); k++)
    for(int j = 0; j < w.dimension(1); j++)
      for(int i = 0; i < w.dimension(0); i++)
      {
        const double value = w.value(i + qint64(w.dimension(0)) * (j + qint64(w.dimension(1)) * k));
        const int index = int(value + 0.5) - 1;
        QVERIFY2(index >= 0 && index < 24 && std::fabs(value - (index + 1)) < 1e-5 && found[index] == false, "voxel values");
        found[index] = true;

        const int si = index % 4, sj = (index / 4) % 3, sk = index / 12;
        const double expected[3] = { 1.6 * si - 1.5 * sj - 3.0, 1.2 * si + 2.0 * sj - 2.5, -3.0 * sk + 10.0 };
        double p[3];
        w.position(i, j, k, p);
        for(int a = 0; a < 3; a++)
          QVERIFY2(std::fabs(p[a] - expected[a]) < 1e-4,
                   qPrintable(QString("voxel with value %1: coordinate %2 is %3 instead of %4").arg(index + 1).arg(a).arg(p[a]).arg(expected[a])));
      }
}

// the files of a file object that exist
QStringList existingFiles(const CMedIOData* file)
{
  QStringList names;
  foreach(const QString& name, file->fileNames())
  {
    if(QFileInfo::exists(name))
      names << name;
  }
  return names;
}

} // namespace

// The oblique volume resampled onto the patient axes, by hand: the centers of its voxels
// lie in x = -6..1.8 (7.8 mm: 4 steps of 2 mm), y = -2.5..5.1 (7.6 mm: 4 steps of 2.5 mm)
// and z = 7..10, which gives 5 x 5 x 2 voxels around the same center (-2.1, 1.3, 8.5):
//   x = -6.1 + 2 a,  y = -3.7 + 2.5 b,  z = 10 - 3 c
// Its axes are 1.05 voxels off the patient axes (CMedIOVolume::obliqueDeviation(): the
// corner 1.5 and 1 voxels from the center is moved by 0.4 x 1.5 + 1.5 x 1 = 2.1 mm along
// x). Taken as the patient axes without resampling (a tolerance above that), the volume
// keeps its center: x = -5.1 + 2 i, y = -1.2 + 2.5 j, z = 10 - 3 k.
namespace {

// the difference allowed between the values of the test volume (1 to 24) read from a file
// and the expected ones. Resampled values are no whole numbers, so the images of a DICOM
// series hold them rounded (see DicomRounding)
double valueTolerance(CMedIOData::Format format)
{
  return format == CMedIOData::DICOM ? 1e-4 + 24.0 * DicomRounding : 1e-4;
}

const double ResampledAffine[3][4] = { { 2.0, 0.0, 0.0, -6.1 }, { 0.0, 2.5, 0.0, -3.7 }, { 0.0, 0.0, -3.0, 10.0 } };
const double CenteredAffine[3][4] = { { 2.0, 0.0, 0.0, -5.1 }, { 0.0, 2.5, 0.0, -1.2 }, { 0.0, 0.0, -3.0, 10.0 } };

// the volume (in the orientation LPI) has the affine; Philips files store no position
// within the planes
void compareAffine(const CMedIOVolume& w, const double affine[3][4], CMedIOData::Format format)
{
  for(int i = 0; i < 3; i++)
    for(int j = 0; j < 4; j++)
    {
      if(format == CMedIOData::Philips && j == 3 && i < 2)
        continue;
      QVERIFY2(std::fabs(w.affine(i, j) - affine[i][j]) < 1e-4,
               qPrintable(QString("affine[%1][%2] is %3 instead of %4").arg(i).arg(j).arg(w.affine(i, j)).arg(affine[i][j])));
    }
}

// write the two frames into a new file with the settings given, its main header made
// from the first one with the same settings; false if the header or a frame is refused
bool writeFrames(const QString& name, CMedIOData::Format format, const CMedIOVolume frames[2],
                 CMedIOData::ObliqueHandling handling, CMedIOVolume::Interpolation interpolation, double tolerance,
                 bool* resampled)
{
  CMedIOHeader* header = NULL;
  if(CMedIOData::mainHeaderFromVolume(frames[0], format, 2, header, handling, interpolation, tolerance) == false || header == NULL)
    return false;
  QScopedPointer<CMedIOHeader> mainHeader(header);
  QScopedPointer<CMedIOData> out(CMedIODataFactory::createForWriting(name, format));
  if(out.isNull())
    return false;
  out->setObliqueHandling(handling);
  out->setResampleInterpolation(interpolation);
  out->setObliqueTolerance(tolerance);
  bool result = out->open(QIODevice::WriteOnly) && out->writeMainHeader(*mainHeader);
  *resampled = true;
  for(int f = 0; f < 2 && result; f++)
  {
    result = out->writeVolume(frames[f], short(f + 1));
    *resampled = *resampled && out->wasResampled();
  }
  out->close();
  if(result == false)
    out->removeFiles();
  return result && out->errorStatus() == CMedIOData::MERR_Ok;
}

} // namespace

void TestConversions::obliqueVolumes_data()
{
  QTest::addColumn<int>("target");
  QTest::addColumn<bool>("stored");

  // NIfTI (qform/sform), HDF5 (affine) and DICOM (Image Orientation (Patient)) store the
  // directions of the voxel axes; ECAT7 and Philips headers and Interfile headers as STIR
  // writes them have voxel sizes and offsets only
  QTest::newRow("ECAT7") << 0 << false;
  QTest::newRow("NIfTI") << 1 << true;
  QTest::newRow("Philips") << 2 << false;
  QTest::newRow("Interfile") << 3 << false;
  QTest::newRow("HDF5") << 4 << true;
  QTest::newRow("DICOM") << 5 << true;
}

// Volumes with oblique axes written with writeVolume(): kept by the formats that store
// the axes; for the others brought onto the patient axes as the settings of the file say
void TestConversions::obliqueVolumes()
{
  QFETCH(int, target);
  QFETCH(bool, stored);
  const Target& t = Targets[target];
  if(t.format == CMedIOData::HDF5 && CHDF5File::hasSupport() == false)
    QSKIP("no HDF5 support");

  const CMedIOVolume frames[2] = { testVolume(ObliqueAffine, 10.0), testVolume(ObliqueAffine, 30.0) };
  const CMedIOVolume aligned = testVolume(AlignedAffine);
  QVERIFY(frames[0].isEmpty() == false && frames[1].isEmpty() == false && aligned.isEmpty() == false);
  QCOMPARE(frames[0].orientation(), QString("LPI"));
  QVERIFY(std::fabs(frames[0].obliqueDeviation() - 1.05) < 1e-9);

  // hand computed positions of the oblique volume, e.g. of its last voxel (3, 2, 1):
  // x = 4.8 - 3 - 3, y = 3.6 + 4 - 2.5, z = -3 + 10
  double p[3];
  frames[0].position(3, 2, 1, p);
  QVERIFY(std::fabs(p[0] + 1.2) < 1e-12 && std::fabs(p[1] - 5.1) < 1e-12 && std::fabs(p[2] - 7.0) < 1e-12);

  // the settings of a new file
  {
    QScopedPointer<CMedIOData> file(CMedIODataFactory::createForWriting(m_tmp.filePath(QString("settings") + t.suffix), t.format));
    QVERIFY(file.isNull() == false);
    QCOMPARE(file->obliqueHandling(), CMedIOData::ResampleIfNeeded);
    QCOMPARE(file->resampleInterpolation(), CMedIOVolume::Trilinear);
    QCOMPARE(file->obliqueTolerance(), 0.1);
    QVERIFY(file->wasResampled() == false);
    file->setObliqueTolerance(0.25);
    QCOMPARE(file->obliqueTolerance(), 0.25);
    file->setObliqueTolerance(-1.0);   // ignored
    QCOMPARE(file->obliqueTolerance(), 0.25);
    file->setObliqueTolerance(0.0);
    QCOMPARE(file->obliqueTolerance(), 0.0);
  }

  struct Case
  {
    const char* name;
    CMedIOData::ObliqueHandling handling;
    CMedIOVolume::Interpolation interpolation;
    double tolerance;
    bool written;              // formats without rotation
    bool resampled;
    const double (*affine)[4]; // of the frames read (formats without rotation)
  };
  const Case cases[] = {
    { "default", CMedIOData::ResampleIfNeeded, CMedIOVolume::Trilinear, 0.1, true, true, ResampledAffine },
    { "nearest", CMedIOData::ResampleIfNeeded, CMedIOVolume::NearestNeighbor, 0.1, true, true, ResampledAffine },
    { "always", CMedIOData::ResampleAlways, CMedIOVolume::Trilinear, 0.1, true, true, ResampledAffine },
    // the axes are 1.05 voxels off: within a tolerance of 1.1 voxels, in every mode
    { "tolerance", CMedIOData::ResampleIfNeeded, CMedIOVolume::Trilinear, 1.1, true, false, CenteredAffine },
    { "tolerance-fail", CMedIOData::FailOnOblique, CMedIOVolume::Trilinear, 1.1, true, false, CenteredAffine },
    { "just-outside", CMedIOData::ResampleIfNeeded, CMedIOVolume::Trilinear, 1.0, true, true, ResampledAffine },
    { "closest", CMedIOData::ClosestAxes, CMedIOVolume::Trilinear, 0.1, true, false, AlignedAffine },
    { "fail", CMedIOData::FailOnOblique, CMedIOVolume::Trilinear, 0.1, false, false, NULL }
  };

  for(unsigned n = 0; n < sizeof(cases) / sizeof(cases[0]); n++)
  {
    const Case& c = cases[n];
    const QString name = m_tmp.filePath(QString("oblique-%1-%2%3").arg(t.name, c.name, t.suffix));
    // the formats that store the axes take the volume as it is, unless every volume is resampled
    const bool keeps = stored && c.handling != CMedIOData::ResampleAlways;
    const bool resamples = keeps ? false : (c.resampled || (stored && c.tolerance < 1.05));
    const double (*affine)[4] = keeps ? ObliqueAffine : (resamples ? ResampledAffine : c.affine);

    bool resampled = false;
    const bool written = writeFrames(name, t.format, frames, c.handling, c.interpolation, c.tolerance, &resampled);
    QVERIFY2(written == (stored || c.written), c.name);
    if(written == false)
    {
      // nothing is left of a file that refused a frame, and one without rotation takes
      // the volume without rotation as before
      QScopedPointer<CMedIOData> out(CMedIODataFactory::createForWriting(name, t.format));
      QVERIFY2(existingFiles(out.data()).isEmpty(), c.name);
      CMedIOHeader* header = NULL;
      QVERIFY(CMedIOData::mainHeaderFromVolume(aligned, t.format, 1, header) && header != NULL);
      QScopedPointer<CMedIOHeader> mainHeader(header);
      out->setObliqueHandling(CMedIOData::FailOnOblique);
      QVERIFY(out->open(QIODevice::WriteOnly) && out->writeMainHeader(*mainHeader));
      QVERIFY(out->writeVolume(frames[0], 1) == false);
      QVERIFY(out->errorStatus() != CMedIOData::MERR_Ok);
      QVERIFY(out->writeVolume(aligned, 1));
      QCOMPARE(out->errorStatus(), CMedIOData::MERR_Ok);
      QVERIFY(out->wasResampled() == false);
      out->close();
      QScopedPointer<CMedIOData> in(openFile(name));
      QVERIFY(in.isNull() == false);
      QCOMPARE(in->frameNumbers().size(), 1);
      CMedIOVolume w;
      QVERIFY(in->readVolume(w, in->frameNumbers().first()) && w.reorient("LPI"));
      compareAffine(w, AlignedAffine, t.format);
      for(int i = 0; i < 24; i++)
        QCOMPARE(w.value(i), double(i + 1));
      continue;
    }
    QVERIFY2(resampled == resamples, c.name);

    // the frames expected: as they are, or resampled (the values of
    // CMedIOVolume::resampleToPatientAxes() are tested in testMedIOVolume)
    CMedIOVolume expected = frames[0];
    if(resamples)
      QVERIFY(expected.resampleToPatientAxes(c.interpolation));

    QScopedPointer<CMedIOData> in(openFile(name));
    QVERIFY2(in.isNull() == false, c.name);
    QCOMPARE(in->dataFormat(), t.format);
    QCOMPARE(in->frameNumbers().size(), 2);
    for(int f = 0; f < 2; f++)
    {
      CMedIOVolume w;
      QVERIFY(in->readVolume(w, in->frameNumbers().at(f)));
      QVERIFY(in->wasResampled() == false);
      QCOMPARE(w.hasObliqueAxes(), keeps);
      if(keeps)
      {
        // every voxel at its position, in whatever order the file stores the voxels
        compareObliquePositions(w);
        if(QTest::currentTestFailed())
          return;
      }
      QVERIFY(w.reorient("LPI"));
      QCOMPARE(w.voxelCount(), expected.voxelCount());
      QCOMPARE(w.dimension(0), resamples ? 5 : 4);
      QCOMPARE(w.dimension(1), resamples ? 5 : 3);
      QCOMPARE(w.dimension(2), 2);
      compareAffine(w, affine, t.format);
      if(QTest::currentTestFailed())
        QFAIL(c.name);
      for(qint64 i = 0; i < w.voxelCount(); i++)
        QVERIFY2(std::fabs(w.value(i) - expected.value(i)) < valueTolerance(t.format), c.name);
      QCOMPARE(w.frameStart(), 10.0 + 20.0 * f);
      QCOMPARE(w.frameDuration(), 20.0);
    }
  }

  if(stored == false)
    return;

  // a file of the format with the oblique frames, converted into every format: kept by
  // those that store the axes, resampled for the others (the main header of the source
  // in their representation describes the resampled frames)
  const QString name = m_tmp.filePath(QString("oblique-%1-default%2").arg(t.name, t.suffix));
  for(unsigned k = 0; k < sizeof(Targets) / sizeof(Targets[0]); k++)
  {
    const Target& next = Targets[k];
    if(next.format == CMedIOData::HDF5 && CHDF5File::hasSupport() == false)
      continue;
    const bool keeps = (next.format == CMedIOData::NIFTI || next.format == CMedIOData::HDF5 || next.format == CMedIOData::DICOM);
    const QString converted = m_tmp.filePath(QString("oblique-%1-to-%2%3").arg(t.name, next.name, next.suffix));
    QString error;
    QVERIFY2(convert(name, converted, next.format, &error), qPrintable(QString(next.name) + ": " + error));
    QScopedPointer<CMedIOData> result(openFile(converted));
    QVERIFY(result.isNull() == false);
    QCOMPARE(result->frameNumbers().size(), 2);
    for(int f = 0; f < 2; f++)
    {
      CMedIOVolume w;
      QVERIFY(result->readVolume(w, result->frameNumbers().at(f)));
      if(keeps)
        compareObliquePositions(w);
      else
      {
        QVERIFY(w.hasObliqueAxes() == false && w.reorient("LPI"));
        QCOMPARE(w.dimension(0), 5); QCOMPARE(w.dimension(1), 5); QCOMPARE(w.dimension(2), 2);
        compareAffine(w, ResampledAffine, next.format);
      }
      if(QTest::currentTestFailed())
        QFAIL(next.name);
    }
  }

  // read as volumes on the patient axes (ResampleAlways): resampled, with the attributes
  // of the frames; the other settings read the frames as they are
  {
    QScopedPointer<CMedIOData> in(openFile(name));
    QVERIFY(in.isNull() == false);
    CMedIOVolume w, expected = frames[0];
    QVERIFY(in->readVolume(w, 1) && w.hasObliqueAxes() && in->wasResampled() == false);
    in->setObliqueHandling(CMedIOData::ResampleAlways);
    in->setResampleInterpolation(CMedIOVolume::NearestNeighbor);
    QVERIFY(in->readVolume(w, 2) && in->wasResampled());
    QVERIFY(w.hasObliqueAxes() == false && w.reorient("LPI"));
    QVERIFY(expected.resampleToPatientAxes(CMedIOVolume::NearestNeighbor));
    compareAffine(w, ResampledAffine, t.format);
    QCOMPARE(w.voxelCount(), expected.voxelCount());
    for(qint64 i = 0; i < w.voxelCount(); i++)
      QVERIFY(std::fabs(w.value(i) - expected.value(i)) < valueTolerance(t.format));
    QCOMPARE(w.frameStart(), 30.0);

    // with a tolerance above the deviation: the voxels of the file on the closest axes
    in->setObliqueTolerance(2.0);
    QVERIFY(in->readVolume(w, 1) && in->wasResampled() == false);
    QVERIFY(w.hasObliqueAxes() == false && w.reorient("LPI"));
    compareAffine(w, CenteredAffine, t.format);
    for(int i = 0; i < 24; i++)
      QVERIFY(std::fabs(w.value(i) - (i + 1)) < 1e-5);
  }

  // a NIfTI file with other voxel axes does not take the volume: neither one without
  // rotation nor one with another rotation
  if(t.format == CMedIOData::NIFTI)
  {
    const double other[3][4] = { { 1.2, -2.0, 0.0, -3.0 }, { 1.6, 1.5, 0.0, -2.5 }, { 0.0, 0.0, -3.0, 10.0 } };
    const CMedIOVolume sources[2] = { aligned, testVolume(other) };
    for(int k = 0; k < 2; k++)
    {
      const QString otherName = m_tmp.filePath(QString("oblique-other-axes-%1.nii").arg(k));
      CMedIOHeader* header = NULL;
      QVERIFY(CMedIOData::mainHeaderFromVolume(sources[k], t.format, 1, header) && header != NULL);
      QScopedPointer<CMedIOHeader> mainHeader(header);
      QScopedPointer<CMedIOData> out(CMedIODataFactory::createForWriting(otherName, t.format));
      QVERIFY(out.isNull() == false);
      QVERIFY(out->open(QIODevice::WriteOnly) && out->writeMainHeader(*mainHeader));
      QVERIFY(out->writeVolume(frames[0], 1) == false);
      QVERIFY(out->errorStatus() != CMedIOData::MERR_Ok);
      QVERIFY(out->writeVolume(sources[k], 1));
      out->close();
      QVERIFY(existingFiles(out.data()).isEmpty() == false && out->removeFiles());
    }
  }
}

// An oblique NIfTI or HDF5 file or DICOM series read with readMatrix() and readMainHeader(): in the
// representation of the formats without rotation the frames are on the patient axes (as
// the settings of the file say), with headers describing them; written with
// writeMatrix(), the matrix of the file itself is brought onto the patient axes by the
// file written.
void TestConversions::obliqueMatrices_data()
{
  QTest::addColumn<int>("source");
  QTest::addColumn<int>("target");

  const int sources[] = { 1, 4, 5 };
  for(unsigned s = 0; s < sizeof(sources) / sizeof(sources[0]); s++)
    for(int target = 0; target < int(sizeof(Targets) / sizeof(Targets[0])); target++)
      QTest::newRow(qPrintable(QString("%1 -> %2").arg(Targets[sources[s]].name, Targets[target].name))) << sources[s] << target;
}

void TestConversions::obliqueMatrices()
{
  QFETCH(int, source);
  QFETCH(int, target);
  const Target& s = Targets[source];
  const Target& t = Targets[target];
  if((s.format == CMedIOData::HDF5 || t.format == CMedIOData::HDF5) && CHDF5File::hasSupport() == false)
    QSKIP("no HDF5 support");
  const bool stored = (t.format == CMedIOData::NIFTI || t.format == CMedIOData::HDF5 || t.format == CMedIOData::DICOM);

  // the source: a file of the oblique volume
  const CMedIOVolume frames[2] = { testVolume(ObliqueAffine, 10.0), testVolume(ObliqueAffine, 30.0) };
  const QString sourceName = m_tmp.filePath(QString("oblique-matrix-source-%1-%2%3").arg(s.name, t.name, s.suffix));
  bool resampled = true;
  QVERIFY(writeFrames(sourceName, s.format, frames, CMedIOData::ResampleIfNeeded, CMedIOVolume::Trilinear, 0.1, &resampled));
  QVERIFY(resampled == false);
  CMedIOVolume expected = frames[0];
  QVERIFY(expected.resampleToPatientAxes());

  struct Case { const char* name; CMedIOData::ObliqueHandling handling; };
  const Case cases[] = { { "default", CMedIOData::ResampleIfNeeded }, { "always", CMedIOData::ResampleAlways },
                         { "closest", CMedIOData::ClosestAxes }, { "fail", CMedIOData::FailOnOblique } };
  for(unsigned n = 0; n < sizeof(cases) / sizeof(cases[0]); n++)
  {
    const Case& c = cases[n];
    QScopedPointer<CMedIOData> in(openFile(sourceName));
    QVERIFY(in.isNull() == false);
    in->setObliqueHandling(c.handling);
    const bool resamples = (c.handling == CMedIOData::ResampleAlways) || (c.handling == CMedIOData::ResampleIfNeeded && stored == false);
    const bool fails = (c.handling == CMedIOData::FailOnOblique && stored == false);

    // the main header and the matrices in the representation of the target
    CMedIOHeader* header = NULL;
    QCOMPARE(in->readMainHeader(header, t.format) && header != NULL, fails == false);
    QScopedPointer<CMedIOHeader> mainHeader(header);
    QCOMPARE(in->wasResampled(), resamples);
    QByteArray* data = NULL;
    CMedIOHeader* subHeader = NULL;
    QCOMPARE(in->readMatrix(data, subHeader, t.format, short(2)) && data != NULL && subHeader != NULL, fails == false);
    QScopedPointer<QByteArray> matrix(data);
    QScopedPointer<CMedIOHeader> matrixHeader(subHeader);
    QCOMPARE(in->wasResampled(), resamples);
    if(fails)
    {
      QVERIFY(in->errorStatus() != CMedIOData::MERR_Ok);
      continue;
    }

    // the ECAT7 representation: dimensions and voxel sizes (cm) of the frame returned
    if(t.format == CMedIOData::ECAT)
    {
      const CECAT7SubHeaderImage* ecat = dynamic_cast<const CECAT7SubHeaderImage*>(matrixHeader.data());
      QVERIFY(ecat != NULL);
      QCOMPARE(int(ecat->x_Dimension()), resamples ? 5 : 4);
      QCOMPARE(int(ecat->y_Dimension()), resamples ? 5 : 3);
      QCOMPARE(int(ecat->z_Dimension()), 2);
      QVERIFY(std::fabs(ecat->x_Pixel_Size() - 0.2) < 1e-6);
      QVERIFY(std::fabs(ecat->y_Pixel_Size() - 0.25) < 1e-6);
      // the center of the planes: (-2.1, 1.3) mm resampled, and for the closest axes
      // x = -3 + 1.5 x 2, y = -2.5 + 1 x 2.5 (voxel (0, 0, 0) keeps its position)
      QVERIFY(std::fabs(ecat->x_Offset() - (resamples ? -0.21 : 0.0)) < 1e-5);
      QVERIFY(std::fabs(ecat->y_Offset() - (resamples ? 0.13 : 0.0)) < 1e-5);
      const CECAT7MainHeader* ecatMain = dynamic_cast<const CECAT7MainHeader*>(mainHeader.data());
      QVERIFY(ecatMain != NULL);
      QCOMPARE(int(ecatMain->num_Planes()), 2);
      QCOMPARE(int(ecatMain->num_Frames()), 2);
      // (the whole numbers of the volume are 16 bit integers in the images of a DICOM
      // series; resampled values are float32)
      const int bytes = (s.format == CMedIOData::DICOM) ? int(sizeof(qint16)) : int(sizeof(float));
      QCOMPARE(matrix->size(), resamples ? 50 * int(sizeof(float)) : 24 * bytes);
    }

    // written into a file of the target with writeMatrix(): the frames of the source, on
    // the patient axes where the representation has no rotation
    const QString name = m_tmp.filePath(QString("oblique-matrix-%1-%2-%3%4").arg(s.name, t.name, c.name, t.suffix));
    {
      QScopedPointer<CMedIOData> out(CMedIODataFactory::createForWriting(name, t.format));
      QVERIFY(out.isNull() == false);
      QVERIFY(out->open(QIODevice::WriteOnly) && out->writeMainHeader(*mainHeader));
      for(short f = 1; f <= 2; f++)
      {
        QByteArray* frameData = NULL;
        CMedIOHeader* frameHeader = NULL;
        QVERIFY(in->readMatrix(frameData, frameHeader, t.format, f) && frameData != NULL && frameHeader != NULL);
        const bool written = out->writeMatrix(*frameData, *frameHeader, f, mainHeader.data());
        delete frameData;
        delete frameHeader;
        QVERIFY2(written, c.name);
        QVERIFY(out->wasResampled() == false);   // the matrix was resampled when it was read
      }
      out->close();
    }
    QScopedPointer<CMedIOData> written(openFile(name));
    QVERIFY(written.isNull() == false);
    QCOMPARE(written->frameNumbers().size(), 2);
    for(int f = 0; f < 2; f++)
    {
      CMedIOVolume w;
      QVERIFY(written->readVolume(w, written->frameNumbers().at(f)));
      if(resamples)
      {
        QVERIFY(w.hasObliqueAxes() == false && w.reorient("LPI"));
        compareAffine(w, ResampledAffine, t.format);
        QCOMPARE(w.voxelCount(), expected.voxelCount());
        for(qint64 i = 0; i < w.voxelCount(); i++)
          QVERIFY2(std::fabs(w.value(i) - expected.value(i)) < valueTolerance(t.format), c.name);
      }
      else if(stored)
        compareObliquePositions(w);
      else
      {
        // the closest axes: the voxels of the file at other positions
        QVERIFY(w.hasObliqueAxes() == false && w.reorient("LPI"));
        compareAffine(w, AlignedAffine, t.format);
        for(int i = 0; i < 24; i++)
          QVERIFY(std::fabs(w.value(i) - (i + 1)) < 1e-5);
      }
      if(QTest::currentTestFailed())
        QFAIL(c.name);
      QVERIFY(std::fabs(w.frameStart() - (10.0 + 20.0 * f)) < 1e-3);
    }
  }

  // the matrix of the file in its own format (with its rotation), written into a file of
  // the target: the file written brings it onto the patient axes
  QScopedPointer<CMedIOData> in(openFile(sourceName));
  QVERIFY(in.isNull() == false);
  CMedIOHeader* header = NULL;
  QVERIFY(in->readMainHeader(header, t.format) && header != NULL);
  QScopedPointer<CMedIOHeader> mainHeader(header);
  CMedIOHeader* ownMain = NULL;
  QVERIFY(in->readMainHeader(ownMain) && ownMain != NULL);
  QScopedPointer<CMedIOHeader> ownMainHeader(ownMain);
  const QString name = m_tmp.filePath(QString("oblique-own-matrix-%1-%2%3").arg(s.name, t.name, t.suffix));
  QScopedPointer<CMedIOData> out(CMedIODataFactory::createForWriting(name, t.format));
  QVERIFY(out.isNull() == false && out->open(QIODevice::WriteOnly) && out->writeMainHeader(*mainHeader));
  for(short f = 1; f <= 2; f++)
  {
    QByteArray* data = NULL;
    CMedIOHeader* subHeader = NULL;
    QVERIFY(in->readMatrix(data, subHeader, f) && data != NULL && subHeader != NULL);
    QVERIFY(in->wasResampled() == false);
    const bool written = out->writeMatrix(*data, *subHeader, f, ownMainHeader.data());
    delete data;
    delete subHeader;
    QVERIFY(written);
    QCOMPARE(out->wasResampled(), stored == false);
  }
  out->close();
  QScopedPointer<CMedIOData> written(openFile(name));
  QVERIFY(written.isNull() == false);
  CMedIOVolume w;
  QVERIFY(written->readVolume(w, written->frameNumbers().value(1, -1)));
  if(stored)
    compareObliquePositions(w);
  else
  {
    QVERIFY(w.hasObliqueAxes() == false && w.reorient("LPI"));
    compareAffine(w, ResampledAffine, t.format);
    for(qint64 i = 0; i < w.voxelCount(); i++)
      QVERIFY(std::fabs(w.value(i) - expected.value(i)) < valueTolerance(t.format));
  }
}

// the settings new files start with, also used by mainHeaderFromVolume() without settings
void TestConversions::obliqueDefaults()
{
  QCOMPARE(CMedIOData::defaultObliqueHandling(), CMedIOData::ResampleIfNeeded);
  QCOMPARE(CMedIOData::defaultResampleInterpolation(), CMedIOVolume::Trilinear);
  QCOMPARE(CMedIOData::defaultObliqueTolerance(), 0.1);

  CMedIOData::setDefaultObliqueHandling(CMedIOData::FailOnOblique);
  CMedIOData::setDefaultResampleInterpolation(CMedIOVolume::NearestNeighbor);
  CMedIOData::setDefaultObliqueTolerance(0.5);
  CMedIOData::setDefaultObliqueTolerance(-2.0);   // ignored
  QScopedPointer<CMedIOData> file(CMedIODataFactory::createForWriting(m_tmp.filePath("defaults.v"), CMedIOData::ECAT));
  const CMedIOData::ObliqueHandling handling = file.isNull() ? CMedIOData::ResampleIfNeeded : file->obliqueHandling();
  const CMedIOVolume::Interpolation interpolation = file.isNull() ? CMedIOVolume::Trilinear : file->resampleInterpolation();
  const double tolerance = file.isNull() ? 0.0 : file->obliqueTolerance();
  const double defaultTolerance = CMedIOData::defaultObliqueTolerance();
  CMedIOHeader* header = NULL;
  const bool refused = (CMedIOData::mainHeaderFromVolume(testVolume(ObliqueAffine), CMedIOData::ECAT, 1, header) == false);
  delete header;

  // (restored before anything is verified: the other tests use the defaults)
  CMedIOData::setDefaultObliqueHandling(CMedIOData::ResampleIfNeeded);
  CMedIOData::setDefaultResampleInterpolation(CMedIOVolume::Trilinear);
  CMedIOData::setDefaultObliqueTolerance(0.1);

  QCOMPARE(handling, CMedIOData::FailOnOblique);
  QCOMPARE(interpolation, CMedIOVolume::NearestNeighbor);
  QCOMPARE(tolerance, 0.5);
  QCOMPARE(defaultTolerance, 0.5);
  QVERIFY(refused);

  // with the defaults: the header of the resampled volume (5 x 5 x 2 voxels)
  QVERIFY(CMedIOData::mainHeaderFromVolume(testVolume(ObliqueAffine), CMedIOData::ECAT, 1, header) && header != NULL);
  QVERIFY(dynamic_cast<const CECAT7MainHeader*>(header) != NULL);
  QCOMPARE(int(static_cast<const CECAT7MainHeader*>(header)->num_Planes()), 2);
  delete header;
  header = NULL;
  // an invalid tolerance is refused
  QVERIFY(CMedIOData::mainHeaderFromVolume(testVolume(ObliqueAffine), CMedIOData::ECAT, 1, header, CMedIOData::ResampleIfNeeded,
                                           CMedIOVolume::Trilinear, -1.0) == false);
  QVERIFY(header == NULL);
}

// The NIfTI header of an oblique volume: sform and qform as the NIfTI-1 standard defines
// them (RAS coordinates, voxel order of the files written by libmedio: planes from
// inferior to superior). Expected values by hand:
//   RAS position of NIfTI voxel (i, j, k) = LPS position of voxel (i, j, 1 - k) of the
//   volume with x and y negated:
//     x = -1.6 i + 1.5 j + 3,  y = -1.2 i - 2 j + 2.5,  z = 3 k + 7
//   qform: voxel sizes (2, 2.5, 3), qfac 1 (det > 0) and the rotation matrix
//     R = [[-0.8, 0.6, 0], [-0.6, -0.8, 0], [0, 0, 1]], a rotation about z by the angle
//     phi with cos(phi) = -0.8 and sin(phi) = -0.6, i.e. the quaternion
//     a = cos(phi/2) = sqrt((1 - 0.8) / 2) = sqrt(0.1), b = c = 0,
//     d = sin(phi)/(2a) = -0.3/sqrt(0.1) = -sqrt(0.9)
// A volume with sheared axes has no qform, an axis-aligned one the header as before.
void TestConversions::obliqueNiftiHeader()
{
  CMedIOHeader* header = NULL;
  QVERIFY(CMedIOData::mainHeaderFromVolume(testVolume(ObliqueAffine), CMedIOData::NIFTI, 1, header) && header != NULL);
  QScopedPointer<CMedIOHeader> mainHeader(header);
  const CNIFTI1MainHeader* nifti = dynamic_cast<const CNIFTI1MainHeader*>(header);
  QVERIFY(nifti != NULL);

  const double srow[3][4] = { { -1.6, 1.5, 0.0, 3.0 }, { -1.2, -2.0, 0.0, 2.5 }, { 0.0, 0.0, 3.0, 7.0 } };
  QCOMPARE(int(nifti->sform_Code()), 1);
  for(short j = 0; j < 4; j++)
  {
    QVERIFY2(std::fabs(nifti->srow_X(j) - srow[0][j]) < 1e-6, qPrintable(QString("srow_x[%1]").arg(j)));
    QVERIFY2(std::fabs(nifti->srow_Y(j) - srow[1][j]) < 1e-6, qPrintable(QString("srow_y[%1]").arg(j)));
    QVERIFY2(std::fabs(nifti->srow_Z(j) - srow[2][j]) < 1e-6, qPrintable(QString("srow_z[%1]").arg(j)));
  }

  const double sizes[4] = { 1.0, 2.0, 2.5, 3.0 };
  for(short i = 0; i < 4; i++)
    QVERIFY2(std::fabs(nifti->pix_Dim(i) - sizes[i]) < 1e-6, qPrintable(QString("pixdim[%1]").arg(i)));
  QCOMPARE(int(nifti->qform_Code()), 1);
  QVERIFY(std::fabs(nifti->quatern_B()) < 1e-6);
  QVERIFY(std::fabs(nifti->quatern_C()) < 1e-6);
  QVERIFY(std::fabs(nifti->quatern_D() + std::sqrt(0.9)) < 1e-6);
  QVERIFY(std::fabs(nifti->qoffset_X() - 3.0) < 1e-6);
  QVERIFY(std::fabs(nifti->qoffset_Y() - 2.5) < 1e-6);
  QVERIFY(std::fabs(nifti->qoffset_Z() - 7.0) < 1e-6);

  // sheared axes (x axis tilted towards y only): the sform alone
  const double sheared[3][4] = { { 2.0, 0.0, 0.0, -3.0 }, { 0.5, 2.5, 0.0, -2.5 }, { 0.0, 0.0, -3.0, 10.0 } };
  QVERIFY(CMedIOData::mainHeaderFromVolume(testVolume(sheared), CMedIOData::NIFTI, 1, header) && header != NULL);
  mainHeader.reset(header);
  nifti = dynamic_cast<const CNIFTI1MainHeader*>(header);
  QVERIFY(nifti != NULL);
  QCOMPARE(int(nifti->sform_Code()), 1);
  QCOMPARE(int(nifti->qform_Code()), 0);
  QVERIFY(std::fabs(nifti->srow_X(0) + 2.0) < 1e-6 && std::fabs(nifti->srow_X(1)) < 1e-6);
  QVERIFY(std::fabs(nifti->srow_Y(0) + 0.5) < 1e-6 && std::fabs(nifti->srow_Y(1) + 2.5) < 1e-6);

  // without rotation: qform and sform of the ECAT7 geometry (rotation by 180 degrees
  // about z), as before
  QVERIFY(CMedIOData::mainHeaderFromVolume(testVolume(AlignedAffine), CMedIOData::NIFTI, 1, header) && header != NULL);
  mainHeader.reset(header);
  nifti = dynamic_cast<const CNIFTI1MainHeader*>(header);
  QVERIFY(nifti != NULL);
  QCOMPARE(int(nifti->qform_Code()), 1);
  QCOMPARE(double(nifti->quatern_B()), 0.0);
  QCOMPARE(double(nifti->quatern_C()), 0.0);
  QCOMPARE(double(nifti->quatern_D()), 1.0);
  QCOMPARE(double(nifti->srow_X(0)), -2.0);
  QCOMPARE(double(nifti->srow_X(1)), 0.0);
  QCOMPARE(double(nifti->srow_Y(0)), 0.0);
  QCOMPARE(double(nifti->srow_Y(1)), -2.5);
}

//---------------------------------------------------------------------------------------------
// CMedIOData::mainHeaderFromMatrix(): an image a program holds in memory as matrices with
// their headers (no source file) is written into a file of every writable format

namespace {

// an image in memory: the main header and, per frame, the matrix and its header in the
// representation of a format
struct MemoryImage
{
  MemoryImage() : mainHeader(NULL) { }
  ~MemoryImage()
  {
    delete mainHeader;
    qDeleteAll(matrices);
    qDeleteAll(subHeaders);
  }

  CMedIOHeader* mainHeader;
  QList<QByteArray*> matrices;
  QList<CMedIOHeader*> subHeaders;

  private:
    Q_DISABLE_COPY(MemoryImage)
};

// read all frames of a file in the representation of a format; the file is closed afterwards
bool readIntoMemory(const QString& source, CMedIOData::Format representation, MemoryImage& image)
{
  QScopedPointer<CMedIOData> in(openFile(source));
  if(in.isNull() || in->readMainHeader(image.mainHeader, representation) == false || image.mainHeader == NULL)
    return false;

  foreach(short number, in->frameNumbers())
  {
    QByteArray* data = NULL;
    CMedIOHeader* subHeader = NULL;
    const bool read = in->readMatrix(data, subHeader, representation, number) && data != NULL && subHeader != NULL;
    image.matrices << data;
    image.subHeaders << subHeader;
    if(read == false)
      return false;
  }
  in->close();

  return image.matrices.isEmpty() == false;
}

// the main header passed with the matrices: the NIfTI representation of a frame is a
// main header itself and takes none
const CMedIOHeader* matrixMainHeader(const MemoryImage& image, CMedIOData::Format representation)
{
  return representation == CMedIOData::NIFTI ? NULL : image.mainHeader;
}

// the attributes of a frame: those of its sub header, for the NIfTI representation the
// entry of "Frames"
QJsonObject frameAttributes(const CMedIOHeader& subHeader, CMedIOData::Format representation)
{
  if(representation != CMedIOData::NIFTI)
    return subHeader.attributes();
  const QJsonArray frames = subHeader.attributes().value("Frames").toArray();
  return frames.isEmpty() ? QJsonObject() : frames.first().toObject();
}

// write the image into a new file: the main header made from the first matrix and its
// headers, then every matrix
bool writeFromMemory(const MemoryImage& image, CMedIOData::Format representation, const QString& target,
                     CMedIOData::Format format, QString* error)
{
  const CMedIOHeader* const matrixHeader = matrixMainHeader(image, representation);
  const int frames = image.matrices.size();

  CMedIOHeader* header = NULL;
  if(CMedIOData::mainHeaderFromMatrix(*image.matrices.first(), *image.subHeaders.first(), matrixHeader,
                                      format, frames, header) == false || header == NULL)
  {
    *error = "cannot make the main header";
    return false;
  }
  QScopedPointer<CMedIOHeader> mainHeader(header);
  if(mainHeader->medIOData() != NULL)
  {
    *error = "the main header is linked to a file";
    return false;
  }

  // a NIfTI file stores the frame attributes of all frames with its main header: the
  // header has those of the first frame, the others are given here
  if(format == CMedIOData::NIFTI && frames > 1)
  {
    QJsonArray all;
    foreach(const CMedIOHeader* subHeader, image.subHeaders)
      all.append(frameAttributes(*subHeader, representation));
    if(mainHeader->attributes().value("Frames").toArray().first() != all.first())
    {
      *error = "the main header does not have the attributes of the first frame";
      return false;
    }
    mainHeader->updateAttributes(QJsonObject{{"Frames", all}});
  }

  QScopedPointer<CMedIOData> out(CMedIODataFactory::createForWriting(target, format));
  if(out.isNull() || out->open(QIODevice::WriteOnly) == false || out->writeMainHeader(*mainHeader) == false)
  {
    *error = "cannot write the main header";
    return false;
  }
  for(int f = 0; f < frames; f++)
  {
    if(out->writeMatrix(*image.matrices.at(f), *image.subHeaders.at(f), short(f + 1), matrixHeader) == false)
    {
      *error = QString("cannot write frame %1").arg(f + 1);
      out->abort();
      return false;
    }
  }
  out->close();

  return true;
}

// the frames of an image held in the ECAT7 representation as float32 with the scale
// factor 1, as an application holds an image it works on (computed here, not by libmedio:
// value = stored value x scale factor; the calibration factor stays with the main header)
bool ecatMatricesToFloat(MemoryImage& image)
{
  for(int f = 0; f < image.matrices.size(); f++)
  {
    CECAT7SubHeaderImage* subHeader = dynamic_cast<CECAT7SubHeaderImage*>(image.subHeaders.at(f));
    if(subHeader == NULL)
      return false;
    const qint64 voxels = qint64(subHeader->x_Dimension()) * subHeader->y_Dimension() * subHeader->z_Dimension();
    const QByteArray& stored = *image.matrices.at(f);
    QByteArray values(int(voxels * qint64(sizeof(float))), '\0');
    float* out = reinterpret_cast<float*>(values.data());
    const double scale = subHeader->scale_Factor();
    switch(subHeader->data_Type())
    {
      case CECATSubHeader::ByteData:
        if(stored.size() < voxels) return false;
        for(qint64 i = 0; i < voxels; i++)
          out[i] = float(reinterpret_cast<const quint8*>(stored.constData())[i] * scale);
      break;
      case CECATSubHeader::SunShort:
        if(stored.size() < voxels * 2) return false;
        for(qint64 i = 0; i < voxels; i++)
          out[i] = float(reinterpret_cast<const qint16*>(stored.constData())[i] * scale);
      break;
      case CECATSubHeader::SunLong:
        if(stored.size() < voxels * 4) return false;
        for(qint64 i = 0; i < voxels; i++)
          out[i] = float(reinterpret_cast<const qint32*>(stored.constData())[i] * scale);
      break;
      case CECATSubHeader::IEEEFloat:
        if(stored.size() < voxels * 4) return false;
        for(qint64 i = 0; i < voxels; i++)
          out[i] = float(reinterpret_cast<const float*>(stored.constData())[i] * scale);
      break;
      default:
        return false;
    }
    *image.matrices[f] = values;
    subHeader->setData_Type(CECATSubHeader::IEEEFloat);
    subHeader->setScale_Factor(1.0f);
    subHeader->setImage_Min(0);
    subHeader->setImage_Max(0);
  }
  return true;
}

// the attributes of a file
QJsonObject attributesOf(const QString& name)
{
  QJsonObject attributes;
  QScopedPointer<CMedIOData> file(openFile(name));
  if(file.isNull() == false)
    file->readAttributes(attributes);
  return attributes;
}

// the keys two attribute objects differ in, with the path of nested objects and arrays
void attributeDifferences(const QJsonValue& a, const QJsonValue& b, const QString& path, QStringList& differences)
{
  if(a == b)
    return;
  if(a.isObject() && b.isObject())
  {
    const QJsonObject x = a.toObject();
    const QJsonObject y = b.toObject();
    QStringList keys = x.keys();
    foreach(const QString& key, y.keys())
      if(keys.contains(key) == false)
        keys << key;
    foreach(const QString& key, keys)
      attributeDifferences(x.value(key), y.value(key), path.isEmpty() ? key : path + "." + key, differences);
  }
  else if(a.isArray() && b.isArray() && a.toArray().size() == b.toArray().size())
  {
    for(int i = 0; i < a.toArray().size(); i++)
      attributeDifferences(a.toArray().at(i), b.toArray().at(i), QString("%1[%2]").arg(path).arg(i), differences);
  }
  else
    differences << QString("%1: %2 / %3").arg(path, QString::fromUtf8(QJsonDocument(QJsonArray() << a).toJson(QJsonDocument::Compact)).left(60),
                                               QString::fromUtf8(QJsonDocument(QJsonArray() << b).toJson(QJsonDocument::Compact)).left(60));
}

} // namespace

// Every test image, held in memory in the ECAT7 representation (main header, image sub
// headers and matrices, as an application has them), is written into every format. One
// image is also held in the representations of the other formats writeMatrix() takes.
// The file has the frames and attributes of the source; for the images of ECAT7 files it
// is also compared with the file the main header of the source file gives.
void TestConversions::mainHeaderFromMatrix_data()
{
  QTest::addColumn<MedIOTestFile>("file");
  QTest::addColumn<int>("representation");
  QTest::addColumn<int>("target");

  struct Representation { const char* name; CMedIOData::Format format; };
  const Representation others[] = { { "NIfTI", CMedIOData::NIFTI }, { "Philips", CMedIOData::Philips },
                                    { "Interfile", CMedIOData::Interfile } };

  bool any = false;
  foreach(const MedIOTestFile& file, m_data.files)
  {
    if(file.format == "raw" || file.relativePath.endsWith(".pair") || file.relativePath.endsWith(".syn"))
      continue;
    // (one of the DICOM series, a small one: reading a series takes most of the time of
    // a row, and the conversions of all of them are tested by allFormats())
    if(file.format == "dicom" && file.relativePath != "dicom/pet-bladder-static")
      continue;
    for(unsigned t = 0; t < sizeof(Targets) / sizeof(Targets[0]); t++)
    {
      QTest::newRow(qPrintable(file.relativePath + " as ECAT7 -> " + Targets[t].name))
          << file << int(CMedIOData::ECAT) << int(t);
      any = true;
      // (a NIfTI file stores all frames with the data type and scaling of the matrix its
      // main header is made from: the frames of this image have different scale factors,
      // see the float matrices of the ECAT7 representation below)
      if(file.relativePath != "ecat/pet-dynamic.v" || Targets[t].format == CMedIOData::NIFTI)
        continue;
      for(unsigned r = 0; r < sizeof(others) / sizeof(others[0]); r++)
        QTest::newRow(qPrintable(file.relativePath + " as " + others[r].name + " -> " + Targets[t].name))
            << file << int(others[r].format) << int(t);
    }
  }

  if(any == false)
    QTest::newRow("no files") << MedIOTestFile() << int(CMedIOData::ECAT) << 0;
}

void TestConversions::mainHeaderFromMatrix()
{
  QFETCH(MedIOTestFile, file);
  QFETCH(int, representation);
  QFETCH(int, target);
  if(file.path.isEmpty())
    QSKIP("no test data");

  const Target& t = Targets[target];
  if(t.format == CMedIOData::HDF5 && CHDF5File::hasSupport() == false)
    QSKIP("no HDF5 support");
  const CMedIOData::Format held = CMedIOData::Format(representation);
  const QString source = fileToOpen(file);
  const QString base = m_tmp.filePath(QString("memory_%1_%2").arg(representation).arg(QString(file.relativePath).replace('/', '_')));
  const QString name = base + t.suffix;

  // the image in memory, without its file
  MemoryImage image;
  QVERIFY(readIntoMemory(source, held, image));

  // a NIfTI file of several frames: all frames are stored with the data type and scaling
  // of the matrix the main header is made from, so the application gives float matrices
  const bool asFloat = (held == CMedIOData::ECAT && t.format == CMedIOData::NIFTI && image.matrices.size() > 1);
  if(asFloat)
    QVERIFY(ecatMatricesToFloat(image));

  QString error;
  QVERIFY2(writeFromMemory(image, held, name, t.format, &error), qPrintable(error));

  // the frames and attributes of the source (an attribute the representation held or
  // the target cannot store is not compared)
  const QList<CMedIOData::Format> through = QList<CMedIOData::Format>() << held << t.format;
  compareFiles(source, name, t.format, through);
  if(QTest::currentTestFailed() || held != CMedIOData::ECAT || file.format != "ecat")
    return;

  // An image of an ECAT7 file: its headers in memory hold what the file holds, so the
  // main header made from them is the main header of the file in the format of the
  // target (readMainHeader(), as medioConvert converts), and the same matrices written
  // with either header give the same file: frames, and all attributes incl. those of
  // the frames.
  const QString reference = base + "_reference" + t.suffix;
  {
    QScopedPointer<CMedIOData> in(openFile(source));
    QVERIFY(in.isNull() == false);
    CMedIOHeader* header = NULL;
    QVERIFY(in->readMainHeader(header, t.format) && header != NULL);
    QScopedPointer<CMedIOHeader> mainHeader(header);
    QScopedPointer<CMedIOData> out(CMedIODataFactory::createForWriting(reference, t.format));
    QVERIFY(out.isNull() == false && out->open(QIODevice::WriteOnly) && out->writeMainHeader(*mainHeader));
    for(int f = 0; f < image.matrices.size(); f++)
      QVERIFY(out->writeMatrix(*image.matrices.at(f), *image.subHeaders.at(f), short(f + 1), image.mainHeader));
    out->close();
  }
  compareFiles(reference, name, t.format, through);
  if(QTest::currentTestFailed())
    return;

  // (a new DICOM series gets new identifiers whenever it is written)
  QStringList differences;
  attributeDifferences(attributesOf(name), attributesOf(reference), QString(), differences);
  if(t.format == CMedIOData::DICOM)
    differences = differences.filter(QRegularExpression("^(?!(DICOM\\.)?[A-Za-z]*UID:)"));
  QVERIFY2(differences.isEmpty(), qPrintable(differences.join("; ")));
}

void TestConversions::mainHeaderFromMatrixErrors()
{
  const QString source = medioTestDataDir() + "/ecat/pet-dynamic.v";
  if(QFileInfo::exists(source) == false)
    QSKIP("no test data");

  MemoryImage ecat;
  QVERIFY(readIntoMemory(source, CMedIOData::ECAT, ecat));
  const QByteArray& data = *ecat.matrices.first();
  const CMedIOHeader& subHeader = *ecat.subHeaders.first();

  CMedIOHeader* const set = reinterpret_cast<CMedIOHeader*>(1);
  CMedIOHeader* header = set;

  // numbers of frames outside 1..32767
  const int numbers[] = { 0, -1, 32768 };
  for(int n : numbers)
  {
    header = set;
    QVERIFY(CMedIOData::mainHeaderFromMatrix(data, subHeader, ecat.mainHeader, CMedIOData::NIFTI, n, header) == false);
    QVERIFY(header == NULL);
  }

  // formats that cannot be written
  const CMedIOData::Format formats[] = { CMedIOData::ConcordeMicropet, CMedIOData::PhilipsBin, CMedIOData::Unknown };
  for(CMedIOData::Format format : formats)
  {
    header = set;
    QVERIFY(CMedIOData::mainHeaderFromMatrix(data, subHeader, ecat.mainHeader, format, 1, header) == false);
    QVERIFY(header == NULL);
  }

  // a main header of another format than the matrix, as writeMatrix() refuses it
  MemoryImage philips;
  QVERIFY(readIntoMemory(source, CMedIOData::Philips, philips));
  header = set;
  QVERIFY(CMedIOData::mainHeaderFromMatrix(data, subHeader, philips.mainHeader, CMedIOData::NIFTI, 1, header) == false);
  QVERIFY(header == NULL);

  // a sub header that describes no matrix: a main header
  header = set;
  QVERIFY(CMedIOData::mainHeaderFromMatrix(data, *ecat.mainHeader, NULL, CMedIOData::NIFTI, 1, header) == false);
  QVERIFY(header == NULL);

  // a matrix that does not have the voxels of its header
  header = set;
  QVERIFY(CMedIOData::mainHeaderFromMatrix(data.left(data.size() / 4), subHeader, ecat.mainHeader, CMedIOData::NIFTI, 1, header) == false);
  QVERIFY(header == NULL);

  // an invalid tolerance
  header = set;
  QVERIFY(CMedIOData::mainHeaderFromMatrix(data, subHeader, ecat.mainHeader, CMedIOData::NIFTI, 1, header,
                                           CMedIOData::ResampleIfNeeded, CMedIOVolume::Trilinear, -1.0) == false);
  QVERIFY(header == NULL);

  // no data
  header = set;
  QVERIFY(CMedIOData::mainHeaderFromMatrix(NULL, 0, subHeader, ecat.mainHeader, CMedIOData::NIFTI, 1, header) == false);
  QVERIFY(header == NULL);

  // the largest number of frames, and the matrix given as array: the same header
  QVERIFY(CMedIOData::mainHeaderFromMatrix(data, subHeader, ecat.mainHeader, CMedIOData::ECAT, 32767, header) && header != NULL);
  QScopedPointer<CMedIOHeader> fromByteArray(header);
  QCOMPARE(int(header->headerFormat()), int(CMedIOHeader::ECATMainHeader));
  QCOMPARE(int(static_cast<CECAT7MainHeader*>(header)->num_Frames()), 32767);
  QVERIFY(CMedIOData::mainHeaderFromMatrix(data.constData(), static_cast<unsigned int>(data.size()), subHeader, ecat.mainHeader,
                                           CMedIOData::ECAT, 32767, header) && header != NULL);
  QScopedPointer<CMedIOHeader> fromArray(header);
  QCOMPARE(fromArray->attributes(), fromByteArray->attributes());
  QCOMPARE(int(static_cast<CECAT7MainHeader*>(header)->num_Frames()), 32767);

  // the ECAT7 main header of an ECAT7 matrix is optional (bed position, calibration factor)
  QVERIFY(CMedIOData::mainHeaderFromMatrix(data, subHeader, NULL, CMedIOData::NIFTI, 3, header) && header != NULL);
  QScopedPointer<CMedIOHeader> withoutMainHeader(header);
  QCOMPARE(CMedIOData::requiredFrames(*header), 3);

  // ECAT7 matrices without main header for an ECAT7 file: the calibration factor 1
  QVERIFY(CMedIOData::mainHeaderFromMatrix(data, subHeader, NULL, CMedIOData::ECAT, 3, header) && header != NULL);
  QScopedPointer<CMedIOHeader> ecatWithoutMainHeader(header);
  QCOMPARE(int(header->headerFormat()), int(CMedIOHeader::ECATMainHeader));
  QCOMPARE(double(static_cast<CECAT7MainHeader*>(header)->calibration_Factor()), 1.0);
  QCOMPARE(int(static_cast<CECAT7MainHeader*>(header)->num_Frames()), 3);

  // with their main header: its copy, with the calibration factor of the matrices and
  // not linked to a file
  QVERIFY(CMedIOData::mainHeaderFromMatrix(data, subHeader, ecat.mainHeader, CMedIOData::ECAT, 3, header) && header != NULL);
  QScopedPointer<CMedIOHeader> ecatWithMainHeader(header);
  QVERIFY(header != ecat.mainHeader && header->medIOData() == NULL);
  QCOMPARE(static_cast<CECAT7MainHeader*>(header)->calibration_Factor(),
           static_cast<CECAT7MainHeader*>(ecat.mainHeader)->calibration_Factor());
  QVERIFY(static_cast<CECAT7MainHeader*>(ecat.mainHeader)->calibration_Factor() != 1.0f);
  QCOMPARE(int(static_cast<CECAT7MainHeader*>(header)->num_Frames()), 3);

  // the header of a NIfTI file has the attributes of the frame as first entry of "Frames"
  const QJsonArray frames = withoutMainHeader->attributes().value("Frames").toArray();
  QCOMPARE(frames.size(), 1);
  QCOMPARE(frames.first().toObject(), subHeader.attributes());
  QVERIFY(subHeader.attributes().isEmpty() == false);
}

// A matrix with oblique voxel axes (the NIfTI representation of a frame): the main header
// of a format that stores them has these axes, the header of the other formats describes
// the frame on the patient axes, as writeMatrix() of a file with the same settings stores
// it, and FailOnOblique makes no header for them.
void TestConversions::mainHeaderFromMatrixOblique()
{
  // a NIfTI file with the oblique frame, and its matrix in the NIfTI representation
  const QString oblique = m_tmp.filePath("matrix-oblique-source.nii");
  {
    CMedIOHeader* header = NULL;
    QVERIFY(CMedIOData::mainHeaderFromVolume(testVolume(ObliqueAffine), CMedIOData::NIFTI, 1, header) && header != NULL);
    QScopedPointer<CMedIOHeader> mainHeader(header);
    QScopedPointer<CMedIOData> out(CMedIODataFactory::createForWriting(oblique, CMedIOData::NIFTI));
    QVERIFY(out.isNull() == false && out->open(QIODevice::WriteOnly) && out->writeMainHeader(*mainHeader));
    QVERIFY(out->writeVolume(testVolume(ObliqueAffine), 1));
    out->close();
  }
  MemoryImage image;
  QVERIFY(readIntoMemory(oblique, CMedIOData::NIFTI, image));
  const QByteArray& data = *image.matrices.first();
  const CMedIOHeader& subHeader = *image.subHeaders.first();

  struct Case
  {
    const char* name;
    CMedIOData::Format format;
    CMedIOData::ObliqueHandling handling;
    double tolerance;
    bool made;       // a header is made
    bool keeps;      // the file has the oblique axes
    int nx, ny;      // dimensions of the frame in the file
    const double (*affine)[4];
  };
  const Case cases[] = {
    { "NIfTI", CMedIOData::NIFTI, CMedIOData::ResampleIfNeeded, 0.1, true, true, 4, 3, ObliqueAffine },
    { "ECAT7 resampled", CMedIOData::ECAT, CMedIOData::ResampleIfNeeded, 0.1, true, false, 5, 5, ResampledAffine },
    { "Interfile resampled", CMedIOData::Interfile, CMedIOData::ResampleIfNeeded, 0.1, true, false, 5, 5, ResampledAffine },
    { "ECAT7 within the tolerance", CMedIOData::ECAT, CMedIOData::ResampleIfNeeded, 2.0, true, false, 4, 3, CenteredAffine },
    { "ECAT7 refused", CMedIOData::ECAT, CMedIOData::FailOnOblique, 0.1, false, false, 0, 0, NULL },
    { "NIfTI on the patient axes", CMedIOData::NIFTI, CMedIOData::ResampleAlways, 0.1, true, false, 5, 5, ResampledAffine }
  };

  for(unsigned c = 0; c < sizeof(cases) / sizeof(cases[0]); c++)
  {
    const Case& k = cases[c];
    CMedIOHeader* header = reinterpret_cast<CMedIOHeader*>(1);
    const bool made = CMedIOData::mainHeaderFromMatrix(data, subHeader, NULL, k.format, 1, header, k.handling,
                                                       CMedIOVolume::Trilinear, k.tolerance);
    QVERIFY2(made == k.made, k.name);
    if(made == false)
    {
      QVERIFY2(header == NULL, k.name);
      continue;
    }
    QVERIFY2(header != NULL, k.name);
    QScopedPointer<CMedIOHeader> mainHeader(header);

    // a file with the settings of the header takes the matrix
    const QString name = m_tmp.filePath(QString("matrix-oblique-%1").arg(c)) +
                         (k.format == CMedIOData::NIFTI ? ".nii" : (k.format == CMedIOData::ECAT ? ".v" : ".hv"));
    {
      QScopedPointer<CMedIOData> out(CMedIODataFactory::createForWriting(name, k.format));
      QVERIFY2(out.isNull() == false, k.name);
      out->setObliqueHandling(k.handling);
      out->setObliqueTolerance(k.tolerance);
      QVERIFY2(out->open(QIODevice::WriteOnly) && out->writeMainHeader(*mainHeader), k.name);
      QVERIFY2(out->writeMatrix(data, subHeader, 1), k.name);
      out->close();
    }

    QScopedPointer<CMedIOData> in(openFile(name));
    QVERIFY2(in.isNull() == false, k.name);
    CMedIOVolume w;
    QVERIFY2(in->readVolume(w, 1), k.name);
    QVERIFY2(w.hasObliqueAxes() == k.keeps, k.name);
    if(k.keeps)
      compareObliquePositions(w);
    else
    {
      QVERIFY2(w.reorient("LPI"), k.name);
      compareAffine(w, k.affine, k.format);
    }
    if(QTest::currentTestFailed())
      QFAIL(k.name);
    QVERIFY2(w.dimension(0) == k.nx && w.dimension(1) == k.ny && w.dimension(2) == 2, k.name);
  }
}

QTEST_GUILESS_MAIN(TestConversions)
#include "testConversions.moc"
