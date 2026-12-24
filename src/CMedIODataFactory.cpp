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

//! @file CMedIODataFactory.cpp
//! @brief contains the implementation of the class CMedIODataFactory

#include "CMedIODataFactory.h"

#include "CECATFile.h"
#include "CMedIOData.h"
#include "CConcordeFile.h"
#include "CConcordeSinogram.h"
#include "CConcordeImage.h"
#include "CPhilipsFile.h"
#include "CNIFTIFile.h"
#include "CInterfileFile.h"
#include "CHDF5File.h"
#include "CDicomFile.h"
#include "CDicomLocation.h"

#include <QFileInfo>

#include <rtdebug.h>

CMedIOData::Format CMedIODataFactory::identify(const QString& fileName)
{
  ENTER();

  CMedIOData::Format result;

  // HDF5 and DICOM files with the prefix "DICM" first: their signatures are unambiguous
  // (DICOM: also a directory with such a file, which is a series).
  // Interfile before Philips and NIfTI: Interfile uses their file name extensions
  // (.img, .hdr) and is identified by its content.
  // DICOM files without the prefix last: they are recognized by the start of their data set
  // (the location of a series at a DICOM node is no file: nothing is looked at)
  if(CDicomLocation::isLocation(fileName))
    result = CMedIOData::DICOM;
  else if(CHDF5File::isOfType(fileName))
    result = CMedIOData::HDF5;
  else if(CDicomFile::hasDicomPrefix(fileName))
    result = CMedIOData::DICOM;
  else if(CECATFile::isOfType(fileName))
    result = CMedIOData::ECAT;
  else if(CInterfileFile::isOfType(fileName))
    result = CMedIOData::Interfile;
  else if(CPhilipsFile::isOfType(fileName))
    result = CMedIOData::Philips;
  else if(CNIFTIFile::isOfType(fileName))
    result = CMedIOData::NIFTI;
  else if(CConcordeFile::isOfType(fileName))
    result = CMedIOData::ConcordeMicropet;
  else if(CDicomFile::isOfType(fileName))
    result = CMedIOData::DICOM;
  else
    result = CMedIOData::Unknown;  

  RETURN(result);
  return result;
}

//  Class: CMedIODataFactory
//  method: create
//!
//! This method tries to identify the medical data format of the given file.
//! So it allows an easy handling of files with the medio library.
//! 
//! @param file: filename where medical data is located
//! @return CMedIOData object if format is known otherwise NULL
////////////////////////////////////////////////////////////////////////////////
CMedIOData* CMedIODataFactory::create(const QString& fileName) {
  ENTER();
  CMedIOData* mData;

  // here we check for our different main data formats 
  // (the location of a series at a DICOM node first: it is no file, and it is
  // retrieved when it is opened)
  if(CDicomLocation::isLocation(fileName))
    mData = new CDicomFile(fileName);
  else if((mData = CHDF5File::createFromFile(fileName)))
    D("HDF5 file found");
  else if(CDicomFile::hasDicomPrefix(fileName) && (mData = CDicomFile::createFromFile(fileName)))
    D("DICOM series found");
  else if((mData = CECATFile::createFromFile(fileName)))
    D("ECAT format found");
  else if((mData = CConcordeFile::createFromFile(fileName)))
    D("Concorde microPET format found");
  else if((mData = CInterfileFile::createFromFile(fileName)))
    D("Interfile file found");
  else if((mData = CPhilipsFile::createFromFile(fileName)))
    D("Philips file found");
  else if((mData = CNIFTIFile::createFromFile(fileName)))
  {
    D("NIfTI file found");
  }
  else if((mData = CDicomFile::createFromFile(fileName)))
  {
    D("DICOM file without prefix found");
  }
  else
  {
    E("Can not identify file format");
    mData = NULL;
  }
  
  RETURN(mData);
  return mData;
}

