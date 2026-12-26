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

// Tests of the command line tool medioConvert and of the names <source>2<target> it is
// also installed with: the programs are run on the test datasets, and the files they
// write are read with the library and compared with their sources.

#include <QtTest/QtTest>
#include <QMap>
#include <QJsonArray>
#include <QJsonObject>
#include <QProcess>
#include <QScopedPointer>
#include <QTemporaryDir>

#include <cmath>

#include "CDicomClient.h"
#include "CDicomPdu.h"
#include "CDicomServer.h"
#include "CHDF5File.h"
#include "CMedIOData.h"
#include "CMedIODataFactory.h"
#include "CMedIOHeader.h"
#include "CMedIOVolume.h"
#include "MedIOTestData.h"
#include "DicomPeer.h"

#include <QJsonDocument>
#include <QProcessEnvironment>
#include <QRegularExpression>

namespace {

struct Format
{
  const char* name;
  const char* extension;
  CMedIOData::Format format;
  const char* source;   // a dynamic test dataset of the format
};

const Format Formats[] = {
  { "ecat", ".v", CMedIOData::ECAT, "ecat/pet-dynamic.v" },
  { "nifti", ".nii", CMedIOData::NIFTI, "nifti/pet-dynamic.nii.gz" },
  { "philips", ".img", CMedIOData::Philips, "philips/pet-dynamic.img" },
  { "interfile", ".hv", CMedIOData::Interfile, "interfile/pet-bladder-dynamic.siemens/pet-bladder-dynamic.mhdr" },
  { "hdf5", ".h5", CMedIOData::HDF5, NULL }   // made from the ECAT7 dataset
};
const int FormatCount = sizeof(Formats) / sizeof(Formats[0]);

// a program of the build tree by its name without version (and without .exe)
QString tool(const QString& name)
{
  return QString(MEDIO_TOOL_DIR) + "/" + name + "-" + MEDIO_TOOL_VERSION + MEDIO_TOOL_SUFFIX;
}

struct Result
{
  int exitCode;
  QString output;
  QString error;
};

Result run(const QString& program, const QStringList& arguments)
{
  Result result = { -1, QString(), QString() };
  QProcess process;
  process.start(program, arguments);
  if(process.waitForFinished(120000) && process.exitStatus() == QProcess::NormalExit)
    result.exitCode = process.exitCode();
  result.output = QString::fromLocal8Bit(process.readAllStandardOutput());
  result.error = QString::fromLocal8Bit(process.readAllStandardError());
  return result;
}

QByteArray content(const QString& fileName)
{
  QFile file(fileName);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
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

// A DICOM series stores 16 bit integers with a scale factor per image: values that are no
// 16 bit integers are rounded to the 65535 steps of the largest value of their slice, i.e.
// by at most 0.5 / 32767 = 1.53e-5 of that value
const double DicomRounding = 1.6e-5;

// empty if the file holds the frames of the source (values, positions, timing), else what differs
QString difference(const QString& sourceName, const QString& targetName, CMedIOData::Format format)
{
  QScopedPointer<CMedIOData> source(openFile(sourceName));
  QScopedPointer<CMedIOData> target(openFile(targetName));
  if(source.isNull() || target.isNull())
    return "cannot open " + (source.isNull() ? sourceName : targetName);
  if(target->dataFormat() != format)
    return QString("the format is %1").arg(CMedIODataFactory::formatName(target->dataFormat()));

  const QList<short> frames = source->frameNumbers();
  const QList<short> written = target->frameNumbers();
  if(frames.isEmpty() || written.size() != frames.size())
    return QString("%1 instead of %2 frames").arg(written.size()).arg(frames.size());

  for(int f = 0; f < frames.size(); f++)
  {
    CMedIOVolume v, w;
    if(source->readVolume(v, frames[f]) == false || target->readVolume(w, written[f]) == false ||
       w.reorient(v.orientation()) == false)
      return QString("cannot read frame %1").arg(f + 1);
    if(w.voxelCount() != v.voxelCount())
      return QString("frame %1 has another size").arg(f + 1);
    // Philips files store no position within the planes
    if(format != CMedIOData::Philips && w.hasSameGeometry(v) == false)
      return QString("the voxels of frame %1 have other positions").arg(f + 1);

    double maxDifference = 0.0, maxValue = 0.0;
    for(qint64 i = 0; i < v.voxelCount(); i++)
    {
      maxDifference = qMax(maxDifference, std::fabs(v.value(i) - w.value(i)));
      maxValue = qMax(maxValue, std::fabs(v.value(i)));
    }
    if(maxDifference > (format == CMedIOData::DICOM ? DicomRounding : 1e-6) * maxValue)
      return QString("the values of frame %1 differ by %2 (max. value %3)").arg(f + 1).arg(maxDifference).arg(maxValue);
    if(std::fabs(w.frameStart() - v.frameStart()) > 1e-3 || std::fabs(w.frameDuration() - v.frameDuration()) > 1e-3)
      return QString("the timing of frame %1 differs").arg(f + 1);
  }

  // the decay factors of the frames, in the formats that store them
  if(format == CMedIOData::ECAT || format == CMedIOData::NIFTI || format == CMedIOData::HDF5)
  {
    QJsonObject from, to;
    if(source->readAttributes(from) == false || target->readAttributes(to) == false)
      return "cannot read the attributes";
    const QJsonArray sourceFrames = from.value("Frames").toArray();
    const QJsonArray targetFrames = to.value("Frames").toArray();
    for(int f = 0; f < sourceFrames.size(); f++)
    {
      const QJsonValue factor = sourceFrames.at(f).toObject().value("DecayFactor");
      if(factor.isDouble() && targetFrames.at(f).toObject().value("DecayFactor") != factor)
        return QString("DecayFactor of frame %1 differs").arg(f + 1);
    }
  }

  // an attribute every format stores
  QJsonObject a, b;
  if(source->readAttributes(a) == false || target->readAttributes(b) == false)
    return "cannot read the attributes";
  if(a.contains("PatientWeight") && a.value("PatientWeight") != b.value("PatientWeight"))
    return "PatientWeight differs";

  return QString();
}

} // namespace

class TestMedioConvert : public QObject
{
  Q_OBJECT

  private slots:
    void initTestCase();
    void help();
    void conversions_data();
    void conversions();
    void niftiOptions_data();
    void niftiOptions();
    void niftiOptionsOfOtherConversions();
    void defaultOutput();
    void formatOption();
    void layoutOption();
    void existingOutput();
    void errors();
    void inputIsKept();
    void withoutHdf5Support();
    void obliqueImages();
    void dicomSeries_data();
    void dicomSeries();
    void dicomSeriesErrors();
    void dicomMedium();
    void dicomTarget_data();
    void dicomTarget();
    void dicomTargetDirectory();
    void dicomCompression();
    void failedConversion();
    void dicomTargetErrors();
    void dicomLocations();
    void dicomNodes();

  private:
    QString sourceOf(const Format& format) const;

