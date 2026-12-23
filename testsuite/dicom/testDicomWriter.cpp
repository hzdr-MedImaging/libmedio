/*
 * libmedio - C++ I/O Library for loading/saving medical data formats
 *            https://github.com/hzdr-MedImaging/libmedio
 *
 * Copyright (C) 2004-2026 hzdr.de and contributors
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *   http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 */

// Tests of writing DICOM series (CDicomFile opened for writing): the files of a new
// series and their elements (the description of the series, the UIDs, the times, the
// matrix and the positions of the slices, the stored values and their scaling), which
// are compared with values worked out here from the volumes and attributes written; the
// directory of a series, which only exists when the series is complete; what is not
// written (images of another modality than PT). The series are read again as well.
// Written series are also read with pydicom by the tests of the Python bindings
// (python/tests/test_dicom_write.py).

#include <QtTest/QtTest>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopedPointer>
#include <QMap>
#include <QSet>
#include <QTemporaryDir>
#include <QtEndian>

#include <cmath>
#include <limits>

#include "CDicomDataSet.h"
#include "CDicomFile.h"
#include "CDicomFrameHeader.h"
#include "CDicomInstance.h"
#include "CDicomMainHeader.h"
#include "CDicomSeries.h"
#include "CMedIOData.h"
#include "CMedIODataFactory.h"
#include "CMedIOHeader.h"
#include "CMedIOMatrix.h"
#include "CMedIOVolume.h"

Q_DECLARE_METATYPE(CMedIOVolume)

namespace {

// tags of elements that have no name in CDicomSeries.h
namespace Tag {
  const quint32 MediaStorageSOPClassUID = 0x00020002;
  const quint32 MediaStorageSOPInstanceUID = 0x00020003;
  const quint32 TransferSyntaxUID = 0x00020010;
  const quint32 ImplementationClassUID = 0x00020012;
  const quint32 ImplementationVersionName = 0x00020013;
  const quint32 SpecificCharacterSet = 0x00080005;
  const quint32 ImageType = 0x00080008;
  const quint32 ContentDate = 0x00080023;
  const quint32 ContentTime = 0x00080033;
  const quint32 CollimatorType = 0x00181181;
  const quint32 AccessionNumber = 0x00080050;
  const quint32 PatientName = 0x00100010;
  const quint32 PatientID = 0x00100020;
  const quint32 StudyInstanceUID = 0x0020000D;
  const quint32 FrameOfReferenceUID = 0x00200052;
  const quint32 SliceLocation = 0x00201041;
  const quint32 CorrectedImage = 0x00280051;
  const quint32 PixelRepresentation = 0x00280103;
  const quint32 NumberOfTimeSlices = 0x00540101;
  const quint32 RadionuclideCodeSequence = 0x00540300;
  const quint32 SeriesType = 0x00541000;
  const quint32 Units = 0x00541001;
  const quint32 CountsSource = 0x00541002;
  const quint32 DecayCorrection = 0x00541102;
  const quint32 DecayFactor = 0x00541321;
  const quint32 DeadTimeFactor = 0x00541324;
}

const char* const PETImageStorage = "1.2.840.10008.5.1.4.1.1.128";
const char* const ExplicitVRLittleEndian = "1.2.840.10008.1.2.1";

QString fixture(const QString& name)
{
  return QString(MEDIO_DICOM_FIXTURE_DIR) + "/" + name;
}

// the volume of the tests: 4 x 3 x 2 voxels at the LPS positions (mm)
//   x = -3 + 2 i,  y = -2 + 2.5 j,  z = 30 - 3 k
// with the values given by the function (the default: 0.25 + i + 10 j + 100 k + 1000 f,
// which are no whole numbers)
const int Nx = 4, Ny = 3, Nz = 2;
const double TestAffine[3][4] = { { 2.0, 0.0, 0.0, -3.0 }, { 0.0, 2.5, 0.0, -2.0 }, { 0.0, 0.0, -3.0, 30.0 } };

double testValue(int i, int j, int k, int f)
{
  return 0.25 + i + 10.0 * j + 100.0 * k + 1000.0 * f;
}

CMedIOVolume testVolume(int f, double start, double duration)
{
  QByteArray data(Nx * Ny * Nz * int(sizeof(float)), '\0');
  float* values = reinterpret_cast<float*>(data.data());
  for(int k = 0; k < Nz; k++)
    for(int j = 0; j < Ny; j++)
      for(int i = 0; i < Nx; i++)
        values[i + Nx * (j + Ny * k)] = float(testValue(i, j, k, f));

  CMedIOVolume v;
  if(v.setData(Nx, Ny, Nz, CMedIOVolume::Float32, data))
  {
    v.setAffine(TestAffine);
    v.setFrameStart(start);
    v.setFrameDuration(duration);
  }
  return v;
}

// a volume of the same geometry with the values of an array of any type
template <typename T>
CMedIOVolume volumeOf(CMedIOVolume::DataType type, const QVector<T>& values)
{
  CMedIOVolume v;
  const QByteArray data(reinterpret_cast<const char*>(values.constData()), values.size() * int(sizeof(T)));
  if(values.size() == Nx * Ny * Nz && v.setData(Nx, Ny, Nz, type, data))
    v.setAffine(TestAffine);
  return v;
}

// an image of a series: its file meta information, its data set and its stored values
struct Image
{
  CDicomDataSet meta;
  CDicomDataSet d;
  QVector<qint16> pixels;
};

bool readImage(const QString& fileName, Image& image, QString* error)
{
  CDicomInstance instance;
  QByteArray data;
  if(instance.read(fileName) == false || instance.readPixelData(data, 2) == false)
  {
    *error = fileName + ": " + instance.error();
    return false;
  }
  image.meta = instance.metaInformation();
  image.d = instance.dataSet();
  image.pixels.resize(data.size() / 2);
  for(int i = 0; i < image.pixels.size(); i++)
    image.pixels[i] = qFromLittleEndian<qint16>(reinterpret_cast<const uchar*>(data.constData()) + 2 * i);
  return true;
}

// the images of a series in the order of their file names
bool readImages(const QString& directory, QList<Image>& images, QString* error)
{
  images.clear();
  foreach(const QString& name, QDir(directory).entryList(QDir::Files, QDir::Name))
  {
    Image image;
    if(readImage(QDir(directory).filePath(name), image, error) == false)
      return false;
    images << image;
  }
  return true;
}

// date (DA) and time (TM) of a data set as seconds since 1970 of their digits
bool secondsOf(const QString& date, const QString& time, double& seconds)
{
  const QDate day = QDate::fromString(date, "yyyyMMdd");
  const QTime clock = QTime::fromString(time.left(6), "HHmmss");
  if(day.isValid() == false || clock.isValid() == false || date.size() != 8 || time.size() < 6)
    return false;
  seconds = double(QDateTime(day, clock, Qt::UTC).toSecsSinceEpoch());
  if(time.size() > 6)
    seconds += ("0" + time.mid(6)).toDouble();
  return true;
}

// a UID as libmedio makes it: "2.25." and a decimal number, at most 64 characters
bool isNewUID(const QString& uid)
{
  return QRegularExpression("^2\\.25\\.[1-9][0-9]{0,38}$").match(uid).hasMatch() && uid.size() <= 64;
}

// the entries of a directory
QStringList entries(const QString& directory)
{
  return QDir(directory).entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDir::Name);
}

// a new series of two frames of the test volume in the directory; false if it is refused
bool writeTestSeries(const QString& directory, QString* error = NULL)
{
  QScopedPointer<CMedIOData> out(CMedIODataFactory::createForWriting(directory, CMedIOData::DICOM));
  CDicomFile* file = dynamic_cast<CDicomFile*>(out.data());
  if(file == NULL)
    return false;
  CMedIOHeader* header = NULL;
  bool result = file->open(QIODevice::WriteOnly) &&
                CMedIOData::mainHeaderFromVolume(testVolume(0, 10.0, 20.0), CMedIOData::DICOM, 2, header) && header != NULL &&
                file->writeMainHeader(*header) &&
                file->writeVolume(testVolume(0, 10.0, 20.0), 1) && file->writeVolume(testVolume(1, 30.0, 20.0), 2) &&
                file->finish();
  delete header;
  if(error)
    *error = file->openError();
  file->close();
  return result;
}

// a new series of the test volume (frames of 300 s) with the attributes of its main
// header and of its frames, as the series of a main header of the format independent
// interface; false if it is refused
bool writeSeriesOf(const QString& directory, const QJsonObject& main, const QList<QJsonObject>& frames, QString* error)
{
  CDicomMainHeader mainHeader;
  mainHeader.setNumFrames(frames.size());
  CDicomFile file(directory);
  bool result = mainHeader.updateAttributes(main) && file.open(QIODevice::WriteOnly) && file.writeMainHeader(mainHeader);
  for(int f = 0; f < frames.size() && result; f++)
  {
    CMedIOVolume v = testVolume(f, 300.0 * f, 300.0);
    v.setAttributes(frames.at(f));
    result = file.writeVolume(v, short(f + 1));
  }
  result = result && file.finish();
  if(error)
    *error = file.openError();
  file.close();
  return result;
}

} // namespace

class TestDicomWriter : public QObject
{
  Q_OBJECT

  private slots:
    void initTestCase();
    void factory();
    void series();
    void storedValues_data();
    void storedValues();
    void valuesThatAreNoNumbers();
    void attributes();
    void decayCorrection_data();
    void decayCorrection();
    void decayCorrectionOfSlices();
    void timeZone_data();
    void timeZone();
    void radionuclideCode_data();
    void radionuclideCode();
    void elementsWithDefaults();
    void floatGeometry_data();
    void floatGeometry();
    void multiFrameImage();
    void multiFrameImageFile();
    void multiFrameImageOfSeries_data();
    void multiFrameImageOfSeries();
    void seriesWithoutFrameTimes();
    void rewrittenSeries();
    void multiFrameSource_data();
    void multiFrameSource();
    void compressedSource();
    void gatedSource();
    void slicesOfSource();
    void nativeInterface();
    void modalities();
    void ctAndMrSeries_data();
    void ctAndMrSeries();
    void ctAndMrImages();
    void enhancedCtAndMrImages_data();
    void enhancedCtAndMrImages();
    void slices_data();
    void slices();
    void ctAndMrMultiFrameImage_data();
    void ctAndMrMultiFrameImage();
    void multiFrameImageOfMixedValues();
    void encapsulatedPixelData();
    void compressed_data();
    void compressed();
    void directory();
    void incompleteSeries();
    void replacedDirectory();
    void refusedVolumes();
    void shearedVolume();

  private:
    QTemporaryDir m_tmp;
};

void TestDicomWriter::initTestCase()
{
  QVERIFY(m_tmp.isValid());
}

// a DICOM series is a format to write; it is not known by the name of its directory, but
// a file with the extension .dcm is a DICOM file: a multi-frame image
void TestDicomWriter::factory()
{
  CMedIOData::Format format = CMedIOData::Unknown;
  QVERIFY(CMedIODataFactory::formatFromName("dicom", format));
  QCOMPARE(format, CMedIOData::DICOM);
  QCOMPARE(CMedIODataFactory::formatOfFileName(m_tmp.filePath("series")), CMedIOData::Unknown);
  QCOMPARE(CMedIODataFactory::formatOfFileName(m_tmp.filePath("series.dcm")), CMedIOData::DICOM);
  QCOMPARE(CMedIODataFactory::formatOfFileName(m_tmp.filePath("IMAGE.DCM")), CMedIOData::DICOM);

  QScopedPointer<CMedIOData> file(CMedIODataFactory::createForWriting(m_tmp.filePath("factory"), CMedIOData::DICOM));
  QVERIFY(file.isNull() == false);
  QCOMPARE(file->dataFormat(), CMedIOData::DICOM);
  QVERIFY(dynamic_cast<CDicomFile*>(file.data()) != NULL);
  QCOMPARE(file->fileName(), m_tmp.filePath("factory"));
  // (nothing is made before the series is opened)
  QVERIFY(QFileInfo::exists(m_tmp.filePath("factory")) == false);

  // the main header of a volume: of a PET series with its frames and slices
  CMedIOHeader* header = NULL;
  QVERIFY(CMedIOData::mainHeaderFromVolume(testVolume(0, 0.0, 1.0), CMedIOData::DICOM, 3, header) && header != NULL);
  QScopedPointer<CMedIOHeader> mainHeader(header);
  const CDicomMainHeader* dicom = dynamic_cast<const CDicomMainHeader*>(header);
  QVERIFY(dicom != NULL);
  QCOMPARE(dicom->numFrames(), 3);
  QCOMPARE(dicom->numSlices(), Nz);
  QCOMPARE(CMedIOData::requiredFrames(*header), 3);
}

// The files of a new series of two frames, written with the format independent
// interface: every element that describes the images, and the series read again.
void TestDicomWriter::series()
{
  const QString name = m_tmp.filePath("series");
  const double starts[2] = { 10.0, 30.0 };
  const QDateTime before = QDateTime::currentDateTimeUtc().addSecs(-2);
  QStringList names;
  QString uid;
  {
    QScopedPointer<CMedIOData> out(CMedIODataFactory::createForWriting(name, CMedIOData::DICOM));
    QVERIFY(out.isNull() == false);
    CDicomFile* file = static_cast<CDicomFile*>(out.data());
    CMedIOHeader* header = NULL;
    QVERIFY(CMedIOData::mainHeaderFromVolume(testVolume(0, starts[0], 20.0), CMedIOData::DICOM, 2, header) && header != NULL);
    QScopedPointer<CMedIOHeader> mainHeader(header);
    QVERIFY2(out->open(QIODevice::WriteOnly), qPrintable(file->openError()));
    QVERIFY(out->isOpen() && out->isWritable());
    QCOMPARE(file->numFrames(), 0);
    QVERIFY2(out->writeMainHeader(*mainHeader), qPrintable(file->openError()));
    QCOMPARE(file->numFrames(), 2);
    for(int f = 0; f < 2; f++)
    {
      QVERIFY2(out->writeVolume(testVolume(f, starts[f], 20.0), short(f + 1)), qPrintable(file->openError()));
      QVERIFY(out->wasResampled() == false);
    }
    uid = file->seriesInstanceUID();
    QVERIFY(isNewUID(uid));
    out->close();
    QCOMPARE(out->errorStatus(), CMedIOData::MERR_Ok);
    QVERIFY(file->openError().isEmpty());
    names = out->fileNames();
    QCOMPARE(file->seriesFileNames(), names);
    QCOMPARE(file->seriesInstanceUID(), uid);
  }
  const QDateTime after = QDateTime::currentDateTimeUtc().addSecs(2);

  // the files: an image per slice, frame by frame, and nothing else
  const QStringList expectedNames = QStringList() << "IM000001.dcm" << "IM000002.dcm" << "IM000003.dcm" << "IM000004.dcm";
  QCOMPARE(entries(name), expectedNames);
  QCOMPARE(names.size(), 4);
  for(int n = 0; n < 4; n++)
    QCOMPARE(QFileInfo(names[n]).absoluteFilePath(), QFileInfo(QDir(name).filePath(expectedNames[n])).absoluteFilePath());
  QCOMPARE(entries(m_tmp.path()).filter("series"), QStringList() << "series");

  QList<Image> images;
  QString error;
  QVERIFY2(readImages(name, images, &error), qPrintable(error));
  QCOMPARE(images.size(), 4);

  QSet<QString> instances;
  double seriesTime = 0.0;
  for(int n = 0; n < 4; n++)
  {
    const CDicomDataSet& d = images[n].d;
    const CDicomDataSet& meta = images[n].meta;
    const int f = n / Nz, k = n % Nz;

    // the file: a PET image in explicit VR little endian
    QVERIFY(CDicomInstance::isDicomFile(QDir(name).filePath(expectedNames[n])));
    QCOMPARE(meta.text(Tag::MediaStorageSOPClassUID), QString(PETImageStorage));
    QCOMPARE(meta.text(Tag::TransferSyntaxUID), QString(ExplicitVRLittleEndian));
    QCOMPARE(meta.text(Tag::ImplementationClassUID), QString::fromLatin1(CDicomInstance::implementationClassUID()));
    QVERIFY(meta.text(Tag::ImplementationVersionName).startsWith("LIBMEDIO_"));
    QVERIFY(meta.text(Tag::ImplementationVersionName).size() <= 16);
    QCOMPARE(d.text(DicomTag::SOPClassUID), QString(PETImageStorage));
    QCOMPARE(d.text(DicomTag::Modality), QString("PT"));

    // the UIDs: new ones, the one of the series and those of the study and the frame of
    // reference in all images, the one of the image in this image only
    QVERIFY(isNewUID(d.text(DicomTag::SOPInstanceUID)));
    QCOMPARE(meta.text(Tag::MediaStorageSOPInstanceUID), d.text(DicomTag::SOPInstanceUID));
    QVERIFY(instances.contains(d.text(DicomTag::SOPInstanceUID)) == false);
    instances.insert(d.text(DicomTag::SOPInstanceUID));
    QCOMPARE(d.text(DicomTag::SeriesInstanceUID), uid);
    QVERIFY(isNewUID(d.text(Tag::StudyInstanceUID)) && isNewUID(d.text(Tag::FrameOfReferenceUID)));
    QCOMPARE(d.text(Tag::StudyInstanceUID), images[0].d.text(Tag::StudyInstanceUID));
    QCOMPARE(d.text(Tag::FrameOfReferenceUID), images[0].d.text(Tag::FrameOfReferenceUID));
    QVERIFY(d.text(Tag::StudyInstanceUID) != uid && d.text(Tag::FrameOfReferenceUID) != uid);

    // the series: dynamic PET images without units and corrections
    QCOMPARE(d.texts(Tag::ImageType), QStringList() << "DERIVED" << "PRIMARY");
    QCOMPARE(d.texts(Tag::SeriesType), QStringList() << "DYNAMIC" << "IMAGE");
    QCOMPARE(d.text(Tag::Units), QString("NONE"));
    QCOMPARE(d.text(Tag::CountsSource), QString("EMISSION"));
    QCOMPARE(d.text(Tag::DecayCorrection), QString("NONE"));
    QVERIFY(d.contains(Tag::DecayFactor) == false);
    QCOMPARE(int(d.number(DicomTag::NumberOfSlices)), Nz);
    QCOMPARE(int(d.number(Tag::NumberOfTimeSlices)), 2);
    QCOMPARE(int(d.number(DicomTag::ImageIndex)), n + 1);
    QCOMPARE(int(d.number(DicomTag::InstanceNumber)), n + 1);
    // (the elements a PET image has without value)
    QVERIFY(d.contains(Tag::PatientName) && d.text(Tag::PatientName).isEmpty());
    QVERIFY(d.contains(Tag::PatientID) && d.contains(Tag::AccessionNumber) && d.contains(Tag::CorrectedImage));
    QVERIFY(d.contains(DicomTag::RadiopharmaceuticalInformationSequence) && d.contains(DicomTag::StudyDate));
    QVERIFY(d.contains(Tag::SpecificCharacterSet) == false);

    // the matrix: rows along x, columns along y, the slice at z = 30 - 3 k
    QCOMPARE(int(d.number(DicomTag::Rows)), Ny);
    QCOMPARE(int(d.number(DicomTag::Columns)), Nx);
    QCOMPARE(d.text(DicomTag::PixelSpacing), QString("2.5\\2"));
    QCOMPARE(d.text(DicomTag::ImageOrientationPatient), QString("1\\0\\0\\0\\1\\0"));
    QCOMPARE(d.text(DicomTag::ImagePositionPatient), QString("-3\\-2\\%1").arg(30 - 3 * k));
    QCOMPARE(d.number(Tag::SliceLocation), 30.0 - 3.0 * k);
    QCOMPARE(d.number(DicomTag::SliceThickness), 3.0);

    // the frame times (ms): the duration and the middle of the frame, and the start of
    // the frame after the time of the series, which is the time the series was written at
    QCOMPARE(d.text(DicomTag::ActualFrameDuration), QString("20000"));
    QCOMPARE(d.number(DicomTag::FrameReferenceTime), (starts[f] + 10.0) * 1000.0);
    QCOMPARE(d.text(DicomTag::TimezoneOffsetFromUTC), QString("+0000"));
    double acquisition = 0.0;
    QVERIFY(secondsOf(d.text(DicomTag::SeriesDate), d.text(DicomTag::SeriesTime), seriesTime));
    QVERIFY(secondsOf(d.text(DicomTag::AcquisitionDate), d.text(DicomTag::AcquisitionTime), acquisition));
    QCOMPARE(acquisition - seriesTime, starts[f]);
    QVERIFY(seriesTime >= double(before.toSecsSinceEpoch()) && seriesTime <= double(after.toSecsSinceEpoch()));
    QVERIFY(d.contains(DicomTag::AcquisitionDateTime) == false);

    // the stored values: signed 16 bit integers, the largest value of the slice as 32767
    QCOMPARE(int(d.number(DicomTag::SamplesPerPixel)), 1);
    QCOMPARE(d.text(DicomTag::PhotometricInterpretation), QString("MONOCHROME2"));
    QCOMPARE(int(d.number(DicomTag::BitsAllocated)), 16);
    QCOMPARE(int(d.number(DicomTag::BitsStored)), 16);
    QCOMPARE(int(d.number(DicomTag::HighBit)), 15);
    QCOMPARE(int(d.number(Tag::PixelRepresentation)), 1);
    QCOMPARE(d.text(DicomTag::RescaleIntercept), QString("0"));
    const double largest = testValue(Nx - 1, Ny - 1, k, f);
    const double slope = d.number(DicomTag::RescaleSlope);
    QVERIFY2(std::fabs(slope - largest / 32767.0) <= 1e-10 * slope, qPrintable(d.text(DicomTag::RescaleSlope)));
    QVERIFY(d.text(DicomTag::RescaleSlope).size() <= 16);
    QCOMPARE(images[n].pixels.size(), Nx * Ny);
    for(int j = 0; j < Ny; j++)
      for(int i = 0; i < Nx; i++)
      {
        // (row j, column i of the image)
        const int stored = images[n].pixels[i + Nx * j];
        QCOMPARE(stored, int(std::floor(testValue(i, j, k, f) / slope + 0.5)));
        QVERIFY(std::fabs(stored * slope - testValue(i, j, k, f)) <= 0.5 * slope * (1.0 + 1e-9));
      }
    QCOMPARE(int(images[n].pixels[Nx * Ny - 1]), 32767);
  }

  // read again: the frames at their positions, with their times and values
  QCOMPARE(CMedIODataFactory::identify(name), CMedIOData::DICOM);
  QScopedPointer<CMedIOData> in(CMedIODataFactory::create(name));
  QVERIFY(in.isNull() == false && in->open(QIODevice::ReadOnly));
  QCOMPARE(in->frameNumbers().size(), 2);
  for(int f = 0; f < 2; f++)
  {
    const CMedIOVolume expected = testVolume(f, starts[f], 20.0);
    CMedIOVolume v;
    QVERIFY(in->readVolume(v, short(f + 1)));
    QCOMPARE(v.dataType(), CMedIOVolume::Int16);
    QVERIFY(v.reorient(expected.orientation()));
    QVERIFY(v.hasSameGeometry(expected));
    for(qint64 i = 0; i < v.voxelCount(); i++)
      QVERIFY(std::fabs(v.value(i) - expected.value(i)) <= 0.5 / 32767.0 * testValue(Nx - 1, Ny - 1, Nz - 1, f) * (1.0 + 1e-9));
    QCOMPARE(v.frameStart(), starts[f]);
    QCOMPARE(v.frameDuration(), 20.0);
  }
  QJsonObject attributes;
  QVERIFY(in->readAttributes(attributes));
  QCOMPARE(attributes.value("SeriesInstanceUID").toString(), uid);
  QCOMPARE(attributes.value("DICOM").toObject().value("Modality").toString(), QString("PT"));
}

// The stored values of the images: 16 bit integers are written as they are, with the
// scale factors of their slices, and whole numbers that fit as well; everything else is
// rounded to the 16 bits of an image, slice by slice.
void TestDicomWriter::storedValues_data()
{
  QTest::addColumn<CMedIOVolume>("volume");
  // the stored values of the images are those of the volume (otherwise its physical
  // values are stored, rounded where they are no whole numbers within 16 bit)
  QTest::addColumn<bool>("exact");

  const int count = Nx * Ny * Nz;
  {
    QVector<qint16> values(count);
    for(int i = 0; i < count; i++)
      values[i] = qint16(i % 2 ? -1000 * i : 1300 * i);
    values[0] = -32768;
    values[count - 1] = 32767;
    CMedIOVolume v = volumeOf(CMedIOVolume::Int16, values);
    QTest::newRow("int16") << v << true;
    v.setScaleFactor(0, 0.125);
    v.setScaleFactor(1, 3.5e-7);
    QTest::newRow("int16 with a scale factor per slice") << v << true;
    v.setIntercept(-1024.0);
    QTest::newRow("int16 with an intercept") << v << false;
    v.setIntercept(0.0);
    v.setScaleFactor(1, -2.0);
    QTest::newRow("int16 with a negative scale factor") << v << false;
  }
  {
    QVector<quint8> values(count);
    for(int i = 0; i < count; i++)
      values[i] = quint8(10 * i + 3);
    QTest::newRow("uint8") << volumeOf(CMedIOVolume::UInt8, values) << true;
  }
  {
    QVector<quint16> values(count);
    for(int i = 0; i < count; i++)
      values[i] = quint16(1400 * i);
    CMedIOVolume v = volumeOf(CMedIOVolume::UInt16, values);
    v.setScaleFactor(0, 2.5);
    v.setScaleFactor(1, 2.5);
    QTest::newRow("uint16 within 16 bit signed") << v << true;
    for(int i = 0; i < count; i++)
      values[i] = quint16(2800 * i + 1);
    QTest::newRow("uint16 beyond 16 bit signed") << volumeOf(CMedIOVolume::UInt16, values) << false;
  }
  {
    QVector<qint32> values(count);
    for(int i = 0; i < count; i++)
      values[i] = -30000 + 2600 * i;
    QTest::newRow("int32 within 16 bit") << volumeOf(CMedIOVolume::Int32, values) << true;
    values[5] = 100000;
    QTest::newRow("int32 beyond 16 bit") << volumeOf(CMedIOVolume::Int32, values) << false;
  }
  {
    QVector<float> values(count);
    for(int i = 0; i < count; i++)
      values[i] = float(i - 5);
    QTest::newRow("float32 whole numbers") << volumeOf(CMedIOVolume::Float32, values) << true;
    for(int i = 0; i < count; i++)
      values[i] = float(1e-7 * (i - 5) * (i + 1));
    QTest::newRow("float32 small values") << volumeOf(CMedIOVolume::Float32, values) << false;
    for(int i = 0; i < count; i++)
      values[i] = float(4.5e9 * (i + 0.5));
    QTest::newRow("float32 large values") << volumeOf(CMedIOVolume::Float32, values) << false;
    for(int i = 0; i < count; i++)
      values[i] = (i < Nx * Ny) ? 0.0f : float(-2.5 * i);
    QTest::newRow("float32 zeros and negative values") << volumeOf(CMedIOVolume::Float32, values) << false;
  }
  {
    QVector<double> values(count);
    for(int i = 0; i < count; i++)
      values[i] = 1234.56789 * std::sin(i + 1.0);
    QTest::newRow("float64") << volumeOf(CMedIOVolume::Float64, values) << false;
  }
}

