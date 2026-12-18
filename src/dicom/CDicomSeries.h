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


//! @file CDicomSeries.h
//! @brief private helper (not installed): the images of a DICOM series as volumes

#ifndef CDICOMSERIES_H
#define CDICOMSERIES_H

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>
#include <QVector>

#include "CDicomDataSet.h"
#include "CMedIOVolume.h"

class CDicomInstance;

//! DICOM tags of the images of a series
namespace DicomTag {
  const quint32 DirectoryRecordSequence = 0x00041220;            // (0004,1220) SQ
  const quint32 RecordInUseFlag = 0x00041410;                    // (0004,1410) US
  const quint32 ReferencedFileID = 0x00041500;                   // (0004,1500) CS
  const quint32 ImageType = 0x00080008;                          // (0008,0008) CS
  const quint32 SOPClassUID = 0x00080016;                        // (0008,0016) UI
  const quint32 SOPInstanceUID = 0x00080018;                     // (0008,0018) UI
  const quint32 StudyDate = 0x00080020;                          // (0008,0020) DA
  const quint32 SeriesDate = 0x00080021;                         // (0008,0021) DA
  const quint32 AcquisitionDate = 0x00080022;                    // (0008,0022) DA
  const quint32 AcquisitionDateTime = 0x0008002A;                // (0008,002A) DT
  const quint32 StudyTime = 0x00080030;                          // (0008,0030) TM
  const quint32 SeriesTime = 0x00080031;                         // (0008,0031) TM
  const quint32 AcquisitionTime = 0x00080032;                    // (0008,0032) TM
  const quint32 Modality = 0x00080060;                           // (0008,0060) CS
  const quint32 TimezoneOffsetFromUTC = 0x00080201;              // (0008,0201) SH
  const quint32 SeriesDescription = 0x0008103E;                  // (0008,103E) LO
  const quint32 SliceThickness = 0x00180050;                     // (0018,0050) DS
  const quint32 SpacingBetweenSlices = 0x00180088;               // (0018,0088) DS
  const quint32 TriggerTime = 0x00181060;                        // (0018,1060) DS
  const quint32 RadiopharmaceuticalStartTime = 0x00181072;       // (0018,1072) TM
  const quint32 RadionuclideHalfLife = 0x00181075;               // (0018,1075) DS
  const quint32 RadiopharmaceuticalStartDateTime = 0x00181078;   // (0018,1078) DT
  const quint32 ActualFrameDuration = 0x00181242;                // (0018,1242) IS
  const quint32 FrameAcquisitionDateTime = 0x00189074;           // (0018,9074) DT
  const quint32 FrameReferenceDateTime = 0x00189151;             // (0018,9151) DT
  const quint32 FrameAcquisitionDuration = 0x00189220;           // (0018,9220) FD
  const quint32 DecayCorrectionDateTime = 0x00189701;            // (0018,9701) DT
  const quint32 DecayCorrected = 0x00189758;                     // (0018,9758) CS
  const quint32 AttenuationCorrected = 0x00189759;               // (0018,9759) CS
  const quint32 ScatterCorrected = 0x00189760;                   // (0018,9760) CS
  const quint32 DeadTimeCorrected = 0x00189761;                  // (0018,9761) CS
  const quint32 GantryMotionCorrected = 0x00189762;              // (0018,9762) CS
  const quint32 PatientMotionCorrected = 0x00189763;             // (0018,9763) CS
  const quint32 CountLossNormalizationCorrected = 0x00189764;    // (0018,9764) CS
  const quint32 RandomsCorrected = 0x00189765;                   // (0018,9765) CS
  const quint32 NonUniformRadialSamplingCorrected = 0x00189766;  // (0018,9766) CS
  const quint32 SensitivityCalibrated = 0x00189767;              // (0018,9767) CS
  const quint32 DetectorNormalizationCorrection = 0x00189768;    // (0018,9768) CS
  const quint32 SeriesInstanceUID = 0x0020000E;                  // (0020,000E) UI
  const quint32 SeriesNumber = 0x00200011;                       // (0020,0011) IS
  const quint32 AcquisitionNumber = 0x00200012;                  // (0020,0012) IS
  const quint32 InstanceNumber = 0x00200013;                     // (0020,0013) IS
  const quint32 ImagePositionPatient = 0x00200032;               // (0020,0032) DS
  const quint32 ImageOrientationPatient = 0x00200037;            // (0020,0037) DS
  const quint32 TemporalPositionIdentifier = 0x00200100;         // (0020,0100) IS
  const quint32 InStackPositionNumber = 0x00209057;              // (0020,9057) UL
  const quint32 TemporalPositionIndex = 0x00209128;              // (0020,9128) UL
  const quint32 DimensionIndexValues = 0x00209157;               // (0020,9157) UL
  const quint32 DimensionIndexPointer = 0x00209165;              // (0020,9165) AT
  const quint32 DimensionIndexSequence = 0x00209222;             // (0020,9222) SQ
  const quint32 SamplesPerPixel = 0x00280002;                    // (0028,0002) US
  const quint32 PhotometricInterpretation = 0x00280004;          // (0028,0004) CS
  const quint32 NumberOfFrames = 0x00280008;                     // (0028,0008) IS
  const quint32 Rows = 0x00280010;                               // (0028,0010) US
  const quint32 Columns = 0x00280011;                            // (0028,0011) US
  const quint32 PixelSpacing = 0x00280030;                       // (0028,0030) DS
  const quint32 CorrectedImage = 0x00280051;                     // (0028,0051) CS
  const quint32 BitsAllocated = 0x00280100;                      // (0028,0100) US
  const quint32 BitsStored = 0x00280101;                         // (0028,0101) US
  const quint32 HighBit = 0x00280102;                            // (0028,0102) US
  const quint32 RescaleIntercept = 0x00281052;                   // (0028,1052) DS
  const quint32 RescaleSlope = 0x00281053;                       // (0028,1053) DS
  const quint32 MeasurementUnitsCodeSequence = 0x004008EA;       // (0040,08EA) SQ
  const quint32 RealWorldValueMappingSequence = 0x00409096;      // (0040,9096) SQ
  const quint32 RealWorldValueIntercept = 0x00409224;            // (0040,9224) FD
  const quint32 RealWorldValueSlope = 0x00409225;                // (0040,9225) FD
  const quint32 RadiopharmaceuticalInformationSequence = 0x00540016;   // (0054,0016) SQ
  const quint32 DetectorInformationSequence = 0x00540022;        // (0054,0022) SQ
  const quint32 SliceVector = 0x00540080;                        // (0054,0080) US
  const quint32 NumberOfSlices = 0x00540081;                     // (0054,0081) US
  const quint32 Units = 0x00541001;                              // (0054,1001) CS
  const quint32 DecayCorrection = 0x00541102;                    // (0054,1102) CS
  const quint32 FrameReferenceTime = 0x00541300;                 // (0054,1300) DS
  const quint32 ImageIndex = 0x00541330;                         // (0054,1330) US
  const quint32 GridFrameOffsetVector = 0x3004000C;              // (3004,000C) DS
  const quint32 DoseGridScaling = 0x3004000E;                    // (3004,000E) DS
  const quint32 SharedFunctionalGroupsSequence = 0x52009229;     // (5200,9229) SQ
  const quint32 PerFrameFunctionalGroupsSequence = 0x52009230;   // (5200,9230) SQ
}

