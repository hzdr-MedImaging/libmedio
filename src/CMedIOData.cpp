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

//! @file CMedIOData.cpp
//! @brief contains the implementation of the class CMedIOData

#include "CMedIOData.h"
#include "CMedIOHeader.h"
#include "CMedIOHeaderDictionary.h"
#include "CMedIOMatrix.h"
#include "CMedIOVolume.h"
#include "MedIOLimits.h"
#include "CECATFile.h"
#include "CECATMainHeader.h"
#include "CECAT7MainHeader.h"
#include "CNIFTIFile.h"
#include "CNIFTIMainHeader.h"
#include "CNIFTI1MainHeader.h"
#include "CNIFTI2MainHeader.h"
#include "CPhilipsFile.h"
#include "CPhilipsMainHeader.h"
#include "CInterfileFile.h"
#include "CInterfileMainHeader.h"
#include "CHDF5File.h"
#include "CHDF5MainHeader.h"
#include "CDicomFile.h"
#include "CDicomMainHeader.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QString>

#include <climits>
#include <cstring>

#include <cmath>

#include <rtdebug.h>

// matrix data given as pointer and length is wrapped into a QByteArray: false
// (error status set) if the length does not fit into one
static bool matrixFitsByteArray(unsigned int size, int& errorStatus)
{
  if(MedIOLimits::fitsByteArray(size))
    return true;

  E("the matrix data (%u bytes) is too large for a QByteArray", size);
  errorStatus = CMedIOData::MERR_Unspecified;
  return false;
}

//  Class: CMedIOData
//  Constructor: CMedIOData
//!
//! constructs a CMedIOData object
//!
////////////////////////////////////////////////////////////////////////////////
// the settings new files start with (see setDefaultObliqueHandling())
static CMedIOData::ObliqueHandling s_obliqueHandling = CMedIOData::ResampleIfNeeded;
static CMedIOVolume::Interpolation s_resampleInterpolation = CMedIOVolume::Trilinear;
static double s_obliqueTolerance = 0.1;

CMedIOData::CMedIOData(const QString& fileName) : QFile(fileName) {
  m_iErrStatus = MERR_Ok;
  m_obliqueHandling = s_obliqueHandling;
  m_resampleInterpolation = s_resampleInterpolation;
  m_dObliqueTolerance = s_obliqueTolerance;
  m_bResampled = false;
}

//  Class: CMedIOData
//  Destructor:  CMedIOData
//!
//! destructucts a CMedIOData object.
//! 
////////////////////////////////////////////////////////////////////////////////
CMedIOData::~CMedIOData()
{

}

void CMedIOData::abort()
{
  ENTER();

  // (the formats that write files have an abort() of their own, see CMedIOData.h)
  close();

  LEAVE();
}

//! @brief for querying error status information
//! @return integer value for the specific error reason
int CMedIOData::errorStatus(void) const
{ 
  return m_iErrStatus;
}

int CMedIOData::userRtti() const
{
  ENTER();

  RETURN(-1);
  return -1;
}

//=============================================================================================
// images with oblique voxel axes

void CMedIOData::setObliqueHandling(CMedIOData::ObliqueHandling handling)
{
  m_obliqueHandling = handling;
}

CMedIOData::ObliqueHandling CMedIOData::obliqueHandling() const
{
  return m_obliqueHandling;
}

void CMedIOData::setResampleInterpolation(CMedIOVolume::Interpolation interpolation)
{
  m_resampleInterpolation = interpolation;
}

CMedIOVolume::Interpolation CMedIOData::resampleInterpolation() const
{
  return m_resampleInterpolation;
}

void CMedIOData::setObliqueTolerance(double voxels)
{
  if(std::isfinite(voxels) && voxels >= 0.0)
    m_dObliqueTolerance = voxels;
  else
    W("invalid tolerance for oblique voxel axes (%g voxels), it stays %g", voxels, m_dObliqueTolerance);
}

