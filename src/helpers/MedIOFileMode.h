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

//! @brief whether the process can list what an existing directory holds (it may read and
//!        search it)
bool canList(const QString& directory);

//! @brief Whether removeDirectory() can remove the files in an existing directory: its
//!        access rights allow the process to remove them, or it belongs to the process,
//!        which can give itself these rights. In a directory with the sticky bit that does
//!        not belong to the process, also every file in it has to belong to the process.
//!        The rights of the files do not count. Sub directories are not looked into.
//!        Always true on systems without modes (Windows).
bool canEmpty(const QString& directory);

//! @brief Removes a directory with everything in it. A directory that belongs to the
//!        process gets the rights of its owner (S_IRWXU) first, so that also the files of
//!        a directory that is not writable can be removed (the files themselves need no
//!        rights for that); its sub directories do not. A link is removed, not what it
//!        leads to.
//! @return false if anything of it is left
bool removeDirectory(const QString& directory);

//! @brief Gives a complete file that was written under another name in the same
//!        directory (unusedName()) its name. It takes the place of an existing file of
//!        that name, whatever the rights of that file are, and gets its access rights.
//!        The file that is replaced is there until the new one has its name (on Windows
//!        it is removed first).
//! @return false if the file cannot get its name; it still has its temporary name then
bool replace(const QString& fileName, const QString& temporaryName);

//! The access rights of a file that a new file of the same name replaces.
struct Rights
{
  Rights() : known(false), mode(0) {}

  bool known;     //!< there was a file, and its rights could be read
  quint32 mode;   //!< as read() gives it
};

//! @brief Removes a file that a new file of the same name is to replace and gives its
//!        access rights. A file can be removed whatever its own rights are (they are
//!        those of its directory that count), so that also a file that is not writable
//!        is replaced, as by the formats that rename a complete file to its name.
//! @return false if there is a file that cannot be removed; true also if there is none
bool removeReplaced(const QString& fileName, Rights& rights);

//! @brief For a file that could not be opened for writing because its access rights do
//!        not allow it: removes it and gives its rights, so that the file can be created
//!        anew. The writers that write into an existing file (it keeps its rights, links
//!        and owner then) replace a file that is not writable this way.
//! @return true if the file was removed; false if there is no such file, if it cannot be
//!         removed, and on systems without modes (Windows), where nothing is done
bool removeUnwritable(const QString& fileName, Rights& rights);

//! @brief gives a new file the access rights of the file it replaces (removeReplaced(),
//!        removeUnwritable());
//!        a file that replaces none keeps the rights it was created with
//! @return false if the rights of a replaced file cannot be set
bool restore(const QString& fileName, const Rights& rights);

} // namespace MedIOFileMode

#endif // MEDIOFILEMODE_H