void TestDicomWriter::storedValues()
{
  QFETCH(CMedIOVolume, volume);
  QFETCH(bool, exact);
  QVERIFY(volume.isEmpty() == false);

  const QString name = m_tmp.filePath(QString("values-%1").arg(QTest::currentDataTag()).replace(' ', '_'));
  {
    CMedIOHeader* header = NULL;
    QVERIFY(CMedIOData::mainHeaderFromVolume(volume, CMedIOData::DICOM, 1, header) && header != NULL);
    QScopedPointer<CMedIOHeader> mainHeader(header);
    CDicomFile file(name);
    QVERIFY2(file.open(QIODevice::WriteOnly) && file.writeMainHeader(*mainHeader) && file.writeVolume(volume, 1) && file.finish(),
             qPrintable(file.openError()));
  }

  QList<Image> images;
  QString error;
  QVERIFY2(readImages(name, images, &error), qPrintable(error));
  QCOMPARE(images.size(), Nz);
  for(int k = 0; k < Nz; k++)
  {
    const CDicomDataSet& d = images[k].d;
    QCOMPARE(d.texts(Tag::SeriesType), QStringList() << "STATIC" << "IMAGE");
    QVERIFY(d.contains(Tag::NumberOfTimeSlices) == false);
    QCOMPARE(d.text(DicomTag::RescaleIntercept), QString("0"));
    const double slope = d.number(DicomTag::RescaleSlope);
    QVERIFY(slope > 0.0);

    double largest = 0.0;
    for(int i = 0; i < Nx * Ny; i++)
      largest = qMax(largest, std::fabs(volume.value(i + qint64(Nx) * Ny * k)));
    if(exact)
    {
      // the stored values and the scale factor of the slice (1 for whole numbers)
      const bool integers = (volume.dataType() != CMedIOVolume::Float32);
      QVERIFY(std::fabs(slope - (integers ? volume.scaleFactor(k) : 1.0)) <= 1e-10 * slope);
      for(int i = 0; i < Nx * Ny; i++)
      {
        const qint64 voxel = i + qint64(Nx) * Ny * k;
        QCOMPARE(double(images[k].pixels[i]), integers ? volume.storedValue(voxel) : volume.value(voxel));
      }
    }
    else
    {
      // rounded to the steps of the largest value of the slice; whole numbers within
      // 16 bit are stored as they are (also a slice of zeros)
      bool whole = (largest <= 32767.0);
      for(int i = 0; i < Nx * Ny; i++)
      {
        const double value = volume.value(i + qint64(Nx) * Ny * k);
        whole = whole && (value == std::floor(value));
      }
      QVERIFY2(std::fabs(slope - (whole ? 1.0 : largest / 32767.0)) <= 1e-10 * slope, qPrintable(d.text(DicomTag::RescaleSlope)));
      for(int i = 0; i < Nx * Ny; i++)
      {
        const double value = volume.value(i + qint64(Nx) * Ny * k);
        QCOMPARE(double(images[k].pixels[i]), std::floor(value / slope + 0.5));
      }
    }
  }

  // read again: the values of the volume, exactly or within half a step of the 16 bits
  QScopedPointer<CMedIOData> in(CMedIODataFactory::create(name));
  QVERIFY(in.isNull() == false && in->open(QIODevice::ReadOnly));
  CMedIOVolume v;
  QVERIFY(in->readVolume(v, 1) && v.reorient(volume.orientation()));
  QVERIFY(v.hasSameGeometry(volume));
  for(int k = 0; k < Nz; k++)
  {
    double largest = 0.0;
    for(int i = 0; i < Nx * Ny; i++)
      largest = qMax(largest, std::fabs(volume.value(i + qint64(Nx) * Ny * k)));
    for(int i = 0; i < Nx * Ny; i++)
    {
      const qint64 voxel = i + qint64(Nx) * Ny * k;
      const double tolerance = exact ? 1e-9 * largest : 0.5 / 32767.0 * largest * (1.0 + 1e-6);
      QVERIFY2(std::fabs(v.value(voxel) - volume.value(voxel)) <= tolerance,
               qPrintable(QString("voxel %1: %2 instead of %3").arg(voxel).arg(v.value(voxel)).arg(volume.value(voxel))));
    }
  }
}

// values that are no numbers are written as 0, infinite ones as the largest and the
// smallest value of an image
void TestDicomWriter::valuesThatAreNoNumbers()
{
  QVector<float> values(Nx * Ny * Nz);
  for(int i = 0; i < values.size(); i++)
    values[i] = float(0.5 * (i + 1));
  values[1] = std::numeric_limits<float>::quiet_NaN();
  values[2] = std::numeric_limits<float>::infinity();
  values[3] = -std::numeric_limits<float>::infinity();
  const CMedIOVolume volume = volumeOf(CMedIOVolume::Float32, values);
  QVERIFY(volume.isEmpty() == false);

  const QString name = m_tmp.filePath("no-numbers");
  {
    CMedIOHeader* header = NULL;
    QVERIFY(CMedIOData::mainHeaderFromVolume(volume, CMedIOData::DICOM, 1, header) && header != NULL);
    QScopedPointer<CMedIOHeader> mainHeader(header);
    CDicomFile file(name);
    QVERIFY2(file.open(QIODevice::WriteOnly) && file.writeMainHeader(*mainHeader) && file.writeVolume(volume, 1) && file.finish(),
             qPrintable(file.openError()));
  }

  QList<Image> images;
  QString error;
  QVERIFY2(readImages(name, images, &error), qPrintable(error));
  QCOMPARE(images.size(), Nz);
  // the largest number of the first slice is 0.5 x 12
  const double slope = images[0].d.number(DicomTag::RescaleSlope);
  QVERIFY(std::fabs(slope - 6.0 / 32767.0) <= 1e-10 * slope);
  QCOMPARE(int(images[0].pixels[0]), int(std::floor(0.5 / slope + 0.5)));
  QCOMPARE(int(images[0].pixels[1]), 0);
  QCOMPARE(int(images[0].pixels[2]), 32767);
  QCOMPARE(int(images[0].pixels[3]), -32768);
  QCOMPARE(int(images[0].pixels[Nx * Ny - 1]), 32767);
}

// The attributes of the image in the elements of the series: the description of the
// patient and the tracer, the UIDs of the study and the frame of reference, the times in
// the time zone of the image, the frame attributes; text beyond ASCII is UTF-8.
void TestDicomWriter::attributes()
{
  const double halfLife = 6586.2;
  const double lambda = std::log(2.0) / halfLife;
  const double starts[2] = { 0.0, 90.0 };
  const double durations[2] = { 90.0, 600.0 };
  // the time the activity has its mean of the frame at, after the start of the frame:
  // exp(-lambda t) = (1 - exp(-lambda T)) / (lambda T)
  double mean[2];
  double decay[2];
  for(int f = 0; f < 2; f++)
  {
    const double x = lambda * durations[f];
    mean[f] = std::log(x / (1.0 - std::exp(-x))) / lambda;
    decay[f] = std::exp(lambda * starts[f]) * x / (1.0 - std::exp(-x));
  }
  QVERIFY(mean[1] > 290.0 && mean[1] < 300.0);   // before the middle of the frame

  QJsonObject section;
  section["Modality"] = "PT";
  section["StationName"] = "PET 1";
  section["SOPInstanceUID"] = "1.2.3.9";           // of an image: not taken
  section["Rows"] = 99;                            // described by the volume: not taken
  section["RescaleSlope"] = 99.0;
  section["(0009,0010)"] = QJsonObject{{"vr", "LO"}, {"Value", "LIBMEDIO TEST"}};
  section["(0009,1001)"] = QJsonObject{{"vr", "LO"}, {"Value", "private text"}};
  QJsonObject main;
  main["PatientName"] = QString::fromUtf8("M\xC3\xBCller^J\xC3\xB6rg");
  main["PatientID"] = "ID 17";
  main["PatientWeight"] = 72.5;
  main["StudyInstanceUID"] = "1.2.826.0.1.3680043.8.498.1";
  main["FrameOfReferenceUID"] = "1.2.826.0.1.3680043.8.498.2";
  main["SeriesInstanceUID"] = "1.2.826.0.1.3680043.8.498.3";   // a new series gets a new one
  main["AcquisitionDateTime"] = "2024-03-05T23:59:30.5+02:00";
  main["Radiopharmaceutical"] = "FDG";
  main["RadiopharmaceuticalStartDateTime"] = "2024-03-05T22:10:00+01:00";
  main["RadionuclideTotalDose"] = 250e6;
  main["RadionuclideHalfLife"] = halfLife;
  main["Units"] = "BQML";
  main["DecayCorrection"] = "START";
  main["CorrectedImage"] = QJsonArray() << "DECY" << "ATTN";
  main["SeriesType"] = QJsonArray() << "WHOLE BODY" << "IMAGE";   // two frames: a dynamic series
  main["DICOM"] = section;

  QJsonObject frames[2];
  // (a Frame Reference Time that is the time of the frame within half a millisecond is
  // kept, another one is not; a Decay Factor is kept, a missing one worked out)
  frames[0]["FrameReferenceTime"] = std::floor(mean[0] * 1000.0 + 0.5);
  frames[0]["DecayFactor"] = 1.25;
  frames[0]["DeadTimeFactor"] = 1.5;
  frames[0]["DICOM"] = QJsonObject{{"AcquisitionNumber", 7}, {"ImageIndex", 99}};
  frames[1]["FrameReferenceTime"] = 1234.0;
  frames[1]["ActualFrameDuration"] = 99;   // described by the volume: not taken

  const QString name = m_tmp.filePath("attributes");
  QString uid;
  {
    CDicomMainHeader mainHeader;
    mainHeader.setNumFrames(2);
    QVERIFY(mainHeader.updateAttributes(main));
    CDicomFile file(name);
    QVERIFY2(file.open(QIODevice::WriteOnly) && file.writeMainHeader(mainHeader), qPrintable(file.openError()));
    for(int f = 0; f < 2; f++)
    {
      CMedIOVolume v = testVolume(f, starts[f], durations[f]);
      v.setAttributes(frames[f]);
      QVERIFY2(file.writeVolume(v, short(f + 1)), qPrintable(file.openError()));
    }
    uid = file.seriesInstanceUID();
    QVERIFY2(file.finish(), qPrintable(file.openError()));
  }

  QList<Image> images;
  QString error;
  QVERIFY2(readImages(name, images, &error), qPrintable(error));
  QCOMPARE(images.size(), 4);
  for(int n = 0; n < 4; n++)
  {
    const CDicomDataSet& d = images[n].d;
    const int f = n / Nz;

    // text in UTF-8
    QCOMPARE(d.text(Tag::SpecificCharacterSet), QString("ISO_IR 192"));
    QVERIFY(d.find(Tag::PatientName) != NULL);
    QCOMPARE(d.find(Tag::PatientName)->value.trimmed(), QByteArray("M\xC3\xBCller^J\xC3\xB6rg"));
    QCOMPARE(d.text(Tag::PatientName), QString::fromUtf8("M\xC3\xBCller^J\xC3\xB6rg"));
    QCOMPARE(d.text(Tag::PatientID), QString("ID 17"));
    QCOMPARE(d.number(0x00101030), 72.5);                 // Patient's Weight

    // the UIDs of the study and the frame of reference, a new one of the series
    QCOMPARE(d.text(Tag::StudyInstanceUID), QString("1.2.826.0.1.3680043.8.498.1"));
    QCOMPARE(d.text(Tag::FrameOfReferenceUID), QString("1.2.826.0.1.3680043.8.498.2"));
    QCOMPARE(d.text(DicomTag::SeriesInstanceUID), uid);
    QVERIFY(isNewUID(uid));
    QVERIFY(isNewUID(d.text(DicomTag::SOPInstanceUID)));

    // the elements of the section, without those of the images
    QCOMPARE(d.text(0x00081010), QString("PET 1"));        // Station Name
    QCOMPARE(d.text(0x00090010), QString("LIBMEDIO TEST"));
    QCOMPARE(d.text(0x00091001), QString("private text"));
    QCOMPARE(int(d.number(DicomTag::Rows)), Ny);
    QVERIFY(d.number(DicomTag::RescaleSlope) < 1.0);
    QCOMPARE(int(d.number(DicomTag::ImageIndex)), n + 1);
    QCOMPARE(d.contains(DicomTag::AcquisitionNumber), f == 0);
    if(f == 0)
      QCOMPARE(int(d.number(DicomTag::AcquisitionNumber)), 7);

    // the series
    QCOMPARE(d.texts(Tag::SeriesType), QStringList() << "DYNAMIC" << "IMAGE");
    QCOMPARE(d.text(Tag::Units), QString("BQML"));
    QCOMPARE(d.text(Tag::DecayCorrection), QString("START"));
    QCOMPARE(d.texts(Tag::CorrectedImage), QStringList() << "DECY" << "ATTN");

    // the times, in the time zone of the start of the acquisition (+02:00): the series
    // starts with the acquisition, the second frame 90 s later on the next day, and the
    // tracer was given at 23:10 of that zone
    QCOMPARE(d.text(DicomTag::TimezoneOffsetFromUTC), QString("+0200"));
    QCOMPARE(d.text(DicomTag::SeriesDate), QString("20240305"));
    QCOMPARE(d.text(DicomTag::SeriesTime), QString("235930.5"));
    QCOMPARE(d.text(DicomTag::StudyDate), QString("20240305"));
    QCOMPARE(d.text(DicomTag::StudyTime), QString("235930.5"));
    QCOMPARE(d.text(DicomTag::AcquisitionDate), QString(f == 0 ? "20240305" : "20240306"));
    QCOMPARE(d.text(DicomTag::AcquisitionTime), QString(f == 0 ? "235930.5" : "000100.5"));
    const CDicomDataSet::Element* sequence = d.find(DicomTag::RadiopharmaceuticalInformationSequence);
    QVERIFY(sequence != NULL && sequence->items.size() == 1);
    const CDicomDataSet& item = sequence->items.first();
    QCOMPARE(item.text(DicomTag::RadiopharmaceuticalStartTime), QString("231000"));
    QCOMPARE(item.number(DicomTag::RadionuclideHalfLife), halfLife);
    QCOMPARE(item.text(0x00180031), QString("FDG"));        // Radiopharmaceutical
    QCOMPARE(item.number(0x00181074), 250e6);               // Radionuclide Total Dose
    QVERIFY(item.contains(Tag::RadionuclideCodeSequence));

    // the frame: its duration, the time of its mean activity and the decay factor
    QCOMPARE(d.text(DicomTag::ActualFrameDuration), QString::number(int(durations[f] * 1000.0)));
    const double reference = d.number(DicomTag::FrameReferenceTime);
    if(f == 0)
      QCOMPARE(reference, std::floor(mean[0] * 1000.0 + 0.5));
    else
      QVERIFY2(std::fabs(reference - (starts[1] + mean[1]) * 1000.0) < 1e-6, qPrintable(d.text(DicomTag::FrameReferenceTime)));
    QVERIFY2(std::fabs(d.number(Tag::DecayFactor) - (f == 0 ? 1.25 : decay[1])) < 1e-9, qPrintable(d.text(Tag::DecayFactor)));
    QCOMPARE(d.contains(Tag::DeadTimeFactor), f == 0);
    if(f == 0)
      QCOMPARE(d.number(Tag::DeadTimeFactor), 1.5);
  }

  // read again: the attributes, and the frame times from the times of the images
  CDicomFile in(name);
  QVERIFY2(in.open(QIODevice::ReadOnly), qPrintable(in.openError()));
  QJsonObject read;
  QVERIFY(in.readAttributes(read));
  const char* const kept[] = { "PatientName", "PatientID", "PatientWeight", "StudyInstanceUID", "FrameOfReferenceUID",
                               "Radiopharmaceutical", "RadionuclideTotalDose", "RadionuclideHalfLife", "Units",
                               "DecayCorrection", "CorrectedImage" };
  for(unsigned k = 0; k < sizeof(kept) / sizeof(kept[0]); k++)
    QVERIFY2(read.value(kept[k]) == main.value(kept[k]), kept[k]);
  QCOMPARE(read.value("SeriesInstanceUID").toString(), uid);
  QCOMPARE(read.value("SeriesType").toArray(), QJsonArray() << "DYNAMIC" << "IMAGE");
  QCOMPARE(QDateTime::fromString(read.value("AcquisitionDateTime").toString(), Qt::ISODateWithMs),
           QDateTime::fromString("2024-03-05T23:59:30.5+02:00", Qt::ISODateWithMs));
  QCOMPARE(QDateTime::fromString(read.value("RadiopharmaceuticalStartDateTime").toString(), Qt::ISODateWithMs),
           QDateTime::fromString("2024-03-05T22:10:00+01:00", Qt::ISODateWithMs));
  const QJsonObject readSection = read.value("DICOM").toObject();
  QCOMPARE(readSection.value("StationName").toString(), QString("PET 1"));
  QCOMPARE(readSection.value("(0009,1001)").toObject().value("Value").toString(), QString("private text"));
  QCOMPARE(read.value("Frames").toArray().size(), 2);
  for(int f = 0; f < 2; f++)
  {
    CMedIOVolume v;
    QVERIFY(in.readVolume(v, short(f + 1)));
    QVERIFY(std::fabs(v.frameStart() - starts[f]) < 1e-6);
    QVERIFY(std::fabs(v.frameDuration() - durations[f]) < 1e-9);
    const QJsonObject frame = read.value("Frames").toArray().at(f).toObject();
    QVERIFY(std::fabs(frame.value("DecayFactor").toDouble() - (f == 0 ? 1.25 : decay[1])) < 1e-9);
  }
}

// a static image without frame times and without any attribute: a static series whose
// frame has no duration
//-----------------------------------------------------------------------------------------
// Decay Correction (0054,1102), which every PET image has: the term of the attributes,
// and without one what the attributes say about the correction. Its terms (PS3.3
// C.8.9.1): NONE, START (corrected to the start of the series) and ADMIN (to the start
// of the administration).
//
// Values that are corrected to another time (DecayCorrectionDateTime) have no term. They
// are written corrected to the start of the series, so that START says what they are:
// multiplied by 2^(-t / T) for the time t from that time until the start of the series
// and the half life T (6586.2 s here). The factor is one of the Rescale Slope of every
// image, whose stored values stay as they are, and of a Decay Factor of the attributes,
// and Decay Correction DateTime is the start of the series then. Values without a half
// life or in a unit that does not decay are written as they are.

void TestDicomWriter::decayCorrection_data()
{
  QTest::addColumn<QString>("term");               // the attribute DecayCorrection
  QTest::addColumn<QStringList>("corrected");      // CorrectedImage
  QTest::addColumn<QString>("correctedTo");        // DecayCorrectionDateTime
  QTest::addColumn<QString>("units");
  QTest::addColumn<bool>("halfLife");              // the attributes give the half life
  QTest::addColumn<double>("givenFactor");         // DecayFactor of the frames, 0: none
  QTest::addColumn<QString>("expected");
  QTest::addColumn<bool>("factor");                // a Decay Factor is written
  QTest::addColumn<QString>("expectedTime");       // Decay Correction DateTime, empty: as given
  QTest::addColumn<double>("scale");               // the factor of the values

  const QStringList decay = QStringList() << "NORM" << "DECY";
  // the series starts at 17:00:00+01:00, the administration at 15:30:00+01:00
  QTest::newRow("not decay corrected") << "" << (QStringList() << "NORM" << "ATTN") << "" << "BQML" << true << 0.0
                                       << "NONE" << false << "" << 1.0;
  QTest::newRow("no corrections") << "" << QStringList() << "" << "BQML" << true << 0.0 << "NONE" << false << "" << 1.0;
  QTest::newRow("decay corrected") << "" << decay << "" << "BQML" << true << 0.0 << "START" << true << "" << 1.0;
  QTest::newRow("to the start of the series") << "" << decay << "2026-03-10T16:00:00Z" << "BQML" << true << 0.0
                                              << "START" << true << "" << 1.0;
  QTest::newRow("to the start of the administration") << "" << decay << "2026-03-10T14:30:00Z" << "BQML" << true << 0.0
                                                      << "ADMIN" << false << "" << 1.0;
  QTest::newRow("to the administration, another zone") << "" << decay << "2026-03-10T09:30:00-05:00" << "BQML" << true << 0.0
                                                       << "ADMIN" << false << "" << 1.0;
  // No term of DICOM: the values are written corrected to the start of the series. A time
  // 20 minutes after the start: 2^(1200 / 6586.2) = 1.13461209; 10 minutes before it:
  // 2^(-600 / 6586.2) = 0.93880695 (the activity at the start is the smaller one).
  QTest::newRow("to another time") << "" << decay << "2026-03-10T16:20:00Z" << "BQML" << true << 0.0
                                   << "START" << true << "2026-03-10T16:00:00Z" << 1.1346120912933357;
  QTest::newRow("to a time before the start") << "" << decay << "2026-03-10T15:50:00Z" << "CNTS" << true << 0.0
                                              << "START" << true << "2026-03-10T16:00:00Z" << 0.9388069505626716;
  QTest::newRow("to a time before the start, another zone") << "" << decay << "2026-03-10T10:50:00-05:00" << "PROPCPS" << true
                                                            << 0.0 << "START" << true << "2026-03-10T16:00:00Z"
                                                            << 0.9388069505626716;
  // (a Decay Factor of the attributes is the one of the correction to that time: 1.25 * 1.13461209)
  QTest::newRow("to another time, with factors") << "" << decay << "2026-03-10T16:20:00Z" << "BQML" << true << 1.25
                                                 << "START" << true << "2026-03-10T16:00:00Z" << 1.1346120912933357;
  // not without a half life, and not for values that do not decay (standardized uptake
  // values are the same at every time): START with the values as they are, and the time
  QTest::newRow("to another time, no half life") << "" << decay << "2026-03-10T16:20:00Z" << "BQML" << false << 0.0
                                                 << "START" << false << "" << 1.0;
  QTest::newRow("to another time, uptake values") << "" << decay << "2026-03-10T16:20:00Z" << "GML" << true << 0.0
                                                  << "START" << true << "" << 1.0;
  // the term of the attributes is taken as it is, with the values as they are
  QTest::newRow("term START") << "START" << decay << "2026-03-10T14:30:00Z" << "BQML" << true << 0.0 << "START" << true << "" << 1.0;
  QTest::newRow("term START, another time") << "START" << decay << "2026-03-10T16:20:00Z" << "BQML" << true << 0.0
                                            << "START" << true << "" << 1.0;
  QTest::newRow("term ADMIN") << "ADMIN" << decay << "" << "BQML" << true << 0.0 << "ADMIN" << false << "" << 1.0;
  QTest::newRow("term NONE") << "NONE" << QStringList() << "" << "BQML" << true << 0.0 << "NONE" << false << "" << 1.0;
}