    QTemporaryDir m_tmp;
    QString m_hdf5;   // the ECAT7 dataset converted into HDF5 (with HDF5 support)
    bool m_data;
};

QString TestMedioConvert::sourceOf(const Format& format) const
{
  return format.source ? medioTestDataDir() + "/" + format.source : m_hdf5;
}

void TestMedioConvert::initTestCase()
{
  QVERIFY(m_tmp.isValid());
  QVERIFY2(QFileInfo::exists(tool("medioConvert")), qPrintable(tool("medioConvert")));
  m_data = QFileInfo::exists(sourceOf(Formats[0]));

  if(m_data && CHDF5File::hasSupport())
  {
    m_hdf5 = m_tmp.filePath("source.h5");
    const Result result = run(tool("medioConvert"), QStringList() << sourceOf(Formats[0]) << m_hdf5);
    QVERIFY2(result.exitCode == 0, qPrintable(result.error));
  }
}

void TestMedioConvert::help()
{
  foreach(const QString& option, QStringList() << "-h" << "--help")
  {
    const Result result = run(tool("medioConvert"), QStringList() << option);
    QCOMPARE(result.exitCode, 0);
    QVERIFY(result.output.contains("<input> <output>") && result.output.contains("--format"));
    QCOMPARE(result.output.contains("(this one was)"), CHDF5File::hasSupport());
    // series at DICOM nodes of the network
    QVERIFY(result.output.contains("dicom://<AE title>@<host>[:<port>]/<study UID>/<series UID>") &&
            result.output.contains("MEDIO_DICOM_AETITLE"));
    QCOMPARE(result.output.contains("(this build has it)"), CDicomClient::hasSupport());
    QCOMPARE(result.output.contains("(this build has none)"), CDicomClient::hasSupport() == false);
  }

  // the names <source>2<target> describe their conversion
  const Result alias = run(tool("philips2ecat"), QStringList() << "--help");
  QCOMPARE(alias.exitCode, 0);
  QVERIFY(alias.output.contains("<input> [output]"));
  QVERIFY(alias.output.contains("format philips into the format ecat"));
  QVERIFY(alias.output.contains("extension .v"));

  // without files: the usage and an error status
  QCOMPARE(run(tool("medioConvert"), QStringList()).exitCode, 1);
  QCOMPARE(run(tool("philips2ecat"), QStringList()).exitCode, 1);
}

// every format into every other format, with the program named after the conversion
// and with medioConvert itself
void TestMedioConvert::conversions_data()
{
  QTest::addColumn<int>("source");
  QTest::addColumn<int>("target");

  for(int s = 0; s < FormatCount; s++)
  {
    for(int t = 0; t < FormatCount; t++)
    {
      if(s != t)
        QTest::newRow(qPrintable(QString("%1 -> %2").arg(Formats[s].name, Formats[t].name))) << s << t;
    }
  }
}

void TestMedioConvert::conversions()
{
  QFETCH(int, source);
  QFETCH(int, target);
  if(m_data == false)
    QSKIP("no test data");
  const Format& s = Formats[source];
  const Format& t = Formats[target];
  const bool hdf5 = (s.format == CMedIOData::HDF5 || t.format == CMedIOData::HDF5);
  const QString alias = QString("%1 2%2").arg(s.name, t.name).remove(' ');

  // the names with hdf5 exist with HDF5 support only
  if(hdf5 && CHDF5File::hasSupport() == false)
  {
    QVERIFY(QFileInfo::exists(tool(alias)) == false);
    QSKIP("no HDF5 support");
  }

  const QString input = sourceOf(s);
  const QString output = m_tmp.filePath(alias + t.extension);
  Result result = run(tool(alias), QStringList() << input << output);
  QVERIFY2(result.exitCode == 0, qPrintable(result.error));
  QVERIFY(result.output.contains(" -> "));
  QCOMPARE(difference(input, output, t.format), QString());

  // medioConvert writes the same files
  const QString general = m_tmp.filePath(alias + "-general" + t.extension);
  result = run(tool("medioConvert"), QStringList() << input << general);
  QVERIFY2(result.exitCode == 0, qPrintable(result.error));
  QCOMPARE(difference(input, general, t.format), QString());
  if(t.format != CMedIOData::HDF5 && t.format != CMedIOData::Interfile)   // these store a time or the file name
    QCOMPARE(content(general), content(output));
}

// the options for NIfTI files of ecat2nifti and philips2nifti, which medioConvert takes
// as well: both write the same files
void TestMedioConvert::niftiOptions_data()
{
  QTest::addColumn<int>("source");
  QTest::addColumn<QStringList>("options");

  for(int s = 0; s <= 2; s += 2)
  {
    const QString name = Formats[s].name;
    QTest::newRow(qPrintable(name + ": none")) << s << QStringList();
    QTest::newRow(qPrintable(name + ": -2")) << s << (QStringList() << "-2");
    QTest::newRow(qPrintable(name + ": --float")) << s << (QStringList() << "--float");
    QTest::newRow(qPrintable(name + ": --normalize")) << s << (QStringList() << "--normalize");
    QTest::newRow(qPrintable(name + ": --sidecar")) << s << (QStringList() << "--sidecar");
    QTest::newRow(qPrintable(name + ": --no-extension")) << s << (QStringList() << "--no-extension");
    QTest::newRow(qPrintable(name + ": all")) << s << (QStringList() << "-2" << "--float" << "--sidecar" << "--no-extension");
  }
}

void TestMedioConvert::niftiOptions()
{
  QFETCH(int, source);
  QFETCH(QStringList, options);
  if(m_data == false)
    QSKIP("no test data");

  const Format& s = Formats[source];
  const QString input = sourceOf(s);
  const QString base = m_tmp.filePath(QString("options-%1-%2").arg(s.name, QString(QTest::currentDataTag()).section(' ', 1).remove('-')));
  const QString named = base + "-named.nii";
  const QString general = base + "-general.nii";
  QVERIFY(QDir().mkpath(base + "-default"));
  const QString copy = base + "-default/image" + s.extension;
  QVERIFY(QFile::copy(input, copy));

  QCOMPARE(run(tool(QString(s.name) + "2nifti"), options + (QStringList() << input << named)).exitCode, 0);
  QCOMPARE(run(tool("medioConvert"), options + (QStringList() << input << general)).exitCode, 0);

  const QByteArray file = content(named);
  QVERIFY(file.size() > 348);
  QCOMPARE(content(general), file);

  // the default output of the named program: the name of the input with .nii (the
  // metadata of the file names its source, so the same source is converted for that)
  QCOMPARE(run(tool(QString(s.name) + "2nifti"), options + (QStringList() << copy)).exitCode, 0);
  QCOMPARE(run(tool("medioConvert"), options + (QStringList() << copy << base + "-default/named.nii")).exitCode, 0);
  QVERIFY(content(base + "-default/image.nii").size() > 348);
  QCOMPARE(content(base + "-default/image.nii"), content(base + "-default/named.nii"));

  // what the options change: the NIfTI version (size of the header), the data type,
  // the sidecar file and the header extensions (the offset of the data)
  const bool nifti2 = options.contains("-2");
  const qint32 headerSize = *reinterpret_cast<const qint32*>(file.constData());
  QCOMPARE(headerSize, nifti2 ? 540 : 348);
  const qint16 datatype = *reinterpret_cast<const qint16*>(file.constData() + (nifti2 ? 12 : 70));
  if(options.contains("--float") || options.contains("--normalize"))
    QCOMPARE(int(datatype), 16);   // float32
  const QString sidecar = base + "-general.json";
  QCOMPARE(QFileInfo::exists(sidecar), options.contains("--sidecar"));
  QCOMPARE(QFileInfo::exists(base + "-named.json"), options.contains("--sidecar"));
  if(options.contains("--sidecar"))
    QCOMPARE(content(sidecar), content(base + "-named.json"));
  const qint64 offset = nifti2 ? *reinterpret_cast<const qint64*>(file.constData() + 168)
                               : qint64(*reinterpret_cast<const float*>(file.constData() + 108));
  if(options.contains("--no-extension"))
    QCOMPARE(offset, qint64(headerSize + 4));
  else
    QVERIFY(offset > headerSize + 4);

  // the file is converted back by both programs alike
  const QString back = base + "-back" + s.extension;
  const QString generalBack = base + "-general-back" + s.extension;
  QCOMPARE(run(tool(QString("nifti2") + s.name), QStringList() << named << back).exitCode, 0);
  QCOMPARE(run(tool("medioConvert"), QStringList() << named << generalBack).exitCode, 0);
  QVERIFY(content(back).isEmpty() == false);
  QCOMPARE(content(generalBack), content(back));
  // the frame timing is part of the metadata, which --no-extension leaves out
  if(options.contains("--no-extension") == false || options.contains("--sidecar"))
    QCOMPARE(difference(input, back, s.format), QString());
}

// the options are for ECAT7 and Philips files converted into NIfTI only
void TestMedioConvert::niftiOptionsOfOtherConversions()
{
  if(m_data == false)
    QSKIP("no test data");

  QDir(m_tmp.path()).mkdir("other");
  const QDir dir(m_tmp.filePath("other"));
  const QStringList options = QStringList() << "-2" << "--float" << "--sidecar" << "--no-extension";
  foreach(const QString& option, options)
  {
    // into another format, and from another format into NIfTI
    Result result = run(tool("medioConvert"), QStringList() << option << sourceOf(Formats[0]) << dir.filePath("a.img"));
    QCOMPARE(result.exitCode, 1);
    QVERIFY2(result.error.contains("for ECAT7 and Philips files converted into NIfTI only"), qPrintable(result.error));
    result = run(tool("medioConvert"), QStringList() << option << sourceOf(Formats[3]) << dir.filePath("a.nii"));
    QCOMPARE(result.exitCode, 1);
    QVERIFY2(result.error.contains("for ECAT7 and Philips files converted into NIfTI only"), qPrintable(result.error));
    // the names of the other conversions do not know them
    QCOMPARE(run(tool("nifti2ecat"), QStringList() << option << sourceOf(Formats[1]) << dir.filePath("a.v")).exitCode, 1);
    result = run(tool("interfile2nifti"), QStringList() << option << sourceOf(Formats[3]) << dir.filePath("a.nii"));
    QCOMPARE(result.exitCode, 1);
    QVERIFY2(result.error.contains("unknown option"), qPrintable(result.error));
  }
  QCOMPARE(dir.entryList(QDir::Files), QStringList());

  // the input is not replaced by its own conversion
  const QString file = dir.filePath("same.nii");
  QCOMPARE(run(tool("ecat2nifti"), QStringList() << sourceOf(Formats[0]) << file).exitCode, 0);
  const QByteArray before = content(file);
  const Result result = run(tool("medioConvert"), QStringList() << "-f" << "ecat" << file << file);
  QCOMPARE(result.exitCode, 1);
  QVERIFY2(result.error.contains("is a file of the input"), qPrintable(result.error));
  QCOMPARE(content(file), before);
}

// the output of <source>2<target> defaults to the name of the input with the extension of the target
void TestMedioConvert::defaultOutput()
{
  if(m_data == false)
    QSKIP("no test data");

  QDir(m_tmp.path()).mkdir("default");
  const QString input = m_tmp.filePath("default/image.nii.gz");
  QVERIFY(QFile::copy(sourceOf(Formats[1]), input));

  QCOMPARE(run(tool("nifti2interfile"), QStringList() << input).exitCode, 0);
  QCOMPARE(difference(input, m_tmp.filePath("default/image.hv"), CMedIOData::Interfile), QString());
  QVERIFY(QFileInfo::exists(m_tmp.filePath("default/image.v")));   // the data file of the header

  if(CHDF5File::hasSupport())
  {
    QCOMPARE(run(tool("nifti2hdf5"), QStringList() << input).exitCode, 0);
    QCOMPARE(difference(input, m_tmp.filePath("default/image.h5"), CMedIOData::HDF5), QString());
    QVERIFY(QFile::remove(m_tmp.filePath("default/image.v")) && QFile::remove(m_tmp.filePath("default/image.hv")));
    QCOMPARE(run(tool("hdf52ecat"), QStringList() << m_tmp.filePath("default/image.h5")).exitCode, 0);
    QCOMPARE(difference(input, m_tmp.filePath("default/image.v"), CMedIOData::ECAT), QString());
  }
}

// --layout gives the layout of an HDF5 file: an image of ITK or a MINC 2 file instead of
// the layout of libmedio; a file named .mnc is a MINC 2 file without it
void TestMedioConvert::layoutOption()
{
  if(m_data == false)
    QSKIP("no test data");
  if(CHDF5File::hasSupport() == false)
    QSKIP("no HDF5 support");

  QDir(m_tmp.path()).mkdir("layout");
  const QDir dir(m_tmp.filePath("layout"));
  const QString input = sourceOf(Formats[0]);

  struct Case { const char* program; QStringList options; const char* extension; CHDF5File::Layout layout; };
  const Case cases[] = {
    { "medioConvert", QStringList(), ".h5", CHDF5File::MedioImage },
    { "medioConvert", QStringList() << "--layout" << "medio", ".h5", CHDF5File::MedioImage },
    { "medioConvert", QStringList() << "--layout" << "itk", ".h5", CHDF5File::ITKImage },
    { "medioConvert", QStringList() << "--layout=ITK", ".h5", CHDF5File::ITKImage },
    { "medioConvert", QStringList() << "--layout" << "minc", ".h5", CHDF5File::MINC2Image },
    { "medioConvert", QStringList(), ".mnc", CHDF5File::MINC2Image },
    { "medioConvert", QStringList() << "--format" << "hdf5", ".MNC", CHDF5File::MINC2Image },
    { "medioConvert", QStringList() << "--layout" << "medio", ".mnc", CHDF5File::MedioImage },
    { "medioConvert", QStringList() << "--layout" << "itk", ".mnc", CHDF5File::ITKImage },
    { "ecat2hdf5", QStringList(), ".h5", CHDF5File::MedioImage },
    { "ecat2hdf5", QStringList() << "--layout" << "itk", ".h5", CHDF5File::ITKImage },
    { "ecat2hdf5", QStringList() << "--layout=itk", ".h5", CHDF5File::ITKImage },
    { "ecat2hdf5", QStringList() << "--layout=MINC", ".h5", CHDF5File::MINC2Image },
    { "ecat2hdf5", QStringList(), ".mnc", CHDF5File::MINC2Image }
  };
  for(unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
  {
    const QString output = dir.filePath(QString("layout-%1%2").arg(i).arg(cases[i].extension));
    const Result result = run(tool(cases[i].program), cases[i].options + (QStringList() << input << output));
    QVERIFY2(result.exitCode == 0, qPrintable(result.error));
    CHDF5File file(output);
    QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.openError()));
    QCOMPARE(file.layout(), cases[i].layout);
    file.close();
    QCOMPARE(difference(input, output, CMedIOData::HDF5), QString());

    // an image of ITK and a MINC 2 file are converted like any other file
    const QString back = dir.filePath(QString("back-%1.v").arg(i));
    QCOMPARE(run(tool("hdf52ecat"), QStringList() << output << back).exitCode, 0);
    QCOMPARE(difference(input, back, CMedIOData::ECAT), QString());
    QVERIFY(QFile::remove(output) && QFile::remove(back));
  }

  // without an output name a MINC 2 file gets the extension .mnc
  QVERIFY(QFile::copy(input, dir.filePath("pet.v")));
  QCOMPARE(run(tool("ecat2hdf5"), QStringList() << "--layout" << "minc" << dir.filePath("pet.v")).exitCode, 0);
  QCOMPARE(run(tool("ecat2hdf5"), QStringList() << dir.filePath("pet.v")).exitCode, 0);
  QCOMPARE(dir.entryList(QDir::Files), QStringList() << "pet.h5" << "pet.mnc" << "pet.v");
  {
    CHDF5File minc(dir.filePath("pet.mnc")), own(dir.filePath("pet.h5"));
    QVERIFY(minc.open(QIODevice::ReadOnly) && own.open(QIODevice::ReadOnly));
    QCOMPARE(minc.layout(), CHDF5File::MINC2Image);
    QCOMPARE(own.layout(), CHDF5File::MedioImage);
  }
  QCOMPARE(difference(input, dir.filePath("pet.mnc"), CMedIOData::HDF5), QString());
  QVERIFY(QFile::remove(dir.filePath("pet.v")) && QFile::remove(dir.filePath("pet.mnc")) && QFile::remove(dir.filePath("pet.h5")));

