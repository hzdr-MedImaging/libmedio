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
//! frameFromVolume(). Frames are written with their stored values and scaling in the
//! voxel order of the frame; CDicomFile makes the 16 bit integers of the images of them.

#include "CMedIOMatrix.h"
#include "CDicomFile.h"
#include "CDicomFrameHeader.h"
#include "CDicomMainHeader.h"
#include "CMedIOHeaderMapping.h"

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

// the frame as DICOM matrix: its stored values in the voxel order of the frame
bool dicomMatrix(const CMedIOFrame& f, QByteArray& data, CDicomFrameHeader& header)
{
  const CMedIOVolume& v = f.volume;
  if(v.isEmpty())
    return false;

  double m[3][4];
  v.affine(m);
  header.setDimensions(v.dimension(0), v.dimension(1), v.dimension(2));
  header.setDataType(v.dataType());
  for(int k=0; k < v.dimension(2); k++)
    header.setScaleFactor(k, v.scaleFactor(k));
  header.setIntercept(v.intercept());
  header.setAffine(m);
  header.setTiming(v.frameStart(), v.frameDuration());
  MedIOHeaderMapping::transfer(f.frameAttributes, header);
  data = v.data();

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

bool dicomMatrixFromFrame(const CMedIOFrame& f, QByteArray& data, CMedIOHeader*& header)
{
  ENTER();

  CDicomFrameHeader* frameHeader = new CDicomFrameHeader();
  bool result = dicomMatrix(f, data, *frameHeader);
  if(result)
    header = frameHeader;
  else
    delete frameHeader;

  RETURN(result);
  return result;
}

bool dicomMainHeaderFromFrame(const CMedIOFrame& f, CMedIOHeader*& header)
{
  ENTER();

  // (the modality and the SOP class of the images are those CDicomFile writes)
  CDicomMainHeader* mainHeader = new CDicomMainHeader();
  mainHeader->setNumFrames(f.mainHeader.num_Frames() > 0 ? f.mainHeader.num_Frames() : 1);
  mainHeader->setNumSlices(f.volume.dimension(2));
  header = mainHeader;

  RETURN(true);
  return true;
}

QString dicomVoxelOrder(const CMedIOVolume& volume)
{
  const QString order = volume.orientation();
  if(order.size() != 3)
    return QString("LPI");

  const QChar slices = order.at(2);
  if(slices == QChar('A') || slices == QChar('P'))
    return QString("LI") + slices;
  if(slices == QChar('L') || slices == QChar('R'))
    return QString("PI") + slices;
  return QString("LPI");
}

bool writeDicomFrame(CDicomFile* file, short frame, const CMedIOFrame& f)
{
  ENTER();

  QByteArray data;
  CDicomFrameHeader header;
  bool result = dicomMatrix(f, data, header) && file->writeMatrix(data, header, frame == -1 ? short(1) : frame);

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