double CMedIOData::obliqueTolerance() const
{
  return m_dObliqueTolerance;
}

bool CMedIOData::wasResampled() const
{
  return m_bResampled;
}

void CMedIOData::setDefaultObliqueHandling(CMedIOData::ObliqueHandling handling)
{
  s_obliqueHandling = handling;
}

CMedIOData::ObliqueHandling CMedIOData::defaultObliqueHandling()
{
  return s_obliqueHandling;
}

void CMedIOData::setDefaultResampleInterpolation(CMedIOVolume::Interpolation interpolation)
{
  s_resampleInterpolation = interpolation;
}

CMedIOVolume::Interpolation CMedIOData::defaultResampleInterpolation()
{
  return s_resampleInterpolation;
}

void CMedIOData::setDefaultObliqueTolerance(double voxels)
{
  if(std::isfinite(voxels) && voxels >= 0.0)
    s_obliqueTolerance = voxels;
  else
    W("invalid tolerance for oblique voxel axes (%g voxels), it stays %g", voxels, s_obliqueTolerance);
}

double CMedIOData::defaultObliqueTolerance()
{
  return s_obliqueTolerance;
}

//=============================================================================================
// format independent access to the image matrices (see CMedIOMatrix.h)

// with ResampleAlways also the representation of the format of the file itself is made
// from the frame, if the frame has oblique axes (formats that store them)
static bool nativeRepresentation(CMedIOData* file, CMedIOData::Format format, short frame)
{
  if(format != file->dataFormat())
    return false;
  if(file->obliqueHandling() != CMedIOData::ResampleAlways || MedIOMatrix::storesObliqueAxes(format) == false)
    return true;

  CMedIOVolume volume;
  return file->isOpen() == false || MedIOMatrix::readVolume(file, frame, volume) == false || volume.hasObliqueAxes() == false;
}

bool CMedIOData::readMainHeader(CMedIOHeader*& mainHeader, CMedIOData::Format format)
{
  ENTER();
  bool result = false;
  mainHeader = NULL;

  m_bResampled = false;
  if(nativeRepresentation(this, format, -1)) {
    result = MedIOMatrix::readNativeMainHeader(this, mainHeader);
  } else {
    // (oblique axes: the header of the frame on the patient axes, where the format needs it)
    CMedIOFrame f;
    result = MedIOMatrix::readFrame(this, -1, f) &&
             MedIOMatrix::alignFrame(f, format, MedIOMatrix::ObliqueOptions(this), &m_bResampled) &&
             MedIOMatrix::mainHeaderFromFrame(f, format, this, mainHeader);
  }

  m_iErrStatus = result ? MERR_Ok : MERR_Unspecified;
  RETURN(result);
  return result;
}

bool CMedIOData::readMatrix(QByteArray*& matrixData, CMedIOHeader*& subHeader,
                            CMedIOData::Format format, short frame)
{
  ENTER();
  bool result = false;
  QByteArray data;

  matrixData = NULL;
  subHeader = NULL;

  // Philips: the slices are combined into one frame
  m_bResampled = false;
  if(format != CMedIOData::Philips && nativeRepresentation(this, format, frame)) {
    result = MedIOMatrix::readNativeMatrix(this, frame, data, subHeader);
  } else {
    CMedIOFrame f;
    result = MedIOMatrix::readFrame(this, frame, f) &&
             MedIOMatrix::alignFrame(f, format, MedIOMatrix::ObliqueOptions(this), &m_bResampled) &&
             MedIOMatrix::matrixFromFrame(f, format, data, subHeader);
  }

  if(result)
    matrixData = new QByteArray(data);

  m_iErrStatus = result ? MERR_Ok : MERR_Unspecified;
  RETURN(result);
  return result;
}