  // the option is for HDF5 files, and there are three layouts
  struct Error { const char* program; QStringList arguments; const char* message; };
  const Error errors[] = {
    { "medioConvert", QStringList() << "--layout" << "itk" << input << dir.filePath("a.nii"), "for HDF5 files only" },
    { "medioConvert", QStringList() << "--layout" << "minc1" << input << dir.filePath("a.h5"), "is no layout of HDF5 files" },
    { "medioConvert", QStringList() << "--layout" << "minc" << input << dir.filePath("a.nii"), "for HDF5 files only" },
    { "medioConvert", QStringList() << input << dir.filePath("a.h5") << "--layout", "needs a layout" },
    { "ecat2interfile", QStringList() << "--layout" << "itk" << input << dir.filePath("a.hv"), "for HDF5 files only" },
    { "ecat2hdf5", QStringList() << "--layout=nexus" << input << dir.filePath("a.h5"), "is no layout of HDF5 files" }
  };
  for(unsigned i = 0; i < sizeof(errors) / sizeof(errors[0]); i++)
  {
    const Result result = run(tool(errors[i].program), errors[i].arguments);
    QVERIFY2(result.exitCode == 1, qPrintable(errors[i].arguments.join(' ')));
    QVERIFY2(result.error.contains(errors[i].message), qPrintable(result.error));
  }
  QCOMPARE(dir.entryList(QDir::Files), QStringList());

  // the help names the option
  QVERIFY(run(tool("medioConvert"), QStringList() << "--help").output.contains("--layout <layout>"));
  QVERIFY(run(tool("ecat2hdf5"), QStringList() << "--help").output.contains("[--layout medio|itk|minc]"));
  QVERIFY(run(tool("ecat2interfile"), QStringList() << "--help").output.contains("--layout") == false);
}

// --format gives the format of a name without known extension
void TestMedioConvert::formatOption()
{
  if(m_data == false)
    QSKIP("no test data");

  const QString input = sourceOf(Formats[2]);
  const QStringList options = QStringList() << "-f" << "--format" << "--format=ecat";
  for(int i = 0; i < options.size(); i++)
  {
    const QString output = m_tmp.filePath(QString("format-%1.dat").arg(i));
    QStringList arguments = QStringList() << options[i];
    if(options[i].contains('=') == false)
      arguments << "ecat";
    const Result result = run(tool("medioConvert"), arguments << input << output);
    QVERIFY2(result.exitCode == 0, qPrintable(result.error));
    QCOMPARE(difference(input, output, CMedIOData::ECAT), QString());
  }

  // the option wins over the extension
  const QString output = m_tmp.filePath("format.nii");
  QCOMPARE(run(tool("medioConvert"), QStringList() << "-f" << "ecat" << input << output).exitCode, 0);
  QCOMPARE(CMedIODataFactory::identify(output), CMedIOData::ECAT);
}

// an existing output file is replaced, as by the other converters
void TestMedioConvert::existingOutput()
{
  if(m_data == false)
    QSKIP("no test data");

  foreach(const QString& name, QStringList() << "existing.v" << "existing.h5")
  {
    if(name.endsWith(".h5") && CHDF5File::hasSupport() == false)
      continue;
    const QString output = m_tmp.filePath(name);
    QFile file(output);
    QVERIFY(file.open(QIODevice::WriteOnly) && file.write("existing") == 8);
    file.close();
    const QString input = sourceOf(Formats[1]);
    QCOMPARE(run(tool("medioConvert"), QStringList() << input << output).exitCode, 0);
    QCOMPARE(difference(input, output, CMedIODataFactory::formatOfFileName(output)), QString());
  }
}

// what cannot be converted fails with a message and an error status, and writes no file
void TestMedioConvert::errors()
{
  if(m_data == false)
    QSKIP("no test data");

  QDir(m_tmp.path()).mkdir("errors");
  const QDir dir(m_tmp.filePath("errors"));
  const QString ecat = sourceOf(Formats[0]);
  const QString text = dir.filePath("text.v");
  QFile file(text);
  QVERIFY(file.open(QIODevice::WriteOnly) && file.write("no image") == 8);
  file.close();

  // a compressed sinogram of another compressor version (Interfile header and data file)
  QDir(m_tmp.path()).mkdir("sinogram");
  const QString sinogram = m_tmp.filePath("sinogram/sino-0.s.hdr");
  QFile sinogramHeader(sinogram);
  QVERIFY(sinogramHeader.open(QIODevice::WriteOnly));
  sinogramHeader.write("!INTERFILE:=\r\n%SMS-MI header name space:=sinogram subheader\r\n"
                       "!name of data file:=sino-0.s\r\n%compression:=on\r\n%compressor version:=2.000000\r\n"
                       "data format:=sinogram\r\nnumber format:=signed integer\r\n!number of bytes per pixel:=2\r\n"
                       "matrix size[1]:=4\r\nmatrix size[2]:=2\r\nmatrix size[3]:=5\r\nmatrix size[4]:=3\r\n");
  sinogramHeader.close();
  QFile sinogramData(m_tmp.filePath("sinogram/sino-0.s"));
  QVERIFY(sinogramData.open(QIODevice::WriteOnly) && sinogramData.write(QByteArray(100, 'U')) == 100);
  sinogramData.close();

  struct Case { const char* program; QStringList arguments; const char* message; };
  const Case cases[] = {
    { "medioConvert", QStringList() << dir.filePath("missing.v") << dir.filePath("a.nii"), "does not exist" },
    { "medioConvert", QStringList() << text << dir.filePath("a.nii"), "not a supported image file" },
    { "medioConvert", QStringList() << sinogram << dir.filePath("a.nii"), "is an Interfile file: the data of" },
    { "medioConvert", QStringList() << sinogram << dir.filePath("a.nii"), "are compressed" },
    { "interfile2nifti", QStringList() << m_tmp.filePath("sinogram/sino-0.s") << dir.filePath("a.nii"), "are compressed" },
    { "medioConvert", QStringList() << ecat << dir.filePath("a.xyz"), "unknown file format" },
    { "medioConvert", QStringList() << "-f" << "micropet" << ecat << dir.filePath("a.dat"), "is no format to write" },
    { "medioConvert", QStringList() << ecat << dir.filePath("a.nii") << "-f", "needs a format" },
    { "medioConvert", QStringList() << "--unknown" << ecat << dir.filePath("a.nii"), "unknown option" },
    { "medioConvert", QStringList() << ecat << dir.filePath("missing/a.nii"), "unable to open" },
    { "medioConvert", QStringList() << ecat << dir.filePath("missing/a.hv"), "unable to create" },
    // the input has to be a file of the source format of the name
    { "philips2ecat", QStringList() << ecat << dir.filePath("a.v"), "is no philips file (it is a ecat file)" },
    { "philips2ecat", QStringList() << "--float" << ecat, "unknown option" },
    { "philips2ecat", QStringList() << dir.filePath("missing.img"), "does not exist" }
  };
  for(unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
  {
    const Result result = run(tool(cases[i].program), cases[i].arguments);
    QVERIFY2(result.exitCode == 1, qPrintable(cases[i].arguments.join(' ')));
    QVERIFY2(result.error.contains(cases[i].message), qPrintable(result.error));
  }
  QCOMPARE(dir.entryList(QDir::Files), QStringList() << "text.v");

  // too many or too few files
  QCOMPARE(run(tool("medioConvert"), QStringList() << ecat).exitCode, 1);
  QCOMPARE(run(tool("medioConvert"), QStringList() << ecat << dir.filePath("a.nii") << dir.filePath("b.nii")).exitCode, 1);
  QCOMPARE(dir.entryList(QDir::Files), QStringList() << "text.v");
}

// A conversion that fails after frames were written: the source is an ECAT7 file that is
// cut off within its third frame, so that two frames are written before reading fails.
// Nothing of the new file is left: no HDF5 or MINC file with these two frames, which
// would be a complete file. An existing DICOM series, multi-frame image, HDF5 or MINC
// file of the output name is what it was, byte for byte (these are written under another
// name until they are complete), and so is a NIfTI file, as an ECAT7 file is read
// completely before its NIfTI file is written. Interfile and ECAT7 files are written
// under their own name while the source is read, so that there is no file of the name
// then.
void TestMedioConvert::failedConversion()
{
  if(m_data == false)
    QSKIP("no test data");

  QVERIFY(QDir(m_tmp.path()).mkpath("failed"));
  const QDir dir(m_tmp.filePath("failed"));
  const QString source = sourceOf(Formats[0]);
  const QString full = dir.filePath("full.v");
  const QString cut = dir.filePath("cut.v");
  QVERIFY(QFile::copy(source, full));
  const QByteArray bytes = content(source);
  QVERIFY(bytes.size() > 1000);
  QFile file(cut);
  QVERIFY(file.open(QIODevice::WriteOnly) && file.write(bytes.left(bytes.size() / 10 * 7)) == bytes.size() / 10 * 7);
  file.close();

  // the files of a target with their bytes (of a series: the files of its directory)
  struct Local {
    static QMap<QString, QByteArray> contentOf(const QDir& dir, const QStringList& names)
    {
      QMap<QString, QByteArray> all;
      foreach(const QString& name, names)
      {
        const QString path = dir.filePath(name);
        if(QFileInfo(path).isDir())
        {
          foreach(const QString& entry, QDir(path).entryList(QDir::Files, QDir::Name))
            all.insert(name + "/" + entry, content(QDir(path).filePath(entry)));
        }
        else if(QFileInfo::exists(path))
          all.insert(name, content(path));
      }
      return all;
    }
  };

  const struct { const char* name; const char* second; bool dicom; bool hdf5; bool kept; } targets[] = {
    { "series", NULL, true, false, true },
    { "image.dcm", NULL, false, false, true },
    { "image.h5", NULL, false, true, true },
    { "image.mnc", NULL, false, true, true },
    { "image.nii", NULL, false, false, true },
    { "image.nii.gz", NULL, false, false, true },
    { "image.hv", "image.v", false, false, false },
    { "image.v", NULL, false, false, false },
  };
  const QStringList sources = QStringList() << "cut.v" << "full.v";
  for(unsigned i = 0; i < sizeof(targets) / sizeof(targets[0]); i++)
  {
    if(targets[i].hdf5 && CHDF5File::hasSupport() == false)
      continue;
    const QString output = dir.filePath(targets[i].name);
    QStringList names = QStringList() << targets[i].name;
    if(targets[i].second != NULL)
      names << targets[i].second;
    QStringList options;
    if(targets[i].dicom)
      options << "-f" << "dicom";

    // a new name: nothing is left
    Result result = run(tool("medioConvert"), QStringList(options) << cut << output);
    QVERIFY2(result.exitCode == 1, targets[i].name);
    QVERIFY2(result.error.contains("unable to read frame 3"), qPrintable(result.error));
    QCOMPARE(dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::Name), sources);

    // an existing target of the whole image
    result = run(tool("medioConvert"), QStringList(options) << full << output);
    QVERIFY2(result.exitCode == 0, qPrintable(result.error));
    const QMap<QString, QByteArray> existing = Local::contentOf(dir, names);
    QVERIFY(existing.isEmpty() == false);
    result = run(tool("medioConvert"), QStringList(options) << cut << output);
    QVERIFY2(result.exitCode == 1, targets[i].name);
    if(targets[i].kept)
    {
      QVERIFY2(Local::contentOf(dir, names) == existing, targets[i].name);
      if(QFileInfo(output).isDir())
        QVERIFY(QDir(output).removeRecursively());
      else
        QVERIFY(QFile::remove(output));
    }
    QVERIFY2(dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::Name) == sources, targets[i].name);
  }
}

// the output must not be a file of the input: the default output of an Interfile header
// .hv converted into ECAT7 would be its own data file .v
void TestMedioConvert::inputIsKept()
{
  if(m_data == false)
    QSKIP("no test data");

  QDir(m_tmp.path()).mkdir("kept");
  const QString header = m_tmp.filePath("kept/image.hv");
  const QString data = m_tmp.filePath("kept/image.v");
  QCOMPARE(run(tool("medioConvert"), QStringList() << sourceOf(Formats[0]) << header).exitCode, 0);
  QFile file(data);
  QVERIFY(file.open(QIODevice::ReadOnly));
  const QByteArray content = file.readAll();
  file.close();

  Result result = run(tool("interfile2ecat"), QStringList() << header);
  QCOMPARE(result.exitCode, 1);
  QVERIFY2(result.error.contains("is a file of the input"), qPrintable(result.error));
  result = run(tool("medioConvert"), QStringList() << "-f" << "nifti" << header << header);
  QCOMPARE(result.exitCode, 1);
  QVERIFY2(result.error.contains("is a file of the input"), qPrintable(result.error));

  QVERIFY(file.open(QIODevice::ReadOnly));
  QCOMPARE(file.readAll(), content);
  QCOMPARE(difference(sourceOf(Formats[0]), header, CMedIOData::Interfile), QString());
}

