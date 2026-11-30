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

//! @file CMedIOVolume.h
//! @brief contains definition of the class CMedIOVolume

#ifndef CMEDIOVOLUME_H
#define CMEDIOVOLUME_H

#include <QByteArray>
#include <QJsonObject>
#include <QString>

// forward declarations
class CMedIOVolumePrivate;

//! @class CMedIOVolume
//! @brief format independent 3D image volume (one frame)
//!
//! A CMedIOVolume holds the voxel data of one frame of an image file
//! together with the information needed to interpret it, independent of the
//! file format it was read from:
//!
//! - nx x ny x nz voxels in the byte order of this machine, x running fastest
//! - the data type of the stored values and their scaling to physical values:
//!   physical value = stored value x scaleFactor(plane) + intercept()
//! - the geometry as affine transformation of voxel (i, j, k), 0-based, into
//!   DICOM patient coordinates (LPS, mm): x towards the patient's left, y
//!   towards posterior, z towards superior
//! - the frame timing (s)
//! - the header attributes of the frame (DICOM keywords, e.g. "DecayFactor", and the
//!   native fields of the format it was read from), see attributes()
//!
//! It is the common representation used by CMedIOData::readMatrix() and
//! CMedIOData::writeMatrix() to convert matrix data between the file formats
//! and is returned by CMedIOData::readVolume().
class CMedIOVolume {
  public:
    //! @enum data type of the stored values
    enum DataType { UnknownDataType = 0,
                    UInt8,      //!< unsigned 8 bit integer
                    Int8,       //!< signed 8 bit integer
                    Int16,      //!< signed 16 bit integer
                    UInt16,     //!< unsigned 16 bit integer
                    Int32,      //!< signed 32 bit integer
                    UInt32,     //!< unsigned 32 bit integer
                    Float32,    //!< 32 bit IEEE float
                    Float64     //!< 64 bit IEEE float
                  };

    //! interpolation of resampleToPatientAxes()
    enum Interpolation {
                         NearestNeighbor,  //!< value of the closest voxel
                         Trilinear         //!< linear interpolation of the 8 surrounding voxels
                       };

    CMedIOVolume();
    CMedIOVolume(const CMedIOVolume& src);
    CMedIOVolume& operator=(const CMedIOVolume& src);
    ~CMedIOVolume();

    //! remove the data and reset all values
    void clear();
    bool isEmpty() const;

    //! size of a stored value of the data type in bytes (0: unknown)
    static int bytesPerVoxel(CMedIOVolume::DataType type);

    //! dimensions (axis 0..2)
    int dimension(int axis) const;
    qint64 voxelCount() const;

    //! voxel data: data.size() has to be nx * ny * nz * bytesPerVoxel(type);
    //! the scale factors are reset to 1, the intercept to 0
    bool setData(int nx, int ny, int nz, CMedIOVolume::DataType type, const QByteArray& data);
    CMedIOVolume::DataType dataType() const;
    const QByteArray& data() const;

    //! stored and physical value of voxel index (i + nx * (j + ny * k))
    double storedValue(qint64 index) const;
    double value(qint64 index) const;

    //! scaling: physical value = stored value x scaleFactor(plane) + intercept()
    void setScaleFactor(double factor);              // all planes
    void setScaleFactor(int plane, double factor);   // plane k (0-based)
    double scaleFactor(int plane = 0) const;
    bool hasUniformScaleFactor() const;
    void setIntercept(double intercept);
    double intercept() const;

    //! convert the stored values into physical values (Float32, or Float64 if
    //! the data is Float64), scale factor 1 and intercept 0; false (volume
    //! unchanged) if the physical values do not fit into the voxel data of a
    //! volume (a QByteArray, i.e. less than 2 GB)
    bool convertToPhysicalValues();

    //! geometry: affine m (3 x 4) transforming voxel (i, j, k) into LPS (mm)
    void setAffine(const double m[3][4]);
    void affine(double m[3][4]) const;
    double affine(int row, int column) const;
    void position(double i, double j, double k, double p[3]) const;
    double voxelSize(int axis) const;

    //! orientation code of the voxel axes: for every axis the patient
    //! direction it points to (closest axis for oblique data), e.g. "LPI"
    //! for ECAT7 images (x towards left, y towards posterior, planes from
    //! superior to inferior) or "RAS" (nibabel convention)
    QString orientation() const;