bool CMedIOData::readMatrix(char*& matrixData, unsigned int& len, CMedIOHeader*& subHeader,
                            CMedIOData::Format format, short frame)
{
  ENTER();
  QByteArray* data = NULL;

  matrixData = NULL;
  len = 0;

  bool result = readMatrix(data, subHeader, format, frame);
  if(result) {
    matrixData = new char[data->size()];
    memcpy(matrixData, data->constData(), data->size());
    len = static_cast<unsigned int>(data->size());
  }
  delete data;

  RETURN(result);
  return result;
}

bool CMedIOData::readMainHeader(CMedIOHeader*& mainHeader)
{
  return readMainHeader(mainHeader, dataFormat());
}

bool CMedIOData::readMatrix(QByteArray*& matrixData, CMedIOHeader*& subHeader, short frame)
{
  return readMatrix(matrixData, subHeader, dataFormat(), frame);
}

bool CMedIOData::readMatrix(char*& matrixData, unsigned int& len, CMedIOHeader*& subHeader, short frame)
{
  return readMatrix(matrixData, len, subHeader, dataFormat(), frame);
}

bool CMedIOData::writeMatrix(const QByteArray& matrixData, const CMedIOHeader& subHeader,
                             short frame, const CMedIOHeader* mainHeader)
{
  ENTER();
  bool result = false;
  m_bResampled = false;

  const CMedIOData::Format format = MedIOMatrix::headerDataFormat(subHeader);
  if(MedIOMatrix::mainHeaderFitsMatrix(subHeader, mainHeader) == false) {
    // also rejected where it would not be used (NIfTI, matrices written unchanged)
    E("the main header does not belong to the format of the matrix");
  } else if(format == dataFormat() && format == CMedIOData::ECAT) {
    // matrices of the format of this file are written unchanged (except Philips slices)
    result = MedIOMatrix::writeNativeMatrix(this, frame, matrixData, subHeader);
  } else {
    CMedIOFrame f;
    result = MedIOMatrix::frameFromMatrix(matrixData, subHeader, mainHeader, f) &&
             MedIOMatrix::writeFrame(this, frame, f, &m_bResampled);
  }

  m_iErrStatus = result ? MERR_Ok : MERR_Unspecified;
  RETURN(result);
  return result;
}

bool CMedIOData::writeMatrix(const char* matrixData, unsigned int size, const CMedIOHeader& subHeader,
                             short frame, const CMedIOHeader* mainHeader)
{
  ENTER();
  bool result = (matrixData != NULL) && matrixFitsByteArray(size, m_iErrStatus) &&
                writeMatrix(QByteArray::fromRawData(matrixData, static_cast<int>(size)), subHeader, frame, mainHeader);
  RETURN(result);
  return result;
}

bool CMedIOData::writeMatrix(const QByteArray& matrixData, const CMedIOHeader& subHeader,
                             CMedIOData::Format format, short frame, const CMedIOHeader* mainHeader)
{
  ENTER();
  bool result = false;

  if(format == CMedIOData::Unknown || MedIOMatrix::headerDataFormat(subHeader) != format) {
    E("the sub header does not describe a matrix of data format %d", static_cast<int>(format));
    m_iErrStatus = MERR_Unspecified;
  } else {
    result = writeMatrix(matrixData, subHeader, frame, mainHeader);
  }

  RETURN(result);
  return result;
}

bool CMedIOData::writeMatrix(const char* matrixData, unsigned int size, const CMedIOHeader& subHeader,
                             CMedIOData::Format format, short frame, const CMedIOHeader* mainHeader)
{
  ENTER();
  bool result = (matrixData != NULL) && matrixFitsByteArray(size, m_iErrStatus) &&
                writeMatrix(QByteArray::fromRawData(matrixData, static_cast<int>(size)), subHeader, format, frame, mainHeader);
  RETURN(result);
  return result;
}

QList<short> CMedIOData::frameNumbers()
{
  ENTER();
  const QList<short> numbers = MedIOMatrix::frameNumbers(this);
  LEAVE();
  return numbers;
}

