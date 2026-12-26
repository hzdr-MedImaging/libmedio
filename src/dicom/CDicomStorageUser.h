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


//! @file CDicomStorageUser.h
//! @brief private: contains the definition of the class CDicomStorageUser

#ifndef CDICOMSTORAGEUSER_H
#define CDICOMSTORAGEUSER_H

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

#include "CDicomInstance.h"

class CDicomAssociation;

//! @class CDicomStorageUser
//! @brief the user of the Storage service class (SCU, PS3.4 annex B): sends DICOM files
//!        to a node with C-STORE requests, over one association
//!
//! setFiles() reads what is needed of the files, addContexts() proposes the
//! presentation contexts their SOP classes and transfer syntaxes need (see
//! CDicomStorageFile) and send() sends them over the association that was requested
//! with these contexts. No file is sent if the node did not accept a presentation
//! context every file can be sent in. The files are sent in their order; sending stops
//! at the first file the node does not store. The association is released at the end,
//! also after a failure, unless it was aborted or lost.
class CDicomStorageUser
{
  public:
    CDicomStorageUser();

    //! @brief the files to send
    //! @return false if there is none, one of them is no DICOM file, has no SOP class or
    //!         instance UID or is a DICOMDIR, or they need more presentation contexts
    //!         than an association has; @p error says why
    bool setFiles(const QStringList& fileNames, QString& error);

    //! @brief propose the presentation contexts of the files for an association that is
    //!        not requested yet
    void addContexts(CDicomAssociation& association) const;

    //! @brief send the files over the association, and release it
    //! @return true if the node confirmed every file; otherwise @p error says what
    //!         happened, and sent() what the node has stored
    bool send(CDicomAssociation& association, QString& error);

    //! @brief the files the node confirmed, in the order they were sent
    QStringList sent() const;
    //! @brief the files the node stored with a warning: "file name: what the status says"
    QStringList warnings() const;

  private:
    // what is kept of a file until it is sent
    struct Item {
      QString fileName;
      QByteArray sopClassUID;
      CDicomTransferSyntax syntax;
      bool convertible;
    };

    QList<Item> m_items;
    QList<QByteArray> m_abstractSyntaxes;                //!< of the presentation contexts to propose
    QList<QList<QByteArray> > m_transferSyntaxes;        //!< ... and their transfer syntaxes
    QStringList m_sent;
    QStringList m_warnings;
};

#endif // CDICOMSTORAGEUSER_H
