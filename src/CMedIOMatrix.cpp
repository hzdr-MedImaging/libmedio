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

//! @file CMedIOMatrix.cpp
//! @brief conversion of matrix data between the file formats (see CMedIOMatrix.h)

#include "CMedIOMatrix.h"
#include "CMedIOHeaderMapping.h"
#include "CMedIOHeaderDictionary.h"
#include "CMedIOHeader.h"
#include "CECATFile.h"
#include "CECATSubHeader.h"
#include "CNIFTIFile.h"
#include "CNIFTIMainHeader.h"
#include "CPhilipsFile.h"
#include "CPhilipsSubHeader.h"
#include "CPhilipsMainHeader.h"
#include "CConcordeFile.h"
#include "CConcordeMainHeader.h"
#include "CConcordeFrameHeader.h"
#include "CInterfileFile.h"
#include "CInterfileFrameHeader.h"
#include "CInterfileMainHeader.h"
#include "CHDF5File.h"
#include "CHDF5FrameHeader.h"
#include "CHDF5MainHeader.h"
#include "CDicomFile.h"
#include "CDicomFrameHeader.h"
#include "CDicomMainHeader.h"
#include "CDicomSeriesWriter.h"
#include "MedIOLimits.h"

#include <QJsonArray>
#include <QVector>

#include <cmath>
#include <limits>

#include <QScopedPointer>

#include <rtdebug.h>

