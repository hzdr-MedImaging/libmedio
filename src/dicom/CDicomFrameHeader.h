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


//! @file CDicomFrameHeader.h
//! @brief contains the definition of the class CDicomFrameHeader

#ifndef CDICOMFRAMEHEADER_H
#define CDICOMFRAMEHEADER_H

#include <QString>

#ifndef __MEDIO_PRIVATE__
#include <CMedIOHeader>
#include <CMedIOVolume>
#else
#include <CMedIOHeader.h>
#include <CMedIOVolume.h>
#endif

class CDicomFrameHeaderPrivate;

//! @class CDicomFrameHeader
//! @brief the description of one volume of a DICOM image series (see CDicomFile)
//!
//! A volume is made of the images (slices) of one frame of the series.
//! CDicomFile::readMatrix() gives its voxels in the order of the images (the columns
//! of an image running fastest, then its rows, then the slices in the direction of the
//! normal of the images) as stored values of dataType() in the byte order of this
//! machine:
//!
//!   physical value = stored value x scaleFactor(slice) + intercept()
//!
//! with the Rescale Slope of every image and the Rescale Intercept of the images. The
//! volumes of a series whose images have different intercepts are given with their
//! physical values (float32 or float64, scale factors 1, intercept 0).
//!
//! The format independent attributes (attributes()) are the frame attributes of the
//! first slice of the volume, e.g. ActualFrameDuration, FrameReferenceTime, DecayFactor
//! and DeadTimeFactor, if all of its slices have them with the same value; the values
//! the slices differ in are given with every slice ("Slices", see CDicomSeries.h).
class CDicomFrameHeader : public CMedIOHeader
{
  public:
    //! @brief constructor
    //! @param file the series the header belongs to (load() reads it from there)
    //! @param frame the number of the frame
    CDicomFrameHeader(CMedIOData* file = NULL, short frame = -1);
    CDicomFrameHeader(const CDicomFrameHeader& src);
    virtual ~CDicomFrameHeader();

    //! @brief copy of another DICOM frame header (other headers: nothing is copied)
    CMedIOHeader& operator=(const CMedIOHeader& src);
    CDicomFrameHeader& operator=(const CDicomFrameHeader& src);

    // CMedIOHeader interface
    void clear();
    //! @brief read the header of frame() from the CDicomFile it belongs to
    bool load();
    //! @brief the header of a volume is written with its images (CDicomFile): false
    bool save() const;
    CMedIOHeader::Format headerFormat() const;
    using CMedIOHeader::convertFrom;
    //! @brief copy of a DICOM frame header (header1); false for other headers
    bool convertFrom(const CMedIOHeader* header1, const CMedIOHeader* header2 = NULL);
    CMedIOHeader* clone() const;

    //! @brief number of the frame (1..n)
    short frame() const;
    void setFrame(short frame);

    //! @brief matrix size: columns, rows, slices
    int dimension(int axis) const;
    //! @brief set the matrix size; the scale factors of the slices are reset to 1
    void setDimensions(int nx, int ny, int nz);

    //! @brief data type of the values
    CMedIOVolume::DataType dataType() const;
    void setDataType(CMedIOVolume::DataType type);

    //! @brief scaling: physical value = stored value x scaleFactor(slice) + intercept()
    //!        (slice 0..n-1; 1 for a slice the volume does not have)
    double scaleFactor(int slice = 0) const;
    void setScaleFactor(int slice, double factor);
    double intercept() const;
    void setIntercept(double intercept);

    //! @brief position of the voxels: affine m (3 x 4) transforming voxel (column, row,
    //!        slice) into DICOM patient coordinates (LPS, mm)
    void affine(double m[3][4]) const;
    void setAffine(const double m[3][4]);

    //! @brief start of the acquisition of the volume relative to the start of the
    //!        series and its duration (s)
    double frameStart() const;
    double frameDuration() const;
    void setTiming(double start, double duration);

  private:
    CDicomFrameHeaderPrivate* m_pData;
};

#endif // CDICOMFRAMEHEADER_H