// without HDF5 support, HDF5 files are refused with a message saying so
void TestMedioConvert::withoutHdf5Support()
{
  if(CHDF5File::hasSupport())
    QSKIP("HDF5 support");
  if(m_data == false)
    QSKIP("no test data");

  const QString output = m_tmp.filePath("none.h5");
  Result result = run(tool("medioConvert"), QStringList() << sourceOf(Formats[0]) << output);
  QCOMPARE(result.exitCode, 1);
  QVERIFY2(result.error.contains("without HDF5 support"), qPrintable(result.error));
  QVERIFY(QFileInfo::exists(output) == false);

  // an HDF5 file (its signature) as input
  QFile file(output);
  QVERIFY(file.open(QIODevice::WriteOnly) && file.write(QByteArray("\x89HDF\r\n\x1a\n", 8) + QByteArray(504, '\0')) == 512);
  file.close();
  result = run(tool("medioConvert"), QStringList() << output << m_tmp.filePath("none.v"));
  QCOMPARE(result.exitCode, 1);
  QVERIFY2(result.error.contains("is an HDF5 file") && result.error.contains("without HDF5 support"), qPrintable(result.error));
  QVERIFY(QFileInfo::exists(m_tmp.filePath("none.v")) == false);
}

// Images with oblique voxel axes: converted as they are into the formats that store the
// affine, resampled for the others unless that is switched off.
//
// The image (see testsuite/matrix/testConversions.cpp): 4 x 3 x 2 voxels of 2 x 2.5 x 3 mm
// with the LPS positions  x = 1.6 i - 1.5 j - 3,  y = 1.2 i + 2 j - 2.5,  z = -3 k + 10.
// Resampled by hand: the centers of the voxels lie in x = -6..1.8 (7.8 mm: 4 steps of
// 2 mm), y = -2.5..5.1 (7.6 mm: 4 steps of 2.5 mm) and z = 7..10, which gives 5 x 5 x 2
// voxels around the same center (-2.1, 1.3, 8.5):  x = -6.1 + 2 a,  y = -3.7 + 2.5 b,
// z = 10 - 3 c. Its axes are 1.05 voxels off the patient axes; taken as the patient axes
// (a tolerance above that) the image keeps its center: x = -5.1 + 2 i, y = -1.2 + 2.5 j.
void TestMedioConvert::obliqueImages()
{
  QDir(m_tmp.path()).mkdir("oblique");
  const QDir dir(m_tmp.filePath("oblique"));

  // the image as NIfTI file with two frames and an attribute
  const double affine[3][4] = { { 1.6, -1.5, 0.0, -3.0 }, { 1.2, 2.0, 0.0, -2.5 }, { 0.0, 0.0, -3.0, 10.0 } };
  QByteArray data(24 * int(sizeof(float)), '\0');
  for(int i = 0; i < 24; i++)
    reinterpret_cast<float*>(data.data())[i] = float(i + 1);
  CMedIOVolume volume;
  QVERIFY(volume.setData(4, 3, 2, CMedIOVolume::Float32, data));
  volume.setAffine(affine);
  volume.setFrameDuration(20.0);
  const QString input = dir.filePath("oblique.nii");
  {
    CMedIOHeader* header = NULL;
    QVERIFY(CMedIOData::mainHeaderFromVolume(volume, CMedIOData::NIFTI, 2, header) && header != NULL);
    QScopedPointer<CMedIOHeader> mainHeader(header);
    QVERIFY(mainHeader->updateAttributes(QJsonObject{{"PatientWeight", 72.5}}));
    QScopedPointer<CMedIOData> out(CMedIODataFactory::createForWriting(input, CMedIOData::NIFTI));
    QVERIFY(out.isNull() == false && out->open(QIODevice::WriteOnly) && out->writeMainHeader(*mainHeader));
    QVERIFY(out->writeVolume(volume, 1));
    volume.setFrameStart(20.0);
    QVERIFY(out->writeVolume(volume, 2));
    out->close();
  }
  const QStringList inputOnly = QStringList() << "oblique.nii";

  // --no-resample: no conversion into the formats without rotation, with a message,
  // and no file
  struct Refused { const char* program; const char* output; const char* message; };
  const Refused refused[] = { { "medioConvert", "a.hv", "--no-resample" }, { "nifti2interfile", "a.hv", "--no-resample" },
                              { "medioConvert", "a.v", "resampling is switched off" },
                              { "nifti2philips", "a.img", "resampling is switched off" } };
  for(unsigned i = 0; i < sizeof(refused) / sizeof(refused[0]); i++)
  {
    const Result result = run(tool(refused[i].program), QStringList() << "--no-resample" << input << dir.filePath(refused[i].output));
    QCOMPARE(result.exitCode, 1);
    QVERIFY2(result.error.contains("oblique") && result.error.contains(refused[i].message), qPrintable(result.error));
    QCOMPARE(dir.entryList(QDir::Files), inputOnly);
  }
  // invalid values of the options
  Result result = run(tool("medioConvert"), QStringList() << "--resample=cubic" << input << dir.filePath("a.hv"));
  QCOMPARE(result.exitCode, 1);
  QVERIFY2(result.error.contains("linear or nearest"), qPrintable(result.error));
  result = run(tool("nifti2ecat"), QStringList() << "--oblique-tolerance=-1" << input << dir.filePath("a.v"));
  QCOMPARE(result.exitCode, 1);
  QVERIFY2(result.error.contains("number of voxels"), qPrintable(result.error));
  QCOMPARE(dir.entryList(QDir::Files), inputOnly);

  // the conversions into the formats without rotation resample the image (and say so),
  // with the programs named after the conversion as well; --resample also for NIfTI
  enum Geometry { Resampled, Centered, Kept };
  struct Case { const char* program; QStringList options; const char* output; CMedIOData::Format format; Geometry geometry; bool nearest; };
  const Case cases[] = {
    { "medioConvert", QStringList(), "b.v", CMedIOData::ECAT, Resampled, false },
    { "medioConvert", QStringList(), "b.img", CMedIOData::Philips, Resampled, false },
    { "medioConvert", QStringList(), "b.hv", CMedIOData::Interfile, Resampled, false },
    { "medioConvert", QStringList() << "--resample=nearest", "n.hv", CMedIOData::Interfile, Resampled, true },
    { "medioConvert", QStringList() << "--resample=nearest", "n.v", CMedIOData::ECAT, Resampled, true },
    { "nifti2ecat", QStringList(), "c.v", CMedIOData::ECAT, Resampled, false },
    { "nifti2philips", QStringList() << "--resample=nearest", "c.img", CMedIOData::Philips, Resampled, true },
    { "nifti2interfile", QStringList() << "--resample=linear", "c.hv", CMedIOData::Interfile, Resampled, false },
    // formats that store the affine take the image as it is, unless --resample asks for it
    { "medioConvert", QStringList(), "k.nii", CMedIOData::NIFTI, Kept, false },
    { "medioConvert", QStringList() << "--resample", "r.nii", CMedIOData::NIFTI, Resampled, false },
    // within the tolerance: the voxels of the image on the closest axes
    { "medioConvert", QStringList() << "--oblique-tolerance=1.1", "t.hv", CMedIOData::Interfile, Centered, false },
    { "nifti2ecat", QStringList() << "--oblique-tolerance=1.1", "t.v", CMedIOData::ECAT, Centered, false },
    { "medioConvert", QStringList() << "--no-resample" << "--oblique-tolerance=1.1", "f.img", CMedIOData::Philips, Centered, false },
    // (just below the deviation of 1.05 voxels)
    { "medioConvert", QStringList() << "--oblique-tolerance=1.0", "o.hv", CMedIOData::Interfile, Resampled, false }
  };
  const double grids[2][3][4] = { { { 2.0, 0.0, 0.0, -6.1 }, { 0.0, 2.5, 0.0, -3.7 }, { 0.0, 0.0, -3.0, 10.0 } },
                                  { { 2.0, 0.0, 0.0, -5.1 }, { 0.0, 2.5, 0.0, -1.2 }, { 0.0, 0.0, -3.0, 10.0 } } };
  for(unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
  {
    const Case& c = cases[i];
    const QString output = dir.filePath(c.output);
    result = run(tool(c.program), QStringList() << c.options << input << output);
    QVERIFY2(result.exitCode == 0, qPrintable(QString(c.output) + ": " + result.error));
    QVERIFY2(result.output.contains("is resampled onto the patient axes") == (c.geometry == Resampled), qPrintable(result.output));
    QVERIFY2(result.output.contains("nearest neighbour") == c.nearest, qPrintable(result.output));

    QScopedPointer<CMedIOData> written(openFile(output));
    QVERIFY2(written.isNull() == false, c.output);
    QCOMPARE(written->dataFormat(), c.format);
    QCOMPARE(written->frameNumbers().size(), 2);
    QJsonObject attributes;
    QVERIFY(written->readAttributes(attributes));
    QCOMPARE(attributes.value("PatientWeight").toDouble(), 72.5);
    if(c.geometry == Kept)
    {
      QCOMPARE(difference(input, output, c.format), QString());
      continue;
    }

    // what CMedIOVolume::resampleToPatientAxes() gives (its values are tested in
    // testMedIOVolume), or the voxels of the image
    CMedIOVolume expected;
    QScopedPointer<CMedIOData> source(openFile(input));
    QVERIFY(source.isNull() == false && source->readVolume(expected, 2));
    if(c.geometry == Resampled)
      QVERIFY(expected.resampleToPatientAxes(c.nearest ? CMedIOVolume::NearestNeighbor : CMedIOVolume::Trilinear));
    QVERIFY(expected.reorient("LPI"));
    // (NIfTI files are converted into ECAT7 and Philips files by CNIFTIConverter, which
    // stores 16 bit integers with a scale factor per frame)
    const bool integers16 = (c.format == CMedIOData::ECAT || c.format == CMedIOData::Philips);
    const double tolerance = integers16 ? 24.0 / 32767.0 : 1e-4;

    for(int f = 0; f < 2; f++)
    {
      CMedIOVolume w;
      QVERIFY(written->readVolume(w, written->frameNumbers().at(f)));
      QVERIFY2(w.hasObliqueAxes() == false, c.output);
      QVERIFY(w.reorient("LPI"));

      // the grid computed by hand (Philips files store no position within the planes)
      const int n = (c.geometry == Resampled) ? 5 : 4;
      QCOMPARE(w.dimension(0), n); QCOMPARE(w.dimension(1), n == 5 ? 5 : 3); QCOMPARE(w.dimension(2), 2);
      const double (*grid)[4] = grids[c.geometry == Resampled ? 0 : 1];
      for(int a = 0; a < 3; a++)
        for(int b = 0; b < 4; b++)
        {
          if(c.format == CMedIOData::Philips && b == 3 && a < 2)
            continue;
          QVERIFY2(std::fabs(w.affine(a, b) - grid[a][b]) < 1e-4, qPrintable(QString("%1: affine[%2][%3]").arg(c.output).arg(a).arg(b)));
        }

      bool integers = true;
      double sum = 0.0;
      for(qint64 k = 0; k < w.voxelCount(); k++)
      {
        QVERIFY2(std::fabs(w.value(k) - expected.value(k)) <= tolerance, qPrintable(QString("%1: voxel %2").arg(c.output).arg(k)));
        integers = integers && std::fabs(w.value(k) - std::floor(w.value(k) + 0.5)) <= tolerance;
        sum += w.value(k);
      }
      // the closest voxels have the values of the image, linear interpolation mixes them
      QCOMPARE(integers, c.nearest || c.geometry == Centered);
      QVERIFY(sum > 0.0);
      QVERIFY(std::fabs(w.frameStart() - 20.0 * f) < 1e-3 && std::fabs(w.frameDuration() - 20.0) < 1e-3);
    }
  }

  // through HDF5: the affine is kept, and resampled from there
  if(CHDF5File::hasSupport())
  {
    const QString hdf5 = dir.filePath("d.h5");
    result = run(tool("medioConvert"), QStringList() << input << hdf5);
    QVERIFY2(result.exitCode == 0, qPrintable(result.error));
    QVERIFY(result.output.contains("resampled") == false);
    QCOMPARE(difference(input, hdf5, CMedIOData::HDF5), QString());
    const QString nifti = dir.filePath("d.nii");
    result = run(tool("hdf52nifti"), QStringList() << hdf5 << nifti);
    QVERIFY2(result.exitCode == 0, qPrintable(result.error));
    QCOMPARE(difference(input, nifti, CMedIOData::NIFTI), QString());
    result = run(tool("hdf52ecat"), QStringList() << hdf5 << dir.filePath("d.v"));
    QVERIFY2(result.exitCode == 0, qPrintable(result.error));
    QVERIFY(result.output.contains("is resampled onto the patient axes"));
    QCOMPARE(difference(dir.filePath("b.hv"), dir.filePath("d.v"), CMedIOData::ECAT), QString());
    result = run(tool("hdf52ecat"), QStringList() << "--no-resample" << hdf5 << dir.filePath("e.v"));
    QCOMPARE(result.exitCode, 1);
    QVERIFY(QFileInfo::exists(dir.filePath("e.v")) == false);
  }

  // images without oblique axes are not changed by the options: the same files
  if(m_data)
  {
    const QString plain = dir.filePath("plain.hv");
    QCOMPARE(run(tool("medioConvert"), QStringList() << sourceOf(Formats[0]) << plain).exitCode, 0);
    QVERIFY(content(dir.filePath("plain.v")).isEmpty() == false);
    foreach(const QString& option, QStringList() << "--resample" << "--resample=nearest" << "--no-resample" << "--oblique-tolerance=0")
    {
      const QString other = dir.filePath("option.hv");
      result = run(tool("medioConvert"), QStringList() << option << sourceOf(Formats[0]) << other);
      QVERIFY2(result.exitCode == 0, qPrintable(option + ": " + result.error));
      QVERIFY(result.output.contains("resampled") == false);
      QCOMPARE(content(dir.filePath("option.v")), content(dir.filePath("plain.v")));
      QCOMPARE(content(other), content(plain).replace("plain", "option"));
    }
  }
}

// DICOM series as sources: the directory of a series, or one of its files, into every
// other format that is written
void TestMedioConvert::dicomSeries_data()
{
  QTest::addColumn<int>("target");

  for(int t = 0; t < FormatCount; t++)
    QTest::newRow(qPrintable(QString("dicom -> %1").arg(Formats[t].name))) << t;
}

void TestMedioConvert::dicomSeries()
{
  QFETCH(int, target);
  const QString series = medioTestDataDir() + "/dicom/pet-dynamic";
  if(QFileInfo(series).isDir() == false)
    QSKIP("no test data");
  const Format& t = Formats[target];
  const QString alias = QString("dicom2") + t.name;
  if(t.format == CMedIOData::HDF5 && CHDF5File::hasSupport() == false)
  {
    QVERIFY(QFileInfo::exists(tool(alias)) == false);
    QSKIP("no HDF5 support");
  }

  const QString output = m_tmp.filePath(alias + t.extension);
  Result result = run(tool(alias), QStringList() << series << output);
  QVERIFY2(result.exitCode == 0, qPrintable(result.error));
  QVERIFY(result.output.contains(" -> "));
  QCOMPARE(difference(series, output, t.format), QString());

  // medioConvert, with a file of the series
  const QStringList files = QDir(series).entryList(QDir::Files, QDir::Name);
  QVERIFY(files.size() > 1);
  const QString general = m_tmp.filePath(alias + "-general" + t.extension);
  result = run(tool("medioConvert"), QStringList() << QDir(series).filePath(files.at(files.size() / 2)) << general);
  QVERIFY2(result.exitCode == 0, qPrintable(result.error));
  QCOMPARE(difference(series, general, t.format), QString());
  if(t.format != CMedIOData::HDF5 && t.format != CMedIOData::Interfile)   // these store a time or the file name
    QCOMPARE(content(general), content(output));

  // the files of the series are as they were
  QCOMPARE(QDir(series).entryList(QDir::Files, QDir::Name), files);
}

void TestMedioConvert::dicomSeriesErrors()
{
  const QString series = medioTestDataDir() + "/dicom/pet-bladder-static";
  const QString other = medioTestDataDir() + "/dicom/pet-dynamic";
  if(m_data == false || QFileInfo(series).isDir() == false || QFileInfo(other).isDir() == false)
    QSKIP("no test data");

  const Result help = run(tool("dicom2nifti"), QStringList() << "--help");
  QCOMPARE(help.exitCode, 0);
  QVERIFY(help.output.contains("format dicom into the format nifti"));
  QVERIFY(help.output.contains("directory of a DICOM series"));
  QVERIFY(run(tool("medioConvert"), QStringList() << "--help").output.contains("DICOM"));

  // the default output is named after the directory, with or without a separator at its
  // end, or after the file given
  QVERIFY(QDir(m_tmp.path()).mkpath("dicom/series"));
  const QDir copy(m_tmp.filePath("dicom/series"));
  const QStringList files = QDir(series).entryList(QDir::Files, QDir::Name);
  QVERIFY(files.size() > 1);
  foreach(const QString& file, files)
    QVERIFY(QFile::copy(QDir(series).filePath(file), copy.filePath(file)));
  Result result = run(tool("dicom2nifti"), QStringList() << copy.path() + "/");
  QVERIFY2(result.exitCode == 0, qPrintable(result.error));
  QVERIFY(QFileInfo::exists(m_tmp.filePath("dicom/series.nii")));
  QCOMPARE(difference(series, m_tmp.filePath("dicom/series.nii"), CMedIOData::NIFTI), QString());
  result = run(tool("dicom2ecat"), QStringList() << copy.path());
  QVERIFY2(result.exitCode == 0, qPrintable(result.error));
  QCOMPARE(difference(series, m_tmp.filePath("dicom/series.v"), CMedIOData::ECAT), QString());
  QCOMPARE(copy.entryList(QDir::Files, QDir::Name), files);

  // other files in the directory of a series are not taken for its images: the output of
  // a file of the series is written next to it
  result = run(tool("dicom2interfile"), QStringList() << copy.filePath(files.first()));
  QVERIFY2(result.exitCode == 0, qPrintable(result.error));
  const QString header = copy.filePath(QFileInfo(files.first()).completeBaseName() + ".hv");
  QVERIFY2(QFileInfo::exists(header), qPrintable(header));
  QCOMPARE(difference(series, header, CMedIOData::Interfile), QString());
  QCOMPARE(difference(copy.path(), header, CMedIOData::Interfile), QString());

  // a directory with two series, and files that are no series
  QVERIFY(QDir(m_tmp.path()).mkpath("dicom/two"));
  const QDir two(m_tmp.filePath("dicom/two"));
  QVERIFY(QFile::copy(QDir(series).filePath(files.first()), two.filePath("a.dcm")));
  QVERIFY(QFile::copy(QDir(other).filePath(QDir(other).entryList(QDir::Files, QDir::Name).first()), two.filePath("b.dcm")));
  QVERIFY(QDir(m_tmp.path()).mkpath("dicom/out"));
  const QDir out(m_tmp.filePath("dicom/out"));

  struct Case { const char* program; QStringList arguments; const char* message; };
  const Case cases[] = {
    { "medioConvert", QStringList() << two.path() << out.filePath("a.nii"), "is a DICOM series" },
    { "medioConvert", QStringList() << two.path() << out.filePath("a.nii"), "holds 2 series" },
    { "dicom2ecat", QStringList() << two.path() << out.filePath("a.v"), "holds 2 series" },
    { "dicom2nifti", QStringList() << sourceOf(Formats[0]) << out.filePath("a.nii"), "is no dicom file (it is a ecat file)" },
    { "ecat2nifti", QStringList() << copy.path() << out.filePath("a.nii"), "" },
    { "nifti2ecat", QStringList() << copy.path() << out.filePath("a.v"), "" },
    { "dicom2nifti", QStringList() << out.path(), "is no dicom file" },
    { "dicom2nifti", QStringList() << m_tmp.filePath("dicom/missing"), "does not exist" },
    // the output must not be a file of the series
    { "medioConvert", QStringList() << "-f" << "nifti" << copy.path() << copy.filePath(files.last()), "is a file of the input" }
  };
  for(unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
  {
    const Result failed = run(tool(cases[i].program), cases[i].arguments);
    QVERIFY2(failed.exitCode == 1, qPrintable(cases[i].arguments.join(' ')));
    QVERIFY2(failed.error.contains(cases[i].message), qPrintable(failed.error));
  }
  QVERIFY(out.entryList(QDir::Files).isEmpty());
  QCOMPARE(content(copy.filePath(files.last())), content(QDir(series).filePath(files.last())));

  // series with compressed pixel data (RLE Lossless, JPEG Lossless) are converted like the
  // others; a frame that cannot be decoded leaves no output behind
  const QString compressed = QString(MEDIO_DICOM_FIXTURE_DIR) + "/series";
  result = run(tool("dicom2nifti"), QStringList() << compressed + "/rle" << out.filePath("rle.nii"));
  QVERIFY2(result.exitCode == 0, qPrintable(result.error));
  QCOMPARE(difference(compressed + "/rle", out.filePath("rle.nii"), CMedIOData::NIFTI), QString());
  result = run(tool("dicom2ecat"), QStringList() << compressed + "/jpeg-lossless-frames/b.dcm" << out.filePath("jpeg.v"));
  QVERIFY2(result.exitCode == 0, qPrintable(result.error));
  QCOMPARE(difference(compressed + "/jpeg-lossless-frames", out.filePath("jpeg.v"), CMedIOData::ECAT), QString());
  QVERIFY(QFile::remove(out.filePath("rle.nii")) && QFile::remove(out.filePath("jpeg.v")));

  QVERIFY(QDir(m_tmp.path()).mkpath("dicom/damaged"));
  const QDir damaged(m_tmp.filePath("dicom/damaged"));
  foreach(const QString& name, QDir(compressed + "/jpeg-lossless").entryList(QDir::Files))
    QVERIFY(QFile::copy(compressed + "/jpeg-lossless/" + name, damaged.filePath(name)));
  QFile image(damaged.filePath("mr2.dcm"));
  QVERIFY(image.open(QIODevice::ReadWrite));
  QByteArray bytes = image.readAll();
  const int scan = bytes.indexOf(QByteArray::fromHex("ffda0008"));
  QVERIFY(scan > 0 && scan + 20 < bytes.size());
  // (the scan of the JPEG image ends after a few bytes)
  bytes.replace(scan + 14, 2, QByteArray::fromHex("ffd9"));
  QVERIFY(image.seek(0) && image.write(bytes) == bytes.size());
  image.close();
  const char* const targets[] = { "a.nii", "a.v", "a.hv", "a.h5" };
  for(unsigned i = 0; i < sizeof(targets) / sizeof(targets[0]); i++)
  {
    const Result failed = run(tool("medioConvert"), QStringList() << damaged.path() << out.filePath(targets[i]));
    QVERIFY2(failed.exitCode == 1, targets[i]);
    QVERIFY2(out.entryList(QDir::Files).isEmpty(), targets[i]);
  }
  QVERIFY(run(tool("medioConvert"), QStringList() << "-f" << "dicom" << compressed + "/rle" << out.filePath("series")).exitCode == 0);
  QCOMPARE(QDir(out.filePath("series")).entryList(QDir::Files).size(), 3);
  QVERIFY(QDir(out.filePath("series")).removeRecursively());
}

// A medium with a DICOMDIR as source: the series of the files the DICOMDIR refers to. And
// the series whose values or frames are special: counts with the private factors of
// Philips, a gated series.
void TestMedioConvert::dicomMedium()
{
  const QString fixtures = QString(MEDIO_DICOM_FIXTURE_DIR) + "/series";
  const QString medium = fixtures + "/media";
  QVERIFY(QDir(m_tmp.path()).mkpath("medium/out"));
  const QDir out(m_tmp.filePath("medium/out"));

  // two series: one of them has to be chosen with one of its files
  foreach(const QString& source, QStringList() << medium << medium + "/DICOMDIR")
  {
    const Result failed = run(tool("dicom2nifti"), QStringList() << source << out.filePath("a.nii"));
    QCOMPARE(failed.exitCode, 1);
    QVERIFY2(failed.error.contains("holds 2 series"), qPrintable(failed.error));
  }
  QVERIFY(out.entryList(QDir::Files).isEmpty());
  const QString mr = medium + "/PT000000/ST000000/SE000001";
  Result result = run(tool("dicom2nifti"), QStringList() << mr + "/IM000002" << out.filePath("mr.nii"));
  QVERIFY2(result.exitCode == 0, qPrintable(result.error));
  QCOMPARE(difference(mr, out.filePath("mr.nii"), CMedIOData::NIFTI), QString());

  // a medium with one series: the copy of the directory of the first series with the
  // DICOMDIR, the records of the other series of which are not in use any more (their
  // Record In-use Flag (0004,1410), which is in front of the Referenced File ID)
  const QString pet = "PT000000/ST000000/SE000000";
  QVERIFY(QDir(m_tmp.path()).mkpath("medium/copy/" + pet));
  const QDir copy(m_tmp.filePath("medium/copy"));
  foreach(const QString& name, QDir(medium + "/" + pet).entryList(QDir::Files))
    QVERIFY(QFile::copy(medium + "/" + pet + "/" + name, copy.filePath(pet + "/" + name)));
  QByteArray bytes = content(medium + "/DICOMDIR");
  const QByteArray inUse = QByteArray::fromHex("0400101455530200ffff");
  int disabled = 0;
  for(int at = bytes.indexOf("SE000001"); at >= 0; at = bytes.indexOf("SE000001", at + 8))
  {
    const int flag = bytes.lastIndexOf(inUse, at);
    QVERIFY(flag > 0);
    bytes[flag + 8] = '\0';
    bytes[flag + 9] = '\0';
    disabled++;
  }
  QCOMPARE(disabled, 4);
  QFile dicomdir(copy.filePath("DICOMDIR"));
  QVERIFY(dicomdir.open(QIODevice::WriteOnly) && dicomdir.write(bytes) == bytes.size());
  dicomdir.close();

  result = run(tool("dicom2nifti"), QStringList() << copy.filePath("DICOMDIR") << out.filePath("pet.nii"));
  QVERIFY2(result.exitCode == 0, qPrintable(result.error));
  QCOMPARE(difference(medium + "/" + pet, out.filePath("pet.nii"), CMedIOData::NIFTI), QString());
  result = run(tool("dicom2ecat"), QStringList() << copy.path() << out.filePath("pet.v"));
  QVERIFY2(result.exitCode == 0, qPrintable(result.error));
  QCOMPARE(difference(copy.filePath("DICOMDIR"), out.filePath("pet.v"), CMedIOData::ECAT), QString());
  // (the files of the medium are no target)
  const Result input = run(tool("medioConvert"), QStringList() << "-f" << "nifti" << copy.path() << copy.filePath(pet + "/IM000000"));
  QCOMPARE(input.exitCode, 1);
  QVERIFY2(input.error.contains("is a file of the input"), qPrintable(input.error));
  QCOMPARE(content(copy.filePath(pet + "/IM000000")), content(medium + "/" + pet + "/IM000000"));

  // a file of the medium is missing: nothing is converted
  QVERIFY(QFile::remove(copy.filePath(pet + "/IM000003")));
  QVERIFY(QFile::remove(out.filePath("pet.nii")) && QFile::remove(out.filePath("pet.v")) && QFile::remove(out.filePath("mr.nii")));
  const Result missing = run(tool("dicom2nifti"), QStringList() << copy.filePath("DICOMDIR") << out.filePath("pet.nii"));
  QCOMPARE(missing.exitCode, 1);
  QVERIFY2(missing.error.contains("refers to 1 files that do not exist"), qPrintable(missing.error));
  QVERIFY(out.entryList(QDir::Files).isEmpty());

  // counts of Philips, a gated series
  result = run(tool("dicom2nifti"), QStringList() << fixtures + "/pet-philips" << out.filePath("philips.nii"));
  QVERIFY2(result.exitCode == 0, qPrintable(result.error));
  QCOMPARE(difference(fixtures + "/pet-philips", out.filePath("philips.nii"), CMedIOData::NIFTI), QString());
  result = run(tool("medioConvert"), QStringList() << "-f" << "dicom" << fixtures + "/pet-gated" << out.filePath("gated"));
  QVERIFY2(result.exitCode == 0, qPrintable(result.error));
  QCOMPARE(QDir(out.filePath("gated")).entryList(QDir::Files).size(), 9);
  QCOMPARE(difference(fixtures + "/pet-gated", out.filePath("gated"), CMedIOData::DICOM), QString());
}

// DICOM series as target: every format into a series of PET images, with the program
// named after the conversion and with medioConvert --format dicom (a series is not known
// by the name of its directory)
void TestMedioConvert::dicomTarget_data()
{
  QTest::addColumn<int>("source");

  for(int s = 0; s < FormatCount; s++)
    QTest::newRow(qPrintable(QString("%1 -> dicom").arg(Formats[s].name))) << s;
}

void TestMedioConvert::dicomTarget()
{
  QFETCH(int, source);
  if(m_data == false)
    QSKIP("no test data");
  const Format& s = Formats[source];
  const QString alias = QString(s.name) + "2dicom";
  if(s.format == CMedIOData::HDF5 && CHDF5File::hasSupport() == false)
  {
    QVERIFY(QFileInfo::exists(tool(alias)) == false);
    QSKIP("no HDF5 support");
  }

  const QString input = sourceOf(s);
  const QString output = m_tmp.filePath(alias);
  Result result = run(tool(alias), QStringList() << input << output);
  QVERIFY2(result.exitCode == 0, qPrintable(result.error));
  QVERIFY(result.output.contains(" -> "));
  QVERIFY(QFileInfo(output).isDir());
  QCOMPARE(difference(input, output, CMedIOData::DICOM), QString());

  const QString general = m_tmp.filePath(alias + "-general");
  result = run(tool("medioConvert"), QStringList() << "--format" << "dicom" << input << general);
  QVERIFY2(result.exitCode == 0, qPrintable(result.error));
  QCOMPARE(difference(input, general, CMedIOData::DICOM), QString());

  // the same images in files of the same names, as a series of its own
  const QStringList files = QDir(output).entryList(QDir::Files, QDir::Name);
  QVERIFY(files.size() > 1 && files.first() == "IM000001.dcm");
  QCOMPARE(QDir(general).entryList(QDir::Files, QDir::Name), files);
  QCOMPARE(QDir(output).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).size(), files.size());
  QScopedPointer<CMedIOData> first(openFile(output));
  QScopedPointer<CMedIOData> second(openFile(general));
  QVERIFY(first.isNull() == false && second.isNull() == false);
  QJsonObject a, b;
  QVERIFY(first->readAttributes(a) && second->readAttributes(b));
  QVERIFY(a.value("SeriesInstanceUID").toString().isEmpty() == false);
  QVERIFY(a.value("SeriesInstanceUID") != b.value("SeriesInstanceUID"));

  // the series converted back has the frames of the source
  if(s.format != CMedIOData::HDF5 || CHDF5File::hasSupport())
  {
    const QString back = m_tmp.filePath(alias + "-back" + s.extension);
    result = run(tool(QString("dicom2") + s.name), QStringList() << output << back);
    QVERIFY2(result.exitCode == 0, qPrintable(result.error));
    QCOMPARE(difference(output, back, s.format), QString());
  }

  // An output with the extension .dcm is one file with all images as its frames (a
  // multi-frame image), also without --format: the same frames as the series, in a file
  // that is replaced by the next conversion
  const QString image = m_tmp.filePath(alias + ".dcm");
  result = run(tool(alias), QStringList() << input << image);
  QVERIFY2(result.exitCode == 0, qPrintable(result.error));
  QVERIFY(QFileInfo(image).isFile());
  QCOMPARE(difference(input, image, CMedIOData::DICOM), QString());
  QCOMPARE(difference(output, image, CMedIOData::DICOM), QString());
  QScopedPointer<CMedIOData> multiFrame(openFile(image));
  QVERIFY(multiFrame.isNull() == false);
  QCOMPARE(multiFrame->fileNames().size(), 1);
  QVERIFY(multiFrame->readAttributes(b));
  QCOMPARE(b.value("DICOM").toObject().value("SOPClassUID").toString(), QString("1.2.840.10008.5.1.4.1.1.128.1"));
  const QString firstUID = b.value("SeriesInstanceUID").toString();
  multiFrame.reset();
  result = run(tool("medioConvert"), QStringList() << input << image);
  QVERIFY2(result.exitCode == 0, qPrintable(result.error));
  multiFrame.reset(openFile(image));
  QVERIFY(multiFrame.isNull() == false && multiFrame->readAttributes(b));
  QVERIFY(b.value("SeriesInstanceUID").toString() != firstUID);
  multiFrame.reset();
  if(s.format != CMedIOData::HDF5 || CHDF5File::hasSupport())
  {
    const QString back = m_tmp.filePath(alias + "-image-back" + s.extension);
    result = run(tool(QString("dicom2") + s.name), QStringList() << image << back);
    QVERIFY2(result.exitCode == 0, qPrintable(result.error));
    QCOMPARE(difference(image, back, s.format), QString());
  }
  // (no other files next to it)
  QCOMPARE(QDir(m_tmp.path()).entryList(QStringList() << alias + ".dcm*", QDir::AllEntries | QDir::NoDotAndDotDot),
           QStringList() << alias + ".dcm");
}

// the transfer syntax of a DICOM file: the value of the element (0002,0010) of its meta
// information, which is written with explicit value representations in little endian
static QString transferSyntaxOf(const QString& fileName)
{
  QFile file(fileName);
  if(file.open(QIODevice::ReadOnly) == false)
    return QString();
  const QByteArray head = file.read(2048);
  const int at = head.indexOf(QByteArray("\x02\x00\x10\x00UI", 6), 132);
  if(head.mid(128, 4) != "DICM" || at < 0 || at + 8 > head.size())
    return QString();
  const int length = quint8(head.at(at + 6)) + 256 * quint8(head.at(at + 7));
  QByteArray uid = head.mid(at + 8, length);
  while(uid.endsWith('\0'))
    uid.chop(1);
  return QString::fromLatin1(uid);
}

// The option --compress (or --compress=rle): the pixel data of the images of a series and
// of a multi-frame image is written with RLE Lossless, which changes no value. It is an
// option of DICOM files only.
void TestMedioConvert::dicomCompression()
{
  if(m_data == false)
    QSKIP("no test data");

  const Result help = run(tool("medioConvert"), QStringList() << "--help");
  QCOMPARE(help.exitCode, 0);
  QVERIFY(help.output.contains("--compress"));
  const Result aliasHelp = run(tool("ecat2dicom"), QStringList() << "--help");
  QCOMPARE(aliasHelp.exitCode, 0);
  QVERIFY2(aliasHelp.output.contains("[--compress]"), qPrintable(aliasHelp.output));
  QVERIFY(run(tool("ecat2nifti"), QStringList() << "--help").output.contains("--compress") == false);

  QVERIFY(QDir(m_tmp.path()).mkpath("dicom-compress"));
  const QDir dir(m_tmp.filePath("dicom-compress"));
  const QString input = sourceOf(Formats[0]);

  // a series: the files of the series without compression, each in the other transfer syntax
  Result result = run(tool("ecat2dicom"), QStringList() << input << dir.filePath("plain"));
  QVERIFY2(result.exitCode == 0, qPrintable(result.error));
  result = run(tool("ecat2dicom"), QStringList() << "--compress" << input << dir.filePath("rle"));
  QVERIFY2(result.exitCode == 0, qPrintable(result.error));
  const QStringList files = QDir(dir.filePath("plain")).entryList(QDir::Files, QDir::Name);
  QVERIFY(files.size() > 1);
  QCOMPARE(QDir(dir.filePath("rle")).entryList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::Name), files);
  qint64 plainSize = 0, rleSize = 0;
  foreach(const QString& name, files)
  {
    QCOMPARE(transferSyntaxOf(dir.filePath("plain/" + name)), QString("1.2.840.10008.1.2.1"));
    QCOMPARE(transferSyntaxOf(dir.filePath("rle/" + name)), QString("1.2.840.10008.1.2.5"));
    plainSize += QFileInfo(dir.filePath("plain/" + name)).size();
    rleSize += QFileInfo(dir.filePath("rle/" + name)).size();
  }
  // (the images of the dataset have a background of equal values)
  QVERIFY2(rleSize < plainSize, qPrintable(QString("%1 and %2 bytes").arg(rleSize).arg(plainSize)));
  QCOMPARE(difference(input, dir.filePath("rle"), CMedIOData::DICOM), QString());
  QCOMPARE(difference(dir.filePath("plain"), dir.filePath("rle"), CMedIOData::DICOM), QString());

  // a multi-frame image, with the general name of the tool, the name of the compression
  // and the option behind the files
  result = run(tool("medioConvert"), QStringList() << input << dir.filePath("plain.dcm"));
  QVERIFY2(result.exitCode == 0, qPrintable(result.error));
  result = run(tool("medioConvert"), QStringList() << input << dir.filePath("rle.dcm") << "--compress=RLE");
  QVERIFY2(result.exitCode == 0, qPrintable(result.error));
  QCOMPARE(transferSyntaxOf(dir.filePath("plain.dcm")), QString("1.2.840.10008.1.2.1"));
  QCOMPARE(transferSyntaxOf(dir.filePath("rle.dcm")), QString("1.2.840.10008.1.2.5"));
  QVERIFY(QFileInfo(dir.filePath("rle.dcm")).size() < QFileInfo(dir.filePath("plain.dcm")).size());
  QCOMPARE(difference(input, dir.filePath("rle.dcm"), CMedIOData::DICOM), QString());
  QCOMPARE(difference(dir.filePath("rle"), dir.filePath("rle.dcm"), CMedIOData::DICOM), QString());

  // a compressed series is read and written again, with and without compression
  result = run(tool("medioConvert"), QStringList() << "-f" << "dicom" << "--compress" << dir.filePath("rle") << dir.filePath("again"));
  QVERIFY2(result.exitCode == 0, qPrintable(result.error));
  QCOMPARE(transferSyntaxOf(dir.filePath("again/" + files.first())), QString("1.2.840.10008.1.2.5"));
  QCOMPARE(difference(dir.filePath("rle"), dir.filePath("again"), CMedIOData::DICOM), QString());
  result = run(tool("dicom2nifti"), QStringList() << dir.filePath("rle.dcm") << dir.filePath("back.nii"));
  QVERIFY2(result.exitCode == 0, qPrintable(result.error));
  QCOMPARE(difference(dir.filePath("rle.dcm"), dir.filePath("back.nii"), CMedIOData::NIFTI), QString());
  QCOMPARE(difference(dir.filePath("plain.dcm"), dir.filePath("back.nii"), CMedIOData::NIFTI), QString());

  // errors: other compressions, and files that are no DICOM files; nothing is written
  const QStringList before = dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::Name);
  const struct { const char* name; QStringList arguments; const char* message; } cases[] = {
    { "ecat2dicom", QStringList() << "--compress=jpeg" << input << dir.filePath("jpeg"), "'jpeg' is no compression of DICOM files (rle)" },
    { "medioConvert", QStringList() << "--compress=" << input << dir.filePath("none.dcm"), "is no compression of DICOM files (rle)" },
    { "ecat2interfile", QStringList() << "--compress" << input << dir.filePath("image.hv"), "the option --compress is for DICOM series and multi-frame images only" },
    // (the conversions into NIfTI have the options of their own)
    { "ecat2nifti", QStringList() << "--compress" << input << dir.filePath("image.nii"), "unknown option --compress" },
    { "medioConvert", QStringList() << "--compress" << input << dir.filePath("image.v"), "the option --compress is for DICOM series and multi-frame images only" },
    { "medioConvert", QStringList() << "-f" << "nifti" << "--compress=rle" << input << dir.filePath("image.dcm"), "the option --compress is for DICOM series and multi-frame images only" },
  };
  for(unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
  {
    result = run(tool(cases[i].name), cases[i].arguments);
    QVERIFY2(result.exitCode == 1, qPrintable(cases[i].arguments.join(" ")));
    QVERIFY2(result.error.contains(cases[i].message), qPrintable(result.error));
  }
  QCOMPARE(dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::Name), before);
}