bool CMedIOData::readVolume(CMedIOVolume& volume, short frame)
{
  ENTER();
  m_bResampled = false;
  bool result = MedIOMatrix::readVolume(this, frame, volume);
  // on the patient axes, if every frame is to be (the attributes of the frame are kept)
  if(result && m_obliqueHandling == ResampleAlways)
    result = MedIOMatrix::alignVolume(volume, MedIOMatrix::ObliqueOptions(this), &m_bResampled);
  m_iErrStatus = result ? MERR_Ok : MERR_Unspecified;
  RETURN(result);
  return result;
}

bool CMedIOData::mainHeaderFromVolume(const CMedIOVolume& volume, CMedIOData::Format format,
                                      int numFrames, CMedIOHeader*& mainHeader)
{
  return mainHeaderFromVolume(volume, format, numFrames, mainHeader, defaultObliqueHandling(),
                              defaultResampleInterpolation(), defaultObliqueTolerance());
}

bool CMedIOData::mainHeaderFromVolume(const CMedIOVolume& volume, CMedIOData::Format format,
                                      int numFrames, CMedIOHeader*& mainHeader,
                                      CMedIOData::ObliqueHandling handling,
                                      CMedIOVolume::Interpolation interpolation, double tolerance)
{
  ENTER();
  bool result = false;
  mainHeader = NULL;

  if(numFrames < 1 || numFrames > SHRT_MAX) {
    E("invalid number of frames %d", numFrames);
  } else if(std::isfinite(tolerance) == false || tolerance < 0.0) {
    E("invalid tolerance for oblique voxel axes (%g voxels)", tolerance);
  } else {
    MedIOMatrix::ObliqueOptions options;
    options.handling = handling;
    options.interpolation = interpolation;
    options.tolerance = tolerance;

    // the volume as frame of an ECAT7 file, the common representation of the formats
    // (see CMedIOMatrix.h); without a source file there are no attributes to transfer.
    // Oblique axes: the header of the volume as writeVolume() brings it onto the patient axes
    CMedIOFrame f;
    if(MedIOMatrix::frameFromVolume(volume, f) && MedIOMatrix::alignFrame(f, format, options)) {
      f.mainHeader.setNum_Frames(static_cast<short>(numFrames));
      result = MedIOMatrix::mainHeaderFromFrame(f, format, NULL, mainHeader);
    }
  }

  if(result == false) {
    delete mainHeader;
    mainHeader = NULL;
  }

  RETURN(result);
  return result;
}

bool CMedIOData::mainHeaderFromMatrix(const QByteArray& matrixData, const CMedIOHeader& subHeader,
                                      const CMedIOHeader* matrixMainHeader, CMedIOData::Format format,
                                      int numFrames, CMedIOHeader*& mainHeader)
{
  return mainHeaderFromMatrix(matrixData, subHeader, matrixMainHeader, format, numFrames, mainHeader,
                              defaultObliqueHandling(), defaultResampleInterpolation(), defaultObliqueTolerance());
}

bool CMedIOData::mainHeaderFromMatrix(const char* matrixData, unsigned int size, const CMedIOHeader& subHeader,
                                      const CMedIOHeader* matrixMainHeader, CMedIOData::Format format,
                                      int numFrames, CMedIOHeader*& mainHeader)
{
  ENTER();
  int errorStatus = MERR_Ok;
  mainHeader = NULL;
  bool result = (matrixData != NULL) && matrixFitsByteArray(size, errorStatus) &&
                mainHeaderFromMatrix(QByteArray::fromRawData(matrixData, static_cast<int>(size)), subHeader,
                                     matrixMainHeader, format, numFrames, mainHeader);
  RETURN(result);
  return result;
}

