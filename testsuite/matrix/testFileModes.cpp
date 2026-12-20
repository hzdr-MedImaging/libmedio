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
// or file takes its access rights, in every format and for every file of a target (the
// header and image file of a NIfTI pair, the header and data file of an Interfile image),
// and an existing file is replaced whether it is writable or not.
//
// The expected modes are those of a directory made with mkdir and of a file made with
// open in the same test, under the same umask. Only on systems with a umask (Unix); the
// umask is the one of the process and is set and restored by the test, which runs in a
// process of its own.

#include <QtTest/QtTest>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QRegExp>
#include <QScopedPointer>
#include <QSet>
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
#include <unistd.h>
#endif

namespace {

struct Target
{
  const char* name;
  const char* file;            // the name written
  const char* second;          // another file the format writes (NULL: none)
  CMedIOData::Format format;
  CHDF5File::Layout layout;    // of an HDF5 file
  bool temporary;              // made under a temporary name: an existing target is kept until it is complete
};

const Target Targets[] = {
  { "DICOM series", "series", NULL, CMedIOData::DICOM, CHDF5File::NoLayout, true },
  { "DICOM multi-frame image", "image.dcm", NULL, CMedIOData::DICOM, CHDF5File::NoLayout, true },
  { "HDF5", "image.h5", NULL, CMedIOData::HDF5, CHDF5File::MedioImage, true },
  { "HDF5 image of ITK", "itk.h5", NULL, CMedIOData::HDF5, CHDF5File::ITKImage, true },
  { "MINC 2", "image.mnc", NULL, CMedIOData::HDF5, CHDF5File::MINC2Image, true },
  { "NIfTI", "image.nii", NULL, CMedIOData::NIFTI, CHDF5File::NoLayout, false },
  { "NIfTI compressed", "image.nii.gz", NULL, CMedIOData::NIFTI, CHDF5File::NoLayout, false },
  { "NIfTI pair", "image.hdr", "image.img", CMedIOData::NIFTI, CHDF5File::NoLayout, false },
  { "NIfTI pair compressed", "image.hdr.gz", "image.img.gz", CMedIOData::NIFTI, CHDF5File::NoLayout, false },
  { "ECAT7", "image.v", NULL, CMedIOData::ECAT, CHDF5File::NoLayout, false },
  { "Interfile", "image.hv", "image.v", CMedIOData::Interfile, CHDF5File::NoLayout, false },
  { "Philips", "philips.img", NULL, CMedIOData::Philips, CHDF5File::NoLayout, false }
};
const int TargetCount = int(sizeof(Targets) / sizeof(Targets[0]));

#ifdef Q_OS_UNIX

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

// the group of a file or directory; -1 if it does not exist
qint64 groupOf(const QString& path)
{
  struct stat status;
  return ::stat(QFile::encodeName(path).constData(), &status) == 0 ? qint64(status.st_gid) : -1;
}

// the mode of a file or directory without its type; -1 if it does not exist
int modeOf(const QString& path)
{
  struct stat status;
  if(::stat(QFile::encodeName(path).constData(), &status) != 0)
    return -1;
  return int(status.st_mode & (S_IRWXU | S_IRWXG | S_IRWXO | S_ISUID | S_ISGID | S_ISVTX));
}

// the inode numbers of the files in a directory: which files they are
QSet<quint64> inodesOf(const QString& directory)
{
  QSet<quint64> inodes;
  foreach(const QString& entry, QDir(directory).entryList(QDir::Files | QDir::Hidden | QDir::System))
  {
    struct stat status;
    if(::lstat(QFile::encodeName(QDir(directory).filePath(entry)).constData(), &status) == 0)
      inodes.insert(quint64(status.st_ino));
  }
  return inodes;
}

// sets the effective user of the process and restores the super user
class EffectiveUser
{
  public:
    explicit EffectiveUser(uid_t user) : m_set(::seteuid(user) == 0) {}
    ~EffectiveUser() { if(m_set && ::seteuid(0) != 0) qFatal("the super user cannot be restored"); }
    bool isSet() const { return m_set; }

  private:
    EffectiveUser(const EffectiveUser&);
    EffectiveUser& operator=(const EffectiveUser&);