// the directory of a new series: named after the input by default, and an existing one
// is only replaced if it is empty or holds nothing but the images of a DICOM series
void TestMedioConvert::dicomTargetDirectory()
{
  if(m_data == false)
    QSKIP("no test data");

  const Result help = run(tool("ecat2dicom"), QStringList() << "--help");
  QCOMPARE(help.exitCode, 0);
  QVERIFY(help.output.contains("format ecat into the format dicom"));
  QVERIFY(help.output.contains("directory of the new series"));
  QVERIFY(run(tool("medioConvert"), QStringList() << "--help").output.contains("hdf5 or dicom"));

  QVERIFY(QDir(m_tmp.path()).mkpath("dicom-target"));
  const QDir dir(m_tmp.filePath("dicom-target"));
  const QString input = dir.filePath("image.v");
  QVERIFY(QFile::copy(sourceOf(Formats[0]), input));

  // the default: the name of the input with the extension .dicom
  Result result = run(tool("ecat2dicom"), QStringList() << input);
  QVERIFY2(result.exitCode == 0, qPrintable(result.error));
  const QString series = dir.filePath("image.dicom");
  QVERIFY(QFileInfo(series).isDir());
  QCOMPARE(difference(input, series, CMedIOData::DICOM), QString());
  const QStringList files = QDir(series).entryList(QDir::Files, QDir::Name);

  // an existing series is replaced: by the images of the static dataset
  const QString other = medioTestDataDir() + "/ecat/pet-static.v";
  QVERIFY(QFileInfo::exists(other));
  result = run(tool("medioConvert"), QStringList() << "-f" << "dicom" << other << series);
  QVERIFY2(result.exitCode == 0, qPrintable(result.error));
  QCOMPARE(difference(other, series, CMedIOData::DICOM), QString());
  QVERIFY(QDir(series).entryList(QDir::Files, QDir::Name).size() < files.size());
  // (nothing else is left next to it)
  QCOMPARE(dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::Name), QStringList() << "image.dicom" << "image.v");

  // an empty directory is taken
  QVERIFY(dir.mkdir("empty"));
  result = run(tool("ecat2dicom"), QStringList() << input << dir.filePath("empty"));
  QVERIFY2(result.exitCode == 0, qPrintable(result.error));
  QCOMPARE(QDir(dir.filePath("empty")).entryList(QDir::Files, QDir::Name), files);

  // a directory with other files, a file and a directory that cannot be created are not
  QVERIFY(dir.mkdir("notes"));
  QFile note(dir.filePath("notes/readme.txt"));
  QVERIFY(note.open(QIODevice::WriteOnly) && note.write("text") == 4);
  note.close();
  QFile mixed(dir.filePath("empty/readme.txt"));
  QVERIFY(mixed.open(QIODevice::WriteOnly) && mixed.write("text") == 4);
  mixed.close();
  const QStringList refused = QStringList() << dir.filePath("notes") << dir.filePath("empty") << input
                                            << dir.filePath("notes/readme.txt") << dir.filePath("missing/series");
  foreach(const QString& output, refused)
  {
    result = run(tool("medioConvert"), QStringList() << "-f" << "dicom" << other << output);
    QVERIFY2(result.exitCode == 1, qPrintable(output));
    QVERIFY2(result.error.contains("unable to create"), qPrintable(result.error));
  }
  QCOMPARE(QDir(dir.filePath("notes")).entryList(QDir::AllEntries | QDir::NoDotAndDotDot), QStringList() << "readme.txt");
  QCOMPARE(QDir(dir.filePath("empty")).entryList(QDir::Files, QDir::Name), QStringList(files) << "readme.txt");
  QCOMPARE(content(input), content(sourceOf(Formats[0])));
  QCOMPARE(dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::Name),
           QStringList() << "empty" << "image.dicom" << "image.v" << "notes");
}