bool CMedIOData::mainHeaderFromMatrix(const QByteArray& matrixData, const CMedIOHeader& subHeader,
                                      const CMedIOHeader* matrixMainHeader, CMedIOData::Format format,
                                      int numFrames, CMedIOHeader*& mainHeader,
                                      CMedIOData::ObliqueHandling handling,
                                      CMedIOVolume::Interpolation interpolation, double tolerance)
{
  ENTER();
  bool result = false;
  mainHeader = NULL;

  if(numFrames < 1 || numFrames > SHRT_MAX) {
    E("invalid number of frames %d", numFrames);
  } else if(std::isfinite(tolerance) == false || tolerance < 0.0) {
    E("invalid tolerance for oblique voxel axes (%g voxels)", tolerance);
  } else if(MedIOMatrix::mainHeaderFitsMatrix(subHeader, matrixMainHeader) == false) {
    E("the main header does not belong to the format of the matrix");
  } else {
    MedIOMatrix::ObliqueOptions options;
    options.handling = handling;
    options.interpolation = interpolation;
    options.tolerance = tolerance;

    // the matrix as frame of an ECAT7 file, the common representation of the formats
    // (see CMedIOMatrix.h), with the attributes of its headers. Oblique axes: the header
    // of the frame as writeMatrix() brings it onto the patient axes
    CMedIOFrame f;
    if(MedIOMatrix::frameFromMatrix(matrixData, subHeader, matrixMainHeader, f) &&
       MedIOMatrix::alignFrame(f, format, options)) {
      f.mainHeader.setNum_Frames(static_cast<short>(numFrames));
      if(format == CMedIOData::ECAT && MedIOMatrix::headerDataFormat(subHeader) == CMedIOData::ECAT &&
         matrixMainHeader != NULL) {
        // ECAT7 matrices are written into an ECAT7 file unchanged (writeMatrix()), with
        // their stored values and scale factors: the file needs the main header they
        // belong to, with its calibration factor (the header of the frame has the
        // factor 1, as the scale factors of its volume include it)
        CECAT7MainHeader* ecat = new CECAT7MainHeader(*static_cast<const CECAT7MainHeader*>(matrixMainHeader));
        ecat->setMedIOData(NULL);
        ecat->setNum_Frames(static_cast<short>(numFrames));
        ecat->setNum_Planes(static_cast<short>(f.volume.dimension(2)));
        mainHeader = ecat;
        result = true;
      } else {
        result = MedIOMatrix::mainHeaderFromFrame(f, format, NULL, mainHeader) && mainHeader != NULL;
      }

      // a NIfTI file stores the frame attributes with its main header: those of this
      // frame, as the NIfTI representation of a frame has them (readMatrix())
      if(result && format == CMedIOData::NIFTI && f.frameAttributes.isEmpty() == false)
        mainHeader->updateAttributes(QJsonObject{{QString::fromLatin1(CMedIOHeaderDictionary::FramesKey),
                                                  QJsonArray{f.frameAttributes}}});
    }
  }

  if(result == false) {
    delete mainHeader;
    mainHeader = NULL;
  }

  RETURN(result);
  return result;
}

bool CMedIOData::writeVolume(const CMedIOVolume& volume, short frame)
{
  ENTER();
  m_bResampled = false;
  CMedIOFrame f;
  bool result = MedIOMatrix::frameFromVolume(volume, f);
  if(result) {
    // the attributes of the volume for the sub header of the frame, without what the
    // volume itself describes: the frame duration, and the native fields of the format
    // of this file (dimensions, data type, scaling, geometry, timing). The reconstruction
    // type and the zoom of the reconstruction of an ECAT7 frame do not describe the
    // volume and are kept (the zoom gives the diameter of the reconstruction of the
    // transaxial field of view of the main header).
    f.frameAttributes = volume.attributes();
    f.frameAttributes.remove("ActualFrameDuration");
    switch(dataFormat()) {
      case CMedIOData::ECAT: {
        const QJsonObject native = f.frameAttributes.take("ECAT7").toObject();
        QJsonObject kept;
        foreach(const QString& field, QStringList() << "Recon_Type" << "Recon_Zoom") {
          if(native.contains(field))
            kept[field] = native.value(field);
        }
        if(kept.isEmpty() == false)
          f.frameAttributes["ECAT7"] = kept;
      }
      break;
      case CMedIOData::NIFTI:     f.frameAttributes.remove("NIfTI");     break;
      case CMedIOData::Philips:   f.frameAttributes.remove("Philips");   break;
      case CMedIOData::Interfile: f.frameAttributes.remove("Interfile"); break;
      default: break;
    }
    // A frame has its voxels in the order of ECAT7 frames, with transversal slices. The
    // images of a DICOM series are the slices of the volume: a volume of coronal or
    // sagittal slices keeps them (see MedIOMatrix::dicomVoxelOrder()).
    if(dataFormat() == CMedIOData::DICOM) {
      const QString order = MedIOMatrix::dicomVoxelOrder(volume);
      if(order != f.volume.orientation()) {
        f.volume = volume;
        result = f.volume.reorient(order);
      }
    }
    if(result)
      result = MedIOMatrix::writeFrame(this, frame, f, &m_bResampled);
  }
  m_iErrStatus = result ? MERR_Ok : MERR_Unspecified;
  RETURN(result);
  return result;
}

