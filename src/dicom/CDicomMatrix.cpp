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


//! @file CDicomMatrix.cpp
//! @brief DICOM adapter of the format independent matrix access (see CMedIOMatrix.h)
//!
//! A frame of a series is read as CMedIOVolume in the voxel order of its images with
//! the position of its voxels (CDicomFrameHeader::affine()), the scale factor of every
//! slice and the intercept, and converted into the ECAT7 representation with
//! frameFromVolume().

#include "CMedIOMatrix.h"
#include "CDicomFile.h"
#include "CDicomFrameHeader.h"

#include <rtdebug.h>

namespace MedIOMatrix {

namespace {

bool volumeOfMatrix(const QByteArray& data, const CDicomFrameHeader& header, CMedIOVolume& v)
{
  if(v.setData(header.dimension(0), header.dimension(1), header.dimension(2), header.dataType(), data) == false) {
    E("invalid DICOM matrix (%d bytes)", data.size());
    return false;
  }

  for(int k=0; k < header.dimension(2); k++)
    v.setScaleFactor(k, header.scaleFactor(k));
  v.setIntercept(header.intercept());

  double m[3][4];
  header.affine(m);
  v.setAffine(m);
  v.setFrameStart(header.frameStart());
  v.setFrameDuration(header.frameDuration());

  return true;
}

} // namespace

QList<short> dicomFrameNumbers(CDicomFile* file)
{
  QList<short> numbers;
  for(int frame=1; frame <= file->numFrames(); frame++)
    numbers.append(static_cast<short>(frame));
  return numbers;
}

bool readDicomVolume(CDicomFile* file, short frame, CMedIOVolume& v)
{
  ENTER();

  QByteArray* data = NULL;
  CDicomFrameHeader* header = NULL;
  bool result = file->readMatrix(data, header, frame) && data != NULL && header != NULL &&
                volumeOfMatrix(*data, *header, v);
  delete data;
  delete header;

  RETURN(result);
  return result;
}

bool dicomFrameFromMatrix(const QByteArray& data, const CDicomFrameHeader& header, CMedIOFrame& f)
{
  ENTER();

  CMedIOVolume v;
  bool result = volumeOfMatrix(data, header, v) && frameFromVolume(v, f);

  RETURN(result);
  return result;
}

bool readDicomFrame(CDicomFile* file, short frame, CMedIOFrame& f)
{
  ENTER();

  CMedIOVolume v;
  bool result = readDicomVolume(file, frame, v) && frameFromVolume(v, f);

  RETURN(result);
  return result;
}

} // namespace MedIOMatrix