namespace MedIOMatrix {

//=============================================================================================
// data types

namespace {

// value range of the integer types
bool integerRange(CMedIOVolume::DataType type, double& lo, double& hi)
{
  switch(type) {
    case CMedIOVolume::UInt8:  lo = 0.0;           hi = 255.0;          return true;
    case CMedIOVolume::Int8:   lo = -128.0;        hi = 127.0;          return true;
    case CMedIOVolume::Int16:  lo = -32768.0;      hi = 32767.0;        return true;
    case CMedIOVolume::UInt16: lo = 0.0;           hi = 65535.0;        return true;
    case CMedIOVolume::Int32:  lo = -2147483648.0; hi = 2147483647.0;   return true;
    case CMedIOVolume::UInt32: lo = 0.0;           hi = 4294967295.0;   return true;
    default: break;
  }
  return false;
}

// integer types from the smallest to the largest
const CMedIOVolume::DataType integerTypes[] = { CMedIOVolume::UInt8, CMedIOVolume::Int8,
                                                CMedIOVolume::Int16, CMedIOVolume::UInt16,
                                                CMedIOVolume::Int32, CMedIOVolume::UInt32 };

void setStored(char* data, qint64 i, CMedIOVolume::DataType type, double value)
{
  switch(type) {
    case CMedIOVolume::UInt8:   reinterpret_cast<quint8*>(data)[i] = static_cast<quint8>(value); break;
    case CMedIOVolume::Int8:    reinterpret_cast<qint8*>(data)[i] = static_cast<qint8>(value); break;
    case CMedIOVolume::Int16:   reinterpret_cast<qint16*>(data)[i] = static_cast<qint16>(value); break;
    case CMedIOVolume::UInt16:  reinterpret_cast<quint16*>(data)[i] = static_cast<quint16>(value); break;
    case CMedIOVolume::Int32:   reinterpret_cast<qint32*>(data)[i] = static_cast<qint32>(value); break;
    case CMedIOVolume::UInt32:  reinterpret_cast<quint32*>(data)[i] = static_cast<quint32>(value); break;
    case CMedIOVolume::Float32: reinterpret_cast<float*>(data)[i] = static_cast<float>(value); break;
    case CMedIOVolume::Float64: reinterpret_cast<double*>(data)[i] = value; break;
    case CMedIOVolume::UnknownDataType: break;
  }
}

} // namespace

bool convertStoredValues(CMedIOVolume& v, CMedIOVolume::DataType type)
{
  ENTER();

  if(v.dataType() == type) {
    RETURN(true);
    return true;
  }

  const qint64 voxels = v.voxelCount();
  const qint64 size = voxels * CMedIOVolume::bytesPerVoxel(type);
  if(size > MaxDataSize) {
    E("%lld voxels of data type %d (%lld bytes) do not fit into a volume", voxels, static_cast<int>(type), size);
    RETURN(false);
    return false;
  }

  QByteArray data(static_cast<int>(size), '\0');
  for(qint64 i=0; i < voxels; i++)
    setStored(data.data(), i, type, v.storedValue(i));

  // keep the scaling
  QVector<double> scales(v.dimension(2));
  for(int k=0; k < scales.size(); k++)
    scales[k] = v.scaleFactor(k);
  const double intercept = v.intercept();

  bool result = v.setData(v.dimension(0), v.dimension(1), v.dimension(2), type, data);
  for(int k=0; k < scales.size(); k++)
    v.setScaleFactor(k, scales[k]);
  v.setIntercept(intercept);

  RETURN(result);
  return result;
}

bool fitDataType(CMedIOVolume& v, unsigned allowed, bool planeScales, bool intercept)
{
  ENTER();
  const CMedIOVolume::DataType type = v.dataType();

  bool physical = (intercept == false && v.intercept() != 0.0) ||
                  (planeScales == false && v.hasUniformScaleFactor() == false);

  if(physical == false) {
    if((allowed & typeBit(type)) != 0) {
      RETURN(true);
      return true;
    }

    double lo = 0.0, hi = 0.0;
    if(integerRange(type, lo, hi)) {
      // smallest allowed integer type holding all values of the type ...
      for(unsigned t=0; t < sizeof(integerTypes) / sizeof(integerTypes[0]); t++) {
        double l = 0.0, h = 0.0;
        if((allowed & typeBit(integerTypes[t])) && integerRange(integerTypes[t], l, h) && l <= lo && h >= hi) {
          bool result = convertStoredValues(v, integerTypes[t]);
          RETURN(result);
          return result;
        }
      }

      // ... or all values of the volume
      const qint64 voxels = v.voxelCount();
      lo = std::numeric_limits<double>::max();
      hi = -std::numeric_limits<double>::max();
      for(qint64 i=0; i < voxels; i++) {
        lo = qMin(lo, v.storedValue(i));
        hi = qMax(hi, v.storedValue(i));
      }
      for(unsigned t=0; t < sizeof(integerTypes) / sizeof(integerTypes[0]); t++) {
        double l = 0.0, h = 0.0;
        if((allowed & typeBit(integerTypes[t])) && integerRange(integerTypes[t], l, h) && l <= lo && h >= hi) {
          bool result = convertStoredValues(v, integerTypes[t]);
          RETURN(result);
          return result;
        }
      }
    }
  }

  // physical values as float32 (float64 if the target supports it)
  if(v.convertToPhysicalValues() == false) {
    RETURN(false);
    return false;
  }
  if(v.dataType() == CMedIOVolume::Float64 && (allowed & typeBit(CMedIOVolume::Float64)) == 0 &&
     convertStoredValues(v, CMedIOVolume::Float32) == false) {
    RETURN(false);
    return false;
  }

  bool result = (allowed & typeBit(v.dataType())) != 0;
  if(result == false)
    E("the target format does not support the data type %d", static_cast<int>(v.dataType()));

  RETURN(result);
  return result;
}

CMedIOVolume::DataType volumeType(CECATSubHeader::Data_Type type)
{
  switch(type) {
    case CECATSubHeader::ByteData:  return CMedIOVolume::UInt8;
    case CECATSubHeader::VAX_Ix2:
    case CECATSubHeader::SunShort:  return CMedIOVolume::Int16;
    case CECATSubHeader::VAX_Ix4:
    case CECATSubHeader::SunLong:   return CMedIOVolume::Int32;
    case CECATSubHeader::VAX_Rx4:
    case CECATSubHeader::IEEEFloat: return CMedIOVolume::Float32;
    default: break;
  }
  return CMedIOVolume::UnknownDataType;
}

CECATSubHeader::Data_Type ecatType(CMedIOVolume::DataType type)
{
  switch(type) {
    case CMedIOVolume::UInt8:   return CECATSubHeader::ByteData;
    case CMedIOVolume::Int16:   return CECATSubHeader::SunShort;
    case CMedIOVolume::Int32:   return CECATSubHeader::SunLong;
    case CMedIOVolume::Float32: return CECATSubHeader::IEEEFloat;
    default: break;
  }
  return CECATSubHeader::UnknownDataType;
}

//=============================================================================================
// geometry

double ecatCalibration(const CECATMainHeader* mainHeader)
{
  const CECAT7MainHeader* header = dynamic_cast<const CECAT7MainHeader*>(mainHeader);
  const double factor = header ? header->calibration_Factor() : 1.0;

  return (factor > 0.0 && std::isfinite(factor)) ? factor : 1.0;
}

double ecatScale(double scaleFactor)
{
  return (scaleFactor != 0.0 && std::isfinite(scaleFactor)) ? scaleFactor : 1.0;
}

void ecatAffine(const CECAT7MainHeader& mainHeader, const CECAT7SubHeaderImage& subHeader, double m[3][4])
{
  // ECAT7 stores lengths in cm
  const double px = subHeader.x_Pixel_Size() * 10.0;
  const double py = subHeader.y_Pixel_Size() * 10.0;
  const double pz = subHeader.z_Pixel_Size() * 10.0;

  for(int i=0; i < 3; i++)
    for(int j=0; j < 4; j++)
      m[i][j] = 0.0;

  m[0][0] = px;
  m[1][1] = py;
  m[2][2] = -pz;
  m[0][3] = subHeader.x_Offset() * 10.0 - (subHeader.x_Dimension() - 1) / 2.0 * px;
  m[1][3] = subHeader.y_Offset() * 10.0 - (subHeader.y_Dimension() - 1) / 2.0 * py;
  m[2][3] = (mainHeader.init_Bed_Position() + subHeader.z_Offset()) * 10.0;
}

void setVolumeGeometry(CMedIOFrame& f)
{
  double m[3][4];
  ecatAffine(f.mainHeader, f.subHeader, m);
  f.volume.setAffine(m);
  f.volume.setFrameStart(f.subHeader.frame_Start_Time() / 1000.0);
  f.volume.setFrameDuration(f.subHeader.frame_Duration() / 1000.0);
}

bool frameFromVolume(const CMedIOVolume& volume, CMedIOFrame& f)
{
  ENTER();

  f.volume = volume;
  if(volume.isEmpty() || f.volume.reorient("LPI") == false) {
    E("invalid volume");
    RETURN(false);
    return false;
  }

  const CMedIOVolume& v = f.volume;
  setEcatGeometry(v, f.mainHeader, f.subHeader);
  f.subHeader.setRecon_Zoom(1.0f);
  f.subHeader.setFrame_Start_Time(v.frameStart() > 0.0 ? static_cast<unsigned int>(v.frameStart() * 1000.0 + 0.5) : 0);
  f.subHeader.setFrame_Duration(v.frameDuration() > 0.0 ? static_cast<unsigned int>(v.frameDuration() * 1000.0 + 0.5) : 0);

  f.mainHeader.setNum_Frames(1);
  f.mainHeader.setCalibration_Factor(1.0f);
  // a volume has no scanner and no radionuclide: no scanner model and no positron
  // fraction of the defaults of a new header (ECAT EXACT HR+), which would be read as
  // attributes of the image. The attributes of the source set them, if it has them
  f.mainHeader.setSystem_Type(0);
  f.mainHeader.setBranching_Fraction(0.0f);

  RETURN(true);
  return true;
}

void setEcatGeometry(const CMedIOVolume& v, CECAT7MainHeader& mainHeader, CECAT7SubHeaderImage& subHeader)
{
  const int nx = v.dimension(0), ny = v.dimension(1), nz = v.dimension(2);
  double p[3];
  v.position(0, 0, 0, p);

  // ECAT7 geometry (cm) of the voxel axes (oblique axes: closest axes; the volume keeps
  // its affine, see alignFrame())
  subHeader.setNum_Dimensions(3);
  subHeader.setX_Dimension(nx);
  subHeader.setY_Dimension(ny);
  subHeader.setZ_Dimension(nz);
  subHeader.setX_Pixel_Size(v.voxelSize(0) / 10.0);
  subHeader.setY_Pixel_Size(v.voxelSize(1) / 10.0);
  subHeader.setZ_Pixel_Size(v.voxelSize(2) / 10.0);
  subHeader.setX_Offset((p[0] + (nx - 1) / 2.0 * v.voxelSize(0)) / 10.0);
  subHeader.setY_Offset((p[1] + (ny - 1) / 2.0 * v.voxelSize(1)) / 10.0);
  subHeader.setZ_Offset(0.0f);

  mainHeader.setInit_Bed_Position(p[2] / 10.0);
  mainHeader.setPlane_Separation(v.voxelSize(2) / 10.0);
  mainHeader.setNum_Planes(nz);
  // the total distance scanned (cm): the axial length of the image (a native field
  // Distance_Scanned of the source is set with its attributes afterwards)
  mainHeader.setDistance_Scanned(static_cast<float>(nz * v.voxelSize(2) / 10.0));
  // the transaxial field of view (cm): the width of the image, which is the field of
  // view of a reconstruction with the zoom 1 of the sub header (the diameter of the
  // reconstruction, attribute ReconstructionDiameter, times the zoom of the frame, or
  // a native field Transaxial_FOV of the source is set with its attributes afterwards)
  mainHeader.setTransaxial_FOV(static_cast<float>(nx * v.voxelSize(0) / 10.0));
}

ObliqueOptions::ObliqueOptions()
  : handling(CMedIOData::defaultObliqueHandling()), interpolation(CMedIOData::defaultResampleInterpolation()),
    tolerance(CMedIOData::defaultObliqueTolerance())
{
}

ObliqueOptions::ObliqueOptions(const CMedIOData* file)
  : handling(file->obliqueHandling()), interpolation(file->resampleInterpolation()), tolerance(file->obliqueTolerance())
{
}

bool storesObliqueAxes(CMedIOData::Format format)
{
  return format == CMedIOData::NIFTI || format == CMedIOData::HDF5 || format == CMedIOData::DICOM;
}

bool needsPatientAxes(const CMedIOVolume& volume, CMedIOData::Format format, const ObliqueOptions& options)
{
  if(volume.hasObliqueAxes() == false)
    return false;
  if(storesObliqueAxes(format) == false || options.handling == CMedIOData::ResampleAlways)
    return true;
  // DICOM gives the directions of the rows and columns of an image, which are orthogonal:
  // it stores a rotation, but no shear within the slices
  return format == CMedIOData::DICOM && CDicomSeriesWriter::hasImageAxes(volume) == false;
}

bool alignVolume(CMedIOVolume& volume, const ObliqueOptions& options, bool* resampled)
{
  ENTER();

  if(resampled)
    *resampled = false;
  if(volume.hasObliqueAxes() == false) {
    RETURN(true);
    return true;
  }

  const double deviation = volume.obliqueDeviation();
  bool result = true;

  if(options.handling == CMedIOData::ClosestAxes) {
    W("oblique voxel axes (%g voxels off the patient axes) are taken as the closest patient axes: "
      "the voxels get other positions", deviation);
  } else if(deviation <= options.tolerance) {
    // a negligible rotation: the closest axes, no interpolation
    D("oblique voxel axes within the tolerance (%g of %g voxels): taken as the closest patient axes",
      deviation, options.tolerance);
    result = volume.alignToPatientAxes();
  } else if(options.handling == CMedIOData::FailOnOblique) {
    E("the voxel axes are oblique (%g voxels off the patient axes, tolerance %g), which this representation or "
      "format cannot store: resampling is switched off (CMedIOData::setObliqueHandling())", deviation, options.tolerance);
    result = false;
  } else {
    W("oblique voxel axes (%g voxels off the patient axes): the volume is resampled onto the patient axes (%s)",
      deviation, options.interpolation == CMedIOVolume::NearestNeighbor ? "nearest neighbour" : "linear interpolation");
    result = volume.resampleToPatientAxes(options.interpolation);
    if(result && resampled)
      *resampled = true;
  }

  RETURN(result);
  return result;
}

bool alignFrame(CMedIOFrame& f, CMedIOData::Format format, const ObliqueOptions& options, bool* resampled)
{
  ENTER();

  if(resampled)
    *resampled = false;
  bool result = true;
  if(needsPatientAxes(f.volume, format, options)) {
    result = alignVolume(f.volume, options, resampled);
    // the geometry of the headers: of the new axes (ClosestAxes: as before)
    if(result && f.volume.hasObliqueAxes() == false)
      setEcatGeometry(f.volume, f.mainHeader, f.subHeader);
  }

  RETURN(result);
  return result;
}

CMedIOData::Format headerDataFormat(const CMedIOHeader& header)
{
  switch(header.headerFormat()) {
    case CMedIOHeader::ECATMainHeader:
    case CMedIOHeader::ECATSubHeader:               return CMedIOData::ECAT;
    case CMedIOHeader::NIFTIMainHeader:             return CMedIOData::NIFTI;
    case CMedIOHeader::PhilipsMainHeader:
    case CMedIOHeader::PhilipsSubHeader:            return CMedIOData::Philips;
    case CMedIOHeader::ConcordeMicroPetMainHeader:
    case CMedIOHeader::ConcordeMicroPetFrameHeader: return CMedIOData::ConcordeMicropet;
    case CMedIOHeader::InterfileMainHeader:
    case CMedIOHeader::InterfileFrameHeader:        return CMedIOData::Interfile;
    case CMedIOHeader::HDF5MainHeader:
    case CMedIOHeader::HDF5FrameHeader:             return CMedIOData::HDF5;
    case CMedIOHeader::DicomMainHeader:
    case CMedIOHeader::DicomFrameHeader:            return CMedIOData::DICOM;
    default: break;
  }
  return CMedIOData::Unknown;
}

bool mainHeaderFitsMatrix(const CMedIOHeader& subHeader, const CMedIOHeader* mainHeader)
{
  if(mainHeader == NULL)
    return true;

  CMedIOHeader::Format expected = CMedIOHeader::Unknown;
  switch(headerDataFormat(subHeader)) {
    case CMedIOData::ECAT:             expected = CMedIOHeader::ECATMainHeader; break;
    case CMedIOData::NIFTI:            expected = CMedIOHeader::NIFTIMainHeader; break;
    case CMedIOData::Philips:          expected = CMedIOHeader::PhilipsMainHeader; break;
    case CMedIOData::ConcordeMicropet: expected = CMedIOHeader::ConcordeMicroPetMainHeader; break;
    case CMedIOData::Interfile:        expected = CMedIOHeader::InterfileMainHeader; break;
    case CMedIOData::HDF5:             expected = CMedIOHeader::HDF5MainHeader; break;
    case CMedIOData::DICOM:            expected = CMedIOHeader::DicomMainHeader; break;
    default: break;
  }

  return expected != CMedIOHeader::Unknown && mainHeader->headerFormat() == expected;
}

QList<short> frameNumbers(CMedIOData* file)
{
  QList<short> numbers;
  if(file == NULL || file->isOpen() == false)
    return numbers;

  switch(file->dataFormat()) {
    case CMedIOData::ECAT:             numbers = ecatFrameNumbers(static_cast<CECATFile*>(file)); break;
    case CMedIOData::NIFTI:            numbers = niftiFrameNumbers(static_cast<CNIFTIFile*>(file)); break;
    case CMedIOData::Philips:          numbers = philipsFrameNumbers(static_cast<CPhilipsFile*>(file)); break;
    case CMedIOData::ConcordeMicropet: numbers = concordeFrameNumbers(static_cast<CConcordeFile*>(file)); break;
    case CMedIOData::Interfile:        numbers = interfileFrameNumbers(static_cast<CInterfileFile*>(file)); break;
    case CMedIOData::HDF5:             numbers = hdf5FrameNumbers(static_cast<CHDF5File*>(file)); break;
    case CMedIOData::DICOM:            numbers = dicomFrameNumbers(static_cast<CDicomFile*>(file)); break;
    default: break;
  }
  return numbers;
}

void fileAttributes(CMedIOData* file, short frame, QJsonObject& mainAttributes, QJsonObject& frameAttributes)
{
  ENTER();
  mainAttributes = QJsonObject();
  frameAttributes = QJsonObject();

  const QList<short> numbers = frameNumbers(file);
  if(frame == -1 && numbers.isEmpty() == false)
    frame = numbers.first();

  CMedIOHeader* mh = NULL;
  if(readNativeMainHeader(file, mh) && mh != NULL)
    mainAttributes = mh->attributes();
  delete mh;

  switch(file->dataFormat()) {
    case CMedIOData::ECAT: {
      CECATSubHeader* sh = NULL;
      if(static_cast<CECATFile*>(file)->readSubHeader(sh, frame) && sh != NULL)
        frameAttributes = sh->attributes();
      delete sh;
    }
    break;

    case CMedIOData::Philips: {
      CPhilipsSubHeader* sh = NULL;
      if(static_cast<CPhilipsFile*>(file)->readSubHeader(sh, frame, -1) && sh != NULL)
        frameAttributes = sh->attributes();
      delete sh;
    }
    break;

    case CMedIOData::ConcordeMicropet: {
      CConcordeFrameHeader* fh = NULL;
      if(static_cast<CConcordeFile*>(file)->readSubHeader(fh, frame) && fh != NULL)
        frameAttributes = fh->attributes();
      delete fh;
    }
    break;

    case CMedIOData::Interfile: {
      CInterfileFrameHeader* fh = NULL;
      if(static_cast<CInterfileFile*>(file)->readSubHeader(fh, frame) && fh != NULL)
        frameAttributes = fh->attributes();
      delete fh;
    }
    break;

    case CMedIOData::HDF5: {
      CHDF5FrameHeader* fh = NULL;
      if(static_cast<CHDF5File*>(file)->readSubHeader(fh, frame) && fh != NULL)
        frameAttributes = fh->attributes();
      delete fh;
    }
    break;

    case CMedIOData::DICOM: {
      CDicomFrameHeader* fh = NULL;
      if(static_cast<CDicomFile*>(file)->readSubHeader(fh, frame) && fh != NULL)
        frameAttributes = fh->attributes();
      delete fh;
    }
    break;

    case CMedIOData::NIFTI: {
      // the frame attributes of all frames are stored with the main header
      const QJsonArray frames = mainAttributes.take(QString::fromLatin1(CMedIOHeaderDictionary::FramesKey)).toArray();
      const int index = numbers.indexOf(frame);
      if(index >= 0 && index < frames.size())
        frameAttributes = frames[index].toObject();
    }
    break;

    default:
    break;
  }

  LEAVE();
}

//=============================================================================================
// dispatch to the format adapters

namespace {

bool unsupported(CMedIOData::Format format, const char* what)
{
  Q_UNUSED(format);
  Q_UNUSED(what);
  E("%s is not supported for data format %d", what, static_cast<int>(format));
  return false;
}

} // namespace

bool readVolume(CMedIOData* file, short frame, CMedIOVolume& volume)
{
  ENTER();
  bool result = false;
  bool attributes = true;   // still to be read

  switch(file->dataFormat()) {
    case CMedIOData::NIFTI:
      result = readNiftiVolume(static_cast<CNIFTIFile*>(file), frame, volume);
    break;

    case CMedIOData::Interfile:
      result = readInterfileVolume(static_cast<CInterfileFile*>(file), frame, volume);
    break;

    case CMedIOData::HDF5:
      result = readHdf5Volume(static_cast<CHDF5File*>(file), frame, volume);
    break;

    case CMedIOData::DICOM:
      result = readDicomVolume(static_cast<CDicomFile*>(file), frame, volume);
    break;

    default: {
      // formats storing their images in the ECAT7 voxel order
      CMedIOFrame f;
      result = readFrame(file, frame, f);
      if(result) {
        volume = f.volume;
        volume.setAttributes(f.frameAttributes);
        attributes = false;
      }
    }
    break;
  }

  // the attributes of the frame, which writeVolume() gives to the file written
  if(result && attributes) {
    QJsonObject mainAttributes, frameAttributes;
    fileAttributes(file, frame, mainAttributes, frameAttributes);
    volume.setAttributes(frameAttributes);
  }

  RETURN(result);
  return result;
}

// the format classes read their directories when a file is opened and require an open
// file (assertions in debug builds): the matrix functions fail before they call them
static bool isOpenFile(const CMedIOData* file)
{
  if(file->isOpen())
    return true;
  E("the file %s is not open", file->fileName().toLocal8Bit().constData());
  return false;
}

bool readFrame(CMedIOData* file, short frame, CMedIOFrame& f)
{
  ENTER();
  bool result = false;

  if(isOpenFile(file) == false) {
    RETURN(false);
    return false;
  }

  switch(file->dataFormat()) {
    case CMedIOData::ECAT:
      result = readEcatFrame(static_cast<CECATFile*>(file), frame, f);
    break;

    case CMedIOData::NIFTI:
      result = readNiftiFrame(static_cast<CNIFTIFile*>(file), frame, f);
    break;

    case CMedIOData::Philips:
      result = readPhilipsFrame(static_cast<CPhilipsFile*>(file), frame, f);
    break;

    case CMedIOData::ConcordeMicropet:
      result = readConcordeFrame(static_cast<CConcordeFile*>(file), frame, f);
    break;

    case CMedIOData::Interfile:
      result = readInterfileFrame(static_cast<CInterfileFile*>(file), frame, f);
    break;

    case CMedIOData::HDF5:
      result = readHdf5Frame(static_cast<CHDF5File*>(file), frame, f);
    break;

    case CMedIOData::DICOM:
      result = readDicomFrame(static_cast<CDicomFile*>(file), frame, f);
    break;

    default:
      result = unsupported(file->dataFormat(), "reading matrices in another format");
    break;
  }

  // the representations of the main header give the number of frames, not
  // the highest frame number (ECAT7, Philips)
  if(result)
    f.mainHeader.setNum_Frames(static_cast<short>(frameNumbers(file).size()));

  // attributes of the frame for the targets
  if(result)
    fileAttributes(file, frame, f.mainAttributes, f.frameAttributes);

  RETURN(result);
  return result;
}

bool frameFromMatrix(const QByteArray& data, const CMedIOHeader& header, const CMedIOHeader* mainHeader, CMedIOFrame& f)
{
  ENTER();
  bool result = false;

  switch(headerDataFormat(header)) {
    case CMedIOData::ECAT:
      result = (header.headerFormat() == CMedIOHeader::ECATSubHeader) &&
               ecatFrameFromMatrix(data, static_cast<const CECATSubHeader&>(header), mainHeader, f);
    break;

    case CMedIOData::NIFTI:
      result = niftiFrameFromMatrix(data, static_cast<const CNIFTIMainHeader&>(header), f);
    break;

    case CMedIOData::Philips:
      result = (header.headerFormat() == CMedIOHeader::PhilipsSubHeader) &&
               philipsFrameFromMatrix(data, static_cast<const CPhilipsSubHeader&>(header), mainHeader, f);
    break;

    case CMedIOData::ConcordeMicropet:
      result = (header.headerFormat() == CMedIOHeader::ConcordeMicroPetFrameHeader) &&
               concordeFrameFromMatrix(data, static_cast<const CConcordeFrameHeader&>(header), mainHeader, f);
    break;

    case CMedIOData::Interfile:
      result = (header.headerFormat() == CMedIOHeader::InterfileFrameHeader) &&
               interfileFrameFromMatrix(data, static_cast<const CInterfileFrameHeader&>(header), f);
    break;

    case CMedIOData::HDF5:
      result = (header.headerFormat() == CMedIOHeader::HDF5FrameHeader) &&
               hdf5FrameFromMatrix(data, static_cast<const CHDF5FrameHeader&>(header), f);
    break;

    case CMedIOData::DICOM:
      result = (header.headerFormat() == CMedIOHeader::DicomFrameHeader) &&
               dicomFrameFromMatrix(data, static_cast<const CDicomFrameHeader&>(header), f);
    break;

    default:
      result = unsupported(headerDataFormat(header), "writing matrices of this format into another format");
    break;
  }

  // attributes of the matrix for the targets (the NIfTI representation of a
  // frame holds the main attributes and the frame in "Frames")
  if(result) {
    if(headerDataFormat(header) == CMedIOData::NIFTI) {
      f.mainAttributes = header.attributes();
      const QJsonArray frames = f.mainAttributes.take(QString::fromLatin1(CMedIOHeaderDictionary::FramesKey)).toArray();
      f.frameAttributes = frames.isEmpty() ? QJsonObject() : frames.first().toObject();
    } else {
      f.frameAttributes = header.attributes();
      f.mainAttributes = mainHeader ? mainHeader->attributes() : QJsonObject();
    }
  }

  RETURN(result);
  return result;
}

bool matrixFromFrame(const CMedIOFrame& f, CMedIOData::Format format, QByteArray& data, CMedIOHeader*& header)
{
  ENTER();
  bool result = false;
  header = NULL;

  switch(format) {
    case CMedIOData::ECAT:
      result = ecatMatrixFromFrame(f, data, header);
    break;

    case CMedIOData::NIFTI:
      result = niftiMatrixFromFrame(f, data, header);
    break;

    case CMedIOData::Philips:
      result = philipsMatrixFromFrame(f, data, header);
    break;

    case CMedIOData::Interfile:
      result = interfileMatrixFromFrame(f, data, header);
    break;

    case CMedIOData::HDF5:
      result = hdf5MatrixFromFrame(f, data, header);
    break;

    case CMedIOData::DICOM:
      result = dicomMatrixFromFrame(f, data, header);
    break;

    default:
      result = unsupported(format, "converting matrices into this format");
    break;
  }

  RETURN(result);
  return result;
}

bool mainHeaderFromFrame(const CMedIOFrame& f, CMedIOData::Format format, CMedIOData* source, CMedIOHeader*& header)
{
  ENTER();
  bool result = false;
  header = NULL;

  switch(format) {
    case CMedIOData::ECAT:
      result = ecatMainHeaderFromFrame(f, header);
    break;

    case CMedIOData::NIFTI:
      result = niftiMainHeaderFromFrame(f, source, header);
    break;

    case CMedIOData::Philips:
      result = philipsMainHeaderFromFrame(f, header);
    break;

    case CMedIOData::Interfile:
      result = interfileMainHeaderFromFrame(f, header);
    break;

    case CMedIOData::HDF5:
      result = hdf5MainHeaderFromFrame(f, source, header);
    break;

    case CMedIOData::DICOM:
      result = dicomMainHeaderFromFrame(f, header);
    break;

    default:
      result = unsupported(format, "converting main headers into this format");
    break;
  }

  // attributes of the source (the frame attributes belong to the frames)
  // (ECAT7: the diameter of the reconstruction for the zoom of the frame)
  if(result && header != NULL) {
    const QJsonObject attributes = (format == CMedIOData::ECAT)
      ? MedIOHeaderMapping::ecatMainAttributes(f.mainAttributes, f.frameAttributes, f.subHeader.recon_Zoom())
      : f.mainAttributes;
    MedIOHeaderMapping::transfer(attributes, *header, MedIOHeaderMapping::frameKeys());

    // (the attributes of a source can tell that it is a CT)
    if(format == CMedIOData::Philips)
      resetPhilipsRescale(*static_cast<CPhilipsMainHeader*>(header));
  }

  RETURN(result);
  return result;
}

bool writeFrame(CMedIOData* file, short frame, const CMedIOFrame& source, bool* resampled)
{
  ENTER();
  bool result = false;

  if(resampled)
    *resampled = false;

  if(isOpenFile(file) == false) {
    RETURN(false);
    return false;
  }

  // oblique axes the format cannot store: the frame on the patient axes, as the
  // settings of the file say (nothing is written if that fails)
  const ObliqueOptions options(file);
  QScopedPointer<CMedIOFrame> aligned;
  if(needsPatientAxes(source.volume, file->dataFormat(), options)) {
    aligned.reset(new CMedIOFrame(source));
    if(alignFrame(*aligned, file->dataFormat(), options, resampled) == false) {
      RETURN(false);
      return false;
    }
  }
  const CMedIOFrame& f = aligned.isNull() ? source : *aligned;

  switch(file->dataFormat()) {
    case CMedIOData::ECAT:
      result = writeEcatFrame(static_cast<CECATFile*>(file), frame, f);
    break;

    case CMedIOData::NIFTI:
      result = writeNiftiFrame(static_cast<CNIFTIFile*>(file), frame, f);
    break;

    case CMedIOData::Philips:
      result = writePhilipsFrame(static_cast<CPhilipsFile*>(file), frame, f);
    break;

    case CMedIOData::Interfile:
      result = writeInterfileFrame(static_cast<CInterfileFile*>(file), frame, f);
    break;

    case CMedIOData::HDF5:
      result = writeHdf5Frame(static_cast<CHDF5File*>(file), frame, f);
    break;

    case CMedIOData::DICOM:
      result = writeDicomFrame(static_cast<CDicomFile*>(file), frame, f);
    break;

    default:
      result = unsupported(file->dataFormat(), "writing matrices of another format");
    break;
  }

  RETURN(result);
  return result;
}

bool readNativeMatrix(CMedIOData* file, short frame, QByteArray& data, CMedIOHeader*& header)
{
  ENTER();
  bool result = false;
  header = NULL;

  if(isOpenFile(file) == false) {
    RETURN(false);
    return false;
  }

  switch(file->dataFormat()) {
    case CMedIOData::ECAT: {
      QByteArray* matrix = NULL;
      CECATSubHeader* subHeader = NULL;
      result = static_cast<CECATFile*>(file)->readMatrix(matrix, subHeader, frame);
      if(result) {
        data = *matrix;
        header = subHeader;
      }
      delete matrix;
    }
    break;

    case CMedIOData::ConcordeMicropet: {
      CConcordeFile* concorde = static_cast<CConcordeFile*>(file);
      char* matrix = NULL;
      unsigned int length = 0;
      CConcordeFrameHeader* frameHeader = NULL;
      result = concorde->readMatrix(matrix, length, frameHeader, frame == -1 ? 1 : frame);
      if(result && MedIOLimits::fitsByteArray(length) == false) {
        E("frame %d (%u bytes) is too large for a QByteArray", frame, length);
        delete frameHeader;
        result = false;
      }
      if(result) {
        data = QByteArray(matrix, static_cast<int>(length));
        header = frameHeader;
      }
      delete[] matrix;
    }
    break;

    case CMedIOData::Interfile: {
      QByteArray* matrix = NULL;
      CInterfileFrameHeader* frameHeader = NULL;
      result = static_cast<CInterfileFile*>(file)->readMatrix(matrix, frameHeader, frame);
      if(result) {
        data = *matrix;
        header = frameHeader;
      }
      delete matrix;
    }
    break;

    case CMedIOData::HDF5: {
      QByteArray* matrix = NULL;
      CHDF5FrameHeader* frameHeader = NULL;
      result = static_cast<CHDF5File*>(file)->readMatrix(matrix, frameHeader, frame);
      if(result) {
        data = *matrix;
        header = frameHeader;
      }
      delete matrix;
    }
    break;

    case CMedIOData::DICOM: {
      QByteArray* matrix = NULL;
      CDicomFrameHeader* frameHeader = NULL;
      result = static_cast<CDicomFile*>(file)->readMatrix(matrix, frameHeader, frame);
      if(result) {
        data = *matrix;
        header = frameHeader;
      }
      delete matrix;
    }
    break;

    case CMedIOData::NIFTI: {
      // one volume in the voxel order and datatype of the file and the header
      // of the file with the timing of the frame
      CMedIOVolume volume;
      CNIFTIMainHeader* mainHeader = NULL;
      result = readNiftiVolume(static_cast<CNIFTIFile*>(file), frame, volume, &mainHeader);
      if(result && volume.isEmpty() == false && file->frameNumbers().size() > 1) {
        // (with the attributes of this frame, the header of the file has those of all)
        CNIFTIMainHeader* frameHeader = niftiHeaderOfFrame(mainHeader, frame == -1 ? 0 : frame - 1);
        delete mainHeader;
        mainHeader = frameHeader;
        result = (mainHeader != NULL);
      }
      if(result) {
        setNiftiFrameTiming(mainHeader, volume.frameStart(), volume.frameDuration());
        data = volume.data();
        header = mainHeader;
      }
    }
    break;

    default:
      result = unsupported(file->dataFormat(), "reading matrices");
    break;
  }

  RETURN(result);
  return result;
}

bool readNativeMainHeader(CMedIOData* file, CMedIOHeader*& header)
{
  ENTER();
  bool result = false;
  header = NULL;

  if(isOpenFile(file) == false) {
    RETURN(false);
    return false;
  }

  switch(file->dataFormat()) {
    case CMedIOData::ECAT: {
      CECATMainHeader* mainHeader = NULL;
      result = static_cast<CECATFile*>(file)->readMainHeader(mainHeader);
      header = mainHeader;
    }
    break;

    case CMedIOData::NIFTI: {
      CNIFTIMainHeader* mainHeader = NULL;
      result = static_cast<CNIFTIFile*>(file)->readMainHeader(mainHeader);
      header = mainHeader;
    }
    break;

    case CMedIOData::Philips: {
      CPhilipsMainHeader* mainHeader = NULL;
      result = static_cast<CPhilipsFile*>(file)->readMainHeader(mainHeader);
      header = mainHeader;
    }
    break;

    case CMedIOData::ConcordeMicropet: {
      CConcordeMainHeader* mainHeader = NULL;
      result = static_cast<CConcordeFile*>(file)->readMainHeader(mainHeader);
      header = mainHeader;
    }
    break;

    case CMedIOData::Interfile: {
      CInterfileMainHeader* mainHeader = NULL;
      result = static_cast<CInterfileFile*>(file)->readMainHeader(mainHeader);
      header = mainHeader;
    }
    break;

    case CMedIOData::HDF5: {
      CHDF5MainHeader* mainHeader = NULL;
      result = static_cast<CHDF5File*>(file)->readMainHeader(mainHeader);
      header = mainHeader;
    }
    break;

    case CMedIOData::DICOM: {
      CDicomMainHeader* mainHeader = NULL;
      result = static_cast<CDicomFile*>(file)->readMainHeader(mainHeader);
      header = mainHeader;
    }
    break;

    default:
      result = unsupported(file->dataFormat(), "reading main headers");
    break;
  }

  RETURN(result);
  return result;
}

bool writeNativeMatrix(CMedIOData* file, short frame, const QByteArray& data, const CMedIOHeader& header)
{
  ENTER();
  bool result = false;

  if(isOpenFile(file) == false) {
    RETURN(false);
    return false;
  }

  switch(file->dataFormat()) {
    case CMedIOData::ECAT:
      result = static_cast<CECATFile*>(file)->writeMatrix(data, static_cast<const CECATSubHeader&>(header),
                                                          ecatWriteFrame(frame));
    break;

    default:
      result = unsupported(file->dataFormat(), "writing matrices");
    break;
  }

  RETURN(result);
  return result;
}

} // namespace MedIOMatrix