//! key of the section of the header attributes with the other elements of a series
const char* const DicomSection = "DICOM";

//! key of the attributes of a frame with those of its slices, if they differ: an array
//! with an object per slice in the order of the planes of the volume, which holds the
//! frame attributes and the elements (section "DICOM") the slice has and not all slices
//! of the volume, and its position
const char* const SlicesKey = "Slices";
//! key of the position of a slice in the object of the slice: Image Position (Patient)
const char* const SlicePositionKey = "ImagePositionPatient";

//! @class CDicomSeries
//! @brief the images of one DICOM series, sorted into volumes
//!
//! A series is given by a directory holding its files or by one of its files; the other
//! files of the series are those of the same directory with the same Series Instance
//! UID. Sub directories are not searched.
//!
//! Media: a series is also given by the DICOMDIR of a medium (PS3.10), or by the
//! directory that holds a DICOMDIR and no images itself, and its Series Instance UID.
//! Its files are then among those the records of the DICOMDIR refer to with their
//! Referenced File ID, below the directory of the DICOMDIR (also if the case of the
//! letters of their names differs); records that are not in use are left out. The
//! series of a file is told by the file itself. A series is not read if a file the
//! DICOMDIR refers to does not exist.
//!
//! Compressed pixel data: the frames of images in the transfer syntaxes RLE Lossless and
//! JPEG Lossless (Process 14) are decoded when their volume is read (CDicomCodec.h);
//! series in the other transfer syntaxes with compressed pixel data are not read.
//!
//! Multi-frame images: every frame of a multi-frame image is an image of the series,
//! like the image of a file with one image. Read are
//! - images with functional groups (Enhanced PET, MR and CT, the legacy converted
//!   images and others): the elements of a frame are those of the file without the
//!   functional groups, the functional groups all frames share and the ones of the
//!   frame. The functional groups that hold the position, the orientation and the
//!   spacing of a frame, its scaling, its times and the attributes of a frame are given
//!   by the elements of their item (Pixel Measures, Frame Content, Plane Position,
//!   Plane Orientation, Pixel Value Transformation, Frame VOI LUT, PET Frame Correction Factors and
//!   the unassigned converted attributes of legacy converted images), the other ones
//!   stay the sequences they are. Without a Pixel Value Transformation the values are
//!   scaled with the slope and the intercept of the first Real World Value Mapping.
//! - reconstructed tomographic NM images (Image Type RECON TOMO and RECON GATED TOMO):
//!   the first slice has the position and orientation of the Detector Information
//!   Sequence, the slices of the Slice Vector follow at the Spacing Between Slices
//!   along its normal (against it if the spacing is negative).
//! - RT Dose: the planes at the offsets of the Grid Frame Offset Vector, scaled with
//!   Dose Grid Scaling.
//! Other multi-frame images, whose frames have no positions (planar NM images,
//! ultrasound, secondary captures, ...), are not read.
//!
//! Volumes: the images of a series lie at the positions of the slices of a volume,
//! which are told by their Image Position (Patient) along the normal of the slices. A
//! series with several images per position (the frames of a dynamic study, gates) has
//! as many volumes: the images of a position are put in order by the first of these
//! values that differs between all of them: the index of PET images (Image Index and
//! Number of Slices), Frame Reference Time, the acquisition date and time (of a frame:
//! Frame Acquisition DateTime or Frame Reference DateTime), Temporal Position
//! Identifier (of a frame: Temporal Position Index), Trigger Time, Acquisition Number,
//! Instance Number, the Dimension Index Values of a frame without its position in the
//! stack, and for NM images the number of the frame, as their frames are ordered by
//! the vectors of the Frame Increment Pointer.
//!
//! Geometry: the voxels of a volume are those of its images, the columns of an image
//! running fastest, the slices in the direction of the normal of the images (the cross
//! product of the row and the column direction of Image Orientation (Patient)). The
//! affine of a volume is made of the Image Position (Patient) of its first and last
//! slice, the directions and Pixel Spacing, so that it also describes slices that are
//! shifted against each other (a tilted gantry). A series is only read if every volume
//! has a slice at every position and the slices are equidistant.
//!
//! Values: physical value = stored value x Rescale Slope + Rescale Intercept of the
//! image, which are the scale factor of the plane and the intercept of the volume. The
//! volumes of a series whose images have different intercepts are given with their
//! physical values (float32, or float64 for stored values of 32 bits).
//! PET images of Philips with their values in counts (Units CNTS) are given in the unit
//! of the factor of their private elements (creator "Philips PET Private Group"):
//! (7053,xx09), Activity Concentration Scale Factor, to Bq/ml (Units BQML), or without
//! it (7053,xx00), SUV Scale Factor, to the SUV of the body weight (Units GML). Slope
//! and intercept are multiplied with the factor, the attribute Units is the new unit.
//!
//! Attributes: the main attributes (CMedIOHeaderDictionary) are those of the first slice
//! of the first volume, the frame attributes those of the first slice of every volume
//! that all slices of the volume have with the same value. AcquisitionDateTime is the
//! one of the slice of the first volume that was acquired first.
//! An image with functional groups that has no Units gives the unit of its first Real
//! World Value Mapping (a UCUM code of the PET units, e.g. "Bq/ml" as BQML).
//! The other elements are given in the section "DICOM" of the attributes, as JSON (see
//! CDicomDataSet::toJson() and docs/dicom.md): in the main attributes the elements that
//! are the same in all images of the series, in the attributes of a volume those that
//! are the same in its images but not in the whole series. Elements that differ between
//! the images of a volume are given with its slices (SlicesKey): for every slice the
//! frame attributes and the section "DICOM" of these elements, and its position; values
//! of more than 256 bytes are left out there. Left out are the elements of the attributes
//! (a code sequence with more than the code of its attribute is kept), the elements
//! describing the matrix, the stored values, their scaling and the position of an image,
//! which the volumes give, those describing the frames of a multi-frame image (the
//! vectors of an NM image, the dimensions and stacks of an image with functional
//! groups, the offsets and the scaling of RT Dose), group lengths, overlays and curves,
//! and values longer than 1 MiB (of a volume: 4096 bytes).
//!
//! Timing: the duration of a volume is its Actual Frame Duration (of a frame without:
//! Frame Acquisition Duration). Its start relative to
//! the start of the series is taken from the Frame Reference Time, which is the mean
//! time of the frame, with or without the weights of the decay: whichever makes the
//! frames follow each other without gaps, as a series usually has them. Without Frame
//! Reference Time the volumes start at their acquisition date and time, relative to the
//! first one, or follow each other. A volume whose slices have times of their own (bed
//! positions, continuous bed motion) lasts from the first start to the last end of its
//! slices: by their acquisition times and durations, if these times differ, otherwise
//! with the Frame Reference Time as the middle of the acquisition of a slice.
class CDicomSeries
{
  public:
    //! what a path holds of one series
    struct Info {
      Info() : number(0), images(0) { }

