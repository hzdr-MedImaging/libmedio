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

//! @file MedIOFileMode.cpp
//! @brief private helpers: temporary names and access rights of written files and directories

#include "MedIOFileMode.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QUuid>

#ifdef Q_OS_UNIX
#include <cstdio>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace MedIOFileMode {

namespace {

// names are tried until one is free
const int Attempts = 100;

// six random characters (lower case letters and digits)
QString randomCharacters()
{
  return QString::fromLatin1(QUuid::createUuid().toRfc4122().toHex().left(6));
}

} // namespace

QString unusedName(const QString& path, const QString& suffix)
{
  for(int i=0; i < Attempts; i++) {
    const QString name = path + QChar('.') + randomCharacters() + suffix;
    // (also a link that leads nowhere has its name)
    const QFileInfo info(name);
    if(info.exists() == false && info.isSymLink() == false)
      return name;
  }
  return QString();
}

QString createDirectory(const QString& path)
{
  for(int i=0; i < Attempts; i++) {
    const QString name = unusedName(path);
    if(name.isEmpty())
      break;
    // (fails if the name was taken in the meantime: another one is tried then)
    if(QDir().mkdir(name))
      return name;
    const QFileInfo info(name);
    if(info.exists() == false && info.isSymLink() == false)
      break;
  }
  return QString();
}

bool read(const QString& path, quint32& mode)
{
#ifdef Q_OS_UNIX
  struct stat status;
  if(::stat(QFile::encodeName(path).constData(), &status) != 0)
    return false;
  mode = static_cast<quint32>(status.st_mode) &
         static_cast<quint32>(S_ISDIR(status.st_mode) ? (S_IRWXU | S_IRWXG | S_IRWXO | S_ISGID | S_ISVTX)
                                                      : (S_IRWXU | S_IRWXG | S_IRWXO));
  return true;
#else
  Q_UNUSED(path);
  Q_UNUSED(mode);
  return false;
#endif
}

bool apply(const QString& path, quint32 mode)
{
#ifdef Q_OS_UNIX
  const QByteArray name = QFile::encodeName(path);
  if(::chmod(name.constData(), static_cast<mode_t>(mode)) == 0)
    return true;
  // (some systems refuse the set-group-ID bit to a user who is no member of the group)
  const quint32 rights = mode & static_cast<quint32>(S_IRWXU | S_IRWXG | S_IRWXO);
  return rights != mode && ::chmod(name.constData(), static_cast<mode_t>(rights)) == 0;
#else
  Q_UNUSED(path);
  Q_UNUSED(mode);
  return false;
#endif
}

bool canList(const QString& directory)
{
#ifdef Q_OS_UNIX
  // (the rights of the effective user, as for opening the directory)
  return ::faccessat(AT_FDCWD, QFile::encodeName(directory).constData(), R_OK | X_OK, AT_EACCESS) == 0;
#else
  const QFileInfo info(directory);
  return info.isDir() && info.isReadable();
#endif
}

bool canEmpty(const QString& directory)
{
#ifdef Q_OS_UNIX
  const QByteArray name = QFile::encodeName(directory);
  struct stat status;
  if(::lstat(name.constData(), &status) != 0 || S_ISDIR(status.st_mode) == false)
    return false;

  // a directory of the process: it can give itself the rights it needs (removeDirectory())
  const uid_t user = ::geteuid();
  if(status.st_uid == user)
    return true;
  if(::faccessat(AT_FDCWD, name.constData(), R_OK | W_OK | X_OK, AT_EACCESS) != 0)
    return false;

  // with the sticky bit only the owners of a file and of the directory can remove the file
  if((status.st_mode & S_ISVTX) != 0 && user != 0) {
    const QStringList entries = QDir(directory).entryList(QDir::AllEntries | QDir::Hidden | QDir::System |
                                                          QDir::NoDotAndDotDot);
    foreach(const QString& entry, entries) {
      struct stat file;
      if(::lstat(QFile::encodeName(QDir(directory).filePath(entry)).constData(), &file) != 0 || file.st_uid != user)
        return false;
    }
  }
  return true;
#else
  Q_UNUSED(directory);
  return true;
#endif
}

bool removeDirectory(const QString& directory)
{
  const QFileInfo info(directory);
  if(info.isSymLink())
    return QFile::remove(directory);
  if(info.exists() == false)
    return true;

#ifdef Q_OS_UNIX
  // the files of a directory can be removed if the directory is writable (and searchable);
  // one of the process gets these rights, whatever it had (it is removed)
  const QByteArray name = QFile::encodeName(directory);
  struct stat status;
  if(::lstat(name.constData(), &status) == 0 && S_ISDIR(status.st_mode) && status.st_uid == ::geteuid() &&
     (status.st_mode & S_IRWXU) != S_IRWXU)
    apply(directory, static_cast<quint32>(status.st_mode & (S_IRWXU | S_IRWXG | S_IRWXO | S_ISGID | S_ISVTX)) | S_IRWXU);
#endif

  QDir(directory).removeRecursively();
  const QFileInfo left(directory);
  return left.exists() == false && left.isSymLink() == false;
}

bool replace(const QString& fileName, const QString& temporaryName)
{
  quint32 mode = 0;
  if(read(fileName, mode))
    apply(temporaryName, mode);

#ifdef Q_OS_UNIX
  // (replaces a file of that name in one step)
  return std::rename(QFile::encodeName(temporaryName).constData(), QFile::encodeName(fileName).constData()) == 0;
#else
  if(QFile::exists(fileName) && QFile::remove(fileName) == false)
    return false;
  return QFile::rename(temporaryName, fileName);
#endif
}

bool removeReplaced(const QString& fileName, Rights& rights)
{
  rights = Rights();
  const QFileInfo info(fileName);
  if(info.exists() == false && info.isSymLink() == false)
    return true;

  rights.known = read(fileName, rights.mode);
  return QFile::remove(fileName);
}

bool removeUnwritable(const QString& fileName, Rights& rights)
{
#ifdef Q_OS_UNIX
  Rights replaced;
  if(QFileInfo(fileName).isFile() == false || read(fileName, replaced.mode) == false || QFile::remove(fileName) == false)
    return false;
  replaced.known = true;
  rights = replaced;
  return true;
#else
  Q_UNUSED(fileName);
  Q_UNUSED(rights);
  return false;
#endif
}

bool restore(const QString& fileName, const Rights& rights)
{
  return rights.known == false || apply(fileName, rights.mode);
}

} // namespace MedIOFileMode
