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

// The access rights of the files and directories libmedio writes: those every new file
// and directory gets, i.e. the ones the umask of the process gives (0666 & ~umask for
// files, 0777 & ~umask for directories). The writers that make their result under a
// temporary name next to the target (the directory of a DICOM series, the file of a
// multi-frame image, HDF5 and MINC 2 files) must not hand on the rights of a temporary
// file or directory, which is one for the user alone (0600, 0700): the members of a group
// could not read results in a directory they share. What replaces an existing directory
// or file of these formats takes its access rights.
//
// The expected modes are those of a directory made with mkdir and of a file made with
// open in the same test, under the same umask. Only on systems with a umask (Unix); the
// umask is the one of the process and is set and restored by the test, which runs in a
// process of its own.

#include <QtTest/QtTest>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegExp>
#include <QScopedPointer>
#include <QTemporaryDir>

#include "CMedIOData.h"
#include "CMedIODataFactory.h"
#include "CMedIOHeader.h"
#include "CMedIOVolume.h"
#include "CHDF5File.h"
#include "MedIOFileMode.h"

#ifdef Q_OS_UNIX
#include <sys/stat.h>
#include <sys/types.h>
#endif

namespace {

#ifdef Q_OS_UNIX

struct Target
{
  const char* name;
  const char* file;            // the name written
  const char* second;          // another file the format writes (NULL: none)
  CMedIOData::Format format;
  CHDF5File::Layout layout;    // of an HDF5 file
  bool temporary;              // made under a temporary name: takes the rights of what it replaces
};

const Target Targets[] = {
  { "DICOM series", "series", NULL, CMedIOData::DICOM, CHDF5File::NoLayout, true },
  { "DICOM multi-frame image", "image.dcm", NULL, CMedIOData::DICOM, CHDF5File::NoLayout, true },
  { "HDF5", "image.h5", NULL, CMedIOData::HDF5, CHDF5File::MedioImage, true },
  { "HDF5 image of ITK", "itk.h5", NULL, CMedIOData::HDF5, CHDF5File::ITKImage, true },
  { "MINC 2", "image.mnc", NULL, CMedIOData::HDF5, CHDF5File::MINC2Image, true },
  { "NIfTI", "image.nii", NULL, CMedIOData::NIFTI, CHDF5File::NoLayout, false },
  { "NIfTI compressed", "image.nii.gz", NULL, CMedIOData::NIFTI, CHDF5File::NoLayout, false },
  { "ECAT7", "image.v", NULL, CMedIOData::ECAT, CHDF5File::NoLayout, false },
  { "Interfile", "image.hv", "image.v", CMedIOData::Interfile, CHDF5File::NoLayout, false }
};
const int TargetCount = int(sizeof(Targets) / sizeof(Targets[0]));

// sets the umask of the process and restores it
class Umask
{
  public:
    explicit Umask(mode_t mask) : m_previous(::umask(mask)) {}
    ~Umask() { ::umask(m_previous); }

  private:
    Umask(const Umask&);
    Umask& operator=(const Umask&);

    mode_t m_previous;
};

// the mode of a file or directory without its type; -1 if it does not exist
int modeOf(const QString& path)
{
  struct stat status;
  if(::stat(QFile::encodeName(path).constData(), &status) != 0)
    return -1;
  return int(status.st_mode & (S_IRWXU | S_IRWXG | S_IRWXO | S_ISUID | S_ISGID | S_ISVTX));
}

QStringList entriesOf(const QString& directory)
{
  return QDir(directory).entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDir::Name);
}

// a volume of 4 x 3 x 2 voxels
CMedIOVolume smallVolume()
{
  QByteArray data(4 * 3 * 2 * int(sizeof(float)), '\0');
  float* values = reinterpret_cast<float*>(data.data());
  for(int i = 0; i < 4 * 3 * 2; i++)
    values[i] = float(i + 1);
  const double affine[3][4] = { { 2.0, 0.0, 0.0, -3.0 }, { 0.0, 2.0, 0.0, -2.0 }, { 0.0, 0.0, 3.0, 30.0 } };
  CMedIOVolume volume;
  volume.setData(4, 3, 2, CMedIOVolume::Float32, data);
  volume.setAffine(affine);
  volume.setFrameStart(0.0);
  volume.setFrameDuration(60.0);
  return volume;
}