      QString instanceUID;     //!< Series Instance UID
      QString modality;        //!< e.g. "PT"
      QString description;     //!< Series Description
      int number;              //!< Series Number
      int images;              //!< number of images: files with an image, the frames of multi-frame images
    };

    //! a volume of the series
    struct Volume {
      Volume() : dataType(CMedIOVolume::UnknownDataType), intercept(0.0), start(0.0), duration(0.0) { }

      QVector<int> images;               //!< its images in the order of the slices
      CMedIOVolume::DataType dataType;   //!< data type of the values readVolume() gives
      QVector<double> scaleFactors;      //!< scale factor of every slice
      double intercept;
      double affine[3][4];               //!< LPS position (mm) of voxel (column, row, slice)
      double start;                      //!< s
      double duration;                   //!< s
      QJsonObject attributes;            //!< frame attributes (see above)
    };

    CDicomSeries();

    void clear();
    bool isEmpty() const;

    //! @brief the series a directory holds, or the series of a file
    //! @return false if the path does not exist or holds no DICOM images
    static bool list(const QString& path, QList<Info>& series, QString& error);

    //! @brief read the images of a series
    //! @param path a directory or a file of the series
    //! @param seriesInstanceUID the series to read; empty: the series of the file, or
    //!        the only series of the directory
    //! @return false if there is no such series or its images are no volumes (see
    //!         above); error tells why
    bool load(const QString& path, const QString& seriesInstanceUID, QString& error);

