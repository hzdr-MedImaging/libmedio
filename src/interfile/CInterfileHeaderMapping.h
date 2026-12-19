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

//! @file CInterfileHeaderMapping.h
//! @brief private: the format independent header attributes of Interfile headers
//!        (see CMedIOHeaderMapping.h and docs/interfile.md)

#ifndef CINTERFILEHEADERMAPPING_H
#define CINTERFILEHEADERMAPPING_H

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QPair>
#include <QString>

class CInterfileKeys;

namespace InterfileMapping {

//! @brief units of the physical values as attribute Units: Bq/ml, Bq/cc, BQML, ... are
//!        "BQML" (DICOM), kBq/ml, kBq/cc, KBQCC "KBQCC" (as libmedio gives the values of
//!        PMOD's NIfTI files), 1/cm "1CM"; the other terms of DICOM for the units of PET
//!        images (PROPCPS, CNTS, ..., see MedIOHeaderMapping::petUnits()) are these terms,
//!        whatever their case; other units are returned as given. The values are not
//!        converted.
QString units(const QString& units);

//! @brief true for the keys describing the layout, scaling, geometry or timing of
//!        the image data (normalized names, see CInterfileKeys::normalizedName()):
//!        they are not part of the "Interfile" section of the attributes
bool isLayoutKey(const QString& name);

//! @brief the keys [begin, end) that are no layout keys as JSON object: the keys as
//!        written, repeated keys as array of their values (empty values are left out)
QJsonObject section(const CInterfileKeys& keys, int begin, int end);

//! @brief attributes of a main header: patient, study, equipment, radiopharmaceutical,
//!        energy window, units, reconstruction, and what the header says about the
//!        corrections of the values with the terms of DICOM (CorrectedImage of "applied
//!        corrections", DecayCorrection of "%decay correction" and its reference time,
//!        RandomsCorrectionMethod, ConvolutionKernel of the filter keys, AxialAcceptance
//!        of "%maximum ring difference") and, for Siemens headers, the kind of the
//!        series (SeriesType: a whole body or a dynamic acquisition), see docs/interfile.md
//! @param keys the keys of the main header and the range of its general keys
//! @param dataSet the image header of the first data set of a Siemens main header
//!        (keys not given by the main header are taken from it), or NULL
//! @param units the units of the first frame (see units())
QJsonObject mainAttributes(const CInterfileKeys& keys, int begin, int end, const CInterfileKeys* dataSet,
                           const QString& units);

//! @brief attributes of a frame: ActualFrameDuration (ms), DecayFactor (the decay
//!        correction factor of the planes of a decay corrected Siemens image, 10th value
//!        of "%image info[n]"), ScatterFractionFactor (their scatter fraction, 11th
//!        value; both of the planes that were acquired in the frame, if they have the
//!        same one) and the keys [begin, end) as section "Interfile"; the data set of a sinogram has its type ("scan data type",
//!        e.g. "prompts", "randoms") and TOF bin ("TOF bin", counted from 1 in the order
//!        of the file) in this section
//!        Files written by libmedio give the attributes of frame number index (counted
//!        from 1 in the header, 0: none) with keys of their own, see keysOfFrameAttributes()
QJsonObject frameAttributes(const CInterfileKeys& keys, int begin, int end, double duration,
                            const QString& scanDataType = QString(), int tofBin = 0, int index = 0);

//! @brief the slices of a frame of a Siemens image whose planes have values of their own
//!        (an acquisition with continuous bed motion): "Slices" of the attributes of the
//!        frame, as a DICOM series gives them (docs/dicom.md), an object per plane of the
//!        data file with its position (ImagePositionPatient) and what the planes differ
//!        in: ActualFrameDuration (ms) and FrameReferenceTime (ms, the middle of the
//!        acquisition of the plane after the start of the series), DecayFactor and
//!        ScatterFractionFactor, of the values 13, 12, 10 and 11 of "%image info[n]".
//!        A plane has the values of the entry with its z position (the 2nd value), which
//!        is the entry that describes it (docs/interfile.md). An entry with the
//!        duration 0 is a plane that was not acquired in the frame (a frame of such an
//!        acquisition during which only a part of the planes was in the field of view):
//!        its object has the position only, so that the slice has the values of the
//!        frame, and its other values count for nothing. Empty if the planes do not
//!        differ or have no image info.
//! @param startTime start of the frame (s)
//! @param affine position of the voxels of the frame (LPS, mm)
//! @param planes number of planes of the frame
//! @param unassigned set to true if the slices cannot be given although the header has
//!        image info: entries are missing or cannot be read, or the planes differ, but
//!        not every plane has the one entry at its position
QJsonArray sliceAttributes(const CInterfileKeys& keys, int begin, int end, double startTime, const double affine[3][4],
                           int planes, bool* unassigned = NULL);

//! @brief the keys of a header written by libmedio for the attributes of a main header
//!        (key as written, value), read again by mainAttributes(): patient, study,
//!        equipment, radiopharmaceutical (with the name of the isotope), energy window, units, reconstruction
//!        and corrections;
//!        times with a zone are written in UTC ("GMT+00:00" in the name of the key)
QList<QPair<QString, QString> > keysOfAttributes(const QJsonObject& attributes);

//! @brief the keys of a header written by libmedio for the attributes of frame number
//!        index (key with the index, value), read again by frameAttributes():
//!        "decay correction factor[f]" (DecayFactor), "dead time correction factor[f]"
//!        (DeadTimeFactor), "frame reference time (sec)[f]" (FrameReferenceTime, ms) and
//!        "scatter fraction factor[f]" (ScatterFractionFactor).
//!        They are no keys of STIR, which has none for these values; the duration and
//!        start time of the frame are written with the layout of the data
QList<QPair<QString, QString> > keysOfFrameAttributes(const QJsonObject& attributes, int index);

//! @brief the reconstruction method of the frames, if the attributes of the main
//!        header have none and all frames have the same (e.g. the frames of an ECAT7
//!        file, which gives the method of its reconstruction type with every frame);
//!        empty otherwise
QString reconstructionMethodOfFrames(const QJsonObject& mainAttributes, const QList<QJsonObject>& frames);

} // namespace InterfileMapping

#endif // CINTERFILEHEADERMAPPING_H
