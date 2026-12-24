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


//! @file CDicomLocation.h
//! @brief contains the definition of the class CDicomLocation

#ifndef CDICOMLOCATION_H
#define CDICOMLOCATION_H

#include <QJsonObject>
#include <QString>

#ifndef __MEDIO_PRIVATE__
#include <CDicomNode>
#else
#include <CDicomNode.h>
#endif

class CDicomLocationPrivate;

//! @class CDicomLocation
//! @brief a DICOM node of the network, or a study, a series or an image it has, as
//!        text that can stand where libmedio takes the name of a file
//!
//! @code
//! dicom://<AE title>@<host>[:<port>][/<Study Instance UID>[/<Series Instance UID>[/<SOP Instance UID>]]]
//! @endcode
//!
//! "dicoms://" instead of "dicom://" is a node that secures its connections with TLS.
//! The port is 104, or 2762 with TLS, unless given (see CDicomNode::fromString()).
//!
//! - "dicom://PACS@pacs.example.org:104/1.2.3/1.2.3.4" is the series 1.2.3.4 of the
//!   study 1.2.3 at the node PACS: opened for reading with CMedIODataFactory::create()
//!   or CDicomFile, it is retrieved from the node and read like the series of a directory.
//! - "dicom://PACS@pacs.example.org:104" is the node: a new DICOM series that is written
//!   there (CMedIODataFactory::createForWriting(), CDicomFile) is sent to the node when
//!   it is complete.
//!
//! See CDicomFile and docs/dicom-network.md.
class CDicomLocation
{
  public:
    CDicomLocation();
    //! @param text the location; isValid() tells whether it is one
    explicit CDicomLocation(const QString& text);
    CDicomLocation(const CDicomLocation& other);
    CDicomLocation& operator=(const CDicomLocation& other);
    ~CDicomLocation();

    //! @brief true if a text starts like a location ("dicom://" or "dicoms://", in any
    //!        letter case): it is no name of a file then
    static bool isLocation(const QString& text);

    //! @brief true if the text was a location with a valid node and UIDs
    bool isValid() const;
    //! @brief why it is not valid; empty if it is
    QString error() const;

    //! @brief the node
    CDicomNode node() const;
    //! @brief the UIDs the location names, empty where it names none
    QString studyInstanceUID() const;
    QString seriesInstanceUID() const;
    QString sopInstanceUID() const;
    //! @brief true if the location names something at the node: at least a study
    bool hasStudy() const;

    //! @brief what the location names as the argument of CDicomClient::retrieve(): the
    //!        UIDs it has
    QJsonObject match() const;

    //! @brief the location as text, with the port of the node
    QString toString() const;

  private:
    CDicomLocationPrivate* m_pData;
};

#endif // CDICOMLOCATION_H
