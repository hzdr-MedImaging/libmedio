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

//! @file CDicomSeriesWriter.h
//! @brief private helper (not installed): writes volumes as the images of a DICOM series

#ifndef CDICOMSERIESWRITER_H
#define CDICOMSERIESWRITER_H

#include <QByteArray>
#include <QFile>
#include <QJsonObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include "CDicomDataSet.h"
#include "CMedIOVolume.h"

//! @class CDicomSeriesWriter
//! @brief writes the volumes of an image as a new DICOM series: PET images (Positron
//!        Emission Tomography Image Storage), or CT or MR images, one file per slice
//!
//! The images are PET images unless the attributes say the modality CT or MR (Modality in
//! their section DICOM): then they are CT or MR images (CT Image Storage, MR Image
//! Storage) with the elements of these objects and the stored values, sign and intercept
//! of the volumes. Attributes of another modality are refused: its images need the
//! modules of their own information objects (see docs/dicom.md). The images of a series
//! that was read from an Enhanced CT or MR image get the elements of single images for
//! the functional groups and elements of that object (see CDicomClassic.h).
//!
//! The series is written into a directory of its own: begin() creates a temporary
//! directory next to it, the files of the frames are written there, and finish() gives
//! the directory its name when the main header and all frames were written. Until then,
//! and if writing fails, there is no new directory; an existing directory is only
//! replaced if it is empty or holds nothing but the images of one DICOM series.
//!
//! One multi-frame image: a series whose name is a file with the extension ".dcm" (see
//! isMultiFramePath()) is written as one file with all of its images as frames, a Legacy
//! Converted Enhanced PET Image (PS3.3 A.72), or the Legacy Converted Enhanced CT or MR
//! Image of a CT or MR series (A.70, A.71). The images are made as for a series of
//! single images, and are converted into the multi-frame image when the series is
//! finished, as DICOM defines the conversion of single images (PS3.4): the elements of
//! the patient, study, series and equipment are those of the image, position,
//! orientation, spacing, scaling, window and times are functional groups, and all other
//! elements are the unassigned converted attributes of all frames (if all images have
//! the same value) or of every frame. The frames are in the order of the images, with
//! their volume and slice as dimensions. The file gets its name when it is complete; an
//! existing file is only replaced if it is a multi-frame image. The pixels of a file
//! have at most 4 GiB. See docs/dicom.md.
//!
//! The files (PS3.10, explicit VR little endian) hold the images IM000001.dcm, ... of
//! frame 1, slice 1, 2, ..., frame 2 and so on. Their elements are
//!
//! - the elements of the section "DICOM" of the main attributes and of the attributes of
//!   the frame (see CDicomSeries), as they are, without those describing the layout of
//!   an image, which are made here,
//! - the main attributes and the frame attributes (CMedIOHeaderDictionary),
//! - new UIDs: Series Instance UID and SOP Instance UID are always new ("2.25." and a
//!   UUID), Study Instance UID and Frame of Reference UID are those of the attributes,
//!   or new ones as well,
//! - the description of the matrix and of the position of every slice (Image Position
//!   and Image Orientation (Patient), Pixel Spacing) from the affine of the volume; the
//!   rows and columns of a volume have to be orthogonal,
//! - the stored values as 16 bit integers with the Rescale Slope of every slice and
//!   Rescale Intercept 0, as PET images have them: 16 bit integers without intercept are
//!   written as they are, with the scale factors of their slices; other values are
//!   written as they are, with the scale factors of their slices, and so are whole
//!   numbers that fit into 16 bits, with Rescale Slope 1 (counts, labels); other values
//!   are rounded to 1/32767 of the largest absolute value of their slice (values that
//!   are no numbers are written as 0, infinite ones as the largest and smallest
//!   integer),
//! - the times: Series Date and Series Time are the reference of the frame times and
//!   those of the section "DICOM", otherwise the AcquisitionDateTime of the attributes
//!   (with its time zone as Timezone Offset From UTC), otherwise the time the series is
//!   written at. Acquisition Date and Time of the images of a frame are those of the
//!   sections, otherwise the Frame Acquisition DateTime a frame of a multi-frame image
//!   has there, otherwise the reference and the start of the frame. The times of such a
//!   frame (Frame Acquisition DateTime, Frame Reference DateTime, Frame Acquisition
//!   Duration) are not written, as the images give them otherwise. Actual Frame Duration
//!   is the duration of the frame. Frame Reference Time is the one of the attributes if
//!   it is the time the activity has its mean of the frame at or the middle of the
//!   frame, the two values series have and CDicomSeries takes the start of a frame
//!   from; otherwise it is the time of the mean (the middle without a half life),
//! - the elements of the slices: if the attributes of a frame have those of its slices
//!   ("Slices", as CDicomSeries gives them for a volume whose slices differ, e.g. in
//!   their times and factors), every image gets the elements and frame attributes of
//!   the slice at its position in place of those of the frame (and the start of its
//!   acquisition of its Frame Reference Time as the middle of it, if the slice gives
//!   none). They are left out if
//!   the slices of the volume are not at these positions (a volume that was resampled
//!   or cut),
//! - the geometry of an image read from a NIfTI or ECAT7 file (its attributes have the
//!   section of the native fields of the format), whose sizes and positions are 32 bit
//!   floating point values: with the seven significant digits of such values, which are
//!   the decimal values they were made of (3.3 instead of 3.30000019073486),
//! - the time zone: with the attribute TimezoneOffsetFromUTC all times of the series
//!   are written in that zone (the times of the day, and the dates with times, which
//!   have an offset of their own),
//! - the code of a PET radionuclide that is only given by its name (the code meaning):
//!   the one of DICOM PS3.16 CID 4020 (MedIOHeaderMapping::petRadionuclideCode()),
//! - the elements a PET image has to have, with the values of the attributes or
//!   defaults (Series Type DYNAMIC or STATIC, Units NONE, Counts Source EMISSION, Decay
//!   Correction NONE, Image Type DERIVED\PRIMARY, Collimator Type NONE, Content Date
//!   and Time the start of the acquisition of the image), and empty where DICOM allows it.
//!   Decay Factor is written for decay corrected images only: the one of the attributes,
//!   or the factor of the half life for a correction to the start of the series.
//!
//! Text is encoded in UTF-8 (Specific Character Set ISO_IR 192, if it has characters
//! beyond ASCII).
class CDicomSeriesWriter
{
  public:
    CDicomSeriesWriter();
    //! a series that was not finished is discarded
    ~CDicomSeriesWriter();