    //! reorder the voxels so that the voxel axes point to the patient
    //! directions of the given orientation code (e.g. "LPI"); the geometry
    //! is adjusted, so every voxel keeps its position. Oblique axes are
    //! assigned to the closest patient axis (oblique is set to true). Planes
    //! with different scale factors that do not stay planes are converted
    //! into physical values first (false if that is not possible, see
    //! convertToPhysicalValues()).
    bool reorient(const QString& orientation, bool* oblique = NULL);

    //! true if a voxel axis is not parallel to a patient axis (an affine with a
    //! rotation or shear; as reorient() reports it). ECAT7, Philips and Interfile
    //! files cannot store such axes (see CMedIOData::writeVolume()).
    bool hasObliqueAxes() const;

    //! how far the voxel axes are from their closest patient axes: the largest
    //! distance, in voxels along a patient axis, between a voxel of the volume and its
    //! position on a grid of the closest patient axes with the same voxel sizes and the
    //! same center (reached at the corners of the volume). 0 for axes parallel to the
    //! patient axes and for an empty volume; CMedIOData::obliqueTolerance() is compared
    //! with this value.
    double obliqueDeviation() const;

    //! replace oblique voxel axes by their closest patient axes without changing the
    //! voxel data: the affine gets the closest patient axes with the same voxel sizes,
    //! and the center of the volume keeps its position, so every voxel moves by at most
    //! obliqueDeviation() voxels. Meant for axes that are oblique by a negligible
    //! angle only; false if the voxel axes cannot be assigned to the patient axes.
    bool alignToPatientAxes();

    //! @brief resample a volume with oblique axes onto voxel axes parallel to the patient axes
    //!
    //! The values are interpolated onto a new grid, so that the volume can be written
    //! into a format without rotation. Unlike reorient(), this changes the image:
    //! - the new voxel axes are the closest patient axes of the old ones (the
    //!   orientation() stays), with the same voxel sizes;
    //! - the new grid is centered on the old one and encloses the centers of all its
    //!   voxels, so the dimensions usually grow;
    //! - the values are the physical values (Float32, or Float64 for Float64 data, scale
    //!   factor 1, intercept 0) interpolated at the positions of the new voxels: the
    //!   value of the closest old voxel (NearestNeighbor) or the linear interpolation
    //!   of the 8 surrounding ones (Trilinear, which smoothes the image; in the outer
    //!   half of the outer voxels their values are continued). New voxels whose center
    //!   lies in none of the old voxels are 0.
    //! The frame timing and the attributes are kept. A volume without oblique axes is
    //! not changed at all.
    //! @return false (volume unchanged) for an empty volume, axes that cannot be assigned
    //!         to the patient axes, or a result that does not fit into the voxel data of
    //!         a volume (less than 2 GB)
    bool resampleToPatientAxes(CMedIOVolume::Interpolation interpolation = Trilinear);

    //! true if the other volume has the same dimensions and its voxels the same positions:
    //! every element of the affines differs by at most 1e-3 + 1e-6 x |element| (mm), which
    //! allows for the precision the formats store the geometry with (e.g. float32), so
    //! that the frames of a file can be combined into one 4D array
    bool hasSameGeometry(const CMedIOVolume& other) const;

    //! frame timing (s)
    void setFrameStart(double seconds);
    double frameStart() const;
    void setFrameDuration(double seconds);
    double frameDuration() const;

    //! header attributes of the frame, as CMedIOHeader::attributes() of its sub header
    //! returns them: DICOM keywords (e.g. "DecayFactor", "DeadTimeFactor",
    //! "FrameReferenceTime") and the native fields of the format in a section named
    //! after it (e.g. "ECAT7"). CMedIOData::readVolume() sets the attributes of the
    //! frame read, and CMedIOData::writeVolume() stores those the format of the file
    //! has a place for, so that a frame keeps them when it is written into another
    //! file. They do not describe the volume itself: its voxels, scaling, geometry and
    //! timing are what the methods above return, also where an attribute says something
    //! else (see CMedIOData::writeVolume()). The attributes are kept as they are when
    //! the volume is changed (e.g. by reorient()).
    void setAttributes(const QJsonObject& attributes);
    QJsonObject attributes() const;

  private:
    CMedIOVolumePrivate* m_pData;
};

#endif // CMEDIOVOLUME_H
