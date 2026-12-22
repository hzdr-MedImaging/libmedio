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

#include "CNIFTIConverter.h"
#include "CMedIOHeaderDictionary.h"
#include "CMedIOHeaderMapping.h"
#include "CNIFTIFile.h"
#include "CNIFTIMainHeader.h"
#include "CNIFTI1MainHeader.h"
#include "CNIFTI2MainHeader.h"
#include "CNIFTIGeometry.h"
#include "CECATFile.h"
#include "CECATMainHeader.h"
#include "CECATSubHeader.h"
#include "CECAT7MainHeader.h"
#include "CECAT7SubHeaderImage.h"
#include "CMedIO.h"
#include "CMedIODataFactory.h"
#include "CMedIOMatrix.h"
#include "CMedIOVolume.h"
#include "CPhilipsFile.h"
#include "CPhilipsMainHeader.h"
#include "CPhilipsSubHeader.h"
#include "CPhilipsSubHeaderImage.h"
#include "MedIOFileMode.h"
#include "MedIOLimits.h"

#include <QByteArray>
#include <QFile>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopedPointer>
#include <QVector>

#include <cmath>
#include <cstring>
#include <limits>

#include <rtdebug.h>

namespace {

//=============================================================================================
// helpers

// largest buffer the conversions allocate as QByteArray
const qint64 MaxBufferSize = MedIOLimits::MaxByteArraySize;

bool fail(QString* error, const QString& message)
{
  if(error)
    *error = message;
  E("%s", message.toLatin1().constData());
  return false;
}

// value of voxel i of an ECAT7 matrix in machine byte order
double ecatValue(const char* data, qint64 i, CECATSubHeader::Data_Type type)
{
  switch(type) {
    case CECATSubHeader::ByteData:  return reinterpret_cast<const quint8*>(data)[i];
    case CECATSubHeader::VAX_Ix4:
    case CECATSubHeader::SunLong:   return reinterpret_cast<const qint32*>(data)[i];
    case CECATSubHeader::VAX_Rx4:
    case CECATSubHeader::IEEEFloat: return reinterpret_cast<const float*>(data)[i];
    default:                        return reinterpret_cast<const qint16*>(data)[i];
  }
}

int ecatBytesPerVoxel(CECATSubHeader::Data_Type type)
{
  switch(type) {
    case CECATSubHeader::ByteData:  return 1;
    case CECATSubHeader::VAX_Ix2:
    case CECATSubHeader::SunShort:  return 2;
    case CECATSubHeader::VAX_Ix4:
    case CECATSubHeader::SunLong:
    case CECATSubHeader::VAX_Rx4:
    case CECATSubHeader::IEEEFloat: return 4;
    default:                        return 0;
  }
}

// bytes per voxel of the NIfTI datatypes the converter reads (0: unsupported)
int niftiBytesPerVoxel(int datatype)
{
  switch(datatype) {
    case 2:   // DT_UINT8
    case 256: // DT_INT8
      return 1;
    case 4:   // DT_INT16
    case 512: // DT_UINT16
      return 2;
    case 8:   // DT_INT32
    case 16:  // DT_FLOAT32
    case 768: // DT_UINT32
      return 4;
    case 64:  // DT_FLOAT64
      return 8;
  }
  return 0;
}

// stored value of voxel i of a NIfTI matrix in machine byte order
double niftiValue(const char* data, qint64 i, int datatype)
{
  switch(datatype) {
    case 2:   return reinterpret_cast<const quint8*>(data)[i];
    case 256: return reinterpret_cast<const qint8*>(data)[i];
    case 4:   return reinterpret_cast<const qint16*>(data)[i];
    case 512: return reinterpret_cast<const quint16*>(data)[i];
    case 8:   return reinterpret_cast<const qint32*>(data)[i];
    case 768: return reinterpret_cast<const quint32*>(data)[i];
    case 16:  return reinterpret_cast<const float*>(data)[i];
    default:  return reinterpret_cast<const double*>(data)[i];
  }
}

// header values used by the converter for both NIfTI versions
struct NIFTIInfo
{
  qint64 dim[8];
  int datatype;
  double slope;
  double inter;
};

template <class H>
NIFTIInfo niftiInfo(const H* h)
{
  NIFTIInfo info;
  for(short i=0; i < 8; i++)
    info.dim[i] = h->dim(i);
  info.datatype = h->dataType();
  info.slope = h->scl_Slope();
  info.inter = h->scl_Inter();

  // scl_slope = 0 means no scaling
  if(info.slope == 0.0 || std::isfinite(info.slope) == false) {
    info.slope = 1.0;
    info.inter = 0.0;
  }
  if(std::isfinite(info.inter) == false)
    info.inter = 0.0;

  return info;
}

// adjust the NIfTI header written by ecatToNifti()
template <class H>
void setNIFTIData(H* h, bool floatData, double slope, double intercept, double minValue, double maxValue, double duration)
{
  if(floatData) {
    h->setDataType(NIFTI_DT_FLOAT32);
    h->setBit_Pix(32);
    h->setScl_Slope(1.0);
    h->setScl_Inter(0.0);
  } else {
    h->setScl_Slope(slope);
    h->setScl_Inter(intercept);
  }

  h->setCal_Min(minValue);
  h->setCal_Max(maxValue);
  h->setPix_Dim(4, duration);
  h->setDescrip("converted by libmedio");
}

//=============================================================================================
// Image data in the ECAT7 representation, which is the common intermediate
// format of all conversions: the ECAT7 main header, one image sub header and
// the stored voxel values (ECAT7 voxel order, machine byte order) per frame
// and the factor converting the stored values of every plane into physical
// values (incl. the calibration factor). The values of a Philips CT also have
// an intercept.

struct EcatImage
{
  EcatImage() : ecatFile(CECATMainHeader::ECAT7_Volume16), mainHeader(NULL), intercept(0.0) { }
  ~EcatImage() { delete mainHeader; qDeleteAll(subHeaders); }

