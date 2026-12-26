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
class CDicomClient;

//! @class CDicomFile
//! @brief the images of a DICOM series (PS3.10 files with one image, or multi-frame images)
//!
//! DICOM stores an image as a series of files, one per slice (and per frame of a
//! dynamic study), which are held in a directory, or as multi-frame images, whose
//! frames are slices. The file name of a CDicomFile is
//! that directory, or any file of the series; the other files of the series are found
//! in the same directory by their Series Instance UID (sub directories are not
//! searched). A directory with several series cannot be opened as such: give a file of
//! the series, or choose it with setSeriesInstanceUID(); seriesOf() lists the series.
//! A medium is opened with its DICOMDIR, or with the directory that holds the DICOMDIR
//! and no images itself: its series are those of the files the DICOMDIR refers to (see
//! docs/dicom.md).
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
//! little and big endian, deflated explicit VR little endian) and with pixel data
//! compressed with RLE Lossless or JPEG Lossless (Process 14), of any modality with
//! Image Position (Patient). The frames of multi-frame images are read like the images
//! of files with one image, if they are slices: images with functional groups (Enhanced
//! PET, MR and CT, legacy converted images), reconstructed tomographic NM images and RT
//! Dose (see CDicomSeries and docs/dicom.md). Pixel data compressed with other methods
//! (the other JPEG processes, JPEG-LS, JPEG 2000, ...) and multi-frame images whose
//! frames have no positions are not supported; openError() tells why a series cannot be
//! opened.
//!
//! A new series is written like the files of the other formats: open() it with
//! QIODevice::WriteOnly, write the main header and then the frames with writeMatrix(),
//! or use the format independent methods of CMedIOData (writeMainHeader(),
//! writeVolume(), writeMatrix()). The file name is the directory of the new series,
//! which gets one file per slice (IM000001.dcm, ...). Written are PET images (Positron
//! Emission Tomography Image Storage, explicit VR little endian) with 16 bit integers
//! and the scale factor of every slice, or CT or MR images if the main header says that
//! modality (CT Image Storage, MR Image Storage: with the stored values, sign and
//! intercept of the volumes); a main header of another modality is refused. The series
//! gets a new Series Instance UID and new SOP Instance UIDs; Study Instance UID and Frame
//! of Reference UID are those of the attributes, if they have them. See docs/dicom.md
//! for the elements written.
//!
//! The files are written into a temporary directory next to the one of the series, which
//! gets its name when the series is closed and its main header and all frames of the
//! main header were written: until then, and if writing fails, there is no new
//! directory, and an existing one is left as it is. An existing directory is replaced
//! if it is empty or holds nothing but the images of one DICOM series; a series is not
//! written into a directory with other files. finish() closes the series and tells
//! whether it was written.
//!
//! A file name with the extension ".dcm" that is no directory is one file with all
//! images of the new series as its frames instead: a multi-frame image (Legacy Converted
//! Enhanced PET, CT or MR Image Storage), which is read as the series of these images. It gets its
//! name when it is complete as well, and an existing file is replaced if it is a
//! multi-frame image. See docs/dicom.md.
//!
//! The file name can also be the location of a series at a DICOM node of the network,
//! "dicom://<AE title>@<host>[:<port>]/<Study Instance UID>/<Series Instance UID>" (see
//! CDicomLocation): open() retrieves the series from the node into a temporary
//! directory, from which it is read like any other; the directory is removed when the
//! series is closed. A location that names a study only is its series if it has one,
//! or the one chosen with setSeriesInstanceUID(); seriesOf() queries the node for the
//! series of the study. A new series with the location of a node as its name,
//! "dicom://<AE title>@<host>[:<port>]", is written into a temporary directory and sent
//! to the node when it is complete: finish() tells whether the node has stored all of
//! its images. A series that is aborted, or not completed, is not sent. What a node has
//! stored cannot be taken back: if sending fails in the middle, a part of the images is
//! at the node. client() is the client of these transfers; it has the settings of the
//! environment (CDicomClient::setFromEnvironment()). See docs/dicom-network.md.
class CDicomFile : public CMedIOData
{
  public:
    //! @param fileName the directory of the series, one of its files, the DICOMDIR of a
    //!        medium, or the location of a series or of a node (see CDicomLocation)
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
      int images;              //!< number of images: files with an image, the frames of multi-frame images
    };
    //! @brief the series with images in a directory (for a file: its series; for the
    //!        DICOMDIR of a medium: the series of the files it refers to; for the location
    //!        of a study at a node: the series the node has of it, which it is queried
    //!        for with the settings of the environment, see CDicomClient)
    static QList<Series> seriesOf(const QString& fileName);

    //! @brief true if the file name is the location of a series or of a node
    bool isRemote() const;
    //! @brief The client that retrieves the series of a location, or sends a new series
    //!        to the node of one. It has the settings of the environment
    //!        (CDicomClient::setFromEnvironment()); change them before open().
    CDicomClient& client();
    //! @brief the directory with the files of the series of a location while it is open
    //!        for reading: a temporary one, which is removed when the series is closed
    QString localDirectory() const;

    //! @brief the series to open, for a directory with several series (to be set before
    //!        open(); empty: the series of the file, or the only series of the directory)
    void setSeriesInstanceUID(const QString& uid);
    //! @brief the series chosen, or the series opened
    QString seriesInstanceUID() const;

    //! @brief read the series (QIODevice::ReadOnly) or start a new one (QIODevice::WriteOnly)
    //! @return false if the series cannot be read or its directory cannot be written,
    //!         openError() gives the reason
    bool open(QIODevice::OpenModeFlag mode);
    //! @brief close the series; a new series is completed as by finish()
    void close();
    //! @brief close the series without completing a new one, also if all of its frames
    //!        were written: nothing of it is left, and an existing series or multi-frame
    //!        image of the name stays as it is (see CMedIOData::abort())
    void abort();
    //! @brief close the series. A new series gets its directory now, if its main header
    //!        and all of its frames were written without an error.
    //! @return false if a new series could not be written (there is no new directory
    //!         then, openError() gives the reason); true for a series opened for reading
    bool finish();

    CMedIOData::Format dataFormat() const;

    //! how the pixel data of a new series is written
    enum Compression { NoCompression = 0,   //!< as it is (explicit VR little endian), the default
                       RLELossless          //!< compressed with RLE Lossless (PS3.5 annex G), which changes no value
                     };

    //! @brief Selects how the pixel data of the series that is written with this object
    //!        is stored: without compression (the default) or with RLE Lossless, a
    //!        compression without loss that needs no further library and that the common
    //!        DICOM toolkits read (pydicom, DCMTK, GDCM). The files of a series of single
    //!        images are usually smaller then, and a multi-frame image (".dcm") can hold
    //!        more than the 4 GiB of pixel data a file has room for without compression.
    //!        Set it before the volumes are written.
    void setCompression(Compression compression);
    //! @brief the compression new series are written with (see setCompression())
    Compression compression() const;

    //! @brief the reason why the last open(), write or finish() failed (empty if it did not)
    QString openError() const;

    //! @brief number of volumes of the series: its frames 1..numFrames() (0 if it is not
    //!        open); of a new series the number of frames of its main header
    int numFrames() const;
    //! @brief the files of the open series, frame by frame in the order of the slices (a
    //!        multi-frame image, which holds several slices, once: where its first slice
    //!        is); the files of a new series after it was finished
    QStringList seriesFileNames() const;

    //! @brief the main header of the series (to be deleted by the caller)
    bool readMainHeader(CDicomMainHeader*& mainHeader);
    //! @brief the header of a frame (to be deleted by the caller); frame -1: the first one
    bool readSubHeader(CDicomFrameHeader*& frameHeader, short frame = -1);
    //! @brief the voxels of a frame and its header (to be deleted by the caller):
    //!        columns x rows x slices stored values of CDicomFrameHeader::dataType() in
    //!        the byte order of this machine, the columns running fastest
    bool readMatrix(QByteArray*& data, CDicomFrameHeader*& frameHeader, short frame = -1);

    //! @brief the main header of a new series: its number of frames (numFrames(), at
    //!        least 1) and its attributes. It has to be written before the frames.
    //! @return false for a main header of another modality than PT, openError() gives
    //!         the reason
    bool writeMainHeader(const CDicomMainHeader& mainHeader);
    //! @brief write the images of a frame of a new series
    //! @param data columns x rows x slices stored values of frameHeader.dataType() in the
    //!        byte order of this machine, the columns running fastest
    //! @param frameHeader the matrix size (the same for all frames), the scaling, the
    //!        affine, whose rows and columns have to be orthogonal, the frame timing and
    //!        the attributes of the frame
    //! @param frame the frame 1..n of the main header; -1: frameHeader.frame(), or 1.
    //!        A frame written before is replaced.
    //!
    //! 16 bit integers without intercept are written as they are, with the scale factors
    //! of their slices; other values are rounded to 16 bit integers with a scale factor
    //! per slice (1/32767 of its largest absolute value).
    bool writeMatrix(const QByteArray& data, const CDicomFrameHeader& frameHeader, short frame = -1);

    // the format independent methods of CMedIOData with the same names
    using CMedIOData::readMainHeader;
    using CMedIOData::readMatrix;
    using CMedIOData::writeMainHeader;
    using CMedIOData::writeMatrix;

  private:
    CDicomFile(const CDicomFile&);
    CDicomFile& operator=(const CDicomFile&);

    CDicomFilePrivate* m_pData;
};

#endif // CDICOMFILE_H