void TestDicomWriter::decayCorrection()
{
  QFETCH(QString, term);
  QFETCH(QStringList, corrected);
  QFETCH(QString, correctedTo);
  QFETCH(QString, units);
  QFETCH(bool, halfLife);
  QFETCH(double, givenFactor);
  QFETCH(QString, expected);
  QFETCH(bool, factor);
  QFETCH(QString, expectedTime);
  QFETCH(double, scale);

  QJsonObject main;
  main["AcquisitionDateTime"] = "2026-03-10T17:00:00+01:00";
  main["RadiopharmaceuticalStartDateTime"] = "2026-03-10T15:30:00+01:00";
  main["Radiopharmaceutical"] = "FDG";
  if(halfLife)
    main["RadionuclideHalfLife"] = 6586.2;
  main["Units"] = units;
  if(term.isEmpty() == false)
    main["DecayCorrection"] = term;
  if(corrected.isEmpty() == false)
    main["CorrectedImage"] = QJsonArray::fromStringList(corrected);
  // (the same series without the time its values are corrected to: its values are written as they are)
  const QJsonObject plain = main;
  if(correctedTo.isEmpty() == false)
    main["DecayCorrectionDateTime"] = correctedTo;
  QJsonObject frame;
  if(givenFactor > 0.0)
    frame["DecayFactor"] = givenFactor;

  const QString name = m_tmp.filePath(QString("decay-%1").arg(QTest::currentDataTag()).replace(' ', '_').replace(',', ""));
  QString error;
  QVERIFY2(writeSeriesOf(name, main, QList<QJsonObject>() << frame << frame, &error), qPrintable(error));
  QVERIFY2(writeSeriesOf(name + "-plain", plain, QList<QJsonObject>() << frame << frame, &error), qPrintable(error));

  QList<Image> images, reference;
  QVERIFY2(readImages(name, images, &error), qPrintable(error));
  QVERIFY2(readImages(name + "-plain", reference, &error), qPrintable(error));
  QCOMPARE(images.size(), 2 * Nz);
  QCOMPARE(reference.size(), images.size());
  const double lambda = std::log(2.0) / 6586.2;
  // (the factors written by hand above are those of the decay)
  if(scale != 1.0)
    QVERIFY(std::fabs(scale - std::pow(2.0, (scale > 1.0 ? 1200.0 : -600.0) / 6586.2)) < 1e-15);
  for(int n = 0; n < images.size(); n++)
  {
    const CDicomDataSet& d = images[n].d;
    QCOMPARE(d.text(Tag::DecayCorrection), expected);
    QCOMPARE(d.texts(Tag::CorrectedImage), corrected);
    QCOMPARE(d.text(Tag::Units), units);
    // the values: the stored ones of the series without that time, with its scale factor
    // times the factor of the decay. A Rescale Slope is a decimal string of at most 16
    // characters, which has at least 11 significant digits: the product is written with
    // them (a slope that is not multiplied is one that such a string holds exactly).
    QCOMPARE(images[n].pixels, reference[n].pixels);
    const double slope = d.number(DicomTag::RescaleSlope), plainSlope = reference[n].d.number(DicomTag::RescaleSlope);
    QVERIFY(plainSlope > 0.0);
    if(scale == 1.0)
      QCOMPARE(slope, plainSlope);
    else
      QVERIFY2(std::fabs(slope - plainSlope * scale) <= 5e-11 * plainSlope * scale,
               qPrintable(QString("%1 and %2").arg(slope, 0, 'g', 17).arg(plainSlope * scale, 0, 'g', 17)));
    // the factor of a correction to the start of the series, which only that correction
    // has without a factor of the attributes: the decay until and within the frame. A
    // factor of the attributes is the one of the source.
    QCOMPARE(d.hasNumbers(Tag::DecayFactor), factor);
    if(factor)
    {
      const double x = lambda * 300.0;
      const double value = (givenFactor > 0.0) ? givenFactor * scale
                                               : std::exp(lambda * 300.0 * (n / Nz)) * x / (1.0 - std::exp(-x));
      QVERIFY(std::fabs(d.number(Tag::DecayFactor) - value) < 1e-9 * value);
    }
    // the time the values are corrected to (Decay Correction DateTime), with its offset
    // from UTC: the one of the attributes, or the start of the series the values were
    // corrected to
    QCOMPARE(d.contains(0x00189701), correctedTo.isEmpty() == false);
    if(correctedTo.isEmpty() == false)
    {
      const QString value = d.text(0x00189701);
      const QRegularExpressionMatch match = QRegularExpression("^(\\d{14})([+-])(\\d{2})(\\d{2})$").match(value);
      QVERIFY2(match.hasMatch(), qPrintable(value));
      QDateTime time = QDateTime::fromString(match.captured(1), "yyyyMMddHHmmss");
      time.setOffsetFromUtc((match.captured(2) == "-" ? -1 : 1) * (match.captured(3).toInt() * 3600 + match.captured(4).toInt() * 60));
      QCOMPARE(time.toMSecsSinceEpoch(),
               QDateTime::fromString(expectedTime.isEmpty() ? correctedTo : expectedTime, Qt::ISODate).toMSecsSinceEpoch());
    }
  }

  // the series is read with its values at the start of the series: the volumes of the
  // series without that time, times the factor
  if(scale != 1.0)
  {
    QScopedPointer<CMedIOData> a(CMedIODataFactory::create(name + "-plain"));
    QScopedPointer<CMedIOData> b(CMedIODataFactory::create(name));
    QVERIFY(a.isNull() == false && a->open(QIODevice::ReadOnly) && b.isNull() == false && b->open(QIODevice::ReadOnly));
    QJsonObject attributes;
    QVERIFY(b->readAttributes(attributes));
    QCOMPARE(attributes.value("DecayCorrection").toString(), QString("START"));
    QCOMPARE(QDateTime::fromString(attributes.value("DecayCorrectionDateTime").toString(), Qt::ISODate).toMSecsSinceEpoch(),
             QDateTime::fromString(expectedTime, Qt::ISODate).toMSecsSinceEpoch());
    foreach(short number, a->frameNumbers())
    {
      CMedIOVolume v, w;
      QVERIFY(a->readVolume(v, number) && b->readVolume(w, number));
      double largest = 0.0;
      for(qint64 i = 0; i < v.voxelCount(); i++)
      {
        largest = qMax(largest, std::fabs(v.value(i)));
        QVERIFY(std::fabs(w.value(i) - v.value(i) * scale) <= 5e-11 * std::fabs(v.value(i) * scale));
      }
      QVERIFY(largest > 0.0);
    }
  }
}

// The slices of a frame that have a Decay Factor of their own (a scan with continuous bed
// motion, "Slices" of the attributes of the frame): of values that are corrected to
// another time than the start of the series, every one of them is the factor of the
// correction to that time, and is written times the factor of the decay until the start
// (10 minutes after that time: 2^(-600 / 6586.2) = 0.93880695), like the values.
void TestDicomWriter::decayCorrectionOfSlices()
{
  QJsonObject main;
  main["AcquisitionDateTime"] = "2026-03-10T17:00:00+01:00";
  main["Radiopharmaceutical"] = "FDG";
  main["RadionuclideHalfLife"] = 6586.2;
  main["Units"] = "BQML";
  main["CorrectedImage"] = QJsonArray() << "DECY";
  main["DecayCorrectionDateTime"] = "2026-03-10T15:50:00Z";
  const double scale = 0.9388069505626716;

  CMedIOVolume v = testVolume(0, 0.0, 300.0);
  double m[3][4];
  v.affine(m);
  QJsonArray slices;
  for(int k = 0; k < Nz; k++)
  {
    QJsonObject slice;
    slice["ImagePositionPatient"] = QJsonArray() << m[0][3] + k * m[0][2] << m[1][3] + k * m[1][2] << m[2][3] + k * m[2][2];
    slice["DecayFactor"] = 1.5 + 0.25 * k;
    slices << slice;
  }
  QJsonObject frame;
  frame["Slices"] = slices;
  v.setAttributes(frame);

  const QString name = m_tmp.filePath("decay-slices");
  {
    CDicomMainHeader mainHeader;
    mainHeader.setNumFrames(1);
    CDicomFile file(name);
    QVERIFY(mainHeader.updateAttributes(main) && file.open(QIODevice::WriteOnly) && file.writeMainHeader(mainHeader));
    QVERIFY(file.writeVolume(v, 1));
    QVERIFY2(file.finish(), qPrintable(file.openError()));
  }

  QList<Image> images;
  QString error;
  QVERIFY2(readImages(name, images, &error), qPrintable(error));
  QCOMPARE(images.size(), Nz);
  QSet<int> found;
  foreach(const Image& image, images)
  {
    // the slice of the volume at the position of the image
    int slice = -1;
    for(int k = 0; k < Nz; k++)
    {
      double distance = 0.0;
      for(int i = 0; i < 3; i++)
        distance += std::fabs(image.d.number(DicomTag::ImagePositionPatient, 0.0, i) - (m[i][3] + k * m[i][2]));
      if(distance < 1e-6)
        slice = k;
    }
    QVERIFY(slice >= 0 && found.contains(slice) == false);
    found.insert(slice);
    QCOMPARE(image.d.text(Tag::DecayCorrection), QString("START"));
    const double expected = (1.5 + 0.25 * slice) * scale;
    QVERIFY2(std::fabs(image.d.number(Tag::DecayFactor) - expected) < 1e-12 * expected,
             qPrintable(QString("slice %1: %2").arg(slice).arg(image.d.number(Tag::DecayFactor), 0, 'g', 17)));
  }
  QCOMPARE(found.size(), Nz);
}

//-----------------------------------------------------------------------------------------
// The times of a series are written in the time zone of the attribute
// TimezoneOffsetFromUTC (also given as element of the section DICOM), with that offset:
// the times of the day, which have no zone of their own, and the dates with times. Without
// it they are in the zone of AcquisitionDateTime, as before.

void TestDicomWriter::timeZone_data()
{
  QTest::addColumn<QString>("offset");         // TimezoneOffsetFromUTC, empty: none
  QTest::addColumn<bool>("inSection");         // given as element of the section DICOM
  QTest::addColumn<QString>("seriesDate");
  QTest::addColumn<QString>("seriesTime");
  QTest::addColumn<QString>("secondFrame");    // Acquisition Time of the second frame
  QTest::addColumn<QString>("administration"); // Radiopharmaceutical Start Time
  QTest::addColumn<QString>("zone");

  // the acquisition starts at 23:50:04.5 UTC, the administration at 22:40:00 UTC, the
  // second frame 300 s after the first one
  QTest::newRow("as the attributes") << "" << false << "20261113" << "235004.5" << "235504.5" << "224000" << "+0000";
  QTest::newRow("+0100") << "+0100" << false << "20261114" << "005004.5" << "005504.5" << "234000" << "+0100";
  QTest::newRow("+0100, section") << "+0100" << true << "20261114" << "005004.5" << "005504.5" << "234000" << "+0100";
  QTest::newRow("-0330") << "-0330" << false << "20261113" << "202004.5" << "202504.5" << "191000" << "-0330";
  QTest::newRow("+0000") << "+0000" << false << "20261113" << "235004.5" << "235504.5" << "224000" << "+0000";
}

void TestDicomWriter::timeZone()
{
  QFETCH(QString, offset);
  QFETCH(bool, inSection);
  QFETCH(QString, seriesDate);
  QFETCH(QString, seriesTime);
  QFETCH(QString, secondFrame);
  QFETCH(QString, administration);
  QFETCH(QString, zone);

  QJsonObject main;
  main["AcquisitionDateTime"] = "2026-11-13T23:50:04.5Z";
  main["RadiopharmaceuticalStartDateTime"] = "2026-11-13T22:40:00Z";
  main["DecayCorrectionDateTime"] = "2026-11-13T23:50:04.5Z";
  main["Radiopharmaceutical"] = "FDG";
  main["RadionuclideHalfLife"] = 6586.2;
  main["CorrectedImage"] = QJsonArray() << "DECY";
  QJsonObject section;
  // (the study started before the series: its date and time are given as elements, in
  // the zone of the series)
  section["StudyDate"] = "20261113";
  section["StudyTime"] = "164648.898";
  if(offset.isEmpty() == false && inSection)
    section["TimezoneOffsetFromUTC"] = offset;
  else if(offset.isEmpty() == false)
    main["TimezoneOffsetFromUTC"] = offset;
  main["DICOM"] = section;

  const QString name = m_tmp.filePath(QString("zone-%1").arg(QTest::currentDataTag()).replace(' ', '_').replace(',', ""));
  QString error;
  QVERIFY2(writeSeriesOf(name, main, QList<QJsonObject>() << QJsonObject() << QJsonObject(), &error), qPrintable(error));

  QList<Image> images;
  QVERIFY2(readImages(name, images, &error), qPrintable(error));
  QCOMPARE(images.size(), 2 * Nz);
  const QString day = seriesDate.mid(0, 8);
  for(int n = 0; n < images.size(); n++)
  {
    const CDicomDataSet& d = images[n].d;
    QCOMPARE(d.text(DicomTag::TimezoneOffsetFromUTC), zone);
    QCOMPARE(d.text(DicomTag::SeriesDate), seriesDate);
    QCOMPARE(d.text(DicomTag::SeriesTime), seriesTime);
    QCOMPARE(d.text(DicomTag::AcquisitionDate), seriesDate);
    QCOMPARE(d.text(DicomTag::AcquisitionTime), n < Nz ? seriesTime : secondFrame);
    QCOMPARE(d.text(Tag::ContentDate), d.text(DicomTag::AcquisitionDate));
    QCOMPARE(d.text(Tag::ContentTime), d.text(DicomTag::AcquisitionTime));
    QCOMPARE(d.text(DicomTag::StudyDate), QString("20261113"));
    QCOMPARE(d.text(DicomTag::StudyTime), QString("164648.898"));
    QCOMPARE(d.text(Tag::DecayCorrection), QString("START"));
    // the dates with times: in the zone given; as the attributes have them without one
    QCOMPARE(d.text(0x00189701), offset.isEmpty() ? QString("20261113235004.5+0000") : seriesDate + seriesTime + zone);
    const CDicomDataSet::Element* sequence = d.find(DicomTag::RadiopharmaceuticalInformationSequence);
    QVERIFY(sequence != NULL && sequence->items.size() == 1);
    QCOMPARE(sequence->items[0].text(DicomTag::RadiopharmaceuticalStartTime), administration);
    const QString administrationDay = (administration > seriesTime) ? QString("20261113") : seriesDate;
    QCOMPARE(sequence->items[0].text(DicomTag::RadiopharmaceuticalStartDateTime),
             offset.isEmpty() ? QString("20261113224000+0000") : administrationDay + administration + zone);
  }

  // read again: the same times
  QScopedPointer<CMedIOData> written(CMedIODataFactory::create(name));
  QVERIFY(written.isNull() == false && written->open(QIODevice::ReadOnly));
  QJsonObject attributes;
  QVERIFY(written->readAttributes(attributes));
  QCOMPARE(attributes.value("TimezoneOffsetFromUTC").toString(), zone);
  QCOMPARE(QDateTime::fromString(attributes.value("AcquisitionDateTime").toString(), Qt::ISODateWithMs).toUTC(),
           QDateTime::fromString("2026-11-13T23:50:04.5Z", Qt::ISODateWithMs));
  QCOMPARE(QDateTime::fromString(attributes.value("RadiopharmaceuticalStartDateTime").toString(), Qt::ISODate).toUTC(),
           QDateTime::fromString("2026-11-13T22:40:00Z", Qt::ISODate));
  CMedIOVolume first, second;
  QVERIFY(written->readVolume(first, 1) && written->readVolume(second, 2));
  QCOMPARE(first.frameStart(), 0.0);
  QCOMPARE(second.frameStart(), 300.0);
}

//-----------------------------------------------------------------------------------------
// The code of the radionuclide: a radionuclide the attributes give by its name only (the
// code meaning ECAT7 and Interfile files give) gets the code DICOM has for the PET
// radionuclides (PS3.16 CID 4020, checked against pydicom in testMedIOAttributes); a code
// of the attributes is written as it is.

void TestDicomWriter::radionuclideCode_data()
{
  QTest::addColumn<QJsonObject>("code");
  QTest::addColumn<QString>("value");
  QTest::addColumn<QString>("scheme");
  QTest::addColumn<QString>("meaning");

  QTest::newRow("F-18") << QJsonObject{{"CodeMeaning", "^18^Fluorine"}} << "77004003" << "SCT" << "^18^Fluorine";
  QTest::newRow("Cu-61") << QJsonObject{{"CodeMeaning", "^61^Copper"}} << "71425003" << "SCT" << "^61^Copper";
  QTest::newRow("Sc-44") << QJsonObject{{"CodeMeaning", "^44^Scandium"}} << "126600" << "DCM" << "^44^Scandium";
  // no PET radionuclide of DICOM: no code
  QTest::newRow("La-133") << QJsonObject{{"CodeMeaning", "^133^Lanthanum"}} << "" << "" << "^133^Lanthanum";
  QTest::newRow("no radionuclide") << QJsonObject{{"CodeMeaning", "background"}} << "" << "" << "background";
  // the code of a source
  QTest::newRow("code of the source")
      << QJsonObject{{"CodeValue", "C-111A1"}, {"CodingSchemeDesignator", "99SDM"}, {"CodeMeaning", "F^18^[^18^Fluorine]"}}
      << "C-111A1" << "99SDM" << "F^18^[^18^Fluorine]";
  QTest::newRow("no code") << QJsonObject() << "" << "" << "";
}

void TestDicomWriter::radionuclideCode()
{
  QFETCH(QJsonObject, code);
  QFETCH(QString, value);
  QFETCH(QString, scheme);
  QFETCH(QString, meaning);

  QJsonObject main;
  main["Radiopharmaceutical"] = "Tracer";
  if(code.isEmpty() == false)
    main["RadionuclideCodeSequence"] = code;

  const QString name = m_tmp.filePath(QString("nuclide-%1").arg(QTest::currentDataTag()).replace(' ', '_'));
  QString error;
  QVERIFY2(writeSeriesOf(name, main, QList<QJsonObject>() << QJsonObject(), &error), qPrintable(error));

  QList<Image> images;
  QVERIFY2(readImages(name, images, &error), qPrintable(error));
  QCOMPARE(images.size(), Nz);
  foreach(const Image& image, images)
  {
    const CDicomDataSet::Element* sequence = image.d.find(DicomTag::RadiopharmaceuticalInformationSequence);
    QVERIFY(sequence != NULL && sequence->items.size() == 1);
    // (the element every item has, without items if there is no code)
    const CDicomDataSet::Element* nuclide = sequence->items[0].find(Tag::RadionuclideCodeSequence);
    QVERIFY(nuclide != NULL);
    QCOMPARE(nuclide->items.size(), code.isEmpty() ? 0 : 1);
    if(code.isEmpty())
      continue;
    const CDicomDataSet& item = nuclide->items[0];
    QCOMPARE(item.text(DicomTag::CodeValue), value);
    QCOMPARE(item.text(DicomTag::CodingSchemeDesignator), scheme);
    QCOMPARE(item.text(DicomTag::CodeMeaning), meaning);
    QCOMPARE(item.contains(DicomTag::CodeValue), value.isEmpty() == false);
  }

  // read again, the attribute has the code
  QScopedPointer<CMedIOData> written(CMedIODataFactory::create(name));
  QVERIFY(written.isNull() == false && written->open(QIODevice::ReadOnly));
  QJsonObject attributes;
  QVERIFY(written->readAttributes(attributes));
  QJsonObject expected = code;
  if(value.isEmpty() == false)
  {
    expected["CodeValue"] = value;
    expected["CodingSchemeDesignator"] = scheme;
  }
  QCOMPARE(attributes.value("RadionuclideCodeSequence").toObject(), expected);
}

//-----------------------------------------------------------------------------------------
// Elements of the images that have a default and are those of the section DICOM of the
// attributes if it gives them: Image Type, Collimator Type, Slice Thickness, Content Date
// and Time. Number of Time Slices is an element of dynamic series only (PS3.3 C.8.9.1:
// required if the series is dynamic; dciodvfy reports it as an error in other series), and
// Number of R-R Intervals and Number of Time Slots are elements of gated series only, also
// if the source has them (the series of some scanners do).

void TestDicomWriter::elementsWithDefaults()
{
  const quint32 NumberOfTimeSlices = 0x00540101;
  const quint32 NumberOfRRIntervals = 0x00540061, NumberOfTimeSlots = 0x00540071;

  for(int variant = 0; variant < 2; variant++)
  {
    QJsonObject main;
    main["AcquisitionDateTime"] = "2026-11-13T16:50:04.958+01:00";
    QJsonObject section;
    if(variant == 1)
    {
      // a series made by a reconstruction, of a scanner with septa, whose slices are
      // thinner than their distance of 3 mm
      section["ImageType"] = QJsonArray() << "ORIGINAL" << "PRIMARY";
      section["CollimatorType"] = "RING";
      section["SliceThickness"] = 2.0;
      section["ContentDate"] = "20261113";
      section["ContentTime"] = "170000";
      section["AcquisitionNumber"] = 101001;
      section["NumberOfRRIntervals"] = 1;
      section["NumberOfTimeSlots"] = 1;
      main["DICOM"] = section;
    }

    const QString name = m_tmp.filePath(QString("defaults-%1").arg(variant));
    QString error;
    QVERIFY2(writeSeriesOf(name, main, QList<QJsonObject>() << QJsonObject(), &error), qPrintable(error));
    QList<Image> images;
    QVERIFY2(readImages(name, images, &error), qPrintable(error));
    QCOMPARE(images.size(), Nz);
    foreach(const Image& image, images)
    {
      const CDicomDataSet& d = image.d;
      QCOMPARE(d.texts(Tag::ImageType), variant == 0 ? (QStringList() << "DERIVED" << "PRIMARY")
                                                     : (QStringList() << "ORIGINAL" << "PRIMARY"));
      QCOMPARE(d.text(Tag::CollimatorType), QString(variant == 0 ? "NONE" : "RING"));
      QCOMPARE(d.number(DicomTag::SliceThickness), variant == 0 ? 3.0 : 2.0);
      QCOMPARE(d.text(Tag::ContentDate), QString("20261113"));
      QCOMPARE(d.text(Tag::ContentTime), QString(variant == 0 ? "165004.958" : "170000"));
      QCOMPARE(d.text(DicomTag::AcquisitionTime), QString("165004.958"));
      // (not made up: an element of the source only)
      QCOMPARE(d.contains(DicomTag::AcquisitionNumber), variant == 1);
      QCOMPARE(d.texts(Tag::SeriesType), QStringList() << "STATIC" << "IMAGE");
      QVERIFY(d.contains(NumberOfTimeSlices) == false);
      QVERIFY(d.contains(NumberOfRRIntervals) == false);
      QVERIFY(d.contains(NumberOfTimeSlots) == false);
    }
  }
}

//-----------------------------------------------------------------------------------------
// The sizes and positions of the voxels of an image read from a NIfTI or an ECAT7 file
// are 32 bit floating point values (its attributes have the section of the native fields
// of the format). They are written with the seven significant digits such values have:
// 3.3000001907348633, the 32 bit value a pixel spacing of 3.3 mm is read as from a NIfTI
// file, is 3.3 again. The values of other images are written as they are.
// Expected values: the decimal values the 32 bit values were made of.

void TestDicomWriter::floatGeometry_data()
{
  QTest::addColumn<QString>("section");   // of the native fields of the source, empty: none
  QTest::addColumn<bool>("rounded");
  QTest::newRow("NIfTI") << "NIfTI" << true;
  QTest::newRow("ECAT7") << "ECAT7" << true;
  QTest::newRow("DICOM") << "DICOM" << false;
  QTest::newRow("no section") << "" << false;
}

void TestDicomWriter::floatGeometry()
{
  QFETCH(QString, section);
  QFETCH(bool, rounded);

  // the 32 bit values next to 3.3, 2.5 and 2 mm and to the position (-362.142, -462.255,
  // 0.004) mm, of slices that cross z = 0
  const float values[6] = { 3.3f, 2.5f, 2.0f, -362.142f, -462.255f, 0.004f };
  const double spacingX = double(std::nextafter(values[0], 4.0f));   // (as read from a NIfTI file: 3.3000001907...)
  const double affine[3][4] = { { spacingX, 0.0, 0.0, double(values[3]) },
                                { 0.0, double(values[1]), 0.0, double(values[4]) },
                                { 0.0, 0.0, -double(values[2]), double(values[5]) } };
  QVERIFY(spacingX != 3.3 && affine[0][3] != -362.142);

  QJsonObject main;
  if(section.isEmpty() == false)
    main[section] = QJsonObject{{"Modality", "PT"}};
  const QString name = m_tmp.filePath("float-" + QString(QTest::currentDataTag()).replace(' ', '_'));
  {
    CDicomMainHeader mainHeader;
    mainHeader.setNumFrames(1);
    QVERIFY(mainHeader.updateAttributes(main));
    CDicomFile file(name);
    QVERIFY2(file.open(QIODevice::WriteOnly) && file.writeMainHeader(mainHeader), qPrintable(file.openError()));
    CMedIOVolume v = testVolume(0, 0.0, 10.0);
    v.setAffine(affine);
    QVERIFY2(file.writeVolume(v, 1) && file.finish(), qPrintable(file.openError()));
  }

  QList<Image> images;
  QString error;
  QVERIFY2(readImages(name, images, &error), qPrintable(error));
  QCOMPARE(images.size(), Nz);
  for(int k = 0; k < Nz; k++)
  {
    const CDicomDataSet& d = images[k].d;
    const QStringList spacing = d.texts(DicomTag::PixelSpacing);         // between the rows, between the columns
    const QStringList position = d.texts(DicomTag::ImagePositionPatient);
    QCOMPARE(spacing.size(), 2);
    QCOMPARE(position.size(), 3);
    QCOMPARE(spacing.at(0), QString("2.5"));
    QCOMPARE(d.text(DicomTag::SliceThickness), QString("2"));
    QCOMPARE(d.texts(DicomTag::ImageOrientationPatient), QStringList() << "1" << "0" << "0" << "0" << "1" << "0");
    if(rounded)
    {
      QCOMPARE(spacing.at(1), QString("3.3"));
      QCOMPARE(position.at(0), QString("-362.142"));
      QCOMPARE(position.at(1), QString("-462.255"));
      // (a position near 0 has the decimals of the positions of the volume, not seven digits of its own)
      QCOMPARE(position.at(2), QString(k == 0 ? "0.004" : "-1.996"));
      QCOMPARE(d.text(Tag::SliceLocation), position.at(2));
    }
    else
    {
      QCOMPARE(spacing.at(1), QString("3.30000019073486"));
      QVERIFY(position.at(0).startsWith("-362.1419982") && position.at(1).startsWith("-462.2550048"));
      QVERIFY(std::fabs(position.at(2).toDouble() - (double(values[5]) - 2.0 * k)) < 1e-12);
    }
  }
}

//-----------------------------------------------------------------------------------------
// A series written as one multi-frame image: a file with the extension .dcm in place of
// the directory of a series. It is a Legacy Converted Enhanced PET Image (PS3.3 A.72)
// whose frames are the images the series of single images has: what all of them share is
// given once (elements of the image, the functional groups all frames share), what they
// differ in with every frame.
// Expected values: the elements as the standard defines the object (the functional groups
// and their elements, the dimensions), the values of the test volume, and the series of
// single images written of the same volumes, which a multi-frame image has to be read as.