    //! SOP Class UID of the images written: Positron Emission Tomography Image Storage
    static const char* const PETImageStorage;
    //! ... CT Image Storage and MR Image Storage, for the series of these modalities
    static const char* const CTImageStorage;
    static const char* const MRImageStorage;
    //! SOP Class UID of the multi-frame image written: Legacy Converted Enhanced PET Image Storage
    static const char* const LegacyConvertedEnhancedPETImageStorage;
    //! ... Legacy Converted Enhanced CT and MR Image Storage, for the series of these modalities
    static const char* const LegacyConvertedEnhancedCTImageStorage;
    static const char* const LegacyConvertedEnhancedMRImageStorage;

    //! @brief true if a path names a multi-frame image, which holds all images of a
    //!        series in one file: a name with the extension ".dcm" that is no directory.
    //!        All other paths are the directory of a series of single images.
    static bool isMultiFramePath(const QString& path);

    //! @brief true if a multi-frame image can be written as this file: there is no such
    //!        path (but its directory), or it is a DICOM file, which is replaced
    static bool canWriteFile(const QString& fileName, QString& error);
    //! the most images a PET series can have (Image Index is a 16 bit number)
    static const int MaxImages = 65535;

    //! @brief a new unique identifier: "2.25." and the number of a UUID (PS3.5 B.2)
    static QByteArray createUID();

    //! @brief true if a series can be written into the directory: there is no such path
    //!        (but its parent directory), or it is a directory that is empty or holds
    //!        nothing but the images of one DICOM series, which are replaced. It is no
    //!        link, the process can read it and can remove all of its images
    //!        (MedIOFileMode::canEmpty()), also of one that is not writable.
    static bool canWriteInto(const QString& directory, QString& error);

    //! @brief true if the rows and columns of the volume are orthogonal and its slices
    //!        are not within their plane, as DICOM describes images
    static bool hasImageAxes(const CMedIOVolume& volume, QString* error = NULL);

    //! @brief start a new series: creates the temporary directory
    //! @param directory the directory of the series, or the file of a multi-frame image
    //!        (see isMultiFramePath())
    bool begin(const QString& directory, QString& error);
    //! @brief Compresses the pixel data of the images with RLE Lossless (PS3.5 annex G),
    //!        which changes no value: the files of a series, or the frames of a
    //!        multi-frame image, which can then have more than the 4 GiB of pixel data a
    //!        file holds without compression. The setting stays until it is changed.
    void setCompressed(bool rle);
    bool isCompressed() const;

    //! @brief true if the series is written as one multi-frame image
    bool isMultiFrame() const;
    //! @brief true between begin() and finish() or abort()
    bool isActive() const;