// what is not written as DICOM series: images of another modality than PT, CT and MR,
// and a series into the directory of its source
void TestMedioConvert::dicomTargetErrors()
{
  const QString fixtures = QString(MEDIO_DICOM_FIXTURE_DIR) + "/series";
  QVERIFY(QDir(m_tmp.path()).mkpath("dicom-errors"));
  const QDir dir(m_tmp.filePath("dicom-errors"));

  // images without a modality of their own (OT), NM and RT Dose images
  struct Case { const char* series; const char* modality; };
  const Case cases[] = { { "single-slice", "OT" }, { "nm-tomo", "NM" }, { "rt-dose", "RTDOSE" } };
  for(unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
  {
    const Result result = run(tool("medioConvert"), QStringList() << "-f" << "dicom" << fixtures + "/" + cases[i].series
                                                                   << dir.filePath(cases[i].series));
    QVERIFY2(result.exitCode == 1, cases[i].series);
    QVERIFY2(result.error.contains(QString("images of the modality %1 cannot be written yet").arg(cases[i].modality)),
             qPrintable(result.error));
    QVERIFY2(result.error.contains("only PET, CT and MR images"), qPrintable(result.error));
  }
  QVERIFY(dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty());

  // CT and MR series are written as series of their images and as multi-frame image,
  // with the frames of the source
  QVERIFY(QDir(m_tmp.path()).mkpath("dicom-ct-mr"));
  const QDir written(m_tmp.filePath("dicom-ct-mr"));
  foreach(const QString& series, QStringList() << "ct-tilted" << "mr-temporal" << "enhanced-mr")
  {
    const Result result = run(tool("medioConvert"), QStringList() << "-f" << "dicom" << fixtures + "/" + series
                                                                   << written.filePath(series));
    QVERIFY2(result.exitCode == 0, qPrintable(series + ": " + result.error));
    QCOMPARE(difference(fixtures + "/" + series, written.filePath(series), CMedIOData::DICOM), QString());

    const Result image = run(tool("medioConvert"), QStringList() << fixtures + "/" + series << written.filePath(series + ".dcm"));
    QVERIFY2(image.exitCode == 0, qPrintable(series + ".dcm: " + image.error));
    QVERIFY(QFileInfo(written.filePath(series + ".dcm")).isFile());
    QCOMPARE(difference(fixtures + "/" + series, written.filePath(series + ".dcm"), CMedIOData::DICOM), QString());
  }

  // a series of PET images is written as a new series (with medioConvert: there is no
  // program dicom2dicom), but not into its own directory
  QVERIFY(QFileInfo::exists(tool("dicom2dicom")) == false);
  const QString pet = fixtures + "/pet-oblique";
  QVERIFY(QDir(m_tmp.path()).mkpath("dicom-errors/pet"));
  const QDir copy(dir.filePath("pet"));
  const QStringList files = QDir(pet).entryList(QDir::Files, QDir::Name);
  QVERIFY(files.size() > 1);
  foreach(const QString& file, files)
    QVERIFY(QFile::copy(QDir(pet).filePath(file), copy.filePath(file)));

  Result result = run(tool("medioConvert"), QStringList() << "-f" << "dicom" << copy.path() << dir.filePath("new"));
  QVERIFY2(result.exitCode == 0, qPrintable(result.error));
  QCOMPARE(difference(pet, dir.filePath("new"), CMedIOData::DICOM), QString());

  foreach(const QString& input, QStringList() << copy.path() << copy.filePath(files.first()))
  {
    result = run(tool("medioConvert"), QStringList() << "-f" << "dicom" << input << copy.path());
    QVERIFY2(result.exitCode == 1, qPrintable(input));
    QVERIFY2(result.error.contains("is the directory of the input"), qPrintable(result.error));
  }
  QCOMPARE(copy.entryList(QDir::Files, QDir::Name), files);
  foreach(const QString& file, files)
    QCOMPARE(content(copy.filePath(file)), content(QDir(pet).filePath(file)));
  QCOMPARE(dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::Name), QStringList() << "new" << "pet");
}

