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

//! @file MedIOFileMode.h
//! @brief private helpers (not installed): temporary names and access rights of written files and directories

#ifndef MEDIOFILEMODE_H
#define MEDIOFILEMODE_H

#include <QString>
#include <QtGlobal>

//! Names and access rights of the files and directories that are written under a
//! temporary name next to their target and get their name when they are complete.
//!
//! QTemporaryFile and QTemporaryDir create what they make for the user alone (modes 0600
//! and 0700), whatever the umask of the process is, and a file or directory renamed to its
//! target keeps that mode. What is written here is created as every other new file and
//! directory is: with the access rights the umask gives (0666 & ~umask, 0777 & ~umask),
//! so that e.g. the members of a group can read results in a directory they share.
namespace MedIOFileMode {

//! @brief a name next to a path that is not used: "<path>.<random characters><suffix>".
//!        Nothing is created.
QString unusedName(const QString& path, const QString& suffix = QString());

//! @brief creates a new directory "<path>.<random characters>" next to a path, as mkdir
//!        does: with the access rights the umask of the process gives.
//! @return its name, empty if no directory can be created there
QString createDirectory(const QString& path);

//! @brief the access rights (the permission bits of its mode) of an existing file, or of
//!        an existing directory with its set-group-ID and sticky bits
//! @return false if there is no such file or directory, and on systems without modes
//!         (Windows)
bool read(const QString& path, quint32& mode);

//! @brief gives a file or directory the access rights read() gave; without the
//!        set-group-ID and sticky bits if the system refuses these
//! @return false if they cannot be set, and on systems without modes (Windows)
bool apply(const QString& path, quint32 mode);

} // namespace MedIOFileMode

#endif // MEDIOFILEMODE_H