bool CMedIOData::writeMainHeader(CMedIOHeader& mainHeader)
{
  ENTER();
  bool result = false;

  // the header class of the format of this file
  CMedIOHeader::Format expected = CMedIOHeader::Unknown;
  switch(dataFormat())
  {
    case CMedIOData::ECAT:    expected = CMedIOHeader::ECATMainHeader;    break;
    case CMedIOData::NIFTI:   expected = CMedIOHeader::NIFTIMainHeader;   break;
    case CMedIOData::Philips: expected = CMedIOHeader::PhilipsMainHeader; break;
    case CMedIOData::Interfile: expected = CMedIOHeader::InterfileMainHeader; break;
    case CMedIOData::HDF5:    expected = CMedIOHeader::HDF5MainHeader;    break;
    case CMedIOData::DICOM:   expected = CMedIOHeader::DicomMainHeader;   break;
    default:                  break;
  }

  if(expected == CMedIOHeader::Unknown)
    E("main headers of data format %d cannot be written", static_cast<int>(dataFormat()));
  else if(mainHeader.headerFormat() != expected)
    E("the header (format %d) is no main header of data format %d", static_cast<int>(mainHeader.headerFormat()),
      static_cast<int>(dataFormat()));
  else
  {
    // the header is saved into this file by the method of the format class
    CMedIOData* const linked = mainHeader.medIOData();
    mainHeader.setMedIOData(this);

    switch(dataFormat())
    {
      case CMedIOData::ECAT:
        result = static_cast<CECATFile*>(this)->writeMainHeader(static_cast<CECATMainHeader&>(mainHeader));
      break;

      case CMedIOData::NIFTI:
        result = static_cast<CNIFTIFile*>(this)->writeMainHeader(static_cast<CNIFTIMainHeader&>(mainHeader));
      break;

      case CMedIOData::Philips:
      {
        CPhilipsMainHeader& philips = static_cast<CPhilipsMainHeader&>(mainHeader);
        const CPhilipsMainHeader::File_Type type = static_cast<CPhilipsFile*>(this)->requestedFileType();
        if(type != CPhilipsMainHeader::Unknown)
          philips.setFiltyp(type);
        result = static_cast<CPhilipsFile*>(this)->writeMainHeader(philips);
      }
      break;

      case CMedIOData::Interfile:
        result = static_cast<CInterfileFile*>(this)->writeMainHeader(static_cast<CInterfileMainHeader&>(mainHeader));
      break;

      case CMedIOData::HDF5:
        result = static_cast<CHDF5File*>(this)->writeMainHeader(static_cast<const CHDF5MainHeader&>(mainHeader));
      break;

      case CMedIOData::DICOM:
        result = static_cast<CDicomFile*>(this)->writeMainHeader(static_cast<const CDicomMainHeader&>(mainHeader));
      break;

      default:
      break;
    }

    mainHeader.setMedIOData(linked);
  }

  m_iErrStatus = result ? MERR_Ok : MERR_Unspecified;
  RETURN(result);
  return result;
}