CMedIOData::Format CMedIODataFactory::formatOfFileName(const QString& fileName)
{
  ENTER();

  const QString name = QFileInfo(fileName).fileName().toLower();
  CMedIOData::Format result = CMedIOData::Unknown;

  // (a DICOM node of the network takes a DICOM series)
  if(CDicomLocation::isLocation(fileName))
    result = CMedIOData::DICOM;
  else if(name.endsWith(".v"))
    result = CMedIOData::ECAT;
  else if(name.endsWith(".nii") || name.endsWith(".nii.gz") || name.endsWith(".hdr") || name.endsWith(".hdr.gz"))
    result = CMedIOData::NIFTI;
  else if(name.endsWith(".img") || name.endsWith(".syn"))
    result = CMedIOData::Philips;
  else if(name.endsWith(".hv"))
    result = CMedIOData::Interfile;
  else if(name.endsWith(".h5") || name.endsWith(".hdf5") || name.endsWith(".hdf") || name.endsWith(".mnc"))
    result = CMedIOData::HDF5;   // (.mnc: written as MINC 2 file, see CHDF5File::setNewFileLayout())
  else if(name.endsWith(".dcm"))
    result = CMedIOData::DICOM;  // (a multi-frame image; the directory of a series has no extension of its own)

  RETURN(result);
  return result;
}

CMedIOData* CMedIODataFactory::createForWriting(const QString& fileName, CMedIOData::Format format)
{
  ENTER();

  if(format == CMedIOData::Unknown)
    format = formatOfFileName(fileName);

  CMedIOData* result = NULL;
  if(CDicomLocation::isLocation(fileName) && format != CMedIOData::DICOM)
  {
    E("a DICOM node takes DICOM series only, not files of the data format %d", static_cast<int>(format));
    RETURN(result);
    return result;
  }
  switch(format)
  {
    case CMedIOData::ECAT:
      result = new CECATFile(fileName, CECATMainHeader::ECAT7_Volume16);
    break;

    case CMedIOData::NIFTI:
      result = new CNIFTIFile(fileName, CNIFTIMainHeader::NIFTI1);
    break;

    case CMedIOData::Philips:
      result = new CPhilipsFile(fileName, fileName.endsWith(".syn", Qt::CaseInsensitive) ? CPhilipsMainHeader::Syntegra
                                                                                          : CPhilipsMainHeader::Image);
    break;

    case CMedIOData::Interfile:
      result = new CInterfileFile(fileName);
    break;

    case CMedIOData::HDF5:
      result = new CHDF5File(fileName);
    break;

    case CMedIOData::DICOM:
      // (the file name is the directory of the new series, or with the extension .dcm the
      // file of a multi-frame image)
      result = new CDicomFile(fileName);
    break;

    default:
      E("files of data format %d cannot be written", static_cast<int>(format));
    break;
  }

  RETURN(result);
  return result;
}

const char* CMedIODataFactory::formatName(CMedIOData::Format format)
{
  switch(format)
  {
    case CMedIOData::ECAT:             return "ecat";
    case CMedIOData::ConcordeMicropet: return "micropet";
    case CMedIOData::Philips:          return "philips";
    case CMedIOData::PhilipsBin:       return "philipsbin";
    case CMedIOData::NIFTI:            return "nifti";
    case CMedIOData::Interfile:        return "interfile";
    case CMedIOData::HDF5:             return "hdf5";
    case CMedIOData::DICOM:            return "dicom";
    case CMedIOData::Unknown:          break;
  }
  return "unknown";
}

bool CMedIODataFactory::formatFromName(const QString& name, CMedIOData::Format& format)
{
  ENTER();
  bool result = true;

  if(name.startsWith('e', Qt::CaseInsensitive))
    format = CMedIOData::ECAT;
  else if(name.startsWith('u', Qt::CaseInsensitive))
    format = CMedIOData::Unknown;
  else if(name.startsWith('c', Qt::CaseInsensitive) || name.startsWith('m', Qt::CaseInsensitive))
    format = CMedIOData::ConcordeMicropet;
  else if(name.startsWith("philipsbin", Qt::CaseInsensitive))
    format = CMedIOData::PhilipsBin;
  else if(name.startsWith('p', Qt::CaseInsensitive))
    format = CMedIOData::Philips;
  else if(name.startsWith('n', Qt::CaseInsensitive))
    format = CMedIOData::NIFTI;
  else if(name.startsWith('i', Qt::CaseInsensitive))
    format = CMedIOData::Interfile;
  else if(name.startsWith('h', Qt::CaseInsensitive))
    format = CMedIOData::HDF5;
  else if(name.startsWith('d', Qt::CaseInsensitive))
    format = CMedIOData::DICOM;
  else
    result = false;

  RETURN(result);
  return result;
}