// Writes an image of one frame; complete == false: the file is closed after its main
// header, before the volume. Returns false if the image cannot be written (error).
bool writeImage(const QString& name, const Target& target, bool complete, QString& error)
{
  const CMedIOVolume volume = smallVolume();
  QScopedPointer<CMedIOData> out(CMedIODataFactory::createForWriting(name, target.format));
  if(out.isNull())
  {
    error = "no file of this format can be written";
    return false;
  }
  CHDF5File* hdf5 = dynamic_cast<CHDF5File*>(out.data());
  if(hdf5 != NULL && target.layout != CHDF5File::MedioImage && target.layout != CHDF5File::MINC2Image &&
     hdf5->setNewFileLayout(target.layout) == false)
  {
    error = "the layout cannot be set";
    return false;
  }

  CMedIOHeader* header = NULL;
  if(CMedIOData::mainHeaderFromVolume(volume, target.format, 1, header) == false || header == NULL)
  {
    error = "no main header";
    return false;
  }
  QScopedPointer<CMedIOHeader> mainHeader(header);
  if(out->open(QIODevice::WriteOnly) == false || out->writeMainHeader(*mainHeader) == false)
  {
    error = QString("cannot write the main header (status %1)").arg(int(out->errorStatus()));
    return false;
  }
  const bool written = (complete == false) || out->writeVolume(volume, 1);
  out->close();
  if(written == false || (complete && out->errorStatus() != CMedIOData::MERR_Ok))
  {
    error = QString("cannot write the volume (status %1)").arg(int(out->errorStatus()));
    return false;
  }
  return true;
}

#endif // Q_OS_UNIX

} // namespace

class TestFileModes : public QObject
{
  Q_OBJECT

  private:
    QTemporaryDir m_tmp;

  private slots:
    void initTestCase();
    void helpers();
    void newFiles_data();
    void newFiles();
    void replaced_data();
    void replaced();
    void nothingLeft_data();
    void nothingLeft();
};

void TestFileModes::initTestCase()
{
  QVERIFY(m_tmp.isValid());
}

#ifndef Q_OS_UNIX

void TestFileModes::helpers()
{
  // no modes: nothing is read and nothing is set, names and directories are made
  const QString path = m_tmp.filePath("target");
  quint32 mode = 0;
  QVERIFY(MedIOFileMode::read(m_tmp.path(), mode) == false);
  QVERIFY(MedIOFileMode::apply(m_tmp.path(), 0700) == false);
  const QString directory = MedIOFileMode::createDirectory(path);
  QVERIFY(directory.startsWith(path + ".") && QFileInfo(directory).isDir());
  QVERIFY(QFileInfo::exists(MedIOFileMode::unusedName(path)) == false);
}

void TestFileModes::newFiles_data() {}
void TestFileModes::newFiles() { QSKIP("the access rights of new files are tested on systems with a umask"); }
void TestFileModes::replaced_data() {}
void TestFileModes::replaced() { QSKIP("the access rights of new files are tested on systems with a umask"); }
void TestFileModes::nothingLeft_data() {}
void TestFileModes::nothingLeft() { QSKIP("the access rights of new files are tested on systems with a umask"); }

#else

// rows: every target with the umasks 007 (a directory shared by a group) and 022
static void addTargets(bool temporaryOnly)
{
  QTest::addColumn<int>("index");
  QTest::addColumn<int>("mask");

  for(int t = 0; t < TargetCount; t++)
  {
    if(temporaryOnly && Targets[t].temporary == false)
      continue;
    QTest::newRow(qPrintable(QString("%1, umask 007").arg(Targets[t].name))) << t << 0007;
    QTest::newRow(qPrintable(QString("%1, umask 022").arg(Targets[t].name))) << t << 0022;
  }
}

// A directory of the test for the data row, made under the umask in place, and the modes
// a new directory and a new file have there. Returns false if they are not those of the
// umask (a file system without modes).
static bool makeDirectory(const QString& path, int mask, int& directoryMode, int& fileMode)
{
  if(QDir().mkdir(path) == false)
    return false;
  QFile file(QDir(path).filePath("reference"));
  if(file.open(QIODevice::WriteOnly) == false)
    return false;
  file.close();
  directoryMode = modeOf(path) & 0777;
  fileMode = modeOf(file.fileName());
  file.remove();
  return directoryMode == (0777 & ~mask) && fileMode == (0666 & ~mask);
}

// the names a target has in its directory
static QStringList namesOf(const Target& target)
{
  QStringList names = QStringList() << QString::fromLatin1(target.file);
  if(target.second != NULL)
    names << QString::fromLatin1(target.second);
  names.sort();
  return names;
}