  QScopedPointer<CMedIOData> source;        // file the headers were read from
  CECATFile ecatFile;                       // owner of headers created here (never opened)
  CECAT7MainHeader* mainHeader;
  QList<CECAT7SubHeaderImage*> subHeaders;  // one per frame
  QList<QByteArray> matrices;               // stored values per frame
  QList<QVector<double> > planeScales;      // physical value = stored value x planeScales[frame][plane] + intercept
  double intercept;                         // of all frames (Philips CT, 0 otherwise)

  // format independent header attributes of the source (CMedIOHeader::attributes()),
  // given to the headers of the target
  QJsonObject mainAttributes;                 // main header
  QList<QJsonObject> frameAttributes;         // per frame (sub header, first slice, NIfTI "Frames" entry)
};

//---------------------------------------------------------------------------------------------
// ECAT7 file -> EcatImage

bool loadEcat(const QString& fileName, EcatImage& image, QString* error)
{
  CECATFile* ecatFile = new CECATFile(fileName);
  image.source.reset(ecatFile);

  if(ecatFile->open(QIODevice::ReadOnly) == false)
    return fail(error, "unable to open " + fileName + " as ECAT file");

  CECATMainHeader* mainHeader = NULL;
  if(ecatFile->readMainHeader(mainHeader) == false || mainHeader == NULL)
    return fail(error, "unable to read the ECAT main header of " + fileName);

  if(mainHeader->mainHeaderType() != CECATMainHeader::ECAT7MainHeader) {
    delete mainHeader;
    return fail(error, "only ECAT7 files can be converted to NIfTI");
  }
  image.mainHeader = static_cast<CECAT7MainHeader*>(mainHeader);

  // read all frames, by the frame numbers of the file (they do not have to
  // start with 1, num_Frames is not used)
  const QList<short> frames = ecatFile->frameNumbers();
  if(frames.isEmpty())
    return fail(error, "no frames found in " + fileName);
  const double calibration = ecatCalibrationFactor(image.mainHeader);

  foreach(short f, frames) {
    CECATSubHeader* subHeader = NULL;
    QByteArray* matrix = NULL;

    if(ecatFile->readMatrix(matrix, subHeader, f) == false || matrix == NULL || subHeader == NULL) {
      delete matrix;
      delete subHeader;
      return fail(error, QString("unable to read frame %1 of %2").arg(f).arg(fileName));
    }

    image.matrices.append(*matrix);
    delete matrix;

    if(subHeader->subHeaderType() != CECATSubHeader::ECAT7_Image) {
      delete subHeader;
      return fail(error, "only ECAT7 image data can be converted to NIfTI");
    }

    CECAT7SubHeaderImage* s = static_cast<CECAT7SubHeaderImage*>(subHeader);
    image.subHeaders.append(s);
    image.frameAttributes.append(s->attributes());

    double scale = s->scale_Factor();
    if(scale == 0.0 || std::isfinite(scale) == false)
      scale = 1.0;
    image.planeScales.append(QVector<double>(qMax(0, static_cast<int>(s->z_Dimension())), scale * calibration));
  }

  image.mainAttributes = image.mainHeader->attributes();

  ecatFile->close();
  return true;
}

//---------------------------------------------------------------------------------------------
// Philips image/Syntegra file -> EcatImage
//
// The headers are converted with the existing Philips -> ECAT7 header
// conversions. Every slice of a Philips file has its own sub header and
// scale factor (CPhilipsSubHeaderImage::ecat_Scale_Factor()). The image
// positions of the slices (img_pos_x/y) are not used, the position along
// z is given by the bed position (see CNIFTIConverter.h).

bool loadPhilips(const QString& fileName, EcatImage& image, QString* error)
{
  CPhilipsFile* file = new CPhilipsFile(fileName);
  image.source.reset(file);

  if(file->open(QIODevice::ReadOnly) == false)
    return fail(error, "unable to open " + fileName + " as Philips file");

  CPhilipsMainHeader* mainHeader = NULL;
  if(file->readMainHeader(mainHeader) == false || mainHeader == NULL)
    return fail(error, "unable to read the Philips main header of " + fileName);
  QScopedPointer<CPhilipsMainHeader> mainHeaderGuard(mainHeader);

  if(mainHeader->filtyp() != CPhilipsMainHeader::Image && mainHeader->filtyp() != CPhilipsMainHeader::Syntegra)
    return fail(error, "only Philips image and Syntegra files can be converted to NIfTI");

  // the frame numbers of the file (they do not have to start with 1)
  const QList<short> frameNumbers = file->frameNumbers();
  const int frames = frameNumbers.size();
  if(frames < 1)
    return fail(error, "no frames found in " + fileName);

  int nx = 0, ny = 0, nz = 0;
  int dataType = CMedIOVolume::UnknownDataType;
  QScopedPointer<CPhilipsSubHeader> firstSubHeader;
  bool unscaled = false;

  for(int f=0; f < frames; f++) {
    const short frame = frameNumbers[f];

    // all slices of the frame (see CPhilipsMatrix.cpp)
    CMedIOVolume volume;
    CPhilipsSubHeader* first = NULL;
    bool frameUnscaled = false;
    if(MedIOMatrix::readPhilipsFrameData(file, mainHeader, frame, volume, first, &frameUnscaled) == false)
      return fail(error, QString("unable to read frame %1 of %2").arg(frame).arg(fileName));
    QScopedPointer<CPhilipsSubHeader> frameSubHeader(first);
    unscaled = unscaled || frameUnscaled;

    if(f == 0) {
      nx = volume.dimension(0);
      ny = volume.dimension(1);
      nz = volume.dimension(2);
      dataType = volume.dataType();
    } else if(volume.dimension(2) != nz) {
      return fail(error, "the frames of the Philips file differ in their number of slices");
    } else if(volume.dimension(0) != nx || volume.dimension(1) != ny) {
      return fail(error, "the slices of the Philips file differ in their dimensions");
    } else if(volume.dataType() != dataType) {
      return fail(error, "the slices of the Philips file differ in their data type");
    }

    // stored values as ECAT7 data type: unsigned 16 bit values are kept as 32 bit integers
    if(volume.dataType() == CMedIOVolume::UInt16 && MedIOMatrix::convertStoredValues(volume, CMedIOVolume::Int32) == false)
      return fail(error, QString("frame %1 of %2 is too large to be converted").arg(frame).arg(fileName));

    QVector<double> scales(nz);
    for(int k=0; k < nz; k++)
      scales[k] = volume.scaleFactor(k);
    image.intercept = volume.intercept();   // of the main header: the same for all frames

    // ECAT7 image sub header of this frame from the sub header of its first slice
    CECAT7SubHeaderImage* ecatSubHeader = new CECAT7SubHeaderImage(&image.ecatFile);
    image.subHeaders.append(ecatSubHeader);
    if(ecatSubHeader->convertFrom(frameSubHeader.data(), mainHeader) == false)
      return fail(error, "unable to convert the Philips sub header of " + fileName);

    ecatSubHeader->setZ_Dimension(nz);
    ecatSubHeader->setData_Type(MedIOMatrix::ecatType(volume.dataType()));
    ecatSubHeader->setScale_Factor(scales.first());

    image.matrices.append(volume.data());
    image.planeScales.append(scales);
    image.frameAttributes.append(frameSubHeader->attributes());

    if(f == 0)
      firstSubHeader.reset(frameSubHeader.take());
  }

  if(unscaled)
    W("%s: no valid scale factor for some slices, their stored values are used", fileName.toLocal8Bit().constData());

  // ECAT7 main header (the values are converted into physical values already)
  image.mainHeader = new CECAT7MainHeader(&image.ecatFile, CECATMainHeader::ECAT7_Volume16);
  if(image.mainHeader->convertFrom(mainHeader, firstSubHeader.data()) == false)
    return fail(error, "unable to convert the Philips main header of " + fileName);

  image.mainHeader->setNum_Frames(frames);
  image.mainHeader->setNum_Planes(nz);
  image.mainHeader->setCalibration_Factor(1.0f);

  // the ECAT7 field holds 31 characters only: use the file name without its path
  image.mainHeader->setOriginal_File_Name(QFileInfo(fileName).fileName().left(31).toLatin1().constData());

  image.mainAttributes = mainHeader->attributes();

  file->close();
  return true;
}

//---------------------------------------------------------------------------------------------
// EcatImage -> NIfTI file

// voxel data of a frame in NIfTI voxel order (machine byte order): the
// stored values or the physical values as float
void niftiFrameData(const EcatImage& image, int frame, bool storedValues, char* dst)
{
  const CECAT7SubHeaderImage* s = image.subHeaders[frame];
  const CECATSubHeader::Data_Type type = s->data_Type();
  const int bytesPerVoxel = storedValues ? ecatBytesPerVoxel(type) : 4;
  const int nz = s->z_Dimension();
  const qint64 planeVoxels = static_cast<qint64>(s->x_Dimension()) * s->y_Dimension();
  const char* src = image.matrices[frame].constData();

  // NIfTI stores the planes in reversed order (see CNIFTIGeometry.h)
  for(int k=0; k < nz; k++) {
    const qint64 srcPlane = k * planeVoxels;
    const qint64 dstPlane = (nz - 1 - k) * planeVoxels;

    if(storedValues) {
      // the matrices are in machine byte order
      memcpy(dst + dstPlane * bytesPerVoxel, src + srcPlane * bytesPerVoxel, planeVoxels * bytesPerVoxel);
    } else {
      const double scale = image.planeScales[frame][k];
      float* values = reinterpret_cast<float*>(dst) + dstPlane;

      for(qint64 i=0; i < planeVoxels; i++)
        values[i] = static_cast<float>(ecatValue(src, srcPlane + i, type) * scale + image.intercept);
    }
  }
}

bool saveNifti(const EcatImage& image, const QString& niftiFileName, const CNIFTIConverter::Options& options, QString* error)
{
  const int frames = image.subHeaders.size();
  if(frames < 1 || image.matrices.size() != frames || image.planeScales.size() != frames)
    return fail(error, "no image data to convert");

  const CECAT7SubHeaderImage* first = image.subHeaders.first();
  const int nx = first->x_Dimension();
  const int ny = first->y_Dimension();
  const int nz = first->z_Dimension();
  const qint64 voxels = static_cast<qint64>(nx) * ny * nz;
  const qint64 planeVoxels = static_cast<qint64>(nx) * ny;

  if(nx < 1 || ny < 1 || nz < 1)
    return fail(error, "invalid image dimensions");

  // keep the stored values if all planes of all frames share data type and scale factor
  bool storedValues = (options.floatData == false);
  bool sameDuration = true;
  const double slope = image.planeScales.first().isEmpty() ? 1.0 : image.planeScales.first().first();

  for(int f=0; f < frames; f++) {
    const CECAT7SubHeaderImage* s = image.subHeaders[f];

    if(s->x_Dimension() != nx || s->y_Dimension() != ny || s->z_Dimension() != nz || image.planeScales[f].size() != nz)
      return fail(error, "the frames differ in their dimensions");

    if(ecatBytesPerVoxel(s->data_Type()) == 0)
      return fail(error, QString("unsupported ECAT7 data type %1").arg(s->data_Type()));

    if(image.matrices[f].size() < voxels * ecatBytesPerVoxel(s->data_Type()))
      return fail(error, QString("matrix of frame %1 is too small").arg(f + 1));

    if(s->data_Type() != first->data_Type())
      storedValues = false;
    foreach(double scale, image.planeScales[f]) {
      if(scale != slope)
        storedValues = false;
    }

    if(s->frame_Duration() != first->frame_Duration())
      sameDuration = false;
  }

  const int bytesPerVoxel = storedValues ? ecatBytesPerVoxel(first->data_Type()) : 4;

  // the voxel data is converted and written frame by frame, as the whole
  // image may be larger than a QByteArray can hold (2 GB)
  const qint64 frameBytes = voxels * bytesPerVoxel;
  if(frameBytes > MaxBufferSize)
    return fail(error, QString("a frame of %1 bytes is too large to be converted").arg(frameBytes));
  if(frames > std::numeric_limits<short>::max())
    return fail(error, QString("too many frames (%1) to be converted").arg(frames));

  // value range of all frames, which the header written before the voxel data contains
  double minValue = std::numeric_limits<double>::max();
  double maxValue = -std::numeric_limits<double>::max();

  for(int f=0; f < frames; f++) {
    const CECATSubHeader::Data_Type type = image.subHeaders[f]->data_Type();
    const char* src = image.matrices[f].constData();

    for(int k=0; k < nz; k++) {
      const double scale = image.planeScales[f][k];

      for(qint64 i=k * planeVoxels; i < (k + 1) * planeVoxels; i++) {
        const double value = ecatValue(src, i, type) * scale + image.intercept;
        minValue = qMin(minValue, value);
        maxValue = qMax(maxValue, value);
      }
    }
  }

  // write the NIfTI file
  CNIFTIFile niftiFile(niftiFileName, options.niftiVersion == 2 ? CNIFTIMainHeader::NIFTI2 : CNIFTIMainHeader::NIFTI1);
  if(niftiFile.open(QIODevice::WriteOnly) == false)
    return fail(error, "unable to open " + niftiFileName + " for writing");

  QScopedPointer<CNIFTIMainHeader> header(niftiFile.createEmptyHeader());
  bool result = (header.data() != NULL) && header->convertFrom(image.mainHeader, first);
  QJsonObject sidecarJson;

  if(result) {
    const double duration = sameDuration ? first->frame_Duration() / 1000.0 : 0.0;

    if(options.niftiVersion == 2)
      setNIFTIData(static_cast<CNIFTI2MainHeader*>(header.data()), storedValues == false, slope, image.intercept, minValue, maxValue, duration);
    else
      setNIFTIData(static_cast<CNIFTI1MainHeader*>(header.data()), storedValues == false, slope, image.intercept, minValue, maxValue, duration);

    // attributes of the source, the frame attributes of all frames and the frame
    // timing in s (BIDS PET naming)
    MedIOHeaderMapping::transfer(image.mainAttributes, *header, MedIOHeaderMapping::frameKeys());
    QJsonObject json;
    // the radionuclide code is the one of the source: not the code the ECAT7
    // header gives for its isotope name if the source (Philips) has none
    if(image.mainAttributes.contains("RadionuclideCodeSequence") == false)
      json["RadionuclideCodeSequence"] = QJsonValue(QJsonValue::Null);
    QJsonArray frameAttributes, start, durations;
    bool anyFrameAttributes = false;
    for(int f=0; f < frames; f++) {
      const QJsonObject m = (f < image.frameAttributes.size()) ? image.frameAttributes[f] : QJsonObject();
      frameAttributes.append(m);
      anyFrameAttributes = anyFrameAttributes || (m.isEmpty() == false);
      start.append(image.subHeaders[f]->frame_Start_Time() / 1000.0);
      durations.append(image.subHeaders[f]->frame_Duration() / 1000.0);
    }
    if(anyFrameAttributes)
      json[CMedIOHeaderDictionary::FramesKey] = frameAttributes;
    json["FrameTimesStart"] = start;
    json["FrameDuration"] = durations;
    json["ConversionSoftware"] = QString("libmedio %1").arg(CMedIO::version());
    result = header->updateAttributes(json);

    // the attributes as stored in the file (see CNIFTIFile::writeMainHeader())
    const QJsonObject stored = MedIOHeaderMapping::niftiJson(header->attributes());

    // without header extension: remove the attributes from the header
    if(result && options.jsonExtension == false) {
      QJsonObject removed;
      foreach(const QString& key, header->attributes().keys()) {
        if(key != "NIfTI")
          removed[key] = QJsonValue(QJsonValue::Null);
      }
      result = header->updateAttributes(removed);
    }

    // the number of volumes of the header (from num_Frames of the ECAT7 main
    // header) has to match the frames of the file, the volumes are written one by one
    if(result) {
      const NIFTIInfo info = (options.niftiVersion == 2) ? niftiInfo(static_cast<const CNIFTI2MainHeader*>(header.data()))
                                                         : niftiInfo(static_cast<const CNIFTI1MainHeader*>(header.data()));
      qint64 volumes = 1;
      for(int i=4; i <= info.dim[0] && i < 8; i++)
        volumes *= info.dim[i];

      if(volumes != frames) {
        E("the main header defines %lld frames, the file contains %d frames", volumes, frames);
        result = false;
      }
    }

    // the main header with the attributes as JSON header extension
    if(result)
      result = niftiFile.writeMainHeader(*header);

    // the voxel data of each frame
    QByteArray data;
    for(int f=0; f < frames && result; f++) {
      if(data.isEmpty())
        data = QByteArray(static_cast<int>(frameBytes), '\0');

      niftiFrameData(image, f, storedValues, data.data());
      result = niftiFile.writeMatrix(data, static_cast<short>(f + 1));
    }

    sidecarJson = stored;
  }

  // a compressed file is written when closing it (errors are reported by errorStatus())
  niftiFile.close();
  result = result && (niftiFile.errorStatus() == CMedIOData::MERR_Ok);

  // the JSON sidecar file once the NIfTI file is complete
  bool sidecarWritten = false;
  if(result && options.jsonSidecar) {
    // (an existing file that is not writable is replaced by a new one with its access rights)
    QFile sidecar(niftiSidecarFileName(niftiFileName));
    MedIOFileMode::Rights rights;
    sidecarWritten = sidecar.open(QIODevice::WriteOnly | QIODevice::Truncate);
    if(sidecarWritten == false && MedIOFileMode::removeUnwritable(sidecar.fileName(), rights))
      sidecarWritten = sidecar.open(QIODevice::WriteOnly | QIODevice::Truncate);
    result = sidecarWritten &&
             sidecar.write(QJsonDocument(sidecarJson).toJson(QJsonDocument::Indented)) > 0 &&
             sidecar.flush();
    sidecar.close();
    if(result && MedIOFileMode::restore(sidecar.fileName(), rights) == false)
      W("cannot give %s the access rights of the file it replaces", sidecar.fileName().toLocal8Bit().constData());
  }

  if(result == false) {
    // single file or both files of a header/image pair
    QFile::remove(niftiFile.headerFileName());
    QFile::remove(niftiFile.imageFileName());
    if(sidecarWritten)
      QFile::remove(niftiSidecarFileName(niftiFileName));
    return fail(error, "unable to write " + niftiFileName);
  }

  return true;
}

//---------------------------------------------------------------------------------------------
// NIfTI file -> EcatImage (16 bit integers with a scale factor per frame)

bool loadNifti(const QString& niftiFileName, EcatImage& image, QString* error)
{
  CNIFTIFile niftiFile(niftiFileName);
  if(niftiFile.open(QIODevice::ReadOnly) == false)
    return fail(error, "unable to open " + niftiFileName + " as NIfTI file");

  CNIFTIMainHeader* headerPtr = NULL;
  if(niftiFile.readMainHeader(headerPtr) == false || headerPtr == NULL)
    return fail(error, "unable to read the NIfTI header of " + niftiFileName);
  QScopedPointer<CNIFTIMainHeader> header(headerPtr);

  const bool nifti1 = (header->mainHeaderType() == CNIFTIMainHeader::NIFTI1MainHeader);
  const NIFTIInfo info = nifti1 ? niftiInfo(static_cast<const CNIFTI1MainHeader*>(headerPtr))
                                : niftiInfo(static_cast<const CNIFTI2MainHeader*>(headerPtr));

  ECATGeometryFromNIFTI geometry;
  QString geometryError;
  if(ecatGeometryFromNIFTI(headerPtr, geometry, &geometryError) == false)
    return fail(error, geometryError);
  // oblique voxel axes: the frames are brought onto the patient axes as the default
  // settings of CMedIOData say (resampled beyond the tolerance, see below)
  const MedIOMatrix::ObliqueOptions oblique;
  double lps[3][4];
  if(nifti1)
    niftiAffine(*static_cast<const CNIFTI1MainHeader*>(headerPtr), lps);
  else
    niftiAffine(*static_cast<const CNIFTI2MainHeader*>(headerPtr), lps);
  for(int j=0; j < 4; j++) {
    lps[0][j] = -lps[0][j];   // RAS -> LPS
    lps[1][j] = -lps[1][j];
  }

  for(int i=5; i <= info.dim[0]; i++) {
    if(info.dim[i] > 1)
      return fail(error, "NIfTI data with more than 4 dimensions cannot be converted");
  }

  const int bytesPerVoxel = niftiBytesPerVoxel(info.datatype);
  if(bytesPerVoxel == 0)
    return fail(error, QString("unsupported NIfTI datatype %1").arg(info.datatype));

  // metadata: JSON header extension or JSON sidecar file
  const QJsonObject json = niftiMetadata(niftiFile, headerPtr, niftiFileName);

  const int frames = geometry.frames;
  const int nx = geometry.dims[0], ny = geometry.dims[1], nz = geometry.dims[2];
  const qint64 voxels = static_cast<qint64>(nx) * ny * nz;
  const qint64 dimNifti[3] = { info.dim[1], info.dim[2], info.dim[3] };

  // the voxel data is read and converted frame by frame, as the whole image
  // may be larger than a QByteArray can hold (2 GB)
  if(voxels * bytesPerVoxel > MaxBufferSize || voxels * static_cast<qint64>(sizeof(qint16)) > MaxBufferSize)
    return fail(error, QString("a frame of %1 voxels is too large to be converted").arg(voxels));
  if(frames > std::numeric_limits<short>::max())
    return fail(error, QString("too many frames (%1) to be converted").arg(frames));

  // keep the stored values if they are 8/16 bit integers without intercept
  const bool storedValues = (info.datatype == 2 || info.datatype == 256 || info.datatype == 4) && info.inter == 0.0;

  image.mainHeader = new CECAT7MainHeader(&image.ecatFile, CECATMainHeader::ECAT7_Volume16);
  if(image.mainHeader->convertFrom(headerPtr, NULL) == false)
    return fail(error, "unable to convert the NIfTI header of " + niftiFileName);

  // attributes of the NIfTI file (incl. those of CNIFTIConverter of earlier
  // versions, see CMedIOHeaderMapping.h)
  image.mainAttributes = header->attributes();
  const QJsonArray frameAttributes = image.mainAttributes.take(QString::fromLatin1(CMedIOHeaderDictionary::FramesKey)).toArray();
  // (the diameter of the reconstruction for the zoom of the frames)
  MedIOHeaderMapping::transfer(MedIOHeaderMapping::ecatMainAttributes(image.mainAttributes, frameAttributes.first().toObject()),
                               *image.mainHeader, MedIOHeaderMapping::frameKeys());

  // the values already contain the calibration factor
  image.mainHeader->setCalibration_Factor(1.0f);

  for(int f=0; f < frames; f++) {
    QByteArray* matrixPtr = NULL;
    if(niftiFile.readMatrix(matrixPtr, static_cast<short>(f + 1)) == false || matrixPtr == NULL)
      return fail(error, QString("unable to read the voxel data of frame %1 of %2").arg(f + 1).arg(niftiFileName));
    QScopedPointer<QByteArray> matrix(matrixPtr);
    const char* src = matrix->constData();

    // value of NIfTI voxel index of this frame
    auto value = [&](qint64 index) -> double {
      const double v = niftiValue(src, index, info.datatype);
      return storedValues ? v : v * info.slope + info.inter;
    };

    // oblique voxel axes: the frame as volume of its physical values in the ECAT7 voxel
    // order, brought onto the patient axes. Resampled it replaces the voxels of the
    // file; otherwise (axes within the tolerance) it only gives the geometry.
    CMedIOVolume aligned;
    bool resampled = false;
    if(geometry.oblique) {
      if(voxels * static_cast<qint64>(sizeof(float)) > MaxBufferSize)
        return fail(error, QString("a frame of %1 voxels is too large to be converted").arg(voxels));
      QByteArray physical(static_cast<int>(voxels * sizeof(float)), '\0');
      float* values = reinterpret_cast<float*>(physical.data());
      for(qint64 i=0; i < voxels; i++)
        values[i] = static_cast<float>(storedValues ? value(i) * info.slope : value(i));
      if(aligned.setData(static_cast<int>(dimNifti[0]), static_cast<int>(dimNifti[1]), static_cast<int>(dimNifti[2]),
                         CMedIOVolume::Float32, physical) == false)
        return fail(error, "unable to convert the voxel data of " + niftiFileName);
      aligned.setAffine(lps);
      if(aligned.reorient("LPI") == false || aligned.hasObliqueAxes() == false)
        aligned.clear();
      else if(MedIOMatrix::alignVolume(aligned, oblique, &resampled) == false)
        return fail(error, niftiFileName + " has oblique voxel axes, which the format to write cannot store, and "
                           "resampling is switched off");
      // (ClosestAxes: the geometry of the NIfTI header conversion, as before)
      if(aligned.hasObliqueAxes())
        aligned.clear();
    }

    // dimensions of this frame in the ECAT7 voxel order, and its values
    const int fx = resampled ? aligned.dimension(0) : nx;
    const int fy = resampled ? aligned.dimension(1) : ny;
    const int fz = resampled ? aligned.dimension(2) : nz;
    const qint64 frameVoxels = static_cast<qint64>(fx) * fy * fz;
    if(frameVoxels * static_cast<qint64>(sizeof(qint16)) > MaxBufferSize)
      return fail(error, QString("a frame of %1 voxels is too large to be converted").arg(frameVoxels));
    const bool keepStored = storedValues && resampled == false;
    auto frameValue = [&](int i, int j, int k) -> double {
      return resampled ? aligned.value(i + fx * (j + static_cast<qint64>(fy) * k))
                       : value(niftiVoxelIndex(geometry, dimNifti, i, j, k));
    };

    // 16 bit integers with a scale factor per frame (from the largest
    // absolute value of all voxels of the frame). A frame of only integer
    // values that fit into 16 bit integers (e.g. a label image or CT values
    // in HU stored as float) is stored with the scale factor 1, so its
    // values stay integers.
    double scale = info.slope;
    if(keepStored == false) {
      double maxAbs = 0.0;
      bool integers = true;
      auto check = [&](double v) {
        maxAbs = qMax(maxAbs, std::fabs(v));
        if(integers && (v != std::floor(v) || v < -32768.0 || v > 32767.0))
          integers = false;
      };
      if(resampled) {
        for(qint64 i=0; i < frameVoxels; i++)
          check(aligned.value(i));
      } else {
        for(qint64 i=0; i < voxels; i++)
          check(value(i));
      }
      scale = (integers || maxAbs <= 0.0) ? 1.0 : maxAbs / 32767.0;
    }

    // reorder the voxels of this frame into the ECAT7 voxel order
    QByteArray data(static_cast<int>(frameVoxels * sizeof(qint16)), '\0');
    qint16* dst = reinterpret_cast<qint16*>(data.data());
    qint16 minStored = std::numeric_limits<qint16>::max();
    qint16 maxStored = std::numeric_limits<qint16>::min();

    for(int k=0; k < fz; k++) {
      for(int j=0; j < fy; j++) {
        for(int i=0; i < fx; i++) {
          const double v = frameValue(i, j, k);
          const double stored = keepStored ? v : std::floor(v / scale + 0.5);
          qint16& d = dst[i + fx * (j + static_cast<qint64>(fy) * k)];

          d = static_cast<qint16>(qBound(-32768.0, stored, 32767.0));
          minStored = qMin(minStored, d);
          maxStored = qMax(maxStored, d);
        }
      }
    }

    CECAT7SubHeaderImage* subHeader = new CECAT7SubHeaderImage(&image.ecatFile);
    image.subHeaders.append(subHeader);
    // (the conversion takes the attributes of the first entry of "Frames")
    QScopedPointer<CNIFTIMainHeader> frameHeader(f > 0 ? MedIOMatrix::niftiHeaderOfFrame(headerPtr, f) : NULL);
    if(subHeader->convertFrom(NULL, frameHeader.isNull() ? headerPtr : frameHeader.data()) == false)
      return fail(error, "unable to convert the NIfTI header of " + niftiFileName);
    // the geometry of the frame on the patient axes
    if(aligned.isEmpty() == false)
      MedIOMatrix::setEcatGeometry(aligned, *image.mainHeader, *subHeader);

    // attributes of the frame
    image.frameAttributes.append(f < frameAttributes.size() ? frameAttributes[f].toObject() : QJsonObject());
    MedIOHeaderMapping::transfer(image.frameAttributes.last(), *subHeader);
    // the reconstruction method of the image gives the reconstruction type of the frames
    // that have neither a method nor a native reconstruction type of their own
    const QJsonValue method = image.mainAttributes.value("ReconstructionMethod");
    if(method.isString() && image.frameAttributes.last().contains("ReconstructionMethod") == false &&
       image.frameAttributes.last().value("ECAT7").toObject().contains("Recon_Type") == false)
      subHeader->updateAttributes(QJsonObject{{"ReconstructionMethod", method}});

    subHeader->setData_Type(CECATSubHeader::SunShort);
    subHeader->setScale_Factor(scale);
    subHeader->setImage_Min(minStored);
    subHeader->setImage_Max(maxStored);

    // frame timing from the metadata, the NIfTI header otherwise (s -> ms)
    double start = 0.0, duration = 0.0;
    niftiFrameTiming(geometry, json, f, start, duration);
    subHeader->setFrame_Start_Time(ecatFrameTime(start));
    subHeader->setFrame_Duration(ecatFrameTime(duration));

    // reconstruction zoom written by earlier versions
    if(json.contains("Recon_Zoom"))
      subHeader->setRecon_Zoom(json["Recon_Zoom"].toDouble());

    image.matrices.append(data);
    image.planeScales.append(QVector<double>(fz, scale));
  }

  niftiFile.close();
  return true;
}

//---------------------------------------------------------------------------------------------
// EcatImage (16 bit integers) -> ECAT7 file

bool saveEcat(EcatImage& image, const QString& ecatFileName, QString* error)
{
  CECATFile ecatFile(ecatFileName, CECATMainHeader::ECAT7_Volume16);
  if(ecatFile.open(QIODevice::WriteOnly) == false)
    return fail(error, "unable to open " + ecatFileName + " for writing");

  // the main header is saved to the file it is linked to
  image.mainHeader->setMedIOData(&ecatFile);
  bool result = ecatFile.writeMainHeader(*image.mainHeader);

  for(int f=0; f < image.subHeaders.size() && result; f++) {
    result = ecatFile.writeSubHeader(*image.subHeaders[f], f + 1) &&
             ecatFile.writeMatrix(image.matrices[f], f + 1);
  }

  ecatFile.close();
  image.mainHeader->setMedIOData(&image.ecatFile);

  if(result == false) {
    QFile::remove(ecatFileName);
    return fail(error, "unable to write " + ecatFileName);
  }

  return true;
}

//---------------------------------------------------------------------------------------------
// EcatImage (16 bit integers) -> Philips image/Syntegra file
//
// The headers are converted with the existing ECAT7 -> Philips header
// conversions (scale factor as suvscl for calibrated data, as imgscl
// otherwise); every plane is written as slice with its own sub header. Image
// files number their slices from 0, Syntegra files from 1 (like ROVER).

bool savePhilips(EcatImage& image, const QString& philipsFileName, CPhilipsMainHeader::File_Type type, QString* error)
{
  CPhilipsFile file(philipsFileName, type);
  if(file.open(QIODevice::WriteOnly) == false)
    return fail(error, "unable to open " + philipsFileName + " for writing");

  QScopedPointer<CPhilipsMainHeader> mainHeader(file.createEmptyMainHeader());
  bool result = (mainHeader.data() != NULL) &&
                mainHeader->convertFrom(image.mainHeader, image.subHeaders.first());

  // attributes of the source (Philips values that ECAT7 cannot store, too)
  if(result)
    MedIOHeaderMapping::transfer(image.mainAttributes, *mainHeader, MedIOHeaderMapping::frameKeys());

  if(result) {
    mainHeader->setFiltyp(type);
    MedIOMatrix::resetPhilipsRescale(*mainHeader);

    const int firstSlice = (type == CPhilipsMainHeader::Syntegra) ? 1 : 0;
    const int sliceStep = qMax(static_cast<short>(1), mainHeader->slcthk());

    for(int f=0; f < image.subHeaders.size() && result; f++) {
      const CECAT7SubHeaderImage* ecatSubHeader = image.subHeaders[f];
      const int nx = ecatSubHeader->x_Dimension();
      const int ny = ecatSubHeader->y_Dimension();
      const int nz = ecatSubHeader->z_Dimension();
      const qint64 planeVoxels = static_cast<qint64>(nx) * ny;

      if(ecatSubHeader->data_Type() != CECATSubHeader::SunShort ||
         image.matrices[f].size() < planeVoxels * nz * 2) {
        result = false;
        break;
      }

      QScopedPointer<CPhilipsSubHeader> subHeaderPtr(file.createEmptySubHeader());
      CPhilipsSubHeaderImage* subHeader = static_cast<CPhilipsSubHeaderImage*>(subHeaderPtr.data());
      result = (subHeader != NULL) && subHeader->convertFrom(ecatSubHeader, image.mainHeader);
      if(result && f < image.frameAttributes.size())
        MedIOHeaderMapping::transfer(image.frameAttributes[f], *subHeader);

      for(int k=0; k < nz && result; k++) {
        const qint16* plane = reinterpret_cast<const qint16*>(image.matrices[f].constData()) + k * planeVoxels;
        qint16 minValue = std::numeric_limits<qint16>::max();
        qint16 maxValue = std::numeric_limits<qint16>::min();
        double sum = 0.0;
        for(qint64 i=0; i < planeVoxels; i++) {
          minValue = qMin(minValue, plane[i]);
          maxValue = qMax(maxValue, plane[i]);
          sum += plane[i];
        }

        subHeader->setImgmin(minValue);
        subHeader->setImgmax(maxValue);
        subHeader->setImgsum(sum);

        const int slice = firstSlice + k * sliceStep;
        subHeader->setSlcnum(slice);
        result = file.writeMatrix(reinterpret_cast<const char*>(plane), planeVoxels * 2, *subHeader, f + 1, slice);
      }
    }

    if(result)
      result = file.writeMainHeader(*mainHeader);
  }

  file.close();

  if(result == false) {
    QFile::remove(philipsFileName);
    return fail(error, "unable to write " + philipsFileName);
  }

  return true;
}

// Philips file type by the file name (.syn: Syntegra, image otherwise)
CPhilipsMainHeader::File_Type philipsFileType(const QString& fileName)
{
  return fileName.endsWith(".syn", Qt::CaseInsensitive) ? CPhilipsMainHeader::Syntegra : CPhilipsMainHeader::Image;
}

} // namespace