void TestDicomWriter::multiFrameImage()
{
  const quint32 SharedGroups = 0x52009229, PerFrameGroups = 0x52009230;
  const quint32 PixelMeasures = 0x00289110, PlaneOrientation = 0x00209116, PETFrameType = 0x00189751;
  const quint32 UnassignedShared = 0x00209170, UnassignedPerFrame = 0x00209171, FrameContent = 0x00209111;
  const quint32 PlanePosition = 0x00209113, PixelValueTransformation = 0x00289145, FrameVOILUT = 0x00289132;

  QJsonObject section;
  section["StationName"] = "PET 1";
  section["(0009,0010)"] = QJsonObject{{"vr", "LO"}, {"Value", "LIBMEDIO TEST"}};
  section["(0009,1001)"] = QJsonObject{{"vr", "LO"}, {"Value", "private text"}};
  QJsonObject main;
  main["PatientName"] = QString::fromUtf8("M\xC3\xBCller^J\xC3\xB6rg");
  main["PatientID"] = "ID 17";
  main["StudyInstanceUID"] = "1.2.826.0.1.3680043.8.498.1";
  main["FrameOfReferenceUID"] = "1.2.826.0.1.3680043.8.498.2";
  main["AcquisitionDateTime"] = "2026-11-13T16:50:04.5+01:00";
  main["Radiopharmaceutical"] = "FDG";
  main["RadionuclideHalfLife"] = 6586.2;
  main["RadionuclideCodeSequence"] = QJsonObject{{"CodeMeaning", "^18^Fluorine"}};
  main["Units"] = "BQML";
  main["CorrectedImage"] = QJsonArray() << "DECY" << "ATTN";
  main["DICOM"] = section;
  QList<QJsonObject> frames;
  for(int f = 0; f < 2; f++)
  {
    QJsonObject frame;
    frame["DeadTimeFactor"] = 1.5 + f;
    frame["DICOM"] = QJsonObject{{"AcquisitionNumber", 7 + f}, {"(0009,0010)", QJsonObject{{"vr", "LO"}, {"Value", "LIBMEDIO TEST"}}},
                                 {"(0009,1002)", QJsonObject{{"vr", "LO"}, {"Value", QString("frame %1").arg(f + 1)}}}};
    frames << frame;
  }

  QVERIFY(QDir(m_tmp.path()).mkpath("multi-frame"));
  const QDir parent(m_tmp.filePath("multi-frame"));
  const QString name = parent.filePath("image.dcm");
  const QString classic = parent.filePath("series");
  QString error;
  QVERIFY2(writeSeriesOf(name, main, frames, &error), qPrintable(error));
  QVERIFY2(writeSeriesOf(classic, main, frames, &error), qPrintable(error));
  // one file, and nothing else
  QCOMPARE(entries(parent.path()), QStringList() << "image.dcm" << "series");
  QVERIFY(QFileInfo(name).isFile());

  CDicomInstance instance;
  QVERIFY2(instance.read(name), qPrintable(instance.error()));
  const CDicomDataSet& d = instance.dataSet();
  const int count = 2 * Nz;

  // the image
  QCOMPARE(instance.metaInformation().text(Tag::MediaStorageSOPClassUID), QString("1.2.840.10008.5.1.4.1.1.128.1"));
  QCOMPARE(instance.metaInformation().text(Tag::TransferSyntaxUID), QString("1.2.840.10008.1.2.1"));
  QCOMPARE(d.text(DicomTag::SOPClassUID), QString("1.2.840.10008.5.1.4.1.1.128.1"));
  QVERIFY(isNewUID(d.text(DicomTag::SOPInstanceUID)) && isNewUID(d.text(DicomTag::SeriesInstanceUID)));
  QCOMPARE(d.text(DicomTag::Modality), QString("PT"));
  QCOMPARE(int(d.number(DicomTag::NumberOfFrames)), count);
  QCOMPARE(int(d.number(DicomTag::Rows)), Ny);
  QCOMPARE(int(d.number(DicomTag::Columns)), Nx);
  QCOMPARE(int(d.number(DicomTag::BitsAllocated)), 16);
  QCOMPARE(d.texts(Tag::ImageType), QStringList() << "DERIVED" << "PRIMARY" << "VOLUME" << "NONE");
  QCOMPARE(d.text(0x00089205), QString("MONOCHROME"));      // Pixel Presentation
  QCOMPARE(d.text(0x00089206), QString("VOLUME"));          // Volumetric Properties
  QCOMPARE(d.text(0x00089207), QString("NONE"));            // Volume Based Calculation Technique
  QCOMPARE(d.text(0x00189004), QString("RESEARCH"));        // Content Qualification
  QCOMPARE(d.text(0x20500020), QString("IDENTITY"));        // Presentation LUT Shape
  QCOMPARE(d.text(0x00280301), QString("NO"));              // Burned In Annotation
  QCOMPARE(d.text(0x00282110), QString("00"));              // Lossy Image Compression
  QVERIFY(d.find(0x00400555) != NULL && d.find(0x00400555)->items.isEmpty());   // Acquisition Context Sequence
  // (the elements of the patient, the study and the series are elements of the image)
  QCOMPARE(d.text(Tag::SpecificCharacterSet), QString("ISO_IR 192"));
  QCOMPARE(d.text(Tag::PatientName), QString::fromUtf8("M\xC3\xBCller^J\xC3\xB6rg"));
  QCOMPARE(d.text(Tag::StudyInstanceUID), QString("1.2.826.0.1.3680043.8.498.1"));
  QCOMPARE(d.text(Tag::FrameOfReferenceUID), QString("1.2.826.0.1.3680043.8.498.2"));
  QCOMPARE(d.text(DicomTag::SeriesDate), QString("20261113"));
  QCOMPARE(d.text(DicomTag::SeriesTime), QString("165004.5"));
  QCOMPARE(d.text(0x00081010), QString("PET 1"));           // Station Name
  QCOMPARE(d.text(Tag::ContentDate), QString("20261113"));
  QCOMPARE(d.text(Tag::ContentTime), QString("165004.5"));
  // the equipment that made it: (109106, DCM, "Enhanced Multi-frame Conversion Equipment")
  const CDicomDataSet::Element* equipment = d.find(0x0018A001);
  QVERIFY(equipment != NULL && equipment->items.size() == 1);
  QCOMPARE(equipment->items[0].text(0x00080070), QString("libmedio"));
  QVERIFY(equipment->items[0].find(0x0040A170) != NULL && equipment->items[0].find(0x0040A170)->items.size() == 1);
  QCOMPARE(equipment->items[0].find(0x0040A170)->items[0].text(DicomTag::CodeValue), QString("109106"));
  // no elements of single images
  foreach(quint32 tag, QList<quint32>() << DicomTag::ImagePositionPatient << DicomTag::ImageOrientationPatient
                                        << DicomTag::PixelSpacing << DicomTag::RescaleSlope << DicomTag::ImageIndex
                                        << Tag::Units << Tag::SeriesType << DicomTag::FrameReferenceTime)
    QVERIFY2(d.contains(tag) == false, qPrintable(CMedIOHeaderDictionary::tagString(tag)));

  // the dimensions: the volume and the slice in it, both of the Frame Content Sequence
  const CDicomDataSet::Element* dimensions = d.find(DicomTag::DimensionIndexSequence);
  QVERIFY(dimensions != NULL && dimensions->items.size() == 2);
  QCOMPARE(dimensions->items[0].find(DicomTag::DimensionIndexPointer)->value, QByteArray("\x20\x00\x28\x91", 4));
  QCOMPARE(dimensions->items[1].find(DicomTag::DimensionIndexPointer)->value, QByteArray("\x20\x00\x57\x90", 4));
  QCOMPARE(dimensions->items[0].find(0x00209167)->value, QByteArray("\x20\x00\x11\x91", 4));
  QCOMPARE(d.text(0x00209311), QString("3D_TEMPORAL"));
  QVERIFY(d.find(0x00209221) != NULL && d.find(0x00209221)->items.size() == 1);
  QCOMPARE(dimensions->items[0].text(0x00209164), d.find(0x00209221)->items[0].text(0x00209164));

  // what all frames share
  const CDicomDataSet::Element* shared = d.find(SharedGroups);
  QVERIFY(shared != NULL && shared->items.size() == 1);
  const CDicomDataSet& groups = shared->items[0];
  QVERIFY(groups.find(PixelMeasures) != NULL && groups.find(PixelMeasures)->items.size() == 1);
  const CDicomDataSet& measures = groups.find(PixelMeasures)->items[0];
  QCOMPARE(measures.number(DicomTag::PixelSpacing, 0.0, 0), 2.5);   // between the rows
  QCOMPARE(measures.number(DicomTag::PixelSpacing, 0.0, 1), 2.0);
  QCOMPARE(measures.number(DicomTag::SliceThickness), 3.0);
  QCOMPARE(measures.number(DicomTag::SpacingBetweenSlices), 3.0);
  QVERIFY(groups.find(PlaneOrientation) != NULL && groups.find(PlaneOrientation)->items.size() == 1);
  QCOMPARE(groups.find(PlaneOrientation)->items[0].texts(DicomTag::ImageOrientationPatient),
           QStringList() << "1" << "0" << "0" << "0" << "1" << "0");
  QVERIFY(groups.find(PETFrameType) != NULL && groups.find(PETFrameType)->items.size() == 1);
  QCOMPARE(groups.find(PETFrameType)->items[0].texts(0x00089007), QStringList() << "DERIVED" << "PRIMARY" << "VOLUME" << "NONE");
  QCOMPARE(groups.find(PETFrameType)->items[0].text(0x00089206), QString("VOLUME"));
  // (every slice has its scale factor)
  QVERIFY(groups.contains(PixelValueTransformation) == false);
  // the window of all frames: all of their values
  QVERIFY(groups.find(FrameVOILUT) != NULL && groups.find(FrameVOILUT)->items.size() == 1);
  const double windowCenter = groups.find(FrameVOILUT)->items[0].number(0x00281050);
  const double windowWidth = groups.find(FrameVOILUT)->items[0].number(0x00281051);
  double smallest = 1e30, largest = -1e30;
  // the elements of the PET images that are the same in all of them
  QVERIFY(groups.find(UnassignedShared) != NULL && groups.find(UnassignedShared)->items.size() == 1);
  const CDicomDataSet& unassigned = groups.find(UnassignedShared)->items[0];
  QCOMPARE(unassigned.text(Tag::Units), QString("BQML"));
  QCOMPARE(unassigned.texts(Tag::SeriesType), QStringList() << "DYNAMIC" << "IMAGE");
  QCOMPARE(unassigned.text(Tag::DecayCorrection), QString("START"));
  QCOMPARE(unassigned.texts(Tag::CorrectedImage), QStringList() << "DECY" << "ATTN");
  QCOMPARE(int(unassigned.number(DicomTag::NumberOfSlices)), Nz);
  QCOMPARE(int(unassigned.number(Tag::NumberOfTimeSlices)), 2);
  QCOMPARE(unassigned.text(0x00090010), QString("LIBMEDIO TEST"));
  QCOMPARE(unassigned.text(0x00091001), QString("private text"));
  const CDicomDataSet::Element* tracer = unassigned.find(DicomTag::RadiopharmaceuticalInformationSequence);
  QVERIFY(tracer != NULL && tracer->items.size() == 1);
  QCOMPARE(tracer->items[0].find(Tag::RadionuclideCodeSequence)->items[0].text(DicomTag::CodeValue), QString("77004003"));
  QVERIFY(unassigned.contains(DicomTag::AcquisitionNumber) == false && unassigned.contains(DicomTag::ImageIndex) == false);

  // every frame
  const CDicomDataSet::Element* perFrame = d.find(PerFrameGroups);
  QVERIFY(perFrame != NULL && perFrame->items.size() == count);
  QByteArray pixels;
  for(int n = 0; n < count; n++)
  {
    const int f = n / Nz, k = n % Nz;
    const CDicomDataSet& frame = perFrame->items[n];
    QVERIFY(frame.find(FrameContent) != NULL && frame.find(FrameContent)->items.size() == 1);
    const CDicomDataSet& content = frame.find(FrameContent)->items[0];
    QList<double> index;
    QVERIFY(content.numbers(DicomTag::DimensionIndexValues, index));
    QCOMPARE(index, QList<double>() << f + 1 << k + 1);
    QCOMPARE(content.number(DicomTag::TemporalPositionIndex), double(f + 1));
    QCOMPARE(content.number(DicomTag::InStackPositionNumber), double(k + 1));
    QCOMPARE(content.text(0x00209056), QString("1"));       // Stack ID
    // the start of the acquisition of the frame (300 s per frame), its duration in ms
    QCOMPARE(content.text(DicomTag::FrameAcquisitionDateTime), QString(f == 0 ? "20261113165004.5" : "20261113165504.5"));
    QCOMPARE(content.number(DicomTag::FrameAcquisitionDuration), 300000.0);
    QVERIFY(content.text(DicomTag::FrameReferenceDateTime).startsWith(f == 0 ? "2026111316523" : "2026111316573"));

    QVERIFY(frame.find(PlanePosition) != NULL && frame.find(PlanePosition)->items.size() == 1);
    QList<double> position;
    QVERIFY(frame.find(PlanePosition)->items[0].numbers(DicomTag::ImagePositionPatient, position));
    QCOMPARE(position, QList<double>() << -3.0 << -2.0 << 30.0 - 3.0 * k);

    QVERIFY(frame.find(PixelValueTransformation) != NULL && frame.find(PixelValueTransformation)->items.size() == 1);
    const CDicomDataSet& scaling = frame.find(PixelValueTransformation)->items[0];
    const double slope = scaling.number(DicomTag::RescaleSlope);
    QCOMPARE(scaling.number(DicomTag::RescaleIntercept, -1.0), 0.0);
    QCOMPARE(scaling.text(0x00281054), QString("US"));
    QVERIFY(slope > 0.0);

    // the pixels of the frame: the values of the test volume, rounded to 16 bits
    QVERIFY2(instance.readPixelData(pixels, 2, qint64(n) * Nx * Ny * 2, Nx * Ny * 2), qPrintable(instance.error()));
    QCOMPARE(pixels.size(), Nx * Ny * 2);
    const qint16* stored = reinterpret_cast<const qint16*>(pixels.constData());
    for(int j = 0; j < Ny; j++)
    {
      for(int i = 0; i < Nx; i++)
      {
        const double value = stored[i + Nx * j] * slope;
        QVERIFY(std::fabs(value - testValue(i, j, k, f)) <= 0.6 * slope);
        smallest = qMin(smallest, value);
        largest = qMax(largest, value);
      }
    }
    QVERIFY(frame.contains(FrameVOILUT) == false);

    // the elements of the PET image of the frame that not all images have with the same value
    QVERIFY(frame.find(UnassignedPerFrame) != NULL && frame.find(UnassignedPerFrame)->items.size() == 1);
    const CDicomDataSet& own = frame.find(UnassignedPerFrame)->items[0];
    QCOMPARE(int(own.number(DicomTag::ImageIndex)), n + 1);
    QCOMPARE(int(own.number(DicomTag::InstanceNumber)), n + 1);
    QCOMPARE(int(own.number(DicomTag::AcquisitionNumber)), 7 + f);
    QCOMPARE(own.number(Tag::DeadTimeFactor), 1.5 + f);
    QCOMPARE(own.text(DicomTag::AcquisitionTime), QString(f == 0 ? "165004.5" : "165504.5"));
    QVERIFY(own.hasNumbers(DicomTag::FrameReferenceTime) && own.hasNumbers(Tag::DecayFactor));
    // (a private element with its creator, which the items of the other frames have as well)
    QCOMPARE(own.text(0x00090010), QString("LIBMEDIO TEST"));
    QCOMPARE(own.text(0x00091002), QString("frame %1").arg(f + 1));
    QVERIFY(own.contains(Tag::Units) == false && own.contains(DicomTag::ImagePositionPatient) == false);
  }

  QVERIFY(std::fabs(windowCenter - (smallest + largest) / 2.0) < 1e-6 * largest);
  QVERIFY(std::fabs(windowWidth - (largest - smallest)) < 1e-6 * largest);

  // read as a series: the volumes, times and attributes of the series of single images
  CDicomFile multi(name), single(classic);
  QVERIFY2(multi.open(QIODevice::ReadOnly), qPrintable(multi.openError()));
  QVERIFY2(single.open(QIODevice::ReadOnly), qPrintable(single.openError()));
  QCOMPARE(multi.numFrames(), 2);
  QCOMPARE(multi.seriesFileNames(), QStringList() << name);
  for(short frame = 1; frame <= 2; frame++)
  {
    CMedIOVolume v, w;
    QVERIFY(single.readVolume(v, frame) && multi.readVolume(w, frame));
    QVERIFY(w.hasSameGeometry(v));
    QCOMPARE(w.data(), v.data());
    for(int k = 0; k < Nz; k++)
      QCOMPARE(w.scaleFactor(k), v.scaleFactor(k));
    QCOMPARE(w.frameStart(), v.frameStart());
    QCOMPARE(w.frameDuration(), v.frameDuration());
    QJsonObject a = v.attributes(), b = w.attributes();
    QVERIFY(a.isEmpty() == false);
    // (the times of a frame as enhanced images give them are elements of the frame)
    QJsonObject sectionA = a.take("DICOM").toObject(), sectionB = b.take("DICOM").toObject();
    QCOMPARE(b, a);
    foreach(const QString& key, sectionA.keys())
      QVERIFY2(sectionB.value(key) == sectionA.value(key), qPrintable(key));
  }
  QJsonObject a, b;
  QVERIFY(single.readAttributes(a) && multi.readAttributes(b));
  foreach(const QString& key, a.keys())
  {
    if(key != "SeriesInstanceUID" && key != "DICOM" && key != "Frames")
      QVERIFY2(b.value(key) == a.value(key), qPrintable(key));
  }
  const QJsonObject mainA = a.value("DICOM").toObject(), mainB = b.value("DICOM").toObject();
  foreach(const QString& key, mainA.keys())
  {
    if(key != "SOPClassUID" && key != "ImageType")
      QVERIFY2(mainB.value(key) == mainA.value(key), qPrintable(key));
  }
  QCOMPARE(mainB.value("SOPClassUID").toString(), QString("1.2.840.10008.5.1.4.1.1.128.1"));
}

//-----------------------------------------------------------------------------------------
// The file of a multi-frame image: it gets its name when the image is complete, nothing
// is left behind otherwise, and an existing file is only replaced if it is a multi-frame
// image itself.

void TestDicomWriter::multiFrameImageFile()
{
  QVERIFY(QDir(m_tmp.path()).mkpath("multi-frame-file"));
  const QDir parent(m_tmp.filePath("multi-frame-file"));
  const QString name = parent.filePath("image.dcm");
  CDicomMainHeader mainHeader;
  mainHeader.setNumFrames(2);

  // incomplete: no file
  for(int written = 0; written < 2; written++)
  {
    CDicomFile file(name);
    QVERIFY(file.open(QIODevice::WriteOnly) && file.writeMainHeader(mainHeader));
    if(written == 1)
      QVERIFY(file.writeVolume(testVolume(1, 10.0, 10.0), 2));
    QVERIFY(QFileInfo::exists(name) == false);
    file.close();
    QVERIFY2(file.openError().contains(written == 1 ? "only 1 of the 2 frames" : "no volume was written"), qPrintable(file.openError()));
    QVERIFY(entries(parent.path()).isEmpty());
  }

  // complete, the frames written in the other order; its file is the file of the object
  {
    CDicomFile file(name);
    QVERIFY(file.open(QIODevice::WriteOnly) && file.writeMainHeader(mainHeader));
    QVERIFY(file.writeVolume(testVolume(1, 10.0, 10.0), 2) && file.writeVolume(testVolume(0, 0.0, 10.0), 1));
    QVERIFY(QFileInfo::exists(name) == false);
    QVERIFY2(file.finish(), qPrintable(file.openError()));
    QCOMPARE(file.seriesFileNames(), QStringList() << name);
  }
  QCOMPARE(entries(parent.path()), QStringList() << "image.dcm");
  CDicomFile first(name);
  QVERIFY(first.open(QIODevice::ReadOnly));
  const QString uid = first.seriesInstanceUID();
  // (the slices of a series are along the normal of the images: the last plane written first)
  CMedIOVolume v;
  QVERIFY(first.readVolume(v, 2));
  QVERIFY2(std::fabs(v.value(0) - testValue(0, 0, Nz - 1, 1)) < 0.1, qPrintable(QString::number(v.value(0))));
  first.close();

  // replaced by a new image, and not touched by one that fails
  {
    CDicomFile file(name);
    QVERIFY(file.open(QIODevice::WriteOnly) && file.writeMainHeader(mainHeader) && file.writeVolume(testVolume(0, 0.0, 10.0), 1));
    QVERIFY(file.finish() == false);
  }
  CDicomFile kept(name);
  QVERIFY(kept.open(QIODevice::ReadOnly));
  QCOMPARE(kept.seriesInstanceUID(), uid);
  kept.close();
  QString error;
  QVERIFY2(writeTestSeries(name, &error), qPrintable(error));
  CDicomFile replaced(name);
  QVERIFY(replaced.open(QIODevice::ReadOnly));
  QVERIFY(replaced.seriesInstanceUID() != uid);
  replaced.close();
  QCOMPARE(entries(parent.path()), QStringList() << "image.dcm");

  // not replaced: a file that is no multi-frame image; a directory of this name is the
  // directory of a series
  const QString text = parent.filePath("text.dcm");
  {
    QFile file(text);
    QVERIFY(file.open(QIODevice::WriteOnly) && file.write("no DICOM file") > 0);
  }
  QVERIFY(writeTestSeries(text, &error) == false);
  QVERIFY2(error.contains("is no multi-frame DICOM image: it is not replaced"), qPrintable(error));
  QCOMPARE(QFileInfo(text).size(), qint64(13));
  QVERIFY(writeTestSeries(parent.filePath("missing/image.dcm"), &error) == false);
  QVERIFY2(error.contains("does not exist"), qPrintable(error));
  QVERIFY(QDir(parent.path()).mkdir("directory.dcm"));
  QVERIFY2(writeTestSeries(parent.filePath("directory.dcm"), &error), qPrintable(error));
  QCOMPARE(entries(parent.filePath("directory.dcm")).size(), 2 * Nz);
}

//-----------------------------------------------------------------------------------------
// Series of the fixtures written as multi-frame images, with the format independent
// interface: a series whose slices have values of their own (pet-bed-motion: they are the
// values of the frames), a gated series, and series that are multi-frame images
// themselves. Read again, they have the volumes, the times and the attributes of the
// source, and the series of single images written of the multi-frame image has the
// images of the source.

void TestDicomWriter::multiFrameImageOfSeries_data()
{
  QTest::addColumn<QString>("series");
  QTest::newRow("pet-oblique") << "pet-oblique";
  QTest::newRow("pet-bed-motion") << "pet-bed-motion";
  QTest::newRow("pet-gated") << "pet-gated";
  QTest::newRow("enhanced-pet") << "enhanced-pet";
  QTest::newRow("legacy-pet") << "legacy-pet";
  QTest::newRow("rle") << "rle";
  // CT and MR series: Legacy Converted Enhanced CT and MR images
  QTest::newRow("ct-tilted") << "ct-tilted";
  QTest::newRow("mr-temporal") << "mr-temporal";
  QTest::newRow("mr-cine") << "mr-cine";
  QTest::newRow("enhanced-mr") << "enhanced-mr";
  QTest::newRow("enhanced-mr-echoes") << "enhanced-mr-echoes";
  QTest::newRow("jpeg-lossless-frames") << "jpeg-lossless-frames";
}

// copies a series with the format independent interface
static bool copySeries(const QString& source, const QString& target, bool compressed = false)
{
  QScopedPointer<CMedIOData> in(CMedIODataFactory::create(source));
  QScopedPointer<CMedIOData> out(CMedIODataFactory::createForWriting(target, CMedIOData::DICOM));
  CMedIOHeader* header = NULL;
  // (the pixel data with RLE Lossless)
  if(compressed && out.isNull() == false)
    static_cast<CDicomFile*>(out.data())->setCompression(CDicomFile::RLELossless);
  if(in.isNull() || out.isNull() || in->open(QIODevice::ReadOnly) == false || in->readMainHeader(header, CMedIOData::DICOM) == false)
    return false;
  QScopedPointer<CMedIOHeader> mainHeader(header);
  if(out->open(QIODevice::WriteOnly) == false || out->writeMainHeader(*mainHeader) == false)
    return false;
  foreach(short frame, in->frameNumbers())
  {
    CMedIOVolume v;
    if(in->readVolume(v, frame) == false || out->writeVolume(v, frame) == false)
      return false;
  }
  out->close();
  return out->errorStatus() == CMedIOData::MERR_Ok;
}

void TestDicomWriter::multiFrameImageOfSeries()
{
  QFETCH(QString, series);

  // the series as series of single images, as multi-frame image, and the multi-frame
  // image as series of single images again
  const QString source = fixture("series/" + series);
  const QString classic = m_tmp.filePath("of-" + series + "-classic");
  const QString name = m_tmp.filePath("of-" + series + ".dcm");
  const QString again = m_tmp.filePath("of-" + series + "-again");
  QVERIFY(copySeries(source, classic));
  QVERIFY(copySeries(source, name));
  QVERIFY(QFileInfo(name).isFile());
  QVERIFY(copySeries(name, again));
  QVERIFY(QFileInfo(again).isDir());

  QScopedPointer<CMedIOData> in(CMedIODataFactory::create(source));
  QVERIFY(in.isNull() == false && in->open(QIODevice::ReadOnly));
  QScopedPointer<CMedIOData> single(CMedIODataFactory::create(classic));
  QVERIFY(single.isNull() == false && single->open(QIODevice::ReadOnly));
  foreach(const QString& written, QStringList() << name << again)
  {
    QCOMPARE(CMedIODataFactory::identify(written), CMedIOData::DICOM);
    QScopedPointer<CMedIOData> out(CMedIODataFactory::create(written));
    QVERIFY2(out.isNull() == false && out->open(QIODevice::ReadOnly), qPrintable(written));
    QCOMPARE(out->frameNumbers(), in->frameNumbers());
    QCOMPARE(out->fileNames().size(), written == name ? 1 : single->fileNames().size());
    foreach(short frame, in->frameNumbers())
    {
      // the volumes of the source
      CMedIOVolume v, w, c;
      QVERIFY(in->readVolume(v, frame) && out->readVolume(w, frame) && single->readVolume(c, frame));
      QVERIFY2(w.hasSameGeometry(v), qPrintable(written));
      QCOMPARE(w.dataType(), v.dataType());
      for(qint64 i = 0; i < v.voxelCount(); i++)
      {
        QCOMPARE(w.storedValue(i), v.storedValue(i));
        QCOMPARE(w.value(i), v.value(i));
      }
      QCOMPARE(w.frameStart(), v.frameStart());
      QCOMPARE(w.frameDuration(), v.frameDuration());

      // the frame attributes and the values of the slices: those of the series of single
      // images (which has e.g. the Decay Factor of decay corrected images and no values
      // an image has only as element of an enhanced image)
      QJsonObject a = c.attributes(), b = w.attributes();
      const QJsonArray slicesA = a.take("Slices").toArray(), slicesB = b.take("Slices").toArray();
      const QJsonObject sectionA = a.take("DICOM").toObject(), sectionB = b.take("DICOM").toObject();
      QVERIFY2(b == a, qPrintable(written));
      foreach(const QString& key, sectionA.keys())
        QVERIFY2(sectionB.value(key) == sectionA.value(key), qPrintable(written + ": " + key));
      QCOMPARE(slicesB.size(), slicesA.size());
      for(int k = 0; k < slicesA.size(); k++)
      {
        QJsonObject sliceA = slicesA.at(k).toObject(), sliceB = slicesB.at(k).toObject();
        sliceA.remove("ImagePositionPatient");
        sliceB.remove("ImagePositionPatient");
        const QJsonObject elementsA = sliceA.take("DICOM").toObject(), elementsB = sliceB.take("DICOM").toObject();
        QVERIFY2(sliceB == sliceA, qPrintable(QString("%1: slice %2").arg(written).arg(k + 1)));
        foreach(const QString& key, elementsA.keys())
          QVERIFY2(elementsB.value(key) == elementsA.value(key), qPrintable(QString("%1: slice %2, %3").arg(written).arg(k + 1).arg(key)));
      }
    }
    QJsonObject a, b;
    QVERIFY(single->readAttributes(a) && out->readAttributes(b));
    foreach(const QString& key, a.keys())
    {
      if(key != "SeriesInstanceUID" && key != "DICOM" && key != "Frames")
        QVERIFY2(b.value(key) == a.value(key), qPrintable(written + ": " + key));
    }
    // (the kind of the frames is made anew for a multi-frame image)
    const QJsonObject mainA = a.value("DICOM").toObject(), mainB = b.value("DICOM").toObject();
    foreach(const QString& key, mainA.keys())
    {
      if(key != "SOPClassUID" && key != "ImageType" && key != "PETFrameTypeSequence")
        QVERIFY2(mainB.value(key) == mainA.value(key), qPrintable(written + ": " + key));
    }
  }
}