void TestFileModes::helpers()
{
  const Umask umask(0027);
  int directoryMode = 0, fileMode = 0;
  const QString base = m_tmp.filePath("helpers");
  if(makeDirectory(base, 0027, directoryMode, fileMode) == false)
    QSKIP("the file system has no access rights of the umask");
  const QString path = QDir(base).filePath("target");

  // a name that is not used: nothing is created
  const QString name = MedIOFileMode::unusedName(path, ".tmp");
  QVERIFY2(QRegExp("^target\\.[0-9a-f]{6}\\.tmp$").exactMatch(QFileInfo(name).fileName()), qPrintable(name));
  QCOMPARE(QFileInfo(name).absolutePath(), base);
  QVERIFY(QFileInfo::exists(name) == false);
  QVERIFY(MedIOFileMode::unusedName(path) != MedIOFileMode::unusedName(path));
  QVERIFY(entriesOf(base).isEmpty());

  // a new directory: as mkdir makes it, not for the user alone
  const QString directory = MedIOFileMode::createDirectory(path);
  QVERIFY2(QRegExp("^target\\.[0-9a-f]{6}$").exactMatch(QFileInfo(directory).fileName()), qPrintable(directory));
  QVERIFY(QFileInfo(directory).isDir());
  QCOMPARE(modeOf(directory) & 0777, 0750);
  QCOMPARE(modeOf(directory) & 0777, directoryMode);
  const QString other = MedIOFileMode::createDirectory(path);
  QVERIFY(other.isEmpty() == false && other != directory);
  // (none where no directory can be made)
  QVERIFY(MedIOFileMode::createDirectory(QDir(base).filePath("missing/target")).isEmpty());

  // the access rights of a directory and of a file
  quint32 mode = 0;
  QVERIFY(MedIOFileMode::read(directory, mode));
  QCOMPARE(int(mode & 0777), 0750);
  QVERIFY(MedIOFileMode::apply(other, 0700) && MedIOFileMode::read(other, mode));
  QCOMPARE(int(mode), 0700);
  QVERIFY(MedIOFileMode::apply(other, 0755));
  QCOMPARE(modeOf(other) & 0777, 0755);

  QFile file(QDir(directory).filePath("file"));
  QVERIFY(file.open(QIODevice::WriteOnly));
  file.close();
  QVERIFY(MedIOFileMode::read(file.fileName(), mode));
  QCOMPARE(int(mode), 0640);
  QVERIFY(MedIOFileMode::apply(file.fileName(), 0604));
  QCOMPARE(modeOf(file.fileName()), 0604);

  QVERIFY(MedIOFileMode::read(QDir(base).filePath("missing"), mode) == false);
  QVERIFY(MedIOFileMode::apply(QDir(base).filePath("missing"), 0644) == false);
}

//-----------------------------------------------------------------------------------------
// New files and directories have the access rights of the umask, also the files of a
// series, and nothing else is left in their directory.

void TestFileModes::newFiles_data()
{
  addTargets(false);
}

void TestFileModes::newFiles()
{
  QFETCH(int, index);
  QFETCH(int, mask);
  const Target& target = Targets[index];
  if(target.format == CMedIOData::HDF5 && CHDF5File::hasSupport() == false)
    QSKIP("no HDF5 support");

  const Umask umask(static_cast<mode_t>(mask));
  int directoryMode = 0, fileMode = 0;
  const QString base = m_tmp.filePath(QString("new-%1-%2").arg(index).arg(mask));
  if(makeDirectory(base, mask, directoryMode, fileMode) == false)
    QSKIP("the file system has no access rights of the umask");

  QString error;
  const QString name = QDir(base).filePath(QString::fromLatin1(target.file));
  QVERIFY2(writeImage(name, target, true, error), qPrintable(error));
  QCOMPARE(entriesOf(base), namesOf(target));

  foreach(const QString& entry, entriesOf(base))
  {
    const QString path = QDir(base).filePath(entry);
    if(QFileInfo(path).isDir())
    {
      QVERIFY2((modeOf(path) & 0777) == directoryMode, qPrintable(QString("%1: %2").arg(entry).arg(modeOf(path), 0, 8)));
      QVERIFY(entriesOf(path).isEmpty() == false);
      foreach(const QString& image, entriesOf(path))
        QVERIFY2(modeOf(QDir(path).filePath(image)) == fileMode,
                 qPrintable(QString("%1/%2: %3").arg(entry, image).arg(modeOf(QDir(path).filePath(image)), 0, 8)));
    }
    else
      QVERIFY2(modeOf(path) == fileMode, qPrintable(QString("%1: %2").arg(entry).arg(modeOf(path), 0, 8)));
  }
  QCOMPARE(QFileInfo(name).isDir(), index == 0);
}

