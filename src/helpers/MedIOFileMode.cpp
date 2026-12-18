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
#include <sys/stat.h>
#include <sys/types.h>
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