void TestDicomWriter::seriesWithoutFrameTimes()
{
  const QString name = m_tmp.filePath("static");
  const CMedIOVolume volume = testVolume(0, 0.0, 0.0);
  {
    CDicomMainHeader mainHeader;   // one frame
    CDicomFile file(name);
    QVERIFY2(file.open(QIODevice::WriteOnly) && file.writeMainHeader(mainHeader) && file.writeVolume(volume, 1), qPrintable(file.openError()));
    file.close();
    QVERIFY(file.openError().isEmpty());
    QCOMPARE(file.seriesFileNames().size(), Nz);
  }

  QList<Image> images;
  QString error;
  QVERIFY2(readImages(name, images, &error), qPrintable(error));
  QCOMPARE(images.size(), Nz);
  foreach(const Image& image, images)
  {
    QCOMPARE(image.d.texts(Tag::SeriesType), QStringList() << "STATIC" << "IMAGE");
    QCOMPARE(image.d.text(DicomTag::ActualFrameDuration), QString("0"));
    QCOMPARE(image.d.number(DicomTag::FrameReferenceTime), 0.0);
    QCOMPARE(image.d.text(DicomTag::AcquisitionDate), image.d.text(DicomTag::SeriesDate));
    QCOMPARE(image.d.text(DicomTag::AcquisitionTime), image.d.text(DicomTag::SeriesTime));
    // (the time the series was written at is no date of the study)
    QVERIFY(image.d.contains(DicomTag::StudyDate) && image.d.text(DicomTag::StudyDate).isEmpty());
  }

  CDicomFile in(name);
  QVERIFY2(in.open(QIODevice::ReadOnly), qPrintable(in.openError()));
  QCOMPARE(in.numFrames(), 1);
  CMedIOVolume v;
  QVERIFY(in.readVolume(v, 1));
  QCOMPARE(v.frameStart(), 0.0);
  QCOMPARE(v.frameDuration(), 0.0);
}

// A series of PET images read and written as a new series, with the format independent
// interface: the images of the source with all of its elements, also the private ones,
// in files of their own with new UIDs of the series and the images.
void TestDicomWriter::rewrittenSeries()
{
  const QString source = fixture("series/pet-oblique");
  const QString name = m_tmp.filePath("rewritten");

  QScopedPointer<CMedIOData> in(CMedIODataFactory::create(source));
  QVERIFY(in.isNull() == false && in->open(QIODevice::ReadOnly));
  {
    QScopedPointer<CMedIOData> out(CMedIODataFactory::createForWriting(name, CMedIOData::DICOM));
    QVERIFY(out.isNull() == false);
    CMedIOHeader* header = NULL;
    QVERIFY(in->readMainHeader(header, CMedIOData::DICOM) && header != NULL);
    QScopedPointer<CMedIOHeader> mainHeader(header);
    QVERIFY(out->open(QIODevice::WriteOnly) && out->writeMainHeader(*mainHeader));
    foreach(short frame, in->frameNumbers())
    {
      CMedIOVolume v;
      QVERIFY(in->readVolume(v, frame) && out->writeVolume(v, frame));
      QVERIFY(out->wasResampled() == false);
    }
    out->close();
    QCOMPARE(out->errorStatus(), CMedIOData::MERR_Ok);
  }

  QScopedPointer<CMedIOData> written(CMedIODataFactory::create(name));
  QVERIFY(written.isNull() == false && written->open(QIODevice::ReadOnly));
  QCOMPARE(written->frameNumbers(), in->frameNumbers());
  QCOMPARE(written->fileNames().size(), in->fileNames().size());

  // the volumes: the stored values, their scaling, the oblique positions and the times
  foreach(short frame, in->frameNumbers())
  {
    CMedIOVolume v, w;
    QVERIFY(in->readVolume(v, frame) && written->readVolume(w, frame));
    QVERIFY(v.hasObliqueAxes() && w.hasObliqueAxes());
    QVERIFY(w.hasSameGeometry(v));
    QCOMPARE(w.dataType(), v.dataType());
    QCOMPARE(w.voxelCount(), v.voxelCount());
    for(qint64 i = 0; i < v.voxelCount(); i++)
    {
      QCOMPARE(w.storedValue(i), v.storedValue(i));
      QCOMPARE(w.value(i), v.value(i));
    }
    QCOMPARE(w.frameStart(), v.frameStart());
    QCOMPARE(w.frameDuration(), v.frameDuration());
  }

  // the attributes and the other elements: those of the source, but the UID of the series
  QJsonObject a, b;
  QVERIFY(in->readAttributes(a) && written->readAttributes(b));
  QVERIFY(a.value("SeriesInstanceUID").toString().isEmpty() == false);
  QVERIFY(isNewUID(b.value("SeriesInstanceUID").toString()));
  QVERIFY(b.value("SeriesInstanceUID") != a.value("SeriesInstanceUID"));
  QJsonArray framesA = a.value("Frames").toArray(), framesB = b.value("Frames").toArray();
  QCOMPARE(framesB.size(), framesA.size());
  for(int f = 0; f < framesA.size(); f++)
  {
    // (with the decay factors of the decay corrected images, the Frame Reference Time in
    // the middle of the frames and the private elements of the frames)
    QVERIFY(framesA.at(f).toObject().contains("DecayFactor") && framesA.at(f).toObject().contains("FrameReferenceTime"));
    QVERIFY(framesA.at(f).toObject().value("DICOM").toObject().isEmpty() == false);
    QJsonObject frameA = framesA.at(f).toObject(), frameB = framesB.at(f).toObject();
    // the slices have elements of their own (Content Time, private elements, the Scatter
    // Fraction Factor of one slice): every image has those of its slice again. Their
    // positions are those of the images: rounded to micrometres in the source,
    // equidistant in the series written.
    const QJsonArray slicesA = frameA.take("Slices").toArray(), slicesB = frameB.take("Slices").toArray();
    QCOMPARE(frameB, frameA);
    QCOMPARE(slicesA.size(), 4);
    QCOMPARE(slicesB.size(), slicesA.size());
    for(int k = 0; k < slicesA.size(); k++)
    {
      QJsonObject sliceA = slicesA.at(k).toObject(), sliceB = slicesB.at(k).toObject();
      const QJsonArray positionA = sliceA.take("ImagePositionPatient").toArray();
      const QJsonArray positionB = sliceB.take("ImagePositionPatient").toArray();
      QCOMPARE(positionA.size(), 3);
      QCOMPARE(positionB.size(), 3);
      for(int i = 0; i < 3; i++)
        QVERIFY(std::fabs(positionB.at(i).toDouble() - positionA.at(i).toDouble()) < 2e-6);
      QVERIFY(sliceA.value("DICOM").toObject().contains("ContentTime"));
      QCOMPARE(sliceB, sliceA);
    }
  }
  QJsonObject sectionA = a.value("DICOM").toObject(), sectionB = b.value("DICOM").toObject();
  // (elements a PET image has: empty ones and the defaults of what the source does not tell)
  const QStringList added = QStringList() << "ContentDate" << "CorrectedImage" << "CountsSource" << "DecayCorrection" << "Manufacturer"
                                           << "PatientBirthDate" << "PatientGantryRelationshipCodeSequence" << "PatientID"
                                           << "PatientSex" << "PositionReferenceIndicator" << "ReferringPhysicianName"
                                           << "SeriesNumber" << "StudyID";
  foreach(const QString& key, sectionB.keys())
  {
    if(sectionA.contains(key) == false)
    {
      QVERIFY2(added.contains(key), qPrintable(key));
      sectionB.remove(key);
    }
  }
  // (every item of the Radiopharmaceutical Information Sequence has the code of the radionuclide)
  QJsonArray tracer = sectionB.value("RadiopharmaceuticalInformationSequence").toArray();
  QCOMPARE(tracer.size(), 1);
  QJsonObject item = tracer.at(0).toObject();
  QVERIFY(item.contains("RadionuclideCodeSequence"));
  item.remove("RadionuclideCodeSequence");
  sectionB["RadiopharmaceuticalInformationSequence"] = QJsonArray() << item;
  QCOMPARE(sectionB, sectionA);
  a.remove("SeriesInstanceUID"); a.remove("Frames"); a.remove("DICOM");
  b.remove("SeriesInstanceUID"); b.remove("Frames"); b.remove("DICOM");
  QCOMPARE(b, a);

  // the files of the source are as they were
  QScopedPointer<CMedIOData> again(CMedIODataFactory::create(source));
  QVERIFY(again.isNull() == false && again->open(QIODevice::ReadOnly));
  QCOMPARE(again->fileNames(), in->fileNames());
}

// A series read from a multi-frame image is written as PET images, one file per slice:
// the frames of the source with their positions, scaling and times, without what
// describes them in a multi-frame image.
// A series with compressed pixel data (RLE Lossless) as source: the images written
// hold the same values without compression, in explicit VR little endian.
void TestDicomWriter::compressedSource()
{
  const QString source = fixture("series/rle");
  const QString target = m_tmp.filePath("from-rle");

  QScopedPointer<CMedIOData> in(CMedIODataFactory::create(source));
  QVERIFY(in.isNull() == false && in->open(QIODevice::ReadOnly));
  foreach(const QString& name, in->fileNames())
  {
    CDicomInstance instance;
    QVERIFY(instance.read(name));
    QCOMPARE(instance.transferSyntax().uid, QByteArray(CDicomTransferSyntax::RLELossless));
  }

  CMedIOVolume v;
  QVERIFY(in->readVolume(v, 1));
  {
    QScopedPointer<CMedIOData> out(CMedIODataFactory::createForWriting(target, CMedIOData::DICOM));
    QVERIFY(out.isNull() == false);
    CMedIOHeader* header = NULL;
    QVERIFY(in->readMainHeader(header, CMedIOData::DICOM) && header != NULL);
    QScopedPointer<CMedIOHeader> mainHeader(header);
    QVERIFY(out->open(QIODevice::WriteOnly) && out->writeMainHeader(*mainHeader));
    QVERIFY(out->writeVolume(v, 1));
    out->close();
    QCOMPARE(out->errorStatus(), CMedIOData::MERR_Ok);
  }

  QScopedPointer<CMedIOData> written(CMedIODataFactory::create(target));
  QVERIFY(written.isNull() == false && written->open(QIODevice::ReadOnly));
  QCOMPARE(written->fileNames().size(), 3);
  foreach(const QString& name, written->fileNames())
  {
    CDicomInstance instance;
    QVERIFY(instance.read(name));
    QCOMPARE(instance.transferSyntax().uid, QByteArray(CDicomTransferSyntax::ExplicitVRLittleEndian));
    QCOMPARE(instance.pixelLength(), qint64(v.dimension(0) * v.dimension(1) * 2));
    QCOMPARE(instance.fragments(), 0);
  }

  CMedIOVolume w;
  QVERIFY(written->readVolume(w, 1));
  QVERIFY(w.hasSameGeometry(v));
  QCOMPARE(w.dataType(), v.dataType());
  QCOMPARE(w.voxelCount(), v.voxelCount());
  for(int k = 0; k < v.dimension(2); k++)
    QCOMPARE(w.scaleFactor(k), v.scaleFactor(k));
  for(qint64 i = 0; i < v.voxelCount(); i++)
  {
    QCOMPARE(w.storedValue(i), v.storedValue(i));
    QCOMPARE(w.value(i), v.value(i));
  }
}

// A gated series stays one: its frames are the time slots of its R-R intervals, which the
// images tell with the elements of the source (Trigger Time, Frame Time). A series of
// several frames from another source is a dynamic one.
void TestDicomWriter::gatedSource()
{
  const quint32 NumberOfRRIntervals = 0x00540061, NumberOfTimeSlots = 0x00540071, NumberOfTimeSlices = 0x00540101;
  const quint32 FrameTime = 0x00181063, BeatRejectionFlag = 0x00181080;

  QScopedPointer<CMedIOData> in(CMedIODataFactory::create(fixture("series/pet-gated")));
  QVERIFY(in.isNull() == false && in->open(QIODevice::ReadOnly));
  QCOMPARE(in->frameNumbers().size(), 3);
  CMedIOHeader* header = NULL;
  QVERIFY(in->readMainHeader(header, CMedIOData::DICOM) && header != NULL);
  QScopedPointer<CMedIOHeader> mainHeader(header);
  CDicomMainHeader* dicomHeader = dynamic_cast<CDicomMainHeader*>(header);
  QVERIFY(dicomHeader != NULL);
  QList<CMedIOVolume> volumes;
  foreach(short frame, in->frameNumbers())
  {
    CMedIOVolume v;
    QVERIFY(in->readVolume(v, frame));
    volumes << v;
  }
  // (Trigger Time of the time slots as the fixture was made with, see generate_fixtures.py)
  const QStringList triggerTimes = QStringList() << "0" << "250.5" << "501";

  // all time slots; two of them; without the elements of the frames of the source
  for(int variant = 0; variant < 3; variant++)
  {
    const int frames = (variant == 1) ? 2 : 3;
    const QString target = m_tmp.filePath(QString("gated-%1").arg(variant));
    {
      CDicomMainHeader written(*dicomHeader);
      written.setNumFrames(frames);
      CDicomFile out(target);
      QVERIFY2(out.open(QIODevice::WriteOnly) && out.writeMainHeader(written), qPrintable(out.openError()));
      for(int f = 0; f < frames; f++)
      {
        CMedIOVolume v = volumes[f];
        if(variant == 2)
        {
          QJsonObject attributes = v.attributes();
          attributes.remove("DICOM");
          v.setAttributes(attributes);
        }
        QVERIFY2(out.writeVolume(v, static_cast<short>(f + 1)), qPrintable(out.openError()));
      }
      QVERIFY2(out.finish(), qPrintable(out.openError()));
    }

    QList<Image> images;
    QString error;
    QVERIFY2(readImages(target, images, &error), qPrintable(error));
    QCOMPARE(images.size(), frames * 3);
    for(int i = 0; i < images.size(); i++)
    {
      const CDicomDataSet& d = images[i].d;
      const int slot = i / 3;
      QCOMPARE(d.texts(Tag::SeriesType), QStringList() << "GATED" << "IMAGE");
      QCOMPARE(d.number(NumberOfRRIntervals), 1.0);
      QCOMPARE(d.number(NumberOfTimeSlots), double(frames));
      QVERIFY(d.contains(NumberOfTimeSlices) == false);
      QCOMPARE(d.number(DicomTag::ImageIndex), double(i + 1));
      QCOMPARE(d.number(DicomTag::NumberOfSlices), 3.0);
      QCOMPARE(d.text(BeatRejectionFlag), QString("Y"));
      // (the same in all images of the source: an element of the series)
      QCOMPARE(d.text(FrameTime), QString("250.5"));
      if(variant == 2)
        QVERIFY(d.contains(DicomTag::TriggerTime) == false);
      else
        QCOMPARE(d.text(DicomTag::TriggerTime), triggerTimes[slot]);
      QCOMPARE(d.text(DicomTag::FrameReferenceTime), QString("150000"));
      QCOMPARE(d.text(DicomTag::ActualFrameDuration), QString("300000"));
    }

    // read again: the time slots in their order, all of them acquired during the same time
    CDicomFile written(target);
    QVERIFY2(written.open(QIODevice::ReadOnly), qPrintable(written.openError()));
    QCOMPARE(written.numFrames(), frames);
    for(int f = 0; f < frames; f++)
    {
      CMedIOVolume w;
      QVERIFY(written.readVolume(w, static_cast<short>(f + 1)));
      const CMedIOVolume& v = volumes[f];
      QVERIFY(w.hasSameGeometry(v));
      QCOMPARE(w.voxelCount(), v.voxelCount());
      for(qint64 i = 0; i < v.voxelCount(); i++)
      {
        QCOMPARE(w.storedValue(i), v.storedValue(i));
        QCOMPARE(w.value(i), v.value(i));
      }
      QCOMPARE(w.frameStart(), 0.0);
      QCOMPARE(w.frameDuration(), 300.0);
    }
    QJsonObject attributes;
    QVERIFY(written.readAttributes(attributes));
    QCOMPARE(attributes.value("SeriesType").toArray(), QJsonArray() << "GATED" << "IMAGE");
  }

  // the frames of a series that is not gated are time slices
  const QString dynamic = m_tmp.filePath("gated-as-dynamic");
  {
    CDicomMainHeader written(*dicomHeader);
    QVERIFY(written.setAttribute("SeriesType", QJsonArray() << "DYNAMIC" << "IMAGE"));
    CDicomFile out(dynamic);
    QVERIFY2(out.open(QIODevice::WriteOnly) && out.writeMainHeader(written), qPrintable(out.openError()));
    for(int f = 0; f < 3; f++)
      QVERIFY2(out.writeVolume(volumes[f], static_cast<short>(f + 1)), qPrintable(out.openError()));
    QVERIFY2(out.finish(), qPrintable(out.openError()));
  }
  QList<Image> images;
  QString error;
  QVERIFY2(readImages(dynamic, images, &error), qPrintable(error));
  QCOMPARE(images.size(), 9);
  foreach(const Image& image, images)
  {
    QCOMPARE(image.d.texts(Tag::SeriesType), QStringList() << "DYNAMIC" << "IMAGE");
    QCOMPARE(image.d.number(NumberOfTimeSlices), 3.0);
  }
}

void TestDicomWriter::multiFrameSource_data()
{
  QTest::addColumn<QString>("name");
  QTest::addColumn<QStringList>("corrections");   // the terms of Corrected Image

  // (an Enhanced PET image tells its corrections with elements of its own, which are the
  // attributes CorrectedImage and DecayCorrection: see generate_fixtures.py)
  QTest::newRow("Enhanced PET") << "enhanced-pet"
                                << (QStringList() << "DECY" << "ATTN" << "SCAT" << "DTIM" << "CLN" << "RAN" << "DCAL" << "NORM");
  QTest::newRow("Legacy Converted Enhanced PET") << "legacy-pet" << QStringList();
}

void TestDicomWriter::multiFrameSource()
{
  QFETCH(QString, name);
  QFETCH(QStringList, corrections);

  const QString source = fixture("series/" + name);
  const QString target = m_tmp.filePath("from-" + name);

  QScopedPointer<CMedIOData> in(CMedIODataFactory::create(source));
  QVERIFY(in.isNull() == false && in->open(QIODevice::ReadOnly));
  QCOMPARE(in->fileNames().size(), 1);
  int slices = 0;
  {
    QScopedPointer<CMedIOData> out(CMedIODataFactory::createForWriting(target, CMedIOData::DICOM));
    QVERIFY(out.isNull() == false);
    CMedIOHeader* header = NULL;
    QVERIFY(in->readMainHeader(header, CMedIOData::DICOM) && header != NULL);
    QScopedPointer<CMedIOHeader> mainHeader(header);
    QVERIFY(out->open(QIODevice::WriteOnly) && out->writeMainHeader(*mainHeader));
    foreach(short frame, in->frameNumbers())
    {
      CMedIOVolume v;
      QVERIFY(in->readVolume(v, frame) && out->writeVolume(v, frame));
      slices = v.dimension(2);
    }
    out->close();
    QCOMPARE(out->errorStatus(), CMedIOData::MERR_Ok);
  }

  QScopedPointer<CMedIOData> written(CMedIODataFactory::create(target));
  QVERIFY(written.isNull() == false && written->open(QIODevice::ReadOnly));
  QCOMPARE(written->frameNumbers(), in->frameNumbers());
  QVERIFY(in->frameNumbers().size() == 2 && slices > 1);
  QCOMPARE(written->fileNames().size(), 2 * slices);

  foreach(short frame, in->frameNumbers())
  {
    CMedIOVolume v, w;
    QVERIFY(in->readVolume(v, frame) && written->readVolume(w, frame));
    QVERIFY(w.hasSameGeometry(v));
    QCOMPARE(w.dataType(), v.dataType());
    QCOMPARE(w.voxelCount(), v.voxelCount());
    for(int k = 0; k < slices; k++)
      QCOMPARE(w.scaleFactor(k), v.scaleFactor(k));
    for(qint64 i = 0; i < v.voxelCount(); i++)
    {
      QCOMPARE(w.storedValue(i), v.storedValue(i));
      QCOMPARE(w.value(i), v.value(i));
    }
    QCOMPARE(w.frameStart(), v.frameStart());
    QCOMPARE(w.frameDuration(), v.frameDuration());
  }

  // the attributes of the source, also the unit an Enhanced PET image gives with its real
  // world values and the start of its acquisition
  QJsonObject a, b;
  QVERIFY(in->readAttributes(a) && written->readAttributes(b));
  QCOMPARE(a.value("Units").toString(), QString("BQML"));
  QCOMPARE(a.value("AcquisitionDateTime").toString(), QString("2026-06-03T17:04:56.25"));
  QVERIFY(isNewUID(b.value("SeriesInstanceUID").toString()));
  foreach(const QString& key, a.keys())
  {
    if(key != "SeriesInstanceUID" && key != "Frames" && key != "DICOM")
      QVERIFY2(b.value(key) == a.value(key), qPrintable(key));
  }
  // the corrections: the values are corrected for the decay to the start of the acquisition
  QCOMPARE(a.value("DecayCorrection").toString(), QString("START"));
  QCOMPARE(b.value("DecayCorrection").toString(), QString("START"));
  QStringList terms;
  foreach(const QJsonValue& term, b.value("CorrectedImage").toArray())
    terms << term.toString();
  QCOMPARE(terms, corrections);

  const QJsonArray framesA = a.value("Frames").toArray(), framesB = b.value("Frames").toArray();
  QCOMPARE(framesB.size(), framesA.size());
  for(int f = 0; f < framesA.size(); f++)
  {
    const QJsonObject frameA = framesA.at(f).toObject(), frameB = framesB.at(f).toObject();
    QCOMPARE(frameB.value("ActualFrameDuration"), frameA.value("ActualFrameDuration"));
    QVERIFY(frameA.contains("DecayFactor"));
    QCOMPARE(frameB.value("DecayFactor"), frameA.value("DecayFactor"));
    if(frameA.contains("DeadTimeFactor"))
      QCOMPARE(frameB.value("DeadTimeFactor"), frameA.value("DeadTimeFactor"));
    if(frameA.contains("FrameReferenceTime"))
      QCOMPARE(frameB.value("FrameReferenceTime"), frameA.value("FrameReferenceTime"));
    // the times of the frames are those of the images now
    const QJsonObject sectionA = frameA.value("DICOM").toObject(), sectionB = frameB.value("DICOM").toObject();
    QVERIFY(sectionB.contains("FrameAcquisitionDateTime") == false && sectionB.contains("FrameReferenceDateTime") == false &&
            sectionB.contains("FrameAcquisitionDuration") == false);
    // (the date is the same in all images of the series)
    if(sectionA.contains("FrameAcquisitionDateTime"))
      QCOMPARE(b.value("DICOM").toObject().value("AcquisitionDate").toString() + sectionB.value("AcquisitionTime").toString(),
               sectionA.value("FrameAcquisitionDateTime").toString());
  }

  // PET images without the functional groups; the functional groups that are no part of
  // the layout of a frame are kept as they are
  const QJsonObject sectionA = a.value("DICOM").toObject(), sectionB = b.value("DICOM").toObject();
  QCOMPARE(sectionB.value("SOPClassUID").toString(), QString("1.2.840.10008.5.1.4.1.1.128"));
  QVERIFY(sectionA.value("SOPClassUID").toString() != sectionB.value("SOPClassUID").toString());
  foreach(const QString& key, QStringList() << "SharedFunctionalGroupsSequence" << "PerFrameFunctionalGroupsSequence"
                                              << "DimensionIndexSequence" << "DimensionOrganizationSequence" << "NumberOfFrames")
    QVERIFY2(sectionB.contains(key) == false, qPrintable(key));
  if(sectionA.contains("PETFrameTypeSequence"))
    QCOMPARE(sectionB.value("PETFrameTypeSequence"), sectionA.value("PETFrameTypeSequence"));
}

// The methods of CDicomFile itself: the main header and the matrices of a series, read
// with their headers, written as a new series.
//-----------------------------------------------------------------------------------------
// A volume whose slices have elements of their own (the series pet-bed-motion: a scan
// with continuous bed motion, every slice with its Acquisition Time, Actual Frame
// Duration, Frame Reference Time, Decay Factor and Scatter Fraction Factor, see
// generate_fixtures.py): the images written have those of the slice at their position
// ("Slices" of the attributes of the frame), also if the planes of the volume are in
// another order. They are left out if the slices of the volume are not those of the
// source any more.