    QString seriesInstanceUID() const;
    QString modality() const;
    QString sopClassUID() const;
    //! @brief the files of the series, volume by volume in the order of the slices; a
    //!        file with several slices (a multi-frame image) is given once, where its
    //!        first slice is
    QStringList fileNames() const;

    //! @brief matrix size: columns, rows, slices
    int dimension(int axis) const;
    int numVolumes() const;
    const Volume& volume(int index) const;
    //! @brief the main attributes of the series (see above)
    QJsonObject attributes() const;

    //! @brief the values of a volume in the byte order of this machine: columns x rows x
    //!        slices values of the data type of the volume
    bool readVolume(int index, QByteArray& data, QString& error) const;

    //! @brief true for the elements that are no part of the section "DICOM": group
    //!        lengths, the pixels with their overlays and curves, the character set, and
    //!        what the volumes give (the matrix, the stored values, their scaling, the
    //!        position of an image and what describes the frames of a multi-frame image)
    static bool isLayoutElement(quint32 tag);

    //! @brief the time within a frame that its Frame Reference Time gives if it is
    //!        weighted with the decay: the time the activity equals its mean of the
    //!        frame at (the middle of the frame without a half life)
    //! @param duration of the frame (s)
    //! @param halfLife of the radionuclide (s), 0 if unknown
    static double meanTime(double duration, double halfLife);

