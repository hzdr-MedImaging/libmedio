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

//! @file CMedIOMatrix.h
//! @brief private helpers (not installed) converting matrix data between the file formats

#ifndef CMEDIOMATRIX_H
#define CMEDIOMATRIX_H

// Conversion of image matrices between the file formats (see
// CMedIOData::readMatrix()/writeMatrix()).
//
// Every frame is converted via its ECAT7 representation (CMedIOFrame): the
// ECAT7 main header and image sub header, obtained with the existing header
// conversions (convertFrom()), and a CMedIOVolume holding the voxel data in
// the ECAT7 voxel order ("LPI": x towards patient left, y towards posterior,
// planes from superior to inferior) with the data type of the source file
// and the factors converting the stored values into physical values
// (calibration factor included). The adapter of every format converts
// between this representation and its own matrices:
//
//   readFrame()        file frame              -> CMedIOFrame
//   frameFromMatrix()  matrix + header(s)      -> CMedIOFrame
//   matrixFromFrame()  CMedIOFrame             -> matrix + header
//   mainHeaderFromFrame() CMedIOFrame          -> main header
//   writeFrame()       CMedIOFrame             -> frame of a file (main header written before)
//
// Data types (fitDataType()): the stored values are kept if the target
// format can represent them exactly (integers are widened if needed),
// otherwise the physical values are stored as float32.

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QString>

#include "MedIOLimits.h"

#include "CMedIOData.h"
#include "CMedIOVolume.h"
#include "CECATMainHeader.h"
#include "CECAT7MainHeader.h"
#include "CECAT7SubHeaderImage.h"

class CMedIOHeader;
class CECATFile;
class CECATSubHeader;
class CNIFTIFile;
class CNIFTIMainHeader;
class CPhilipsFile;
class CPhilipsMainHeader;
class CPhilipsSubHeader;
class CConcordeFile;
class CConcordeFrameHeader;
class CInterfileFile;
class CInterfileFrameHeader;
class CHDF5File;
class CHDF5FrameHeader;
class QJsonObject;

//! ECAT7 representation of one frame
struct CMedIOFrame
{
  CMedIOFrame() : mainHeader(NULL, CECATMainHeader::ECAT7_Volume16) { }

  CECAT7MainHeader mainHeader;     //!< calibration factor 1 (included in the volume scale factors)
  CECAT7SubHeaderImage subHeader;  //!< geometry, timing and metadata; data type and scale factor are set for the targets
  CMedIOVolume volume;             //!< ECAT7 voxel order, geometry and timing of the headers

  // format independent header attributes of the source (CMedIOHeader::attributes()), given
  // to the headers of the targets (not limited to what ECAT7 can store)
  QJsonObject mainAttributes;        //!< main header of the source
  QJsonObject frameAttributes;       //!< frame of the source (sub header, first slice, NIfTI "Frames" entry)
};