void TestDicomWriter::slicesOfSource()
{
  const quint32 AcquisitionTime = 0x00080032, ScatterFractionFactor = 0x00541323;
  const int slices = 8;

  // the elements of the slices of the source by their z position
  QList<Image> source;
  QString error;
  QVERIFY2(readImages(fixture("series/pet-bed-motion"), source, &error), qPrintable(error));
  QCOMPARE(source.size(), slices);
  QMap<int, const CDicomDataSet*> sourceAt;
  foreach(const Image& image, source)
    sourceAt.insert(qRound(image.d.number(DicomTag::ImagePositionPatient, 0.0, 2)), &image.d);
  QCOMPARE(sourceAt.size(), slices);

  QScopedPointer<CMedIOData> in(CMedIODataFactory::create(fixture("series/pet-bed-motion")));
  QVERIFY(in.isNull() == false && in->open(QIODevice::ReadOnly));
  CMedIOHeader* header = NULL;
  QVERIFY(in->readMainHeader(header, CMedIOData::DICOM) && header != NULL);
  QScopedPointer<CMedIOHeader> mainHeader(header);
  CMedIOVolume volume;
  QVERIFY(in->readVolume(volume, 1));
  QCOMPARE(volume.dimension(2), slices);
  QCOMPARE(volume.attributes().value("Slices").toArray().size(), slices);
  QCOMPARE(volume.frameDuration(), 435.0);
  const int nx = volume.dimension(0), ny = volume.dimension(1);
  double m[3][4];
  volume.affine(m);

  // 0: the volume as it was read; 1: its planes in the other order; 2: moved by half a
  // slice (resampled); 3: without its last slice
  for(int variant = 0; variant < 4; variant++)
  {
    CMedIOVolume v = volume;
    if(variant == 1 || variant == 3)
    {
      const int nz = (variant == 1) ? slices : slices - 1;
      const int planeSize = nx * ny * int(sizeof(qint16));
      QByteArray data;
      for(int k = 0; k < nz; k++)
        data += volume.data().mid((variant == 1 ? slices - 1 - k : k) * planeSize, planeSize);
      CMedIOVolume other;
      QVERIFY(other.setData(nx, ny, nz, volume.dataType(), data));
      double changed[3][4];
      memcpy(changed, m, sizeof(changed));
      for(int i = 0; i < 3 && variant == 1; i++)
      {
        changed[i][3] = m[i][3] + (slices - 1) * m[i][2];
        changed[i][2] = -m[i][2];
      }
      other.setAffine(changed);
      for(int k = 0; k < nz; k++)
        other.setScaleFactor(k, volume.scaleFactor(variant == 1 ? slices - 1 - k : k));
      other.setFrameStart(volume.frameStart());
      other.setFrameDuration(volume.frameDuration());
      other.setAttributes(volume.attributes());
      v = other;
    }
    else if(variant == 2)
    {
      double moved[3][4];
      memcpy(moved, m, sizeof(moved));
      for(int i = 0; i < 3; i++)
        moved[i][3] += 0.5 * m[i][2];
      v.setAffine(moved);
    }
    const bool kept = (variant < 2);

    const QString target = m_tmp.filePath(QString("slices-%1").arg(variant));
    {
      QScopedPointer<CMedIOData> out(CMedIODataFactory::createForWriting(target, CMedIOData::DICOM));
      QVERIFY(out.isNull() == false && out->open(QIODevice::WriteOnly) && out->writeMainHeader(*mainHeader));
      QVERIFY(out->writeVolume(v, 1));
      out->close();
      QCOMPARE(out->errorStatus(), CMedIOData::MERR_Ok);
    }

    QList<Image> images;
    QVERIFY2(readImages(target, images, &error), qPrintable(error));
    QCOMPARE(images.size(), v.dimension(2));
    QSet<QString> acquisitionTimes;
    for(int n = 0; n < images.size(); n++)
    {
      const CDicomDataSet& d = images[n].d;
      QCOMPARE(d.texts(Tag::SeriesType), QStringList() << "WHOLE BODY" << "IMAGE");
      QCOMPARE(d.text(DicomTag::SeriesTime), QString("165004.958"));
      QCOMPARE(d.text(DicomTag::AcquisitionDate), QString("20261113"));
      acquisitionTimes.insert(d.text(AcquisitionTime));
      if(kept)
      {
        // the elements of the slice of the source at the position of the image
        const CDicomDataSet* o = sourceAt.value(qRound(d.number(DicomTag::ImagePositionPatient, 0.0, 2)), NULL);
        QVERIFY(o != NULL);
        QCOMPARE(d.text(AcquisitionTime), o->text(AcquisitionTime));
        QCOMPARE(d.text(DicomTag::ActualFrameDuration), o->text(DicomTag::ActualFrameDuration));
        QCOMPARE(d.number(DicomTag::FrameReferenceTime), o->number(DicomTag::FrameReferenceTime));
        QCOMPARE(d.number(Tag::DecayFactor), o->number(Tag::DecayFactor));
        QCOMPARE(d.number(ScatterFractionFactor), o->number(ScatterFractionFactor));
        QCOMPARE(d.number(DicomTag::RescaleSlope), o->number(DicomTag::RescaleSlope));
      }
      else
      {
        // the values of the frame: its start and duration, the time the activity has
        // its mean at and the factor of a decay correction to the start of the series
        const double lambda = std::log(2.0) / 6586.2;
        const double x = lambda * 435.0;
        QCOMPARE(d.text(AcquisitionTime), QString("165004.958"));
        QCOMPARE(d.text(DicomTag::ActualFrameDuration), QString("435000"));
        QVERIFY(std::fabs(d.number(DicomTag::FrameReferenceTime) - std::log(x / (1.0 - std::exp(-x))) / lambda * 1000.0) < 1e-3);
        QVERIFY(std::fabs(d.number(Tag::DecayFactor) - x / (1.0 - std::exp(-x))) < 1e-9);
        QVERIFY(d.contains(ScatterFractionFactor) == false);
      }
    }
    // (the first three slices of the source started with the scan)
    QCOMPARE(acquisitionTimes.size(), kept ? 6 : 1);

    // read again: the volume lasts as long, and has its slices if they were written
    QScopedPointer<CMedIOData> written(CMedIODataFactory::create(target));
    QVERIFY(written.isNull() == false && written->open(QIODevice::ReadOnly));
    CMedIOVolume w;
    QVERIFY(written->readVolume(w, 1));
    QCOMPARE(w.frameStart(), 0.0);
    QCOMPARE(w.frameDuration(), 435.0);
    QCOMPARE(w.attributes().contains("Slices"), kept);
    QJsonObject attributes;
    QVERIFY(written->readAttributes(attributes));
    QCOMPARE(attributes.value("AcquisitionDateTime").toString(), QString("2026-11-13T16:50:04.958"));
    if(kept)
    {
      const QJsonArray slicesA = volume.attributes().value("Slices").toArray(), slicesB = w.attributes().value("Slices").toArray();
      QCOMPARE(slicesB.size(), slicesA.size());
      for(int k = 0; k < slices; k++)
      {
        // (the volume written from the planes in the other order is read as the source was)
        QJsonObject a = slicesA.at(k).toObject(), b = slicesB.at(k).toObject();
        QCOMPARE(b.take("ImagePositionPatient").toArray().at(2).toDouble(), a.take("ImagePositionPatient").toArray().at(2).toDouble());
        // (the images written have a Content Time, which the source does not have: the
        // start of their acquisition)
        QJsonObject section = b.value("DICOM").toObject();
        QCOMPARE(section.take("ContentTime"), section.value("AcquisitionTime"));
        b["DICOM"] = section;
        QCOMPARE(b, a);
      }
      foreach(const QString& key, QStringList() << "DecayFactor" << "FrameReferenceTime" << "ScatterFractionFactor")
        QVERIFY2(w.attributes().contains(key) == false, qPrintable(key));
    }
  }
}

void TestDicomWriter::nativeInterface()
{
  const QString source = fixture("series/pet-oblique");
  const QString name = m_tmp.filePath("native");

  CDicomFile in(source);
  QVERIFY2(in.open(QIODevice::ReadOnly), qPrintable(in.openError()));
  CDicomMainHeader* mainHeader = NULL;
  QVERIFY(in.readMainHeader(mainHeader) && mainHeader != NULL);
  QScopedPointer<CDicomMainHeader> header(mainHeader);
  QCOMPARE(header->modality(), QString("PT"));
  const int frames = in.numFrames();
  QVERIFY(frames > 1);

  CDicomFile out(name);
  // (nothing is written into a series that is not open, or before its main header)
  QByteArray* data = NULL;
  CDicomFrameHeader* frameHeader = NULL;
  QVERIFY(in.readMatrix(data, frameHeader, 1) && data != NULL && frameHeader != NULL);
  QScopedPointer<QByteArray> first(data);
  QScopedPointer<CDicomFrameHeader> firstHeader(frameHeader);
  QVERIFY(out.writeMainHeader(*header) == false);
  QVERIFY(out.writeMatrix(*first, *firstHeader, 1) == false);
  QVERIFY(out.finish());   // nothing to finish
  QVERIFY2(out.open(QIODevice::WriteOnly), qPrintable(out.openError()));
  QVERIFY(out.writeMatrix(*first, *firstHeader, 1) == false);
  QVERIFY(out.finish() == false);
  QVERIFY(out.isOpen() == false);
  QVERIFY(QFileInfo::exists(name) == false);

  QVERIFY2(out.open(QIODevice::WriteOnly) && out.writeMainHeader(*header), qPrintable(out.openError()));
  for(int f = 1; f <= frames; f++)
  {
    data = NULL;
    frameHeader = NULL;
    QVERIFY(in.readMatrix(data, frameHeader, short(f)) && data != NULL && frameHeader != NULL);
    // (the frame of the header, if none is given)
    const bool written = (f == 1) ? out.writeMatrix(*data, *frameHeader) : out.writeMatrix(*data, *frameHeader, short(f));
    delete data;
    delete frameHeader;
    QVERIFY2(written, qPrintable(out.openError()));
  }
  QVERIFY2(out.finish(), qPrintable(out.openError()));
  QCOMPARE(out.seriesFileNames().size(), in.seriesFileNames().size());
  QVERIFY(out.seriesInstanceUID() != in.seriesInstanceUID());

  CDicomFile written(name);
  QVERIFY2(written.open(QIODevice::ReadOnly), qPrintable(written.openError()));
  QCOMPARE(written.numFrames(), frames);
  QCOMPARE(written.seriesInstanceUID(), out.seriesInstanceUID());
  for(int f = 1; f <= frames; f++)
  {
    CMedIOVolume v, w;
    QVERIFY(in.readVolume(v, short(f)) && written.readVolume(w, short(f)));
    QVERIFY(w.hasSameGeometry(v));
    for(qint64 i = 0; i < v.voxelCount(); i++)
      QCOMPARE(w.value(i), v.value(i));
    QCOMPARE(w.frameStart(), v.frameStart());
    QCOMPARE(w.frameDuration(), v.frameDuration());
  }
}

// PET, CT and MR images are written: a main header of another modality is refused, by
// the modality of the header and by the one of the elements of the source, and nothing is
// written, neither a series nor a multi-frame image.
void TestDicomWriter::modalities()
{
  const char* const refused[] = { "NM", "OT", "RTDOSE", "US" };
  for(unsigned m = 0; m < sizeof(refused) / sizeof(refused[0]); m++)
  {
    for(int how = 0; how < 2; how++)
    {
      const QString name = m_tmp.filePath(QString("modality-%1-%2").arg(refused[m]).arg(how));
      CDicomMainHeader mainHeader;
      if(how == 0)
        mainHeader.setModality(refused[m]);
      else
        QVERIFY(mainHeader.updateAttributes(QJsonObject{{"DICOM", QJsonObject{{"Modality", refused[m]}}}}));
      CDicomFile file(name);
      QVERIFY(file.open(QIODevice::WriteOnly));
      QVERIFY(file.writeMainHeader(mainHeader) == false);
      QVERIFY(file.errorStatus() != CMedIOData::MERR_Ok);
      QVERIFY2(file.openError().contains(QString("images of the modality %1 cannot be written yet: only PET, CT and MR images")
                                         .arg(refused[m])), qPrintable(file.openError()));
      QVERIFY(file.writeVolume(testVolume(0, 0.0, 1.0), 1) == false);
      QVERIFY(file.finish() == false);
      QVERIFY(QFileInfo::exists(name) == false);
    }
  }
  foreach(const QString& modality, QStringList() << "NM" << "RTDOSE")
  {
    const QString name = m_tmp.filePath(QString("modality-%1.dcm").arg(modality));
    CDicomMainHeader mainHeader;
    mainHeader.setModality(modality);
    CDicomFile file(name);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QVERIFY(file.writeMainHeader(mainHeader) == false);
    QVERIFY2(file.openError().contains(QString("images of the modality %1 cannot be written yet").arg(modality)),
             qPrintable(file.openError()));
    QVERIFY(file.finish() == false);
    QVERIFY(QFileInfo::exists(name) == false);
  }
  QVERIFY(entries(m_tmp.path()).filter("modality-").isEmpty());

  // the series of the fixtures of other modalities, with the format independent interface
  foreach(const QString& series, QStringList() << "single-slice" << "float-timed" << "nm-tomo" << "rt-dose")
  {
    const QString name = m_tmp.filePath("modality-" + series);
    QScopedPointer<CMedIOData> in(CMedIODataFactory::create(fixture("series/" + series)));
    QVERIFY(in.isNull() == false && in->open(QIODevice::ReadOnly));
    CMedIOHeader* header = NULL;
    QVERIFY(in->readMainHeader(header, CMedIOData::DICOM) && header != NULL);
    QScopedPointer<CMedIOHeader> mainHeader(header);
    QScopedPointer<CMedIOData> out(CMedIODataFactory::createForWriting(name, CMedIOData::DICOM));
    QVERIFY(out.isNull() == false && out->open(QIODevice::WriteOnly));
    QVERIFY2(out->writeMainHeader(*mainHeader) == false, qPrintable(series));
    out->close();
    QVERIFY(QFileInfo::exists(name) == false);
  }
  QVERIFY(entries(m_tmp.path()).filter("modality-").isEmpty());

  // PET images, by the modality or without one
  CDicomMainHeader pet;
  pet.setModality("PT");
  QVERIFY(pet.updateAttributes(QJsonObject{{"DICOM", QJsonObject{{"Modality", "PT"}}}}));
  CDicomFile file(m_tmp.filePath("modality-PT"));
  QVERIFY(file.open(QIODevice::WriteOnly) && file.writeMainHeader(pet) && file.writeVolume(testVolume(0, 0.0, 1.0), 1));
  QVERIFY2(file.finish(), qPrintable(file.openError()));
  QCOMPARE(entries(m_tmp.path()).filter("modality-"), QStringList() << "modality-PT");
}

// The directory of a new series exists when the series is complete: until then its
// files are in a temporary directory next to it.
void TestDicomWriter::directory()
{
  QVERIFY(QDir(m_tmp.path()).mkpath("directory"));
  const QDir parent(m_tmp.filePath("directory"));
  const QString name = parent.filePath("series");

  {
    CDicomFile file(name);
    QVERIFY(file.fileNames().isEmpty() || QFileInfo::exists(file.fileNames().first()) == false);
    QVERIFY(file.open(QIODevice::ReadWrite) == false);
    QVERIFY(file.openError().isEmpty() == false);
    QVERIFY(entries(parent.path()).isEmpty());

    QVERIFY2(file.open(QIODevice::WriteOnly), qPrintable(file.openError()));
    QVERIFY(QFileInfo::exists(name) == false);
    QCOMPARE(entries(parent.path()).size(), 1);
    const QString temporary = entries(parent.path()).first();
    QVERIFY2(temporary.startsWith("series.") && QFileInfo(parent.filePath(temporary)).isDir(), qPrintable(temporary));

    CDicomMainHeader mainHeader;
    mainHeader.setNumFrames(2);
    QVERIFY(file.writeMainHeader(mainHeader));
    QVERIFY(file.writeVolume(testVolume(0, 0.0, 10.0), 1));
    QCOMPARE(entries(parent.path()), QStringList() << temporary);
    QCOMPARE(entries(parent.filePath(temporary)).size(), Nz);
    QVERIFY(file.writeVolume(testVolume(1, 10.0, 10.0), 2));
    // (a frame can be written again)
    QVERIFY(file.writeVolume(testVolume(0, 0.0, 10.0), 1));
    QCOMPARE(entries(parent.filePath(temporary)).size(), 2 * Nz);
    QVERIFY(QFileInfo::exists(name) == false);

    QVERIFY2(file.finish(), qPrintable(file.openError()));
    QVERIFY(file.isOpen() == false);
    QCOMPARE(entries(parent.path()), QStringList() << "series");
    QCOMPARE(entries(name).size(), 2 * Nz);
    QCOMPARE(file.fileNames().size(), 2 * Nz);
    foreach(const QString& image, file.fileNames())
      QVERIFY2(QFileInfo(image).isFile(), qPrintable(image));

    // the files of the series can be removed, with its directory
    QVERIFY(file.removeFiles());
    QVERIFY(entries(parent.path()).isEmpty());
  }

  // a series that is closed by its destructor is completed as well
  {
    CDicomFile file(name);
    CDicomMainHeader mainHeader;
    QVERIFY(file.open(QIODevice::WriteOnly) && file.writeMainHeader(mainHeader) && file.writeVolume(testVolume(0, 0.0, 10.0), 1));
    QVERIFY(QFileInfo::exists(name) == false);
  }
  QCOMPARE(entries(parent.path()), QStringList() << "series");
  QCOMPARE(entries(name).size(), Nz);

  // a directory that cannot be made, and a file
  CDicomFile missing(parent.filePath("missing/series"));
  QVERIFY(missing.open(QIODevice::WriteOnly) == false);
  QVERIFY2(missing.openError().contains("does not exist"), qPrintable(missing.openError()));
  QVERIFY(missing.errorStatus() != CMedIOData::MERR_Ok);
  const QString image = QDir(name).filePath("IM000001.dcm");
  // (a name with the extension .dcm is the file of a multi-frame image: an image of a
  // series of single images is not replaced by one; other files are no directories)
  CDicomFile onFile(image);
  QVERIFY(onFile.open(QIODevice::WriteOnly) == false);
  QVERIFY2(onFile.openError().contains("is no multi-frame DICOM image: it is not replaced"), qPrintable(onFile.openError()));
  QVERIFY(QFileInfo(image).isFile());
  const QString other = parent.filePath("other.bin");
  {
    QFile file(other);
    QVERIFY(file.open(QIODevice::WriteOnly) && file.write("no DICOM file") > 0);
  }
  CDicomFile onOtherFile(other);
  QVERIFY(onOtherFile.open(QIODevice::WriteOnly) == false);
  QVERIFY2(onOtherFile.openError().contains("is a file"), qPrintable(onOtherFile.openError()));
  QVERIFY(QFile::remove(other));
  QCOMPARE(entries(parent.path()), QStringList() << "series");
}

// a series without its main header or without all of its frames, and one a frame of
// which was refused, is not completed: nothing is left of it
void TestDicomWriter::incompleteSeries()
{
  QVERIFY(QDir(m_tmp.path()).mkpath("incomplete"));
  const QDir parent(m_tmp.filePath("incomplete"));
  const QString name = parent.filePath("series");
  CDicomMainHeader mainHeader;
  mainHeader.setNumFrames(2);

  // nothing written
  {
    CDicomFile file(name);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QVERIFY(file.finish() == false);
    QVERIFY(file.openError().isEmpty() == false);
    QVERIFY(file.errorStatus() != CMedIOData::MERR_Ok);
    QVERIFY(file.fileNames().isEmpty() || QFileInfo::exists(file.fileNames().first()) == false);
  }
  QVERIFY(entries(parent.path()).isEmpty());

  // the main header only, and one of two frames
  for(int written = 0; written < 2; written++)
  {
    CDicomFile file(name);
    QVERIFY(file.open(QIODevice::WriteOnly) && file.writeMainHeader(mainHeader));
    if(written == 1)
      QVERIFY(file.writeVolume(testVolume(1, 10.0, 10.0), 2));
    file.close();
    QVERIFY2(file.openError().contains(written == 1 ? "only 1 of the 2 frames" : "no volume was written"), qPrintable(file.openError()));
    QVERIFY(file.errorStatus() != CMedIOData::MERR_Ok);
    QVERIFY(entries(parent.path()).isEmpty());
  }

  // a matrix that is no volume of its header: the series has failed
  {
    CDicomFile file(name);
    QVERIFY(file.open(QIODevice::WriteOnly) && file.writeMainHeader(mainHeader));
    QVERIFY(file.writeVolume(testVolume(0, 0.0, 10.0), 1));
    CDicomFrameHeader frameHeader;
    frameHeader.setDimensions(Nx, Ny, Nz);
    frameHeader.setDataType(CMedIOVolume::Float32);
    QVERIFY(file.writeMatrix(QByteArray(7, '\0'), frameHeader, 2) == false);
    QVERIFY(file.openError().isEmpty() == false);
    QVERIFY(file.writeVolume(testVolume(1, 10.0, 10.0), 2) == false);
    QVERIFY(file.finish() == false);
    QVERIFY(file.openError().isEmpty() == false);
  }
  QVERIFY(entries(parent.path()).isEmpty());

  // an incomplete series does not touch the series that is there
  QVERIFY(writeTestSeries(name));
  const QStringList files = entries(name);
  QCOMPARE(files.size(), 2 * Nz);
  QList<Image> before;
  QString error;
  QVERIFY2(readImages(name, before, &error), qPrintable(error));
  {
    CDicomFile file(name);
    QVERIFY(file.open(QIODevice::WriteOnly) && file.writeMainHeader(mainHeader) && file.writeVolume(testVolume(1, 0.0, 10.0), 1));
    QCOMPARE(entries(parent.path()).size(), 2);
    QVERIFY(file.finish() == false);
  }
  QCOMPARE(entries(parent.path()), QStringList() << "series");
  QCOMPARE(entries(name), files);
  QList<Image> after;
  QVERIFY2(readImages(name, after, &error), qPrintable(error));
  for(int n = 0; n < before.size(); n++)
    QCOMPARE(after[n].d.text(DicomTag::SOPInstanceUID), before[n].d.text(DicomTag::SOPInstanceUID));
}

// An existing directory is replaced by the new series if it is empty or holds nothing
// but the images of one DICOM series; any other directory is left as it is.
void TestDicomWriter::replacedDirectory()
{
  QVERIFY(QDir(m_tmp.path()).mkpath("replaced"));
  const QDir parent(m_tmp.filePath("replaced"));

  // an empty directory, and a series: replaced by a series of other images
  const QString name = parent.filePath("series");
  QVERIFY(parent.mkdir("series"));
  QString error;
  QVERIFY2(writeTestSeries(name, &error), qPrintable(error));
  QCOMPARE(entries(name).size(), 2 * Nz);
  CDicomFile first(name);
  QVERIFY(first.open(QIODevice::ReadOnly));
  const QString firstUID = first.seriesInstanceUID();
  first.close();
  {
    CDicomMainHeader mainHeader;
    CDicomFile file(name);
    QVERIFY(file.open(QIODevice::WriteOnly) && file.writeMainHeader(mainHeader) && file.writeVolume(testVolume(3, 0.0, 5.0), 1));
    // (the series that is there is kept until the new one is complete)
    QCOMPARE(entries(name).size(), 2 * Nz);
    QVERIFY2(file.finish(), qPrintable(file.openError()));
    QVERIFY(file.seriesInstanceUID() != firstUID);
  }
  QCOMPARE(entries(parent.path()), QStringList() << "series");
  QCOMPARE(entries(name), QStringList() << "IM000001.dcm" << "IM000002.dcm");
  CDicomFile second(name);
  QVERIFY(second.open(QIODevice::ReadOnly));
  QCOMPARE(second.numFrames(), 1);
  QVERIFY(second.seriesInstanceUID() != firstUID);
  second.close();

  // directories that are not replaced: with another file, with a directory, with the
  // images of two series, with a file that is no image
  struct Case { const char* name; const char* message; };
  const Case cases[] = { { "other-file", "holds other files" }, { "sub-directory", "holds other files" },
                         { "two-series", "images of one DICOM series" }, { "no-image", "holds other files" } };
  for(unsigned c = 0; c < sizeof(cases) / sizeof(cases[0]); c++)
  {
    const QString other = parent.filePath(cases[c].name);
    if(c == 2)
      QVERIFY(QDir().mkpath(other));
    else if(c != 3)
      QVERIFY2(writeTestSeries(other, &error), qPrintable(error));
    else
      QVERIFY(QDir().mkpath(other));
    if(c == 0 || c == 3)
    {
      QFile note(QDir(other).filePath("notes.txt"));
      QVERIFY(note.open(QIODevice::WriteOnly) && note.write("notes") == 5);
    }
    else if(c == 1)
      QVERIFY(QDir(other).mkdir("more"));
    else
    {
      QVERIFY(QFile::copy(QDir(name).filePath("IM000001.dcm"), QDir(other).filePath("a.dcm")));
      QVERIFY(QFile::copy(fixture("series/single-slice/image.dcm"), QDir(other).filePath("b.dcm")));
    }
    const QStringList content = entries(other);

    // refused when the series is opened ...
    CDicomFile file(other);
    QVERIFY2(file.open(QIODevice::WriteOnly) == false, cases[c].name);
    QVERIFY2(file.openError().contains(cases[c].message), qPrintable(file.openError()));
    QVERIFY2(file.openError().contains("not replaced"), qPrintable(file.openError()));
    QVERIFY(file.errorStatus() != CMedIOData::MERR_Ok);
    QCOMPARE(entries(other), content);
    QVERIFY(entries(parent.path()).filter(QString(cases[c].name) + ".").isEmpty());
  }

  // ... and when it is completed: a file put into the directory in the meantime
  const QString late = parent.filePath("late");
  QVERIFY2(writeTestSeries(late, &error), qPrintable(error));
  {
    CDicomMainHeader mainHeader;
    CDicomFile file(late);
    QVERIFY(file.open(QIODevice::WriteOnly) && file.writeMainHeader(mainHeader) && file.writeVolume(testVolume(3, 0.0, 5.0), 1));
    QFile note(QDir(late).filePath("notes.txt"));
    QVERIFY(note.open(QIODevice::WriteOnly) && note.write("notes") == 5);
    note.close();
    QVERIFY(file.finish() == false);
    QVERIFY2(file.openError().contains("not replaced"), qPrintable(file.openError()));
  }
  QCOMPARE(entries(late).size(), 2 * Nz + 1);
  QVERIFY(entries(parent.path()).filter("late.").isEmpty());
}

// volumes a series does not take: a frame it does not have, another matrix size than
// the one of its first volume, more images than a PET series can have
void TestDicomWriter::refusedVolumes()
{
  const QString name = m_tmp.filePath("refused");
  CDicomMainHeader mainHeader;
  mainHeader.setNumFrames(2);
  CDicomFile file(name);
  QVERIFY(file.open(QIODevice::WriteOnly));

  // (before the main header)
  QVERIFY(file.writeVolume(testVolume(0, 0.0, 10.0), 1) == false);
  QVERIFY(file.errorStatus() != CMedIOData::MERR_Ok);
  QVERIFY(file.writeMainHeader(mainHeader));
  QCOMPARE(file.errorStatus(), CMedIOData::MERR_Ok);

  QVERIFY(file.writeVolume(testVolume(0, 0.0, 10.0), 3) == false);
  QVERIFY2(file.openError().contains("there is no frame 3"), qPrintable(file.openError()));
  QVERIFY(file.writeVolume(testVolume(0, 0.0, 10.0), 0) == false);
  QVERIFY(file.writeVolume(CMedIOVolume(), 1) == false);
  QVERIFY(file.finish() == false);
  QVERIFY(QFileInfo::exists(name) == false);

  // another matrix size
  QVERIFY(file.open(QIODevice::WriteOnly) && file.writeMainHeader(mainHeader) && file.writeVolume(testVolume(0, 0.0, 10.0), 1));
  CMedIOVolume other;
  QVERIFY(other.setData(Nx, Ny, 1, CMedIOVolume::Float32, QByteArray(Nx * Ny * int(sizeof(float)), '\0')));
  other.setAffine(TestAffine);
  QVERIFY(file.writeVolume(other, 2) == false);
  QVERIFY2(file.openError().contains("same matrix size"), qPrintable(file.openError()));
  QVERIFY(file.finish() == false);
  QVERIFY(QFileInfo::exists(name) == false);

  // 40000 frames of two slices are more than the 65535 images of a PET series
  mainHeader.setNumFrames(40000);
  QVERIFY(file.open(QIODevice::WriteOnly) && file.writeMainHeader(mainHeader));
  QVERIFY(file.writeVolume(testVolume(0, 0.0, 10.0), 1) == false);
  QVERIFY2(file.openError().contains("at most 65535 images"), qPrintable(file.openError()));
  file.close();
  QVERIFY(QFileInfo::exists(name) == false);
  QVERIFY(entries(m_tmp.path()).filter("refused").isEmpty());
}