// the lines of what a program wrote, with the line ends of this file (on Windows a
// program ends its lines with CR LF)
static QString lines(const QString& text)
{
  return QString(text).replace("\r\n", "\n");
}

// what is said of locations that are none, in every build: nothing is connected
void TestMedioConvert::dicomLocations()
{
  QVERIFY(QDir(m_tmp.path()).mkpath("locations"));
  const QDir dir(m_tmp.filePath("locations"));
  const QString series = QString(MEDIO_DICOM_FIXTURE_DIR) + "/series/intercepts";
  const QString form = "dicom://<AE title>@<host>[:<port>][/<study UID>[/<series UID>[/<instance UID>]]]";

  struct Case { QStringList arguments; QString message; };
  QList<Case> cases;
  Case c;
  c.arguments = QStringList() << "dicom://nowhere/1.2.3/1.2.3.4" << dir.filePath("a.nii");
  c.message = "Error: unable to retrieve 'dicom://nowhere/1.2.3/1.2.3.4': 'dicom://nowhere/1.2.3/1.2.3.4' is no location of a "
              "DICOM node: give it as " + form;
  cases.append(c);
  c.arguments = QStringList() << "dicom://PACS@127.0.0.1:1" << dir.filePath("a.nii");
  c.message = "Error: unable to retrieve 'dicom://PACS@127.0.0.1:1': the location names the node only: a series is read with the "
              "UIDs of its study and of the series (dicom://<AE title>@<host>[:<port>]/<study UID>/<series UID>)";
  cases.append(c);
  c.arguments = QStringList() << "dicom://PACS@127.0.0.1:1/1.2.3/series" << dir.filePath("a.nii");
  c.message = "Error: unable to retrieve 'dicom://PACS@127.0.0.1:1/1.2.3/series': 'series' is no Series Instance UID";
  cases.append(c);
  // a node takes DICOM series only
  c.arguments = QStringList() << "-f" << "nifti" << series << "dicom://PACS@127.0.0.1:1";
  c.message = "Error: 'dicom://PACS@127.0.0.1:1' is a DICOM node, which takes DICOM series only";
  cases.append(c);
  c.arguments = QStringList() << series << "dicom://PACS@127.0.0.1:1/1.2.3";
  c.message = "Error: unable to create 'dicom://PACS@127.0.0.1:1/1.2.3': a new series is sent to a node: give the location of the "
              "node, without UIDs (dicom://<AE title>@<host>[:<port>])";
  cases.append(c);
  foreach(const Case& one, cases)
  {
    const Result result = run(tool("medioConvert"), one.arguments);
    QVERIFY2(result.exitCode == 1, qPrintable(one.arguments.join(" ")));
    QVERIFY2(lines(result.error).contains(one.message + "\n"), qPrintable(result.error));
    QCOMPARE(result.output, QString());
  }
  // called as <source>2<target>: a location is a DICOM series, and needs the output
  Result result = run(tool("dicom2nifti"), QStringList() << "dicom://PACS@127.0.0.1:1/1.2.3/1.2.3.4");
  QCOMPARE(result.exitCode, 1);
  QVERIFY2(lines(result.error).contains("Error: the series of a node needs the name of the output\n"), qPrintable(result.error));
  result = run(tool("interfile2nifti"), QStringList() << "dicom://PACS@127.0.0.1:1/1.2.3/1.2.3.4" << dir.filePath("a.nii"));
  QCOMPARE(result.exitCode, 1);
  QVERIFY2(result.error.contains("is no interfile file (it is a dicom file)"), qPrintable(result.error));

#ifndef MEDIO_HAVE_NETWORK
  result = run(tool("medioConvert"), QStringList() << "dicom://PACS@127.0.0.1:1/1.2.3/1.2.3.4" << dir.filePath("a.nii"));
  QCOMPARE(result.exitCode, 1);
  QVERIFY2(lines(result.error).contains("Error: unable to retrieve 'dicom://PACS@127.0.0.1:1/1.2.3/1.2.3.4': this build of "
                                        "libmedio has no network support\n"), qPrintable(result.error));
  result = run(tool("medioConvert"), QStringList() << series << "dicom://PACS@127.0.0.1:1");
  QCOMPARE(result.exitCode, 1);
  QVERIFY2(lines(result.error).contains("Error: unable to create 'dicom://PACS@127.0.0.1:1': this build of libmedio has no "
                                        "network support\n"), qPrintable(result.error));
#endif
  QVERIFY(dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty());
}

