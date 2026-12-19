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


//! @file CDicomMainHeader.h
//! @brief contains the definition of the class CDicomMainHeader

#ifndef CDICOMMAINHEADER_H
#define CDICOMMAINHEADER_H

#include <QString>

#ifndef __MEDIO_PRIVATE__
#include <CMedIOHeader>
#else
#include <CMedIOHeader.h>
#endif

class CDicomMainHeaderPrivate;

//! @class CDicomMainHeader
//! @brief the main header of a DICOM image series (see CDicomFile)
//!
//! A DICOM series has no header of its own: every image repeats what describes the
//! series. The main header holds this as format independent attributes (attributes(),
//! DICOM keywords), taken from the first slice of the first volume; the attributes of
//! the single volumes are those of CDicomFrameHeader.
class CDicomMainHeader : public CMedIOHeader
{
  public:
    //! @brief constructor
    //! @param file the series the header belongs to (load() reads it from there)
    CDicomMainHeader(CMedIOData* file = NULL);
    CDicomMainHeader(const CDicomMainHeader& src);
    virtual ~CDicomMainHeader();

    //! @brief copy of another DICOM main header (other headers: nothing is copied)
    CMedIOHeader& operator=(const CMedIOHeader& src);
    CDicomMainHeader& operator=(const CDicomMainHeader& src);

    // CMedIOHeader interface
    void clear();
    //! @brief read the header from the CDicomFile it belongs to
    bool load();
    //! @brief the header of a series is written with its images (CDicomFile): false
    bool save() const;
    CMedIOHeader::Format headerFormat() const;
    using CMedIOHeader::convertFrom;
    //! @brief copy of a DICOM main header (header1); false for other headers
    bool convertFrom(const CMedIOHeader* header1, const CMedIOHeader* header2 = NULL);
    CMedIOHeader* clone() const;

    //! @brief number of volumes of the series (CMedIOData::frameNumbers())
    int numFrames() const;
    void setNumFrames(int frames);

    //! @brief number of slices of a volume
    int numSlices() const;
    void setNumSlices(int slices);

    //! @brief Modality (0008,0060) of the images, e.g. "PT"
    QString modality() const;
    void setModality(const QString& modality);

    //! @brief SOP Class UID (0008,0016) of the images, e.g. "1.2.840.10008.5.1.4.1.1.128"
    //!        (Positron Emission Tomography Image Storage)
    QString sopClassUID() const;
    void setSopClassUID(const QString& uid);

  private:
    CDicomMainHeaderPrivate* m_pData;
};

#endif // CDICOMMAINHEADER_H