namespace MedIOMatrix {

//---------------------------------------------------------------------------------------------
// common helpers

//! bit of a CMedIOVolume data type in a mask of allowed data types
inline unsigned typeBit(CMedIOVolume::DataType type) { return 1u << static_cast<int>(type); }

//! largest voxel data of a frame (bytes): it is held in a QByteArray
const qint64 MaxDataSize = MedIOLimits::MaxByteArraySize;

//! convert the data type of v into one of the allowed types (see above);
//! planeScales/intercept: the target supports scale factors per plane/an intercept
bool fitDataType(CMedIOVolume& v, unsigned allowed, bool planeScales, bool intercept);

//! change the type of the stored values (the values have to fit into the type)
bool convertStoredValues(CMedIOVolume& v, CMedIOVolume::DataType type);

//! calibration factor of an ECAT7 main header (1 if not set)
double ecatCalibration(const CECATMainHeader* mainHeader);

//! scale factor of an ECAT7 sub header (1 if not set)
double ecatScale(double scaleFactor);

//! frame number to write into an ECAT7 file: frame -1 is frame 1, as for the
//! other formats (CECATFile takes the smallest frame of the file instead,
//! which is 0 in a file without frames)
inline short ecatWriteFrame(short frame) { return frame == -1 ? 1 : frame; }

//! LPS affine (mm) of ECAT7 voxel (i, j, k):
//!   x = x_offset + (i - (nx-1)/2) * px, y = y_offset + (j - (ny-1)/2) * py,
//!   z = init_bed_position + z_offset - k * pz
void ecatAffine(const CECAT7MainHeader& mainHeader, const CECAT7SubHeaderImage& subHeader, double m[3][4]);

//! set the geometry and timing of the frame's volume from its headers
void setVolumeGeometry(CMedIOFrame& frame);

//! ECAT7 representation of a volume without headers (CMedIOData::writeVolume())
bool frameFromVolume(const CMedIOVolume& volume, CMedIOFrame& frame);

//! true if a voxel axis of the volume is not parallel to a patient axis (as
//! CMedIOVolume::reorient() reports it): the ECAT7 representation, which has voxel
//! sizes and offsets only, describes such a volume with its closest axes
bool hasObliqueAxes(const CMedIOVolume& volume);

//! false (with an error message) for a volume with oblique voxel axes and a format
//! that cannot store a rotation (ECAT7, Philips, Interfile as STIR writes it): such a
//! volume is not written, as its voxels would get other positions. NIfTI and HDF5
//! files store the affine of the volume.
bool storableAxes(const CMedIOVolume& volume, CMedIOData::Format format);

//! CMedIOVolume data type of an ECAT7 data type and vice versa
CMedIOVolume::DataType volumeType(CECATSubHeader::Data_Type type);
CECATSubHeader::Data_Type ecatType(CMedIOVolume::DataType type);

//! file format whose matrices are described by a header
CMedIOData::Format headerDataFormat(const CMedIOHeader& header);

//! true if mainHeader is NULL or the main header of the format of the
//! matrix described by subHeader (main header passed to writeMatrix())
bool mainHeaderFitsMatrix(const CMedIOHeader& subHeader, const CMedIOHeader* mainHeader);

//! frame numbers of a file (CMedIOData::frameNumbers())
QList<short> frameNumbers(CMedIOData* file);

//! format independent header attributes of a frame of a file: its main header and the
//! frame (sub header, first slice of Philips frames, NIfTI "Frames" entry)
void fileAttributes(CMedIOData* file, short frame, QJsonObject& mainAttributes, QJsonObject& frameAttributes);

//---------------------------------------------------------------------------------------------
// dispatch to the format adapters

//! frame of a file in its own voxel order (readVolume()) and as CMedIOFrame
bool readVolume(CMedIOData* file, short frame, CMedIOVolume& volume);
bool readFrame(CMedIOData* file, short frame, CMedIOFrame& f);

bool frameFromMatrix(const QByteArray& data, const CMedIOHeader& header, const CMedIOHeader* mainHeader, CMedIOFrame& f);
bool matrixFromFrame(const CMedIOFrame& f, CMedIOData::Format format, QByteArray& data, CMedIOHeader*& header);
bool mainHeaderFromFrame(const CMedIOFrame& f, CMedIOData::Format format, CMedIOData* source, CMedIOHeader*& header);
bool writeFrame(CMedIOData* file, short frame, const CMedIOFrame& f);

//! matrices and main header in the format of the file itself
bool readNativeMatrix(CMedIOData* file, short frame, QByteArray& data, CMedIOHeader*& header);
bool readNativeMainHeader(CMedIOData* file, CMedIOHeader*& header);
bool writeNativeMatrix(CMedIOData* file, short frame, const QByteArray& data, const CMedIOHeader& header);

//---------------------------------------------------------------------------------------------
// ECAT7 adapter (src/ecat/CECATMatrix.cpp)

//! frames with a matrix of the default plane, gate, bed and data (as read by readEcatFrame())
QList<short> ecatFrameNumbers(CECATFile* file);
bool readEcatFrame(CECATFile* file, short frame, CMedIOFrame& f);
bool ecatFrameFromMatrix(const QByteArray& data, const CECATSubHeader& subHeader, const CMedIOHeader* mainHeader, CMedIOFrame& f);
bool ecatMatrixFromFrame(const CMedIOFrame& f, QByteArray& data, CMedIOHeader*& header);
bool ecatMainHeaderFromFrame(const CMedIOFrame& f, CMedIOHeader*& header);
bool writeEcatFrame(CECATFile* file, short frame, const CMedIOFrame& f);

//---------------------------------------------------------------------------------------------
// NIfTI adapter (src/nifti/CNIFTIMatrix.cpp)

//! volumes 1..n (dim[4..7])
QList<short> niftiFrameNumbers(CNIFTIFile* file);
bool readNiftiVolume(CNIFTIFile* file, short frame, CMedIOVolume& v, CNIFTIMainHeader** header = NULL, QJsonObject* metadata = NULL);
bool readNiftiFrame(CNIFTIFile* file, short frame, CMedIOFrame& f);
bool niftiFrameFromMatrix(const QByteArray& data, const CNIFTIMainHeader& header, CMedIOFrame& f);
bool niftiMatrixFromFrame(const CMedIOFrame& f, QByteArray& data, CMedIOHeader*& header);
bool niftiMainHeaderFromFrame(const CMedIOFrame& f, CMedIOData* source, CMedIOHeader*& header);
bool writeNiftiFrame(CNIFTIFile* file, short frame, const CMedIOFrame& f);
void setNiftiFrameTiming(CNIFTIMainHeader* header, double start, double duration);

//! attributes of a NIfTI header converted from an ECAT7 or Philips main
//! header and the sub header of a frame (see CNIFTI1MainHeader::convertFrom()):
//! the attributes of the main header plus "Frames", FrameTimesStart and
//! FrameDuration (s) of all volumes, read from the file the main header belongs
//! to if it is open for reading and has as many frames (otherwise only for a
//! single volume, from the given sub header)
QJsonObject niftiAttributesOfSource(const CMedIOHeader* mainHeader, const CMedIOHeader* subHeader, int volumes);

//! store the start time and duration (s) of volume frame (1-based) in the
//! metadata header extensions of a NIfTI file whose main header was written
//! (see CNIFTIFile::writeMatrix(data, frame, start, duration)); false if the
//! frame has no timing of its own or the timing cannot be stored
bool storeNiftiFrameTiming(CNIFTIFile* file, short frame, double start, double duration);

//---------------------------------------------------------------------------------------------
// Philips adapter (src/philips/CPhilipsMatrix.cpp)

//! frames with at least one slice
QList<short> philipsFrameNumbers(CPhilipsFile* file);
//! all slices of a frame as volume with a scale factor per slice (shared with CNIFTIConverter)
bool readPhilipsFrameData(CPhilipsFile* file, const CPhilipsMainHeader* mainHeader, short frame,
                          CMedIOVolume& v, CPhilipsSubHeader*& firstSlice, bool* unscaled = NULL);
bool readPhilipsFrame(CPhilipsFile* file, short frame, CMedIOFrame& f);
bool philipsFrameFromMatrix(const QByteArray& data, const CPhilipsSubHeader& subHeader, const CMedIOHeader* mainHeader, CMedIOFrame& f);
bool philipsMatrixFromFrame(const CMedIOFrame& f, QByteArray& data, CMedIOHeader*& header);
bool philipsMainHeaderFromFrame(const CMedIOFrame& f, CMedIOHeader*& header);
bool writePhilipsFrame(CPhilipsFile* file, short frame, const CMedIOFrame& f);

//---------------------------------------------------------------------------------------------
// microPET adapter (src/micropet/CConcordeMatrix.cpp), reading only

//! frames 1..total_frames of the main header
QList<short> concordeFrameNumbers(CConcordeFile* file);
bool readConcordeFrame(CConcordeFile* file, short frame, CMedIOFrame& f);
bool concordeFrameFromMatrix(const QByteArray& data, const CConcordeFrameHeader& frameHeader, const CMedIOHeader* mainHeader,
                             CMedIOFrame& f);

//---------------------------------------------------------------------------------------------
// Interfile adapter (src/interfile/CInterfileMatrix.cpp)

//! frames 1..n of the file
QList<short> interfileFrameNumbers(CInterfileFile* file);
bool interfileMatrixFromFrame(const CMedIOFrame& f, QByteArray& data, CMedIOHeader*& header);
bool interfileMainHeaderFromFrame(const CMedIOFrame& f, CMedIOHeader*& header);
bool writeInterfileFrame(CInterfileFile* file, short frame, const CMedIOFrame& f);
//! frame in the voxel order of the file with the position of its voxels
bool readInterfileVolume(CInterfileFile* file, short frame, CMedIOVolume& v);
bool readInterfileFrame(CInterfileFile* file, short frame, CMedIOFrame& f);
bool interfileFrameFromMatrix(const QByteArray& data, const CInterfileFrameHeader& header, CMedIOFrame& f);

//---------------------------------------------------------------------------------------------
// HDF5 adapter (src/hdf5/CHDF5Matrix.cpp)

//! frames of the first gate and bed position of the file
QList<short> hdf5FrameNumbers(CHDF5File* file);
//! frame in the voxel order of the file with the position of its voxels
bool readHdf5Volume(CHDF5File* file, short frame, CMedIOVolume& v);
bool readHdf5Frame(CHDF5File* file, short frame, CMedIOFrame& f);
bool hdf5FrameFromMatrix(const QByteArray& data, const CHDF5FrameHeader& header, CMedIOFrame& f);
bool hdf5MatrixFromFrame(const CMedIOFrame& f, QByteArray& data, CMedIOHeader*& header);
//! main header with the frame attributes of all frames of the source ("Frames"), if it is open
bool hdf5MainHeaderFromFrame(const CMedIOFrame& f, CMedIOData* source, CMedIOHeader*& header);
bool writeHdf5Frame(CHDF5File* file, short frame, const CMedIOFrame& f);

} // namespace MedIOMatrix

#endif // CMEDIOMATRIX_H