  private:
    // an image: a file of the series, or a frame of a multi-frame image
    struct Image {
      Image();

      QString fileName;
      int frame;                 // of a multi-frame image, from 0
      QString problem;           // why the image is no slice of a volume, empty if it can be one
      QString seriesInstanceUID;
      QString sopClassUID;
      QString modality;
      QString description;
      int seriesNumber;
      QString transferSyntax;    // its name
      bool encapsulated;         // the pixel data is compressed
      bool decodable;            // the compression is decoded
      qint64 pixelLength;        // bytes of the pixel data, -1 if it is encapsulated
      bool complete;             // the file holds all of its pixel data
      QString pixelProblem;      // why the frames of compressed pixel data cannot be read, empty if they can

      quint32 pixelTag;
      int rows;
      int columns;
      int samples;
      int numberOfFrames;
      QString photometric;
      int bitsAllocated;
      int bitsStored;
      int highBit;
      bool isSigned;

      bool hasPosition;
      bool hasOrientation;
      bool hasSpacing;
      double position[3];
      double orientation[6];
      double spacing[2];         // between the rows, between the columns
      double thickness;          // Spacing Between Slices or Slice Thickness, 0 if unknown
      double location;           // position along the normal

      double slope;
      double intercept;
      QByteArray units;          // the unit a private scale factor gives the values (Units), empty without one

      // values that tell the volumes apart, in the order they are tried
      enum Key { PetIndex = 0, ReferenceTime, AcquisitionTime, TemporalPosition, Trigger, AcquisitionNumber,
                 InstanceNumber, DimensionIndex, FrameNumber, KeyCount };
      bool hasKey[KeyCount];
      double key[KeyCount];
      QVector<double> dimensionIndex;   // Dimension Index Values without the position in the stack

      bool hasDuration;
      double duration;           // Actual Frame Duration (ms)
      double halfLife;           // s, 0 if unknown

      // for the section "DICOM" of the attributes, until the attributes are set
      QByteArray characterSet;   // Specific Character Set
      CDicomDataSet varying;     // its elements that are not the same in all images of the series
    };

    static bool describe(const CDicomInstance& instance, QList<Image>& images, QList<CDicomDataSet>& dataSets, bool all);
    static void describeImage(const CDicomDataSet& d, Image& image);
    static CDicomDataSet imageDataSet(const CDicomInstance& instance, int frame);
    static QString nameOf(const Image& image);
    static void merge(CDicomDataSet& common, QList<Image>& images, Image& image, const CDicomDataSet& dataSet);
    static void append(QList<Image>& found, CDicomDataSet* common, QList<Image>& images, const QList<CDicomDataSet>& dataSets);
    static bool collect(const QString& path, QString& seriesInstanceUID, QList<Image>& images, QList<Info>* series,
                        CDicomDataSet* common, QString& error);
    bool check(QString& error) const;
    bool sortIntoVolumes(QString& error);
    bool setGeometry(QString& error);
    void setTiming();
    bool setAttributes(QString& error);

    QList<Image> m_images;
    CDicomDataSet m_common;      // elements that are the same in all images, until the attributes are set
    QList<Volume> m_volumes;
    QJsonObject m_attributes;
    double m_normal[3];
};

#endif // CDICOMSERIES_H
