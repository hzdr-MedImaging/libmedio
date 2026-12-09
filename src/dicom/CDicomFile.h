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


//! @file CDicomFile.h
//! @brief contains the definition of the class CDicomFile

#ifndef CDICOMFILE_H
#define CDICOMFILE_H

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

#ifndef __MEDIO_PRIVATE__
#include <CMedIOData>
#include <CMedIOVolume>
#else
#include <CMedIOData.h>
#include <CMedIOVolume.h>
#endif

class CDicomMainHeader;
class CDicomFrameHeader;
class CDicomFilePrivate;

//! @class CDicomFile
//! @brief the images of a DICOM series (PS3.10 files, one image per file)
//!
//! DICOM stores an image as a series of files, one per slice (and per frame of a
//! dynamic study), which are held in a directory. The file name of a CDicomFile is
//! that directory, or any file of the series; the other files of the series are found
//! in the same directory by their Series Instance UID (sub directories are not
//! searched). A directory with several series cannot be opened as such: give a file of
//! the series, or choose it with setSeriesInstanceUID(); seriesOf() lists the series.
//!
//! The format independent interface of CMedIOData (frameNumbers(), readVolume(),
//! readMatrix(), readAttributes()) and the methods of this class give the volumes of
//! the series as frames 1..n: the slices of a volume in the order of their positions,
//! with the affine made of Image Position (Patient), Image Orientation (Patient) and
//! Pixel Spacing, the scale factor (Rescale Slope) of every slice and the frame times
//! made of Frame Reference Time and Actual Frame Duration (see CDicomFrameHeader). A
//! series is only opened if its images are the slices of volumes: every volume has an
//! image at every slice position, and the slices are equidistant.
//!
//! Read are grey scale images with 8, 16 or 32 bit integers or floating point values in
//! the transfer syntaxes without compression (implicit VR little endian, explicit VR
//! little and big endian, deflated explicit VR little endian), of any modality with
//! Image Position (Patient). Multi-frame images and compressed pixel data are not
//! supported; openError() tells why a series cannot be opened.
//!
//! DICOM series cannot be written yet.
class CDicomFile : public CMedIOData
{
  public:
    //! @param fileName the directory of the series or one of its files
    CDicomFile(const QString& fileName = QString());
    virtual ~CDicomFile();

    //! @brief true for a DICOM file and for a directory with at least one DICOM file
    //!        (hidden files and sub directories are not looked at)
    static bool isOfType(const QString& fileName);
    //! @brief true for a file with the preamble and the prefix "DICM" of DICOM files
    //!        (PS3.10) and for a directory with at least one such file. Files without
    //!        them are recognized by isOfType() from the start of their data set.
    static bool hasDicomPrefix(const QString& fileName);
    //! @brief a new CDicomFile (not opened) if isOfType(), otherwise NULL
    static CMedIOData* createFromFile(const QString& fileName);

    //! a series found by seriesOf()
    struct Series {
      Series() : number(0), images(0) { }

      QString instanceUID;     //!< Series Instance UID (0020,000E)
      QString modality;        //!< Modality (0008,0060), e.g. "PT"
      QString description;     //!< Series Description (0008,103E)
      int number;              //!< Series Number (0020,0011)
      int images;              //!< number of files with an image
    };
    //! @brief the series with images in a directory (for a file: its series)
    static QList<Series> seriesOf(const QString& fileName);

    //! @brief the series to open, for a directory with several series (to be set before
    //!        open(); empty: the series of the file, or the only series of the directory)
    void setSeriesInstanceUID(const QString& uid);
    //! @brief the series chosen, or the series opened
    QString seriesInstanceUID() const;

    //! @brief read the series (QIODevice::ReadOnly)
    //! @return false if the series cannot be read, openError() gives the reason
    bool open(QIODevice::OpenModeFlag mode);
    void close();

    CMedIOData::Format dataFormat() const;

    //! @brief the reason why the last open() failed (empty if it did not)
    QString openError() const;

    //! @brief number of volumes of the series: its frames 1..numFrames() (0 if it is not open)
    int numFrames() const;
    //! @brief the files of the open series, frame by frame in the order of the slices
    QStringList seriesFileNames() const;

    //! @brief the main header of the series (to be deleted by the caller)
    bool readMainHeader(CDicomMainHeader*& mainHeader);
    //! @brief the header of a frame (to be deleted by the caller); frame -1: the first one
    bool readSubHeader(CDicomFrameHeader*& frameHeader, short frame = -1);
    //! @brief the voxels of a frame and its header (to be deleted by the caller):
    //!        columns x rows x slices stored values of CDicomFrameHeader::dataType() in
    //!        the byte order of this machine, the columns running fastest
    bool readMatrix(QByteArray*& data, CDicomFrameHeader*& frameHeader, short frame = -1);

    // the format independent methods of CMedIOData with the same names
    using CMedIOData::readMainHeader;
    using CMedIOData::readMatrix;

  private:
    CDicomFile(const CDicomFile&);
    CDicomFile& operator=(const CDicomFile&);

    CDicomFilePrivate* m_pData;
};

#endif // CDICOMFILE_H