//-----------------------------------------------------------------------------------------
// What is written under a temporary name and replaces an existing directory or file
// takes its access rights (a directory also its set-group-ID bit, with which the files
// in it get its group); the files of a series are new files.

void TestFileModes::replaced_data()
{
  addTargets(true);
}

void TestFileModes::replaced()
{
  QFETCH(int, index);
  QFETCH(int, mask);
  const Target& target = Targets[index];
  if(target.format == CMedIOData::HDF5 && CHDF5File::hasSupport() == false)
    QSKIP("no HDF5 support");

  const Umask umask(static_cast<mode_t>(mask));
  int directoryMode = 0, fileMode = 0;
  const QString base = m_tmp.filePath(QString("replaced-%1-%2").arg(index).arg(mask));
  if(makeDirectory(base, mask, directoryMode, fileMode) == false)
    QSKIP("the file system has no access rights of the umask");

  QString error;
  const QString name = QDir(base).filePath(QString::fromLatin1(target.file));
  QVERIFY2(writeImage(name, target, true, error), qPrintable(error));
  const bool directory = QFileInfo(name).isDir();

  // other rights than those of the umask; a directory with the set-group-ID bit, if the
  // file system keeps it
  const QByteArray encoded = QFile::encodeName(name);
  if(directory == false || ::chmod(encoded.constData(), 02750) != 0 || modeOf(name) != 02750)
    QCOMPARE(::chmod(encoded.constData(), directory ? 0750 : 0640), 0);
  const int before = modeOf(name);
  QCOMPARE(before & 0777, directory ? 0750 : 0640);
  QVERIFY(before != (directory ? directoryMode : fileMode));

  QVERIFY2(writeImage(name, target, true, error), qPrintable(error));
  QCOMPARE(entriesOf(base), namesOf(target));
  QCOMPARE(modeOf(name), before);
  if(directory)
  {
    QVERIFY(entriesOf(name).isEmpty() == false);
    foreach(const QString& image, entriesOf(name))
      QCOMPARE(modeOf(QDir(name).filePath(image)), fileMode);
  }

  // ... and a directory for the user alone stays one
  if(directory)
  {
    QCOMPARE(::chmod(encoded.constData(), 0700), 0);
    QVERIFY2(writeImage(name, target, true, error), qPrintable(error));
    QCOMPARE(modeOf(name), 0700);
    QCOMPARE(entriesOf(base), namesOf(target));
  }
}

//-----------------------------------------------------------------------------------------
// A file or series that is not completed leaves nothing behind, and an existing one is
// kept as it is, with its access rights.

void TestFileModes::nothingLeft_data()
{
  addTargets(true);
}

void TestFileModes::nothingLeft()
{
  QFETCH(int, index);
  QFETCH(int, mask);
  const Target& target = Targets[index];
  if(target.format == CMedIOData::HDF5 && CHDF5File::hasSupport() == false)
    QSKIP("no HDF5 support");

  const Umask umask(static_cast<mode_t>(mask));
  int directoryMode = 0, fileMode = 0;
  const QString base = m_tmp.filePath(QString("nothing-%1-%2").arg(index).arg(mask));
  if(makeDirectory(base, mask, directoryMode, fileMode) == false)
    QSKIP("the file system has no access rights of the umask");

  QString error;
  const QString name = QDir(base).filePath(QString::fromLatin1(target.file));
  QVERIFY(writeImage(name, target, false, error));
  QVERIFY2(entriesOf(base).isEmpty(), qPrintable(entriesOf(base).join(", ")));

  QVERIFY2(writeImage(name, target, true, error), qPrintable(error));
  const bool directory = QFileInfo(name).isDir();
  QCOMPARE(::chmod(QFile::encodeName(name).constData(), directory ? 0750 : 0640), 0);
  const QStringList images = directory ? entriesOf(name) : QStringList();
  const qint64 size = QFileInfo(name).size();
  QVERIFY(writeImage(name, target, false, error));
  QCOMPARE(entriesOf(base), namesOf(target));
  QCOMPARE(modeOf(name), directory ? 0750 : 0640);
  if(directory)
    QCOMPARE(entriesOf(name), images);
  else
    QCOMPARE(QFileInfo(name).size(), size);
}

#endif // Q_OS_UNIX

QTEST_GUILESS_MAIN(TestFileModes)

#include "testFileModes.moc"