//=============================================================================================
// public interface

bool CNIFTIConverter::ecatToNifti(const QString& ecatFileName, const QString& niftiFileName,
                                  const Options& options, QString* error)
{
  ENTER();
  EcatImage image;
  bool result = loadEcat(ecatFileName, image, error) &&
                saveNifti(image, niftiFileName, options, error);
  RETURN(result);
  return result;
}

bool CNIFTIConverter::philipsToNifti(const QString& philipsFileName, const QString& niftiFileName,
                                     const Options& options, QString* error)
{
  ENTER();
  EcatImage image;
  bool result = loadPhilips(philipsFileName, image, error) &&
                saveNifti(image, niftiFileName, options, error);
  RETURN(result);
  return result;
}

bool CNIFTIConverter::toNifti(const QString& fileName, const QString& niftiFileName,
                              const Options& options, QString* error)
{
  ENTER();
  bool result = false;

  switch(CMedIODataFactory::identify(fileName)) {
    case CMedIOData::ECAT:
      result = ecatToNifti(fileName, niftiFileName, options, error);
    break;

    case CMedIOData::Philips:
      result = philipsToNifti(fileName, niftiFileName, options, error);
    break;

    default:
      result = fail(error, fileName + " is neither an ECAT7 nor a Philips image file");
    break;
  }

  RETURN(result);
  return result;
}

bool CNIFTIConverter::niftiToEcat(const QString& niftiFileName, const QString& ecatFileName, QString* error)
{
  ENTER();
  EcatImage image;
  bool result = loadNifti(niftiFileName, image, error) &&
                saveEcat(image, ecatFileName, error);
  RETURN(result);
  return result;
}

bool CNIFTIConverter::niftiToPhilips(const QString& niftiFileName, const QString& philipsFileName, QString* error)
{
  ENTER();
  EcatImage image;
  bool result = loadNifti(niftiFileName, image, error) &&
                savePhilips(image, philipsFileName, philipsFileType(philipsFileName), error);
  RETURN(result);
  return result;
}
