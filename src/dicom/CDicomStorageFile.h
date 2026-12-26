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


//! @file CDicomStorageFile.h
//! @brief private: contains the definition of the class CDicomStorageFile

#ifndef CDICOMSTORAGEFILE_H
#define CDICOMSTORAGEFILE_H

#include <QByteArray>
#include <QList>
#include <QString>

#include "CDicomInstance.h"

class CDicomAssociation;

//! @class CDicomStorageFile
//! @brief a DICOM file as the SOP instance a C-STORE request sends to a node (Storage
//!        service class, PS3.4 annex B)
//!
//! The instance is the data set of the file, without its file meta information. It is
//! sent in a presentation context of its SOP class, in the transfer syntax the node
//! accepted for it:
//!
//! - in the transfer syntax of the file, the bytes of the file are sent as they are,
//!   whatever the file holds (also pixel data of a compression libmedio does not decode);
//! - a file without compression (implicit VR little endian, explicit VR little or big
//!   endian, deflated) is sent in explicit or implicit VR little endian: its data set
//!   is decoded and encoded again, which needs it in the memory;
//! - a file whose compression libmedio decodes (CDicomCodec.h; images with one sample
//!   per pixel) is sent in explicit or implicit VR little endian with its frames
//!   decoded: the elements in front of its pixel data, without the offset tables of
//!   compressed frames, and Pixel Data with the values of the frames. Elements behind
//!   the pixel data of such a file are not sent.
//!
//! proposals() gives the transfer syntaxes to propose for the file, so that the first
//! case applies where the node allows it, and every file that can be converted can be
//! sent to a node that takes the default transfer syntax only (PS3.5 10.1).
class CDicomStorageFile
{
  public:
    CDicomStorageFile();

    //! the SOP class of a DICOMDIR, which is no instance to store: "1.2.840.10008.1.3.10"
    static const char* const MediaStorageDirectory;

    //! @brief read what is needed of a file: its SOP class and instance, its transfer
    //!        syntax and whether its pixel data can be decoded
    //! @return false if the file is no DICOM file or has no SOP class or instance UID
    //!         (in its data set or its file meta information); @p error says why
    bool read(const QString& fileName, QString& error);

    QString fileName() const;
    QByteArray sopClassUID() const;
    QByteArray sopInstanceUID() const;
    const CDicomTransferSyntax& transferSyntax() const;
    //! @brief true if the file can be sent in explicit and implicit VR little endian
    bool isConvertible() const;

    //! @brief the transfer syntaxes to propose for the SOP class of the file: one list
    //!        per presentation context, the preferred syntax first
    QList<QList<QByteArray> > proposals() const;

    //! @brief the accepted presentation context of an association to send the file in:
    //!        one with the transfer syntax of the file if there is one, otherwise one
    //!        with explicit or implicit VR little endian if the file can be converted
    //! @return its ID, 0 if there is none
    quint8 chooseContext(const CDicomAssociation& association) const;
    //! @brief the same for a file of a SOP class and a transfer syntax
    static quint8 chooseContext(const CDicomAssociation& association, const QByteArray& sopClassUID,
                                const CDicomTransferSyntax& syntax, bool convertible);

    //! @brief send the data set of the file as the data set of a message whose command
    //!        was sent (CDicomAssociation::sendCommand()), in a transfer syntax
    //! @return false if the file cannot be read or converted (the association is aborted
    //!         then, as a message cannot be left half sent) or the data cannot be sent;
    //!         @p error says why
    bool sendDataSet(CDicomAssociation& association, const QByteArray& transferSyntaxUID, QString& error);

  private:
    bool sendFile(CDicomAssociation& association, QString& error);
    bool sendConverted(CDicomAssociation& association, bool implicitVR, QString& error);
    bool sendDecoded(CDicomAssociation& association, bool implicitVR, QString& error);

    CDicomInstance m_instance;
    QByteArray m_sopClassUID;
    QByteArray m_sopInstanceUID;
    bool m_bDecodable;       //!< the frames of its compressed pixel data can be decoded
    int m_rows;
    int m_columns;
    int m_frames;
    int m_bytesPerValue;
};

#endif // CDICOMSTORAGEFILE_H