    bool m_set;
};

#endif // Q_OS_UNIX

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

// A new image of one frame that is still open: its main header and its volume are
// written. NULL if it cannot be written (error).
CMedIOData* beginImage(const QString& name, const Target& target, QString& error)
{
  const CMedIOVolume volume = smallVolume();
  QScopedPointer<CMedIOData> out(CMedIODataFactory::createForWriting(name, target.format));
  if(out.isNull())
  {
    error = "no file of this format can be written";
    return NULL;
  }
  CHDF5File* hdf5 = dynamic_cast<CHDF5File*>(out.data());
  if(hdf5 != NULL && target.layout != CHDF5File::MedioImage && target.layout != CHDF5File::MINC2Image &&
     hdf5->setNewFileLayout(target.layout) == false)
  {
    error = "the layout cannot be set";
    return NULL;
  }
  CMedIOHeader* header = NULL;
  if(CMedIOData::mainHeaderFromVolume(volume, target.format, 1, header) == false || header == NULL)
  {
    error = "no main header";
    return NULL;
  }
  QScopedPointer<CMedIOHeader> mainHeader(header);
  if(out->open(QIODevice::WriteOnly) == false || out->writeMainHeader(*mainHeader) == false ||
     out->writeVolume(volume, 1) == false)
  {
    error = QString("cannot write the image (status %1)").arg(int(out->errorStatus()));
    return NULL;
  }
  return out.take();
}

// the bytes of the files in a directory, those of the files of a directory in it by
// "<directory>/<file>"
QMap<QString, QByteArray> contentOf(const QString& directory)
{
  QMap<QString, QByteArray> content;
  foreach(const QString& entry, entriesOf(directory))
  {
    const QString path = QDir(directory).filePath(entry);
    if(QFileInfo(path).isDir())
    {
      const QMap<QString, QByteArray> inner = contentOf(path);
      for(QMap<QString, QByteArray>::const_iterator i = inner.constBegin(); i != inner.constEnd(); ++i)
        content.insert(entry + "/" + i.key(), i.value());
      continue;
    }
    QFile file(path);
    if(file.open(QIODevice::ReadOnly))
      content.insert(entry, file.readAll());
  }
  return content;
}

// the number of frames of an image; -1 if it cannot be opened
int framesOf(const QString& name)
{
  QScopedPointer<CMedIOData> in(CMedIODataFactory::create(name));
  if(in.isNull() || in->open(QIODevice::ReadOnly) == false)
    return -1;
  const int frames = in->frameNumbers().size();
  in->close();
  return frames;
}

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
    void groupDirectory_data();
    void groupDirectory();
    void nothingLeft_data();
    void nothingLeft();
    void removeDirectory();
    void replacedUnwritable_data();
    void replacedUnwritable();
    void notReplaced_data();
    void notReplaced();
    void aborted_data();
    void aborted();
};