QStringList CMedIOData::fileNames() const
{
  ENTER();
  QStringList names;

  switch(dataFormat())
  {
    case CMedIOData::NIFTI:
    {
      const CNIFTIFile* nifti = static_cast<const CNIFTIFile*>(this);
      names << nifti->headerFileName();
      if(nifti->imageFileName() != nifti->headerFileName())
        names << nifti->imageFileName();
    }
    break;

    case CMedIOData::ConcordeMicropet:
      names << fileName() << fileName() + ".hdr";
    break;

    case CMedIOData::Interfile:
      names << fileName();
      foreach(const QString& name, static_cast<const CInterfileFile*>(this)->allFileNames())
      {
        if(names.contains(name) == false)
          names << name;
      }
    break;

    case CMedIOData::DICOM:
      // the files of the open series, or of the new series written; a series that is not
      // open: the directory or file given
      // (the location of a series at a node of the network is no file)
      names = static_cast<const CDicomFile*>(this)->seriesFileNames();
      if(names.isEmpty() && static_cast<const CDicomFile*>(this)->isRemote() == false)
        names << fileName();
    break;

    default:
      names << fileName();
    break;
  }

  LEAVE();
  return names;
}

bool CMedIOData::removeFiles()
{
  ENTER();
  bool result = true;

  const QStringList names = fileNames();
  for(int i=0; i < names.size(); i++)
  {
    // (the directory of a DICOM series is no file of it)
    if(QFileInfo(names[i]).isDir())
      continue;
    if(QFile::exists(names[i]) && QFile::remove(names[i]) == false)
    {
      W("unable to remove %s", names[i].toLocal8Bit().constData());
      result = false;
    }
  }

  // the directory of a DICOM series, if nothing else is in it
  if(dataFormat() == CMedIOData::DICOM && names.isEmpty() == false && QFileInfo(names.first()).isDir() == false)
  {
    const QDir directory = QFileInfo(names.first()).absoluteDir();
    if(QFileInfo(fileName()).isDir() && QDir(fileName()).absolutePath() == directory.absolutePath())
      QDir().rmdir(directory.absolutePath());
  }

  RETURN(result);
  return result;
}

bool CMedIOData::readAttributes(QJsonObject& attributes)
{
  ENTER();
  bool result = false;

  // the NIfTI representation of the main header holds the attributes of all frames
  // (readMainHeader() fails without reading if the file is not open)
  CMedIOHeader* header = NULL;
  if(readMainHeader(header, CMedIOData::NIFTI) && header != NULL)
  {
    attributes = header->attributes();
    if(dataFormat() != CMedIOData::NIFTI)
      attributes.remove("NIfTI");
    result = true;
  }
  delete header;

  m_iErrStatus = result ? MERR_Ok : MERR_Unspecified;
  RETURN(result);
  return result;
}

int CMedIOData::requiredFrames(const CMedIOHeader& mainHeader)
{
  ENTER();
  int result = 0;

  if(const CInterfileMainHeader* interfile = dynamic_cast<const CInterfileMainHeader*>(&mainHeader))
    result = interfile->numFrames();
  else if(const CNIFTI1MainHeader* nifti1 = dynamic_cast<const CNIFTI1MainHeader*>(&mainHeader))
    result = (nifti1->dim(0) > 3) ? nifti1->dim(4) : 1;
  else if(const CNIFTI2MainHeader* nifti2 = dynamic_cast<const CNIFTI2MainHeader*>(&mainHeader))
    result = (nifti2->dim(0) > 3) ? static_cast<int>(nifti2->dim(4)) : 1;
  else if(const CDicomMainHeader* dicom = dynamic_cast<const CDicomMainHeader*>(&mainHeader))
    result = qMax(dicom->numFrames(), 1);

  RETURN(result);
  return result;
}