// The images of a DICOM series have orthogonal rows and columns. A volume whose axes are
// sheared within its slices is brought onto the patient axes as the settings of the
// file say, like the volumes with oblique axes for the formats without rotation.
void TestDicomWriter::shearedVolume()
{
  // the columns of the matrix are tilted against its rows: y = -2 + 0.5 i + 2.5 j
  const double sheared[3][4] = { { 2.0, 0.0, 0.0, -3.0 }, { 0.5, 2.5, 0.0, -2.0 }, { 0.0, 0.0, -3.0, 30.0 } };
  CMedIOVolume volume = testVolume(0, 0.0, 10.0);
  volume.setAffine(sheared);

  // tilted slices (the axis across the slices is not their normal) are kept as they are
  const double tilted[3][4] = { { 2.0, 0.0, 0.0, -3.0 }, { 0.0, 2.5, 1.0, -2.0 }, { 0.0, 0.0, -3.0, 30.0 } };
  CMedIOVolume gantry = testVolume(0, 0.0, 10.0);
  gantry.setAffine(tilted);

  CDicomMainHeader mainHeader;
  const QString name = m_tmp.filePath("sheared");
  {
    CDicomFile file(name);
    file.setObliqueHandling(CMedIOData::FailOnOblique);
    QVERIFY(file.open(QIODevice::WriteOnly) && file.writeMainHeader(mainHeader));
    QVERIFY(file.writeVolume(volume, 1) == false);
    QVERIFY(file.errorStatus() != CMedIOData::MERR_Ok);
    QVERIFY(file.writeVolume(gantry, 1));
    QVERIFY(file.wasResampled() == false);
    QVERIFY2(file.finish(), qPrintable(file.openError()));
  }
  {
    CDicomFile in(name);
    QVERIFY(in.open(QIODevice::ReadOnly));
    CMedIOVolume v;
    QVERIFY(in.readVolume(v, 1) && v.reorient(gantry.orientation()));
    QVERIFY(v.hasSameGeometry(gantry));
  }

  // with the default settings the sheared volume is resampled
  {
    CMedIOHeader* header = NULL;
    QVERIFY(CMedIOData::mainHeaderFromVolume(volume, CMedIOData::DICOM, 1, header) && header != NULL);
    QScopedPointer<CMedIOHeader> resampledHeader(header);
    CDicomFile file(name);
    QVERIFY(file.open(QIODevice::WriteOnly) && file.writeMainHeader(*resampledHeader));
    QVERIFY(file.writeVolume(volume, 1));
    QVERIFY(file.wasResampled());
    QVERIFY2(file.finish(), qPrintable(file.openError()));
  }
  CMedIOVolume expected = volume;
  QVERIFY(expected.resampleToPatientAxes());
  CDicomFile in(name);
  QVERIFY(in.open(QIODevice::ReadOnly));
  CMedIOVolume v;
  QVERIFY(in.readVolume(v, 1) && v.reorient(expected.orientation()));
  QVERIFY(v.hasObliqueAxes() == false);
  QVERIFY(v.hasSameGeometry(expected));
  double largest = 0.0;
  for(qint64 i = 0; i < expected.voxelCount(); i++)
    largest = qMax(largest, std::fabs(expected.value(i)));
  for(qint64 i = 0; i < expected.voxelCount(); i++)
    QVERIFY(std::fabs(v.value(i) - expected.value(i)) <= 0.5 / 32767.0 * largest * (1.0 + 1e-6));
}

//-----------------------------------------------------------------------------------------
// CT and MR series: a series that is read is written as a series of CT or MR images (CT
// Image Storage, MR Image Storage) with the volumes of the source. The images have the
// stored values of the volumes with their sign and their scaling (an MR image the
// elements of a scaling only if its values have one), the elements a CT or MR image has
// and none of those of PET images. The series of the fixtures (generate_fixtures.py); the
// images are compared with what pydicom and numpy give of the sources in
// python/tests/test_dicom_write.py.

void TestDicomWriter::ctAndMrSeries_data()
{
  QTest::addColumn<QString>("name");
  QTest::addColumn<QString>("modality");
  QTest::addColumn<bool>("stored");   // the stored values of the source are those of the images

  QTest::newRow("CT, tilted gantry, unsigned values with an intercept") << "ct-tilted" << "CT" << true;
  QTest::newRow("CT, values of different intercepts") << "intercepts" << "CT" << false;
  QTest::newRow("MR, sagittal slices, three volumes") << "mr-temporal" << "MR" << true;
  QTest::newRow("MR, phases of a cine series") << "mr-cine" << "MR" << true;
  QTest::newRow("Enhanced MR, coronal slices, scaled values") << "enhanced-mr" << "MR" << true;
  QTest::newRow("Enhanced MR, two echoes") << "enhanced-mr-echoes" << "MR" << true;
  QTest::newRow("MR, compressed") << "jpeg-lossless" << "MR" << true;
  QTest::newRow("Enhanced MR, compressed frames") << "jpeg-lossless-frames" << "MR" << true;
}

void TestDicomWriter::ctAndMrSeries()
{
  QFETCH(QString, name);
  QFETCH(QString, modality);
  QFETCH(bool, stored);

  const QString source = fixture("series/" + name);
  const QString target = m_tmp.filePath("ct-mr-" + name);

  QScopedPointer<CMedIOData> in(CMedIODataFactory::create(source));
  QVERIFY(in.isNull() == false && in->open(QIODevice::ReadOnly));
  int slices = 0;
  {
    QScopedPointer<CMedIOData> out(CMedIODataFactory::createForWriting(target, CMedIOData::DICOM));
    QVERIFY(out.isNull() == false);
    CMedIOHeader* header = NULL;
    QVERIFY(in->readMainHeader(header, CMedIOData::DICOM) && header != NULL);
    QScopedPointer<CMedIOHeader> mainHeader(header);
    QVERIFY(out->open(QIODevice::WriteOnly) && out->writeMainHeader(*mainHeader));
    foreach(short frame, in->frameNumbers())
    {
      CMedIOVolume v;
      QVERIFY(in->readVolume(v, frame) && out->writeVolume(v, frame));
      slices = v.dimension(2);
    }
    out->close();
    QCOMPARE(out->errorStatus(), CMedIOData::MERR_Ok);
  }

  // read again: the volumes of the source, with their slices and their stored values
  QScopedPointer<CMedIOData> written(CMedIODataFactory::create(target));
  QVERIFY(written.isNull() == false && written->open(QIODevice::ReadOnly));
  QCOMPARE(written->frameNumbers(), in->frameNumbers());
  const int frames = in->frameNumbers().size();
  bool scaled = (modality == "CT") || stored == false, unsignedValues = false;
  foreach(short frame, in->frameNumbers())
  {
    CMedIOVolume v, w;
    QVERIFY(in->readVolume(v, frame) && written->readVolume(w, frame));
    QVERIFY(w.hasSameGeometry(v));
    QCOMPARE(w.orientation(), v.orientation());
    QCOMPARE(w.voxelCount(), v.voxelCount());
    QCOMPARE(w.frameStart(), v.frameStart());
    QCOMPARE(w.frameDuration(), v.frameDuration());
    unsignedValues = (v.dataType() == CMedIOVolume::UInt16);
    scaled = scaled || v.intercept() != 0.0;
    if(stored)
    {
      QCOMPARE(w.dataType(), v.dataType());
      QCOMPARE(w.intercept(), v.intercept());
      for(int k = 0; k < slices; k++)
      {
        QCOMPARE(w.scaleFactor(k), v.scaleFactor(k));
        scaled = scaled || v.scaleFactor(k) != 1.0;
      }
      for(qint64 i = 0; i < v.voxelCount(); i++)
        QCOMPARE(w.storedValue(i), v.storedValue(i));
    }
    else
    {
      // values that are no 16 bit integers with one intercept: rounded like those of PET images
      double largest = 0.0;
      for(qint64 i = 0; i < v.voxelCount(); i++)
        largest = qMax(largest, std::fabs(v.value(i)));
      for(qint64 i = 0; i < v.voxelCount(); i++)
        QVERIFY(std::fabs(w.value(i) - v.value(i)) <= 1.6e-5 * largest);
    }
  }

  // the attributes of the source
  QJsonObject a, b;
  QVERIFY(in->readAttributes(a) && written->readAttributes(b));
  QVERIFY(isNewUID(b.value("SeriesInstanceUID").toString()));
  foreach(const QString& key, a.keys())
  {
    if(key != "SeriesInstanceUID" && key != "Frames" && key != "DICOM")
      QVERIFY2(b.value(key) == a.value(key), qPrintable(key));
  }
  const QJsonObject sectionA = a.value("DICOM").toObject(), sectionB = b.value("DICOM").toObject();
  QCOMPARE(sectionB.value("Modality").toString(), modality);
  QCOMPARE(sectionB.value("SOPClassUID").toString(),
           QString(modality == "CT" ? "1.2.840.10008.5.1.4.1.1.2" : "1.2.840.10008.5.1.4.1.1.4"));
  QCOMPARE(sectionB.value("StudyInstanceUID"), sectionA.value("StudyInstanceUID"));

  // the images: one per slice
  QList<Image> images;
  QString error;
  QVERIFY2(readImages(target, images, &error), qPrintable(error));
  QCOMPARE(images.size(), frames * slices);
  const quint32 ImageIndex = 0x00541330, NumberOfSlices = 0x00540081, FrameReferenceTime = 0x00541300;
  const quint32 ActualFrameDuration = 0x00181242, Radiopharmaceutical = 0x00540016, NumberOfFrames = 0x00280008;
  const quint32 RescaleIntercept = 0x00281052, RescaleSlope = 0x00281053, Modality = 0x00080060, SOPClassUID = 0x00080016;
  const quint32 KVP = 0x00180060, AcquisitionNumber = 0x00200012, PatientPosition = 0x00185100;
  const quint32 ScanningSequence = 0x00180020, SequenceVariant = 0x00180021, ScanOptions = 0x00180022;
  const quint32 MRAcquisitionType = 0x00180023, RepetitionTime = 0x00180080, EchoTime = 0x00180081, EchoTrainLength = 0x00180091;
  const quint32 notWritten[] = { ImageIndex, NumberOfSlices, FrameReferenceTime, ActualFrameDuration, Radiopharmaceutical,
                                 NumberOfFrames, Tag::SeriesType, Tag::Units, Tag::CountsSource, Tag::DecayCorrection,
                                 Tag::DecayFactor, Tag::CorrectedImage, Tag::CollimatorType, Tag::NumberOfTimeSlices,
                                 0x52009229, 0x52009230 };
  foreach(const Image& image, images)
  {
    QCOMPARE(image.d.text(Modality), modality);
    QCOMPARE(image.d.text(SOPClassUID), sectionB.value("SOPClassUID").toString());
    QCOMPARE(image.meta.text(Tag::MediaStorageSOPClassUID), image.d.text(SOPClassUID));
    for(unsigned i = 0; i < sizeof(notWritten) / sizeof(notWritten[0]); i++)
      QVERIFY2(image.d.contains(notWritten[i]) == false, qPrintable(QString::number(notWritten[i], 16)));
    QCOMPARE(image.d.number(Tag::PixelRepresentation), stored && unsignedValues ? 0.0 : 1.0);
    QCOMPARE(image.d.contains(RescaleSlope), scaled);
    QCOMPARE(image.d.contains(RescaleIntercept), scaled);
    QVERIFY(image.d.texts(Tag::ImageType).size() >= 3);
    QVERIFY(image.d.contains(PatientPosition));
    if(modality == "CT")
      QVERIFY(image.d.contains(KVP) && image.d.contains(AcquisitionNumber));
    else
    {
      QVERIFY(image.d.text(ScanningSequence).isEmpty() == false && image.d.text(SequenceVariant).isEmpty() == false);
      QVERIFY(image.d.contains(ScanOptions) && image.d.contains(MRAcquisitionType) && image.d.contains(RepetitionTime) &&
              image.d.contains(EchoTime) && image.d.contains(EchoTrainLength));
    }
  }
}

// Volumes that say to be CT or MR images, by the modality of their main header, and have
// nothing else of one: the images get the values of the elements they need that say the
// least (Image Type DERIVED\SECONDARY and AXIAL for CT, OTHER for MR; Scanning Sequence
// RM and Sequence Variant NONE for MR), and no date and time of a series is made up as
// for PET images, which need one.
void TestDicomWriter::ctAndMrImages()
{
  const quint32 ScanningSequence = 0x00180020, SequenceVariant = 0x00180021, SeriesDate = 0x00080021;
  const quint32 SeriesTime = 0x00080031, AcquisitionDate = 0x00080022, RescaleSlope = 0x00281053;
  foreach(const QString& modality, QStringList() << "CT" << "MR")
  {
    const QString name = m_tmp.filePath("images-" + modality);
    CDicomMainHeader mainHeader;
    mainHeader.setModality(modality);
    mainHeader.setNumFrames(2);
    {
      CDicomFile file(name);
      QVERIFY(file.open(QIODevice::WriteOnly) && file.writeMainHeader(mainHeader));
      QVERIFY(file.writeVolume(testVolume(0, 0.0, 10.0), 1) && file.writeVolume(testVolume(1, 10.0, 10.0), 2));
      QVERIFY2(file.finish(), qPrintable(file.openError()));
    }
    QList<Image> images;
    QString error;
    QVERIFY2(readImages(name, images, &error), qPrintable(error));
    QCOMPARE(images.size(), 2 * Nz);
    foreach(const Image& image, images)
    {
      QCOMPARE(image.d.texts(Tag::ImageType),
               QStringList() << "DERIVED" << "SECONDARY" << (modality == "CT" ? "AXIAL" : "OTHER"));
      QCOMPARE(image.d.text(ScanningSequence), QString(modality == "MR" ? "RM" : ""));
      QCOMPARE(image.d.text(SequenceVariant), QString(modality == "MR" ? "NONE" : ""));
      QVERIFY(image.d.contains(SeriesDate) == false && image.d.contains(SeriesTime) == false &&
              image.d.contains(AcquisitionDate) == false && image.d.contains(Tag::ContentDate) == false);
      // (the values are no integers: signed values with a scale factor)
      QCOMPARE(image.d.number(Tag::PixelRepresentation), 1.0);
      QVERIFY(image.d.number(RescaleSlope) > 0.0);
    }

    // read again: two volumes with their values, in the order they were written in
    CDicomFile file(name);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.numFrames(), 2);
    for(int f = 0; f < 2; f++)
    {
      CMedIOVolume v;
      QVERIFY(file.readVolume(v, short(f + 1)));
      QVERIFY(v.reorient("LPI"));
      const CMedIOVolume expected = testVolume(f, 0.0, 0.0);
      for(qint64 i = 0; i < v.voxelCount(); i++)
        QVERIFY(std::fabs(v.value(i) - expected.value(i)) <= 1.6e-5 * testValue(Nx - 1, Ny - 1, Nz - 1, f));
    }
  }
}

//-----------------------------------------------------------------------------------------
// The images of a series are the slices of the volume: a volume of coronal or sagittal
// slices is written with them, with the rows and columns images of that plane usually
// have (coronal: rows to the left, columns to the feet; sagittal: rows to the back,
// columns to the feet), not as transversal images cut through its slices. Transversal
// slices are written as before, from head to feet.

void TestDicomWriter::slices_data()
{
  QTest::addColumn<QString>("orientation");   // of the volume written
  QTest::addColumn<QString>("order");         // of the voxels of the images
  QTest::addColumn<QList<double> >("rows");   // direction of the rows of the images (LPS)
  QTest::addColumn<QList<double> >("columns");

  const QList<double> left = QList<double>() << 1.0 << 0.0 << 0.0, back = QList<double>() << 0.0 << 1.0 << 0.0;
  const QList<double> feet = QList<double>() << 0.0 << 0.0 << -1.0;
  QTest::newRow("transversal, LPI") << "LPI" << "LPI" << left << back;
  QTest::newRow("transversal, RAS") << "RAS" << "LPI" << left << back;
  QTest::newRow("transversal, PLS") << "PLS" << "LPI" << left << back;
  QTest::newRow("coronal, LIP") << "LIP" << "LIP" << left << feet;
  QTest::newRow("coronal, RSA") << "RSA" << "LIA" << left << feet;
  QTest::newRow("coronal, SLP") << "SLP" << "LIP" << left << feet;
  QTest::newRow("sagittal, PIL") << "PIL" << "PIL" << back << feet;
  QTest::newRow("sagittal, ASR") << "ASR" << "PIR" << back << feet;
  QTest::newRow("sagittal, IAL") << "IAL" << "PIL" << back << feet;
}

void TestDicomWriter::slices()
{
  QFETCH(QString, orientation);
  QFETCH(QString, order);
  QFETCH(QList<double>, rows);
  QFETCH(QList<double>, columns);

  CMedIOVolume volume = testVolume(0, 0.0, 60.0);
  QVERIFY(volume.reorient(orientation));
  QCOMPARE(volume.orientation(), orientation);
  QCOMPARE(MedIOMatrix::dicomVoxelOrder(volume), order);

  const QString name = m_tmp.filePath("slices-" + orientation);
  {
    QScopedPointer<CMedIOData> out(CMedIODataFactory::createForWriting(name, CMedIOData::DICOM));
    QVERIFY(out.isNull() == false);
    CMedIOHeader* header = NULL;
    QVERIFY(CMedIOData::mainHeaderFromVolume(volume, CMedIOData::DICOM, 1, header) && header != NULL);
    QScopedPointer<CMedIOHeader> mainHeader(header);
    QVERIFY(out->open(QIODevice::WriteOnly) && out->writeMainHeader(*mainHeader) && out->writeVolume(volume, 1));
    out->close();
    QCOMPARE(out->errorStatus(), CMedIOData::MERR_Ok);
  }

  // an image per slice of the volume, with the rows and columns of its plane
  QList<Image> images;
  QString error;
  QVERIFY2(readImages(name, images, &error), qPrintable(error));
  QCOMPARE(images.size(), volume.dimension(2));
  CMedIOVolume expected = volume;
  QVERIFY(expected.reorient(order));
  const quint32 Rows = 0x00280010, Columns = 0x00280011, ImageOrientationPatient = 0x00200037;
  foreach(const Image& image, images)
  {
    QCOMPARE(int(image.d.number(Rows)), expected.dimension(1));
    QCOMPARE(int(image.d.number(Columns)), expected.dimension(0));
    QList<double> directions;
    QVERIFY(image.d.numbers(ImageOrientationPatient, directions));
    QCOMPARE(directions, rows + columns);
  }

  // every voxel at its position
  QScopedPointer<CMedIOData> in(CMedIODataFactory::create(name));
  QVERIFY(in.isNull() == false && in->open(QIODevice::ReadOnly));
  CMedIOVolume v;
  QVERIFY(in->readVolume(v, 1) && v.reorient(orientation));
  QVERIFY(v.hasSameGeometry(volume));
  double largest = 0.0;
  for(qint64 i = 0; i < volume.voxelCount(); i++)
    largest = qMax(largest, std::fabs(volume.value(i)));
  for(qint64 i = 0; i < volume.voxelCount(); i++)
    QVERIFY(std::fabs(v.value(i) - volume.value(i)) <= 1.6e-5 * largest);
}

//-----------------------------------------------------------------------------------------
// The multi-frame image of a CT or MR series: a Legacy Converted Enhanced CT or MR Image
// (PS3.3 A.70, A.71), built like the one of a PET series, with the frame type group of
// its modality (CT Image Frame Type, MR Image Frame Type), the stored values of the
// volumes with their sign and bits, and their scaling as Pixel Value Transformation: of a
// CT image always, in Hounsfield units if the images say nothing else, of an MR image
// only if its values have a scaling. The elements of CT and MR images are the unassigned
// converted attributes of the frames. The frames are compared with the volumes pydicom
// and numpy give of the sources in python/tests/test_dicom_write.py.

void TestDicomWriter::ctAndMrMultiFrameImage_data()
{
  QTest::addColumn<QString>("name");
  QTest::addColumn<QString>("sopClass");
  QTest::addColumn<bool>("unsignedValues");
  QTest::addColumn<int>("bits");
  QTest::addColumn<QString>("rescaleType");   // of the Pixel Value Transformation, empty: none

  const QString ct = "1.2.840.10008.5.1.4.1.1.2.2", mr = "1.2.840.10008.5.1.4.1.1.4.4";
  QTest::newRow("CT, unsigned 12 bit values with an intercept") << "ct-tilted" << ct << true << 12 << "HU";
  QTest::newRow("CT, rounded values") << "intercepts" << ct << false << 16 << "HU";
  QTest::newRow("MR, signed values") << "mr-temporal" << mr << false << 16 << "";
  QTest::newRow("MR, unsigned values") << "mr-cine" << mr << true << 12 << "";
  QTest::newRow("Enhanced MR, scaled values") << "enhanced-mr" << mr << true << 12 << "US";
}

void TestDicomWriter::ctAndMrMultiFrameImage()
{
  QFETCH(QString, name);
  QFETCH(QString, sopClass);
  QFETCH(bool, unsignedValues);
  QFETCH(int, bits);
  QFETCH(QString, rescaleType);

  const QString source = fixture("series/" + name);
  const QString target = m_tmp.filePath("ct-mr-" + name + ".dcm");
  QVERIFY(copySeries(source, target));
  QVERIFY(QFileInfo(target).isFile());

  CDicomInstance instance;
  QVERIFY2(instance.read(target), qPrintable(instance.error()));
  const CDicomDataSet& d = instance.dataSet();
  const quint32 SOPClassUID = 0x00080016, NumberOfFrames = 0x00280008, BitsStored = 0x00280101, HighBit = 0x00280102;
  const quint32 CTFrameType = 0x00189329, MRFrameType = 0x00189226, FrameType = 0x00089007, RescaleType = 0x00281054;
  const quint32 RescaleSlope = 0x00281053, RescaleIntercept = 0x00281052;
  const quint32 SharedGroups = 0x52009229, PerFrameGroups = 0x52009230, PETFrameType = 0x00189751;
  const quint32 UnassignedShared = 0x00209170, PixelValueTransformation = 0x00289145, FrameVOILUT = 0x00289132;
  QCOMPARE(d.text(SOPClassUID), sopClass);
  QCOMPARE(instance.metaInformation().text(Tag::MediaStorageSOPClassUID), sopClass);
  QCOMPARE(d.number(Tag::PixelRepresentation), unsignedValues ? 0.0 : 1.0);
  QCOMPARE(int(d.number(BitsStored)), bits);
  QCOMPARE(int(d.number(HighBit)), bits - 1);
  QCOMPARE(d.texts(Tag::ImageType).size(), 4);
  // (a multi-frame image needs them, also if the images of the source have no time)
  QVERIFY(d.text(Tag::ContentDate).size() == 8 && d.text(Tag::ContentTime).size() >= 6);

  QScopedPointer<CMedIOData> in(CMedIODataFactory::create(source));
  QVERIFY(in.isNull() == false && in->open(QIODevice::ReadOnly));
  CMedIOVolume v;
  QVERIFY(in->readVolume(v, in->frameNumbers().first()));
  const int frames = in->frameNumbers().size() * v.dimension(2);
  QCOMPARE(int(d.number(NumberOfFrames)), frames);

  // the functional groups: the frame type of the modality and the scaling
  const CDicomDataSet::Element* sharedGroups = d.find(SharedGroups);
  const CDicomDataSet::Element* perFrame = d.find(PerFrameGroups);
  QVERIFY(sharedGroups != NULL && sharedGroups->items.size() == 1 && perFrame != NULL && perFrame->items.size() == frames);
  const CDicomDataSet& shared = sharedGroups->items.first();
  const bool ct = sopClass.endsWith(".2.2");
  const CDicomDataSet::Element* type = shared.find(ct ? CTFrameType : MRFrameType);
  QVERIFY(type != NULL && type->items.size() == 1);
  QCOMPARE(type->items.first().texts(FrameType), d.texts(Tag::ImageType));
  QVERIFY(shared.contains(ct ? MRFrameType : CTFrameType) == false && shared.contains(PETFrameType) == false);

  int scaled = 0;
  for(int n = 0; n < frames; n++)
  {
    const CDicomDataSet& frame = perFrame->items.at(n);
    const CDicomDataSet::Element* scaling = shared.contains(PixelValueTransformation)
                                            ? shared.find(PixelValueTransformation)
                                            : frame.find(PixelValueTransformation);
    if(scaling == NULL)
      continue;
    scaled++;
    QCOMPARE(scaling->items.size(), 1);
    QCOMPARE(scaling->items.first().text(RescaleType), rescaleType);
    QVERIFY(scaling->items.first().contains(RescaleSlope) && scaling->items.first().contains(RescaleIntercept));
  }
  QCOMPARE(scaled, rescaleType.isEmpty() ? 0 : frames);
  QVERIFY(shared.contains(FrameVOILUT) || perFrame->items.first().contains(FrameVOILUT));
  // (the real world values of an Enhanced MR image are a functional group, not an
  // unassigned attribute)
  if(name == "enhanced-mr")
  {
    const quint32 RealWorldValueMapping = 0x00409096;
    QVERIFY(shared.contains(RealWorldValueMapping));
    QVERIFY(shared.find(UnassignedShared) != NULL &&
            shared.find(UnassignedShared)->items.first().contains(RealWorldValueMapping) == false);
  }
}