void TestFileModes::initTestCase()
{
  QVERIFY(m_tmp.isValid());
  // temporary files of the writers go into a directory of the test, which has to be
  // empty when a file is written
  QVERIFY(QDir().mkdir(m_tmp.filePath("tmp")));
  qputenv("TMPDIR", QFile::encodeName(m_tmp.filePath("tmp")));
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
void TestFileModes::groupDirectory_data() {}
void TestFileModes::groupDirectory() { QSKIP("the access rights of new files are tested on systems with a umask"); }
void TestFileModes::nothingLeft_data() {}
void TestFileModes::nothingLeft() { QSKIP("the access rights of new files are tested on systems with a umask"); }
void TestFileModes::removeDirectory() { QSKIP("the access rights of new files are tested on systems with a umask"); }
void TestFileModes::replacedUnwritable_data() {}
void TestFileModes::replacedUnwritable() { QSKIP("the access rights of new files are tested on systems with a umask"); }
void TestFileModes::notReplaced_data() {}
void TestFileModes::notReplaced() { QSKIP("the access rights of new files are tested on systems with a umask"); }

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

// the files of an image that is no directory: with a text in place of their content
static bool writeMarker(const QString& base, const QStringList& names)
{
  foreach(const QString& name, names)
  {
    QFile file(QDir(base).filePath(name));
    if(file.open(QIODevice::WriteOnly | QIODevice::Truncate) == false || file.write("old") != 3)
      return false;
  }
  return true;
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
  QVERIFY2(entriesOf(m_tmp.filePath("tmp")).isEmpty(), qPrintable(entriesOf(m_tmp.filePath("tmp")).join(", ")));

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
// What replaces an existing directory or file takes its access rights (a directory also
// its set-group-ID bit, with which the files in it get its group); the files of a series
// are new files. A file is replaced whether it is writable or not: the rights of its
// directory decide whether a file can be replaced, as for every program that writes a
// new file and renames it. (The super user can write every file, so that only a run as
// another user tells whether a file that is not writable is replaced.)

void TestFileModes::replaced_data()
{
  addTargets(false);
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
  const QStringList names = namesOf(target);

  if(directory)
  {
    // other rights than those of the umask, with the set-group-ID bit if the file
    // system keeps it
    const QByteArray encoded = QFile::encodeName(name);
    if(::chmod(encoded.constData(), 02750) != 0 || modeOf(name) != 02750)
      QCOMPARE(::chmod(encoded.constData(), 0750), 0);
    const int before = modeOf(name);
    QCOMPARE(before & 0777, 0750);

    QVERIFY2(writeImage(name, target, true, error), qPrintable(error));
    QCOMPARE(entriesOf(base), names);
    QCOMPARE(modeOf(name), before);
    QVERIFY(entriesOf(name).isEmpty() == false);
    foreach(const QString& image, entriesOf(name))
      QCOMPARE(modeOf(QDir(name).filePath(image)), fileMode);

    // ... and a directory for the user alone stays one
    QCOMPARE(::chmod(encoded.constData(), 0700), 0);
    QVERIFY2(writeImage(name, target, true, error), qPrintable(error));
    QCOMPARE(modeOf(name), 0700);
    QCOMPARE(entriesOf(base), names);
    return;
  }

  // files: one the group may read, and one nobody may write; every file of the target
  QList<qint64> sizes;
  foreach(const QString& file, names)
    sizes << QFileInfo(QDir(base).filePath(file)).size();
  const int modes[] = { 0640, 0440 };
  for(int m = 0; m < 2; m++)
  {
    // (a multi-frame image only replaces a multi-frame image)
    if(target.format != CMedIOData::DICOM)
      QVERIFY(writeMarker(base, names));
    foreach(const QString& file, names)
      QCOMPARE(::chmod(QFile::encodeName(QDir(base).filePath(file)).constData(), static_cast<mode_t>(modes[m])), 0);
    QVERIFY(modes[m] != fileMode);

    QVERIFY2(writeImage(name, target, true, error), qPrintable(QString("%1 (mode %2)").arg(error).arg(modes[m], 0, 8)));
    QCOMPARE(entriesOf(base), names);
    QVERIFY2(entriesOf(m_tmp.filePath("tmp")).isEmpty(), qPrintable(entriesOf(m_tmp.filePath("tmp")).join(", ")));
    for(int i = 0; i < names.size(); i++)
    {
      const QString path = QDir(base).filePath(names.at(i));
      QVERIFY2(modeOf(path) == modes[m], qPrintable(QString("%1: %2").arg(names.at(i)).arg(modeOf(path), 0, 8)));
      // (the new file, not the old one; the size of a DICOM file depends on its UIDs)
      if(target.format != CMedIOData::DICOM)
        QCOMPARE(QFileInfo(path).size(), sizes.at(i));
      QVERIFY(QFileInfo(path).size() > 3);
    }
  }
}

//-----------------------------------------------------------------------------------------
// In a directory with the set-group-ID bit (a directory a group shares: what is created
// in it gets its group) new files and directories are what a file made with open and a
// directory made with mkdir are there, with their group, and a file or directory that
// replaces one has its rights and that group.

void TestFileModes::groupDirectory_data()
{
  addTargets(false);
}

void TestFileModes::groupDirectory()
{
  QFETCH(int, index);
  QFETCH(int, mask);
  const Target& target = Targets[index];
  if(target.format == CMedIOData::HDF5 && CHDF5File::hasSupport() == false)
    QSKIP("no HDF5 support");

  const Umask umask(static_cast<mode_t>(mask));
  int directoryMode = 0, fileMode = 0;
  const QString base = m_tmp.filePath(QString("group-%1-%2").arg(index).arg(mask));
  if(makeDirectory(base, mask, directoryMode, fileMode) == false)
    QSKIP("the file system has no access rights of the umask");
  if(::chmod(QFile::encodeName(base).constData(), static_cast<mode_t>(02000 | directoryMode)) != 0 ||
     (modeOf(base) & 02000) == 0)
    QSKIP("the set-group-ID bit of a directory cannot be set");

  // what a new directory and a new file are in this directory
  const QString referenceDirectory = QDir(base).filePath("reference");
  QVERIFY(QDir().mkdir(referenceDirectory));
  QFile referenceFile(QDir(referenceDirectory).filePath("file"));
  QVERIFY(referenceFile.open(QIODevice::WriteOnly));
  referenceFile.close();
  const int newDirectoryMode = modeOf(referenceDirectory), newFileMode = modeOf(referenceFile.fileName());
  const qint64 group = groupOf(referenceDirectory);
  QCOMPARE(groupOf(referenceFile.fileName()), group);
  QCOMPARE(group, groupOf(base));
  QVERIFY(QDir(referenceDirectory).removeRecursively());

  QString error;
  const QString name = QDir(base).filePath(QString::fromLatin1(target.file));
  const QStringList names = namesOf(target);
  QVERIFY2(writeImage(name, target, true, error), qPrintable(error));
  QCOMPARE(entriesOf(base), names);
  const bool directory = QFileInfo(name).isDir();
  foreach(const QString& entry, names)
  {
    const QString path = QDir(base).filePath(entry);
    QVERIFY2(modeOf(path) == (directory ? newDirectoryMode : newFileMode),
             qPrintable(QString("%1: %2").arg(entry).arg(modeOf(path), 0, 8)));
    QCOMPARE(groupOf(path), group);
  }
  if(directory)
  {
    foreach(const QString& image, entriesOf(name))
    {
      QCOMPARE(modeOf(QDir(name).filePath(image)), newFileMode);
      QCOMPARE(groupOf(QDir(name).filePath(image)), group);
    }
  }

  // replaced: the rights of the directory or file that was there
  const int other = directory ? ((newDirectoryMode & 07000) | 0750) : 0640;
  foreach(const QString& entry, names)
    QCOMPARE(::chmod(QFile::encodeName(QDir(base).filePath(entry)).constData(), static_cast<mode_t>(other)), 0);
  const int before = modeOf(name);
  QVERIFY2(writeImage(name, target, true, error), qPrintable(error));
  QCOMPARE(entriesOf(base), names);
  foreach(const QString& entry, names)
  {
    const QString path = QDir(base).filePath(entry);
    QVERIFY2(modeOf(path) == before, qPrintable(QString("%1: %2").arg(entry).arg(modeOf(path), 0, 8)));
    QCOMPARE(groupOf(path), group);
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

//-----------------------------------------------------------------------------------------
// MedIOFileMode::removeDirectory() removes a directory of the process with its files also
// if it is not writable (the rights of the files do not count), a link but not what it
// leads to; canEmpty() tells whether it can.

void TestFileModes::removeDirectory()
{
  const Umask umask(0022);
  int directoryMode = 0, fileMode = 0;
  const QString base = m_tmp.filePath("remove");
  if(makeDirectory(base, 0022, directoryMode, fileMode) == false)
    QSKIP("the file system has no access rights of the umask");

  const int modes[] = { 0755, 0555, 0500, 0300, 0000, 01555 };
  for(int m = 0; m < int(sizeof(modes) / sizeof(modes[0])); m++)
  {
    const QString directory = QDir(base).filePath(QString("directory-%1").arg(modes[m], 0, 8));
    QVERIFY(QDir().mkdir(directory));
    for(int f = 0; f < 3; f++)
    {
      QFile file(QDir(directory).filePath(QString("file-%1").arg(f)));
      QVERIFY(file.open(QIODevice::WriteOnly) && file.write("data") == 4);
      file.close();
      QCOMPARE(::chmod(QFile::encodeName(file.fileName()).constData(), f == 0 ? 0644 : 0444), 0);
    }
    QCOMPARE(::chmod(QFile::encodeName(directory).constData(), static_cast<mode_t>(modes[m])), 0);
    QVERIFY2(MedIOFileMode::canEmpty(directory), qPrintable(QString::number(modes[m], 8)));
    QVERIFY2(MedIOFileMode::removeDirectory(directory), qPrintable(QString::number(modes[m], 8)));
    QVERIFY(QFileInfo(directory).exists() == false);
  }

  // a link: removed, what it leads to stays
  const QString target = QDir(base).filePath("target");
  QVERIFY(QDir().mkdir(target));
  QFile file(QDir(target).filePath("file"));
  QVERIFY(file.open(QIODevice::WriteOnly));
  file.close();
  const QString link = QDir(base).filePath("link");
  QVERIFY(QFile::link(target, link));
  QVERIFY(MedIOFileMode::canEmpty(link) == false);
  QVERIFY(MedIOFileMode::removeDirectory(link));
  QVERIFY(QFileInfo(link).isSymLink() == false && QFileInfo(link).exists() == false);
  QCOMPARE(entriesOf(target), QStringList() << "file");

  // nothing there: nothing to remove
  QVERIFY(MedIOFileMode::removeDirectory(QDir(base).filePath("missing")));
  QVERIFY(MedIOFileMode::canEmpty(QDir(base).filePath("missing")) == false);
  QVERIFY(MedIOFileMode::canEmpty(file.fileName()) == false);
  QCOMPARE(entriesOf(base), QStringList() << "target");
}

//-----------------------------------------------------------------------------------------
// An existing directory of a series that is not writable is replaced as one that is: the
// rights of its parent decide, and nothing of it is left, also not under another name. The
// new directory has its rights. (Also a run as super user, who can remove every file.)

void TestFileModes::replacedUnwritable_data()
{
  QTest::addColumn<int>("mask");
  QTest::addColumn<int>("directoryRights");
  QTest::addColumn<int>("imageRights");

  const int masks[] = { 0007, 0022 };
  for(int m = 0; m < 2; m++)
  {
    const QString umask = QString("umask %1").arg(masks[m], 3, 8, QChar('0'));
    QTest::newRow(qPrintable("0550, " + umask)) << masks[m] << 0550 << -1;
    QTest::newRow(qPrintable("0500, " + umask)) << masks[m] << 0500 << -1;
    QTest::newRow(qPrintable("0555 with the sticky bit, " + umask)) << masks[m] << 01555 << -1;
    // (for comparison: a writable directory of images that are not)
    QTest::newRow(qPrintable("0770 with images 0440, " + umask)) << masks[m] << 0770 << 0440;
  }
}

void TestFileModes::replacedUnwritable()
{
  QFETCH(int, mask);
  QFETCH(int, directoryRights);
  QFETCH(int, imageRights);
  const Target& target = Targets[0];

  const Umask umask(static_cast<mode_t>(mask));
  int directoryMode = 0, fileMode = 0;
  const QString base = m_tmp.filePath(QString("unwritable-%1-%2-%3").arg(mask).arg(directoryRights).arg(imageRights));
  if(makeDirectory(base, mask, directoryMode, fileMode) == false)
    QSKIP("the file system has no access rights of the umask");

  QString error;
  const QString name = QDir(base).filePath(QString::fromLatin1(target.file));
  QVERIFY2(writeImage(name, target, true, error), qPrintable(error));
  QVERIFY(QFileInfo(name).isDir());
  const QStringList images = entriesOf(name);
  const QSet<quint64> before = inodesOf(name);
  QCOMPARE(before.size(), images.size());
  if(imageRights >= 0)
  {
    foreach(const QString& image, images)
      QCOMPARE(::chmod(QFile::encodeName(QDir(name).filePath(image)).constData(), static_cast<mode_t>(imageRights)), 0);
  }
  const QByteArray encoded = QFile::encodeName(name);
  if(::chmod(encoded.constData(), static_cast<mode_t>(directoryRights)) != 0 || modeOf(name) != directoryRights)
    QSKIP("the access rights cannot be set");

  const bool written = writeImage(name, target, true, error);
  // (so that the test directory can be removed, whatever the result is)
  const int after = modeOf(name);
  QVERIFY(::chmod(encoded.constData(), 0750) == 0 || QFileInfo(name).exists() == false);
  QVERIFY2(written, qPrintable(error));

  // the new series with the rights of the one it replaced; nothing else in the directory
  QCOMPARE(entriesOf(base), QStringList() << QString::fromLatin1(target.file));
  QVERIFY2(after == directoryRights, qPrintable(QString::number(after, 8)));
  QCOMPARE(entriesOf(name), images);
  QVERIFY(inodesOf(name).intersect(before).isEmpty());
  foreach(const QString& image, entriesOf(name))
    QCOMPARE(modeOf(QDir(name).filePath(image)), fileMode);
  QVERIFY2(entriesOf(m_tmp.filePath("tmp")).isEmpty(), qPrintable(entriesOf(m_tmp.filePath("tmp")).join(", ")));
}

//-----------------------------------------------------------------------------------------
// An existing directory whose images cannot be removed, which cannot be read, or which is
// a link is not replaced: the series is refused before anything is written, and the
// existing directory and its images are kept as they are (all or nothing). The super user
// can read and remove every file: the directories of another user are tested with a run
// as super user that writes as another user, the directories that cannot be read with a
// run as another user.

void TestFileModes::notReplaced_data()
{
  QTest::addColumn<QString>("kind");
  QTest::addColumn<int>("rights");

  QTest::newRow("cannot be read: 0300") << "own" << 0300;
  QTest::newRow("cannot be read: 0000") << "own" << 0000;
  QTest::newRow("a link to a series") << "link" << 0750;
  QTest::newRow("of another user: 0755") << "other" << 0755;
  QTest::newRow("of another user: 0555") << "other" << 0555;
  QTest::newRow("of another user, writable with the sticky bit: 1777") << "other" << 01777;
}

void TestFileModes::notReplaced()
{
  QFETCH(QString, kind);
  QFETCH(int, rights);
  const Target& target = Targets[0];
  const bool superUser = ::geteuid() == 0;
  if(kind == "own" && superUser)
    QSKIP("the super user can read every directory: tested with a run as another user");
  if(kind == "other" && superUser == false)
    QSKIP("a directory of another user: tested with a run as super user");

  const Umask umask(0022);
  int directoryMode = 0, fileMode = 0;
  const QString base = m_tmp.filePath(QString("not-replaced-%1-%2").arg(kind).arg(rights));
  if(makeDirectory(base, 0022, directoryMode, fileMode) == false)
    QSKIP("the file system has no access rights of the umask");

  QString error;
  const QString series = QDir(base).filePath(kind == "link" ? "linked" : QString::fromLatin1(target.file));
  QVERIFY2(writeImage(series, target, true, error), qPrintable(error));
  const QStringList images = entriesOf(series);
  const QSet<quint64> before = inodesOf(series);
  const QString name = QDir(base).filePath(QString::fromLatin1(target.file));
  if(kind == "link")
    QVERIFY(QFile::link(series, name));
  QStringList entries = entriesOf(base);

  const QByteArray encoded = QFile::encodeName(series);
  QCOMPARE(::chmod(encoded.constData(), static_cast<mode_t>(rights)), 0);
  bool written = false;
  if(kind == "other")
  {
    // a user who may write into the directory of the series (but is no member of the
    // group of its files) and into the one of temporary files, but owns nothing
    const uid_t other = 65534;
    QCOMPARE(::chmod(QFile::encodeName(base).constData(), 0777), 0);
    QCOMPARE(::chmod(QFile::encodeName(m_tmp.path()).constData(), 0711), 0);
    QCOMPARE(::chmod(QFile::encodeName(m_tmp.filePath("tmp")).constData(), 0777), 0);
    {
      const EffectiveUser user(other);
      QVERIFY(user.isSet());
      QVERIFY(::geteuid() == other);
      written = writeImage(name, target, true, error);
    }
    QCOMPARE(::geteuid(), uid_t(0));
    QCOMPARE(::chmod(QFile::encodeName(m_tmp.filePath("tmp")).constData(), 0700), 0);
    QCOMPARE(::chmod(QFile::encodeName(m_tmp.path()).constData(), 0700), 0);
  }
  else
  {
    written = writeImage(name, target, true, error);
  }
  QVERIFY(::chmod(encoded.constData(), 0750) == 0);

  QVERIFY(written == false);
  QCOMPARE(entriesOf(base), entries);
  QCOMPARE(entriesOf(series), images);
  QCOMPARE(inodesOf(series), before);
  QCOMPARE(QFileInfo(name).isSymLink(), kind == "link");
  QVERIFY2(entriesOf(m_tmp.filePath("tmp")).isEmpty(), qPrintable(entriesOf(m_tmp.filePath("tmp")).join(", ")));

  // ... and replaced once it can be
  if(kind != "link")
  {
    QVERIFY2(writeImage(name, target, true, error), qPrintable(error));
    QCOMPARE(entriesOf(base), entries);
    QCOMPARE(entriesOf(name), images);
    QVERIFY(inodesOf(name).intersect(before).isEmpty());
  }
}

#endif // Q_OS_UNIX

//-----------------------------------------------------------------------------------------
// A new file whose writing is aborted (CMedIOData::abort()): nothing of it is left,
// whatever was written, and nothing else next to it or in the directory of temporary
// files. The targets that are made under a temporary name leave an existing target as it
// is, byte for byte; the formats that write into the file of their name removed it when
// the new file was opened, so that there is no file of the name. close() and the
// destructor of a file that is still open complete the file. On all systems.

void TestFileModes::aborted_data()
{
  QTest::addColumn<int>("index");

  for(int t = 0; t < TargetCount; t++)
    QTest::newRow(Targets[t].name) << t;
}

void TestFileModes::aborted()
{
  QFETCH(int, index);
  const Target& target = Targets[index];
  if(target.format == CMedIOData::HDF5 && CHDF5File::hasSupport() == false)
    QSKIP("no HDF5 support");

  const QString base = m_tmp.filePath(QString("aborted-%1").arg(index));
  QVERIFY(QDir().mkdir(base));
  const QString name = QDir(base).filePath(QString::fromLatin1(target.file));
  const QString temporary = m_tmp.filePath("tmp");
  QString error;

  // a new name: nothing is there after the image was written and aborted
  {
    QScopedPointer<CMedIOData> out(beginImage(name, target, error));
    QVERIFY2(out.isNull() == false, qPrintable(error));
    out->abort();
    QVERIFY(out->isOpen() == false);
    QVERIFY2(entriesOf(base).isEmpty(), qPrintable(entriesOf(base).join(", ")));
    // (aborting or closing it again changes nothing)
    out->abort();
    out->close();
    QVERIFY(entriesOf(base).isEmpty());
  }
  QVERIFY(entriesOf(base).isEmpty());
  QVERIFY2(entriesOf(temporary).isEmpty(), qPrintable(entriesOf(temporary).join(", ")));

  // the destructor of a file that is still open completes it, as close() does
  {
    QScopedPointer<CMedIOData> out(beginImage(name, target, error));
    QVERIFY2(out.isNull() == false, qPrintable(error));
  }
  QCOMPARE(framesOf(name), 1);
  const QStringList names = entriesOf(base);
  QVERIFY(names.contains(QString::fromLatin1(target.file)));
  QCOMPARE(names.size(), target.second != NULL ? 2 : 1);
  const QMap<QString, QByteArray> existing = contentOf(base);
  QVERIFY(existing.isEmpty() == false);

  // an existing target: it stays as it is if the new one is made under a temporary name;
  // the other formats have no file of the name any more
  {
    QScopedPointer<CMedIOData> out(beginImage(name, target, error));
    QVERIFY2(out.isNull() == false, qPrintable(error));
    out->abort();
    QVERIFY(out->isOpen() == false);
  }
  if(target.temporary)
  {
    QVERIFY(contentOf(base) == existing);
    QCOMPARE(framesOf(name), 1);
  }
  else
    QVERIFY2(entriesOf(base).isEmpty(), qPrintable(entriesOf(base).join(", ")));
  QVERIFY2(entriesOf(temporary).isEmpty(), qPrintable(entriesOf(temporary).join(", ")));

  // a file that is open for reading is closed by abort(), and stays
  QVERIFY2(writeImage(name, target, true, error), qPrintable(error));
  const QMap<QString, QByteArray> written = contentOf(base);
  {
    QScopedPointer<CMedIOData> in(CMedIODataFactory::create(name));
    QVERIFY(in.isNull() == false && in->open(QIODevice::ReadOnly));
    in->abort();
    QVERIFY(in->isOpen() == false);
  }
  QVERIFY(contentOf(base) == written);
  QCOMPARE(framesOf(name), 1);
  QVERIFY(entriesOf(temporary).isEmpty());
}

QTEST_GUILESS_MAIN(TestFileModes)

#include "testFileModes.moc"