// A series of a node is converted like the series of the directory with its files, and a
// conversion into a node sends the new series to it.
void TestMedioConvert::dicomNodes()
{
#ifndef MEDIO_HAVE_NETWORK
  QSKIP("built without network support");
#else
  QVERIFY(QDir(m_tmp.path()).mkpath("nodes"));
  const QDir dir(m_tmp.filePath("nodes"));
  const QString fixtures = QString(MEDIO_DICOM_FIXTURE_DIR) + "/series";
  const QString study = "1.2.826.0.1.3680043.8.498.100";

  // the conversation "get" of pynetdicom (testsuite/dicom/network): its acceptor sends
  // the three images of the series "intercepts"
  QFile file(QString(MEDIO_DICOM_NETWORK_DIR) + "/conversations.json");
  QVERIFY(file.open(QIODevice::ReadOnly));
  const QJsonArray pdus = QJsonDocument::fromJson(file.readAll()).object().value("conversations").toObject().value("get").toArray();
  QCOMPARE(pdus.size(), 19);

  QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
  foreach(const QString& name, environment.keys())
  {
    if(name.startsWith("MEDIO_DICOM_"))
      environment.remove(name);
  }
  environment.insert("MEDIO_DICOM_AETITLE", "REQUESTOR");
  environment.insert("MEDIO_DICOM_RETRIEVE", "get");
  environment.insert("MEDIO_DICOM_TIMEOUT", "20");

  {
    Peer peer;
    for(int i = 0; i < pdus.size(); i++)
    {
      const QByteArray bytes = QByteArray::fromHex(pdus.at(i).toObject().value("hex").toString().toLatin1());
      if(pdus.at(i).toObject().value("from").toString() == "requestor")
        peer.expect(static_cast<DicomPdu::Type>(bytes[0]));
      else
        peer.answer(bytes);
    }
    const quint16 port = peer.listen();
    QVERIFY(port != 0);
    const QString location = QString("dicom://ACCEPTOR@127.0.0.1:%1/%2/%2.5").arg(port).arg(study);

    QProcess process;
    process.setProcessEnvironment(environment);
    process.start(tool("medioConvert"), QStringList() << location << dir.filePath("node.nii"));
    QVERIFY(process.waitForFinished(120000));
    const QString error = QString::fromLocal8Bit(process.readAllStandardError());
    QVERIFY2(process.exitCode() == 0, qPrintable(error));
    QCOMPARE(QString::fromLocal8Bit(process.readAllStandardOutput()).replace("\r\n", "\n"),
             QString("%1 -> %2\n").arg(location, dir.filePath("node.nii")));
    QVERIFY(peer.wait(30000));
    QVERIFY2(peer.problems().isEmpty(), qPrintable(peer.problems().join("\n")));

    // the file of the series of the directory, byte for byte
    const Result reference = run(tool("medioConvert"), QStringList() << fixtures + "/intercepts" << dir.filePath("directory.nii"));
    QVERIFY2(reference.exitCode == 0, qPrintable(reference.error));
    QVERIFY(content(dir.filePath("node.nii")).isEmpty() == false);
    QVERIFY(content(dir.filePath("node.nii")) == content(dir.filePath("directory.nii")));
  }

  // into a node: a server of libmedio receives the new series, which is the image
  {
    QVERIFY(dir.mkpath("received"));
    CDicomServer server("STORE");
    server.setDirectory(dir.filePath("received"));
    QVERIFY2(server.listen(0, "127.0.0.1"), qPrintable(server.error()));
    const QString location = QString("dicom://STORE@127.0.0.1:%1").arg(server.port());

    QProcess process;
    process.setProcessEnvironment(environment);
    process.start(tool("medioConvert"), QStringList() << fixtures + "/pet-oblique" << location);
    QVERIFY(server.waitForAssociation(120000));
    QVERIFY2(server.serve(), qPrintable(server.error()));
    QVERIFY(process.waitForFinished(120000));
    const QString error = QString::fromLocal8Bit(process.readAllStandardError());
    QVERIFY2(process.exitCode() == 0, qPrintable(error));
    QCOMPARE(QString::fromLocal8Bit(process.readAllStandardOutput()).replace("\r\n", "\n"),
             QString("%1 -> %2\n").arg(fixtures + "/pet-oblique", location));
    QCOMPARE(server.callingAETitle(), QString("REQUESTOR"));
    QCOMPARE(server.receivedFiles().size(), 8);
    QCOMPARE(server.receivedSeries().size(), 1);
    QCOMPARE(difference(fixtures + "/pet-oblique", server.receivedSeries().first(), CMedIOData::DICOM), QString());
  }

  // a node that is not there: nothing is written anywhere
  {
    quint16 port = 0;
    {
      QTcpServer free;
      QVERIFY(free.listen(QHostAddress::LocalHost, 0));
      port = free.serverPort();
    }
    QProcess process;
    process.setProcessEnvironment(environment);
    process.start(tool("medioConvert"), QStringList() << QString("dicom://PACS@127.0.0.1:%1/1.2.3/1.2.3.4").arg(port)
                                                      << dir.filePath("nothing.nii"));
    QVERIFY(process.waitForFinished(120000));
    QCOMPARE(process.exitCode(), 1);
    const QString error = QString::fromLocal8Bit(process.readAllStandardError());
    QVERIFY2(error.contains(QString("Error: unable to retrieve 'dicom://PACS@127.0.0.1:%1/1.2.3/1.2.3.4': PACS@127.0.0.1:%1: cannot "
                                    "connect: ").arg(port)), qPrintable(error));
    QVERIFY(QFileInfo::exists(dir.filePath("nothing.nii")) == false);

    process.start(tool("medioConvert"), QStringList() << fixtures + "/intercepts" << QString("dicom://PACS@127.0.0.1:%1").arg(port));
    QVERIFY(process.waitForFinished(120000));
    QCOMPARE(process.exitCode(), 1);
    const QString sendError = QString::fromLocal8Bit(process.readAllStandardError());
    QVERIFY2(sendError.contains(QString("Error: unable to send the series to 'dicom://PACS@127.0.0.1:%1': PACS@127.0.0.1:%1: cannot "
                                        "connect: ").arg(port)), qPrintable(sendError));
  }
#endif
}

QTEST_GUILESS_MAIN(TestMedioConvert)
#include "testMedioConvert.moc"