// The frames of a multi-frame image have one Pixel Representation: volumes with signed
// and with unsigned values are not written into one image, and nothing is left. A series
// of single images has them, as every image has its own representation.
void TestDicomWriter::multiFrameImageOfMixedValues()
{
  QVector<quint16> large(Nx * Ny * Nz);
  QVector<qint16> negative(Nx * Ny * Nz);
  for(int i = 0; i < Nx * Ny * Nz; i++)
  {
    large[i] = quint16(40000 + i);
    negative[i] = qint16(-100 - i);
  }
  const CMedIOVolume first = volumeOf(CMedIOVolume::UInt16, large), second = volumeOf(CMedIOVolume::Int16, negative);

  foreach(const QString& target, QStringList() << "mixed.dcm" << "mixed")
  {
    const QString name = m_tmp.filePath(target);
    CDicomMainHeader mainHeader;
    mainHeader.setModality("MR");
    mainHeader.setNumFrames(2);
    CDicomFile file(name);
    QVERIFY(file.open(QIODevice::WriteOnly) && file.writeMainHeader(mainHeader) && file.writeVolume(first, 1));
    if(target.endsWith(".dcm"))
    {
      QVERIFY(file.writeVolume(second, 2) == false);
      QVERIFY2(file.openError().contains("either signed or unsigned values"), qPrintable(file.openError()));
      QVERIFY(file.finish() == false);
      QVERIFY(QFileInfo::exists(name) == false);
    }
    else
    {
      QVERIFY(file.writeVolume(second, 2));
      QVERIFY2(file.finish(), qPrintable(file.openError()));
      QList<Image> images;
      QString error;
      QVERIFY2(readImages(name, images, &error), qPrintable(error));
      QCOMPARE(images.size(), 2 * Nz);
      for(int n = 0; n < images.size(); n++)
        QCOMPARE(images.at(n).d.number(Tag::PixelRepresentation), n < Nz ? 0.0 : 1.0);
    }
  }
  QVERIFY(entries(m_tmp.path()).filter("mixed.").isEmpty());
}

//-----------------------------------------------------------------------------------------
// Series read from Enhanced MR and Enhanced CT images, written as single images and as
// legacy converted multi-frame images: the images have the elements single MR and CT
// images tell their acquisition with, made of the functional groups and elements of the
// Enhanced objects (CDicomClassic.h). The expected elements are written by hand, of the
// values data/generate_fixtures.py gives the series enhanced-mr-cine and enhanced-ct; the
// rules themselves are tested with testDicomDataSet (classicElements).

static QJsonObject elementsOf(const char* text)
{
  QJsonParseError error;
  const QJsonDocument doc = QJsonDocument::fromJson(QByteArray(text), &error);
  if(error.error != QJsonParseError::NoError)
    qWarning("%s: %s", text, qPrintable(error.errorString()));
  return doc.object();
}

// The elements of the images a legacy converted multi-frame image was made of, for every
// frame: its unassigned converted attributes, those all frames share, its position and
// its scaling; the Frame Type of its MR or CT Image Frame Type group is the Image Type of
// the image
static QList<CDicomDataSet> convertedImages(const CDicomDataSet& d)
{
  const quint32 Shared = 0x52009229, PerFrame = 0x52009230, UnassignedShared = 0x00209170, UnassignedPerFrame = 0x00209171;
  const quint32 PlanePosition = 0x00209113, PixelValueTransformation = 0x00289145;
  QList<CDicomDataSet> images;
  const CDicomDataSet::Element* shared = d.find(Shared);
  const CDicomDataSet::Element* perFrame = d.find(PerFrame);
  if(shared == NULL || perFrame == NULL || shared->items.size() != 1)
    return images;
  foreach(const CDicomDataSet& frame, perFrame->items)
  {
    CDicomDataSet image;
    const CDicomDataSet* groups[] = { &shared->items.first(), &frame };
    const quint32 taken[] = { UnassignedShared, UnassignedPerFrame, PlanePosition, PixelValueTransformation };
    for(int g = 0; g < 2; g++)
    {
      for(unsigned i = 0; i < sizeof(taken) / sizeof(taken[0]); i++)
      {
        const CDicomDataSet::Element* group = groups[g]->find(taken[i]);
        if(group != NULL && group->items.size() == 1)
        {
          foreach(const CDicomDataSet::Element& e, group->items.first().elements())
            image.insert(e);
        }
      }
      const quint32 frameTypes[] = { 0x00189226, 0x00189329 };
      for(int i = 0; i < 2; i++)
      {
        const CDicomDataSet::Element* group = groups[g]->find(frameTypes[i]);
        if(group != NULL && group->items.size() == 1 && group->items.first().contains(0x00089007))
          image.insert(CDicomDataSet::Element(Tag::ImageType, "CS", group->items.first().find(0x00089007)->value));
      }
    }
    images << image;
  }
  return images;
}

void TestDicomWriter::enhancedCtAndMrImages_data()
{
  QTest::addColumn<QString>("series");
  QTest::addColumn<bool>("multiFrame");

  QTest::newRow("enhanced-mr-cine, series") << "enhanced-mr-cine" << false;
  QTest::newRow("enhanced-mr-cine, multi-frame image") << "enhanced-mr-cine" << true;
  QTest::newRow("enhanced-ct, series") << "enhanced-ct" << false;
  QTest::newRow("enhanced-ct, multi-frame image") << "enhanced-ct" << true;
}

void TestDicomWriter::enhancedCtAndMrImages()
{
  QFETCH(QString, series);
  QFETCH(bool, multiFrame);
  const bool mr = (series == "enhanced-mr-cine");

  const QString source = fixture("series/" + series);
  const QString target = m_tmp.filePath("classic-" + series + (multiFrame ? ".dcm" : ""));
  QVERIFY(copySeries(source, target));

  // the images, or the images the frames of the multi-frame image are made of
  QList<CDicomDataSet> images;
  if(multiFrame)
  {
    CDicomInstance instance;
    QVERIFY2(instance.read(target), qPrintable(instance.error()));
    QCOMPARE(instance.dataSet().text(DicomTag::SOPClassUID),
             QString(mr ? "1.2.840.10008.5.1.4.1.1.4.4" : "1.2.840.10008.5.1.4.1.1.2.2"));
    images = convertedImages(instance.dataSet());
  }
  else
  {
    QList<Image> files;
    QString error;
    QVERIFY2(readImages(target, files, &error), qPrintable(error));
    foreach(const Image& file, files)
    {
      QCOMPARE(file.d.text(DicomTag::SOPClassUID), QString(mr ? "1.2.840.10008.5.1.4.1.1.4" : "1.2.840.10008.5.1.4.1.1.2"));
      images << file.d;
    }
  }
  QCOMPARE(images.size(), mr ? 4 : 3);

  // what all images of the series have ...
  const QJsonObject common = mr
    ? elementsOf(R"json({"ImageType":["ORIGINAL","PRIMARY","CARDIAC","NONE"],
        "ScanningSequence":["GR","IR"],"SequenceVariant":["SK","SP","OSP"],"ScanOptions":["PER","CG","FC","PFP","SP","FS"],
        "MRAcquisitionType":"2D","SequenceName":"cine_fl2d","RepetitionTime":35.5,"EchoTime":1.6,"InversionTime":850.5,
        "NumberOfAverages":2,"ImagingFrequency":123.25,"ImagedNucleus":"1H","MagneticFieldStrength":3,
        "NumberOfPhaseEncodingSteps":192,"EchoTrainLength":1,"PercentSampling":75,"PercentPhaseFieldOfView":100,
        "PixelBandwidth":130,"NominalInterval":857,"LowRRValue":700,"HighRRValue":1000,"IntervalsAcquired":12,
        "IntervalsRejected":1,"HeartRate":70,"ReceiveCoilName":"Head_32","TransmitCoilName":"Body",
        "InPlanePhaseEncodingDirection":"COL","FlipAngle":40,"SAR":0.45,"dBdt":21.5,
        "RRIntervalTimeNominal":857.4,"MRAcquisitionFrequencyEncodingSteps":256,"GradientOutputType":"DB_DT",
        "GradientOutput":21.5,"EchoPulseSequence":"GRADIENT","InversionRecovery":"YES","Spoiling":"RF",
        "MRTimingAndRelatedParametersSequence":[{"(0019,0010)":{"vr":"LO","Value":"LIBMEDIO TEST"},
                                                 "(0019,1001)":{"vr":"DS","Value":7.5}}]})json")
    : elementsOf(R"json({"ImageType":["ORIGINAL","PRIMARY","VOLUME","NONE"],"KVP":120,"DataCollectionDiameter":500,
        "ReconstructionDiameter":350,"DistanceSourceToDetector":1085.6,"DistanceSourceToPatient":595,
        "GantryDetectorTilt":0,"TableHeight":155.5,"RotationDirection":"CW","FilterType":"FLAT","FocalSpots":[1.2],
        "ConvolutionKernel":["Br40"],"FilterMaterial":["ALUMINUM"],"AcquisitionType":"SPIRAL","RevolutionTime":0.5,
        "SingleCollimationWidth":0.6,"TotalCollimationWidth":38.4,"TableSpeed":46.08,"TableFeedPerRotation":23.04,
        "SpiralPitchFactor":0.6,"ReconstructionAlgorithm":"ITERATIVE","ConvolutionKernelGroup":"SOFT_TISSUE",
        "ExposureModulationType":["ANGULAR"],"AcquisitionNumber":2,"ExposureTime":833,
        "RescaleIntercept":-1024,"RescaleSlope":1,"RescaleType":"HU"})json");
  QVERIFY(common.isEmpty() == false);
  // ... and what none has: the functional groups that were taken apart, and the elements
  // whose values are those of other elements now
  const quint32 mrGone[] = { 0x00189006, 0x00189042, 0x00189049, 0x00189114, 0x00189115, 0x00189117, 0x00189119, 0x00189125,
                             0x00189118, 0x00089007, 0x00189082, 0x00189079, 0x00189098, 0x00189100, 0x00189005, 0x00209153,
                             0x00189231 };
  const quint32 ctGone[] = { 0x00189301, 0x00189304, 0x00189308, 0x00189312, 0x00189314, 0x00189321, 0x00189325, 0x00189326,
                             0x00189118, 0x00089007, 0x00189335 };
  const quint32* gone = mr ? mrGone : ctGone;
  const unsigned goneCount = mr ? sizeof(mrGone) / sizeof(mrGone[0]) : sizeof(ctGone) / sizeof(ctGone[0]);

  const quint32 TriggerTime = 0x00181060;
  QSet<QString> found;
  foreach(const CDicomDataSet& image, images)
  {
    const QJsonObject elements = image.toJson();
    QJsonObject expected = common;
    const double z = image.number(DicomTag::ImagePositionPatient, 0.0, 2);
    QString key;
    if(mr)
    {
      // the slices at z = -12 and -4, each in the phases 50 and 350.25 ms after the R wave
      const int phase = (image.number(TriggerTime) < 100.0) ? 0 : 1;
      expected["TriggerTime"] = (phase == 0) ? 50.0 : 350.25;
      QVERIFY(z == -12.0 || z == -4.0);
      key = QString("%1 %2").arg(phase).arg(z);
    }
    else
    {
      // the slices at z = -45, -43.5 and -42 with their table position and exposure: the
      // whole numbers of single images beside the values of the Enhanced image
      const int k = qRound((z + 45.0) / 1.5);
      QVERIFY(k >= 0 && k < 3 && z == -45.0 + 1.5 * k);
      const double time[] = { 833.4, 833.0, 833.4 }, current[] = { 250.5, 260.0, 271.25 }, exposure[] = { 208.767, 217.0, 226.06 };
      const int wholeCurrent[] = { 251, 260, 271 }, wholeExposure[] = { 209, 217, 226 }, micro[] = { 208767, 217000, 226060 };
      expected["TablePosition"] = 120.0 + 1.5 * k;
      expected["ExposureTimeInms"] = time[k];
      expected["XRayTubeCurrentInmA"] = current[k];
      expected["XRayTubeCurrent"] = wholeCurrent[k];
      expected["ExposureInmAs"] = exposure[k];
      expected["Exposure"] = wholeExposure[k];
      expected["ExposureInuAs"] = micro[k];
      expected["CTDIvol"] = 12.3 + 0.25 * k;
      key = QString::number(z);
    }
    QVERIFY2(found.contains(key) == false, qPrintable(key));
    found.insert(key);
    foreach(const QString& name, expected.keys())
    {
      QVERIFY2(elements.contains(name), qPrintable(name));
      QVERIFY2(elements.value(name) == expected.value(name),
               qPrintable(QString("%1: %2").arg(name, QString::fromUtf8(QJsonDocument(QJsonArray() << elements.value(name)
                                                                                      << expected.value(name)).toJson()))));
    }
    for(unsigned i = 0; i < goneCount; i++)
      QVERIFY2(image.contains(gone[i]) == false, qPrintable(QString::number(gone[i], 16)));
    // (the kind of the frames is the Image Type of single images; a multi-frame image
    // has the group of its object)
    if(multiFrame == false)
      QVERIFY(image.contains(mr ? 0x00189226 : 0x00189329) == false);
  }
  QCOMPARE(found.size(), images.size());

  // the volumes are those of the source, in its order: the cardiac phases are told apart
  // by their Trigger Time now
  QScopedPointer<CMedIOData> in(CMedIODataFactory::create(source));
  QScopedPointer<CMedIOData> out(CMedIODataFactory::create(target));
  QVERIFY(in.isNull() == false && in->open(QIODevice::ReadOnly) && out.isNull() == false && out->open(QIODevice::ReadOnly));
  QCOMPARE(out->frameNumbers(), in->frameNumbers());
  QCOMPARE(in->frameNumbers().size(), mr ? 2 : 1);
  foreach(short frame, in->frameNumbers())
  {
    CMedIOVolume v, w;
    QVERIFY(in->readVolume(v, frame) && out->readVolume(w, frame));
    QVERIFY(w.hasSameGeometry(v));
    QCOMPARE(w.dataType(), v.dataType());
    QCOMPARE(w.intercept(), v.intercept());
    for(qint64 i = 0; i < v.voxelCount(); i++)
      QCOMPARE(w.storedValue(i), v.storedValue(i));
  }
}

//-----------------------------------------------------------------------------------------
// Encapsulated pixel data (PS3.5 A.4), as CDicomInstance::writeEncapsulated() writes it for
// the fragments it is given: the element with the VR OB and an undefined length, the Basic
// Offset Table as first item (the offset of every fragment from the first byte behind the
// table: the fragments before it with the 8 bytes of their item headers), an item per
// fragment and the delimiter of the sequence. The expected bytes are written by hand.

void TestDicomWriter::encapsulatedPixelData()
{
  // the Basic Offset Table
  QByteArray table;
  QVERIFY(CDicomInstance::basicOffsetTable(QVector<qint64>() << 6, table));
  QCOMPARE(table, QByteArray("\x00\x00\x00\x00", 4));
  QVERIFY(CDicomInstance::basicOffsetTable(QVector<qint64>() << 6 << 2 << 0x10000 << 4, table));
  // 0, 6 + 8 = 14, 14 + 2 + 8 = 24, 24 + 65536 + 8 = 65568 = 0x00010020
  QCOMPARE(table, QByteArray("\x00\x00\x00\x00" "\x0E\x00\x00\x00" "\x18\x00\x00\x00" "\x20\x00\x01\x00", 16));
  // the largest offset: 0xFFFFFFF6 + 8 = 0xFFFFFFFE, then 0xFFFFFFFE + 2 + 8 does not fit
  QVERIFY(CDicomInstance::basicOffsetTable(QVector<qint64>() << Q_INT64_C(0xFFFFFFF6) << 2, table));
  QCOMPARE(table, QByteArray("\x00\x00\x00\x00" "\xFE\xFF\xFF\xFF", 8));
  QVERIFY(CDicomInstance::basicOffsetTable(QVector<qint64>() << Q_INT64_C(0xFFFFFFF6) << 2 << 2, table));
  QVERIFY(table.isEmpty());
  QVERIFY(CDicomInstance::basicOffsetTable(QVector<qint64>() << Q_INT64_C(0x80000000) << Q_INT64_C(0x80000000) << 2, table));
  QVERIFY(table.isEmpty());
  // (no fragments, an empty or odd one, more bytes than an item has)
  table = "x";
  QVERIFY(CDicomInstance::basicOffsetTable(QVector<qint64>(), table) == false && table.isEmpty());
  QVERIFY(CDicomInstance::basicOffsetTable(QVector<qint64>() << 4 << 0, table) == false && table.isEmpty());
  QVERIFY(CDicomInstance::basicOffsetTable(QVector<qint64>() << 4 << 3, table) == false);
  QVERIFY(CDicomInstance::basicOffsetTable(QVector<qint64>() << Q_INT64_C(0x100000000), table) == false);
  QVERIFY(CDicomInstance::basicOffsetTable(QVector<qint64>() << -2, table) == false);

  // a file with two fragments
  QVERIFY(QDir(m_tmp.path()).mkpath("encapsulated"));
  const QDir dir(m_tmp.filePath("encapsulated"));
  CDicomDataSet d;
  d.insert(CDicomDataSet::Element(DicomTag::SOPClassUID, "UI", "1.2.840.10008.5.1.4.1.1.128"));
  d.insert(CDicomDataSet::Element(DicomTag::SOPInstanceUID, "UI", "2.25.1"));
  d.insert(CDicomDataSet::Element(Tag::PatientID, "LO", "ID"));
  QByteArray fragments("ABCDEFuvwxyz012345", 18);
  QBuffer device(&fragments);
  QVERIFY(device.open(QIODevice::ReadOnly) && device.seek(6));
  QString error;
  const QString name = dir.filePath("two.dcm");
  QVERIFY2(CDicomInstance::writeEncapsulated(name, d, "1.2.840.10008.1.2.5", device, QVector<qint64>() << 4 << 8, error),
           qPrintable(error));
  QCOMPARE(dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot), QStringList() << "two.dcm");
  QFile file(name);
  QVERIFY(file.open(QIODevice::ReadOnly));
  const QByteArray bytes = file.readAll();
  file.close();
  const char expected[] = ("\xE0\x7F\x10\x00" "OB" "\x00\x00" "\xFF\xFF\xFF\xFF"                // Pixel Data, undefined length
                             "\xFE\xFF\x00\xE0" "\x08\x00\x00\x00" "\x00\x00\x00\x00" "\x0C\x00\x00\x00"   // the offsets 0 and 4 + 8
                             "\xFE\xFF\x00\xE0" "\x04\x00\x00\x00" "uvwx"
                             "\xFE\xFF\x00\xE0" "\x08\x00\x00\x00" "yz012345"
                             "\xFE\xFF\xDD\xE0" "\x00\x00\x00\x00");
  const QByteArray pixelData(expected, sizeof(expected) - 1);
  QCOMPARE(pixelData.size(), 12 + 16 + 12 + 16 + 8);
  QVERIFY2(bytes.endsWith(pixelData), bytes.right(pixelData.size()).toHex().constData());
  // (the data set before it: Patient ID is its last element)
  QVERIFY(bytes.left(bytes.size() - pixelData.size()).endsWith(QByteArray("\x10\x00\x20\x00" "LO" "\x02\x00" "ID", 10)));
  CDicomInstance instance;
  QVERIFY2(instance.read(name), qPrintable(instance.error()));
  QCOMPARE(instance.metaInformation().text(Tag::TransferSyntaxUID), QString("1.2.840.10008.1.2.5"));
  QCOMPARE(instance.metaInformation().text(Tag::MediaStorageSOPInstanceUID), QString("2.25.1"));
  QCOMPARE(instance.dataSet().text(Tag::PatientID), QString("ID"));
  QCOMPARE(instance.fragments(), 2);
  QVERIFY(instance.hasAllFragments());

  // nothing is written and no file is left for fragments that cannot be written: an odd
  // one, none, fewer bytes in the device than they have, a data set with pixel data
  const QString other = dir.filePath("other.dcm");
  QVERIFY(device.seek(0));
  QVERIFY(CDicomInstance::writeEncapsulated(other, d, "1.2.840.10008.1.2.5", device, QVector<qint64>() << 4 << 3, error) == false);
  QCOMPARE(error, QString("invalid pixel data"));
  QVERIFY(CDicomInstance::writeEncapsulated(other, d, "1.2.840.10008.1.2.5", device, QVector<qint64>(), error) == false);
  QVERIFY(device.seek(0));
  QVERIFY(CDicomInstance::writeEncapsulated(other, d, "1.2.840.10008.1.2.5", device, QVector<qint64>() << 16 << 4, error) == false);
  QVERIFY2(error.contains("the pixel data cannot be read"), qPrintable(error));
  CDicomDataSet withPixels = d;
  withPixels.insert(CDicomDataSet::Element(DicomTag::PixelData, "OW", QByteArray(4, '\0')));
  QVERIFY(device.seek(0));
  QVERIFY(CDicomInstance::writeEncapsulated(other, withPixels, "1.2.840.10008.1.2.5", device, QVector<qint64>() << 4, error) == false);
  // (an existing file is kept then)
  QVERIFY(device.seek(0));
  QVERIFY(CDicomInstance::writeEncapsulated(name, d, "1.2.840.10008.1.2.5", device, QVector<qint64>() << 16 << 4, error) == false);
  QVERIFY(file.open(QIODevice::ReadOnly));
  QCOMPARE(file.readAll(), bytes);
  file.close();
  QCOMPARE(dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot), QStringList() << "two.dcm");
}

//-----------------------------------------------------------------------------------------
// Compressed pixel data: with CDicomFile::setCompression(RLELossless) the images of a
// series and the frames of a multi-frame image are written with RLE Lossless (transfer
// syntax 1.2.840.10008.1.2.5): encapsulated pixel data with one fragment per frame behind
// a Basic Offset Table. The compression changes no value: the frames are those of the
// same series written without compression, and so are the volumes and attributes that
// are read. pydicom decodes the files in python/tests/test_dicom_write.py.

void TestDicomWriter::compressed_data()
{
  QTest::addColumn<QString>("series");
  QTest::addColumn<bool>("image");   // one multi-frame image

  const char* const names[] = { "pet-oblique", "pet-bed-motion", "enhanced-pet", "ct-tilted", "mr-temporal", "jpeg-lossless" };
  for(unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++)
  {
    QTest::newRow(qPrintable(QString("%1, series").arg(names[i]))) << names[i] << false;
    QTest::newRow(qPrintable(QString("%1, multi-frame image").arg(names[i]))) << names[i] << true;
  }
}

void TestDicomWriter::compressed()
{
  QFETCH(QString, series);
  QFETCH(bool, image);

  CDicomFile settings(m_tmp.filePath("settings"));
  QCOMPARE(settings.compression(), CDicomFile::NoCompression);
  settings.setCompression(CDicomFile::RLELossless);
  QCOMPARE(settings.compression(), CDicomFile::RLELossless);

  const QString source = fixture("series/" + series);
  const QString suffix = image ? ".dcm" : "";
  const QString prefix = QString(image ? "compressed-image-" : "compressed-series-") + series;
  const QString plain = m_tmp.filePath(prefix + "-plain" + suffix);
  const QString rle = m_tmp.filePath(prefix + "-rle" + suffix);
  QVERIFY(copySeries(source, plain, false));
  QVERIFY(copySeries(source, rle, true));
  QCOMPARE(QFileInfo(rle).isFile(), image);
  // (nothing else is left next to them)
  QCOMPARE(QDir(m_tmp.path()).entryList(QStringList() << prefix + "-*", QDir::AllEntries | QDir::NoDotAndDotDot, QDir::Name),
           QStringList() << QFileInfo(plain).fileName() << QFileInfo(rle).fileName());

  // the files: the frames of the files without compression
  QStringList plainFiles, rleFiles;
  if(image)
  {
    plainFiles << plain;
    rleFiles << rle;
  }
  else
  {
    foreach(const QString& name, entries(plain))
      plainFiles << QDir(plain).filePath(name);
    foreach(const QString& name, entries(rle))
      rleFiles << QDir(rle).filePath(name);
  }
  QCOMPARE(rleFiles.size(), plainFiles.size());
  QVERIFY(plainFiles.isEmpty() == false);
  const quint32 Rows = 0x00280010, Columns = 0x00280011, NumberOfFrames = 0x00280008;
  for(int n = 0; n < plainFiles.size(); n++)
  {
    CDicomInstance a, b;
    QVERIFY2(a.read(plainFiles.at(n)) && b.read(rleFiles.at(n)), qPrintable(rleFiles.at(n)));
    QCOMPARE(a.metaInformation().text(Tag::TransferSyntaxUID), QString("1.2.840.10008.1.2.1"));
    QCOMPARE(b.metaInformation().text(Tag::TransferSyntaxUID), QString("1.2.840.10008.1.2.5"));
    const int rows = int(b.dataSet().number(Rows)), columns = int(b.dataSet().number(Columns));
    const int frames = image ? int(b.dataSet().number(NumberOfFrames)) : 1;
    QVERIFY(rows > 0 && columns > 0 && frames > 0);
    QCOMPARE(b.pixelLength(), qint64(-1));
    QCOMPARE(b.fragments(), frames);
    QVERIFY(b.hasAllFragments());
    QCOMPARE(a.pixelLength(), qint64(frames) * rows * columns * 2);

    QByteArray all;
    QVERIFY(a.readPixelData(all, 2));
    for(int f = 0; f < frames; f++)
    {
      QByteArray frame;
      QVERIFY2(b.readFrame(f, frames, rows, columns, 2, frame), qPrintable(b.error()));
      QCOMPARE(frame, all.mid(f * rows * columns * 2, rows * columns * 2));
    }
    // the same elements, but those that are new in every file
    foreach(const CDicomDataSet::Element& e, a.dataSet().elements())
    {
      if(e.vr != "UI" && e.vr != "SQ" && e.tag != Tag::ContentDate && e.tag != Tag::ContentTime)
        QVERIFY2(b.dataSet().contains(e.tag) && b.dataSet().find(e.tag)->value == e.value,
                 qPrintable(QString::number(e.tag, 16)));
    }
  }

  // read as the series without compression is
  QScopedPointer<CMedIOData> in(CMedIODataFactory::create(plain));
  QScopedPointer<CMedIOData> out(CMedIODataFactory::create(rle));
  QVERIFY(in.isNull() == false && in->open(QIODevice::ReadOnly) && out.isNull() == false && out->open(QIODevice::ReadOnly));
  QCOMPARE(out->frameNumbers(), in->frameNumbers());
  foreach(short frame, in->frameNumbers())
  {
    CMedIOVolume v, w;
    QVERIFY(in->readVolume(v, frame) && out->readVolume(w, frame));
    QVERIFY(w.hasSameGeometry(v));
    QCOMPARE(w.dataType(), v.dataType());
    QCOMPARE(w.intercept(), v.intercept());
    for(int k = 0; k < v.dimension(2); k++)
      QCOMPARE(w.scaleFactor(k), v.scaleFactor(k));
    for(qint64 i = 0; i < v.voxelCount(); i++)
      QCOMPARE(w.storedValue(i), v.storedValue(i));
    QCOMPARE(w.frameStart(), v.frameStart());
    QCOMPARE(w.frameDuration(), v.frameDuration());
  }
  QJsonObject a, b;
  QVERIFY(in->readAttributes(a) && out->readAttributes(b));
  foreach(const QString& key, a.keys())
  {
    if(key != "SeriesInstanceUID" && key != "DICOM" && key != "Frames")
      QVERIFY2(b.value(key) == a.value(key), qPrintable(key));
  }
}

QTEST_GUILESS_MAIN(TestDicomWriter)
#include "testDicomWriter.moc"