    //! @brief The factor the values of the PET series are written with, known after
    //!        setSeries(): 1, unless the values are decay corrected to a time DICOM has no
    //!        term for.
    //!
    //! Decay Correction says to which event the values are corrected: START (the start of
    //! the series, Series Date and Time) or ADMIN (the start of the administration). Values
    //! of an activity or of counts (Units BQML, CNTS, CPS, PROPCNTS, PROPCPS) whose
    //! attributes give no term and another time (DecayCorrectionDateTime, e.g. of a
    //! Siemens Interfile image reconstructed with a reference time of its own) are
    //! written corrected to the start of the series, so that START says what they are:
    //! multiplied by 2^(-t / T) for the time t from the time they are corrected to until
    //! the start of the series and the half life T. The factor is one of the Rescale
    //! Slope of the images, whose stored values stay as they are, of the Decay Factor of
    //! the source and of the windows and real world value mappings of its images; Decay
    //! Correction DateTime is the start of the series then. Without a half life, and for
    //! values of other units, the values are written as they are with START and a
    //! warning, as is a series whose attributes say START themselves.
    double decayScale() const;

    //! @brief the description of the series, before its first volume
    //! @param numFrames number of the volumes (frames 1..numFrames) the series gets
    //! @param attributes the main attributes (see above)
    bool setSeries(int numFrames, const QJsonObject& attributes, QString& error);
    bool hasSeries() const;
    int numFrames() const;
    //! @brief the Series Instance UID of the series that is written (after setSeries()),
    //!        or of the series finished last
    QString seriesInstanceUID() const;

    //! @brief write the images of a frame (1..numFrames()); a frame written before is replaced
    //! @param volume the values, their scaling, the affine and the frame timing; all
    //!        volumes of a series have the same matrix size
    //! @param attributes the attributes of the frame (see above)
    bool writeVolume(int frame, const CMedIOVolume& volume, const QJsonObject& attributes, QString& error);

    //! @brief complete the series: its directory gets its name
    //! @return false (and nothing is left behind) if the series is not complete or the
    //!         directory cannot be replaced
    bool finish(QString& error);
    //! @brief discard the series
    void abort();

    //! @brief the files of the series finished last, frame by frame in the order of the slices
    QStringList fileNames() const;

  private:
    CDicomSeriesWriter(const CDicomSeriesWriter&);
    CDicomSeriesWriter& operator=(const CDicomSeriesWriter&);

    //! the modalities whose images are written
    enum Modality { PET, CT, MR };

    QString imageName(int index) const;
    CDicomDataSet multiFrameDataSet() const;
    void completeImage(CDicomDataSet& image);

    QString m_directory;       //!< the directory of the series, or the file of the multi-frame image
    QString m_temporary;       //!< the directory the files are written into
    bool m_bMultiFrame;        //!< the images are the frames of one file
    bool m_bCompressed;        //!< the pixel data is written with RLE Lossless
    QVector<CDicomDataSet> m_images;   //!< multi-frame: the elements of every image, in the order of the frames
    QVector<double> m_smallest;        //!< ... and its smallest and largest stored value
    QVector<double> m_largest;
    QFile m_pixels;            //!< multi-frame: the pixels of the frames, until the file is written
    double m_spacing;          //!< distance of the slices of the volumes along their normal (mm), 0 if they have one slice
    bool m_bSeries;
    Modality m_modality;       //!< of the series (Modality PT, CT or MR)
    bool m_bDefaultsWarned;    //!< elements an image needs were given a default value, which was told once
    int m_representation;      //!< multi-frame, CT and MR: how the values of the frames are stored (-1: no frame yet)
    int m_frames;
    CDicomDataSet m_series;    //!< the elements all images have
    QByteArray m_seriesUID;
    qint64 m_reference;        //!< Series Date and Time: local time in microseconds since 1970
    bool m_bReferenceKnown;    //!< ... is a time of the image (not the time the series is written at)
    double m_halfLife;         //!< s, 0 if unknown
    bool m_bDecayCorrected;    //!< Decay Correction is START
    bool m_bDecayNone;         //!< Decay Correction is NONE
    double m_decayScale;       //!< the factor the values are written with, see decayScale(): 1 unless their decay
                               //!< correction is converted to the start of the series
    bool m_bFloatGeometry;     //!< the positions and sizes of the voxels come from 32 bit floating point values
    int m_dimensions[3];       //!< of the volumes, 0 before the first one
    QSet<int> m_written;       //!< the frames written
    QStringList m_fileNames;   //!< of the series finished last
    QByteArray m_finishedUID;  //!< its Series Instance UID
};

#endif // CDICOMSERIESWRITER_H
