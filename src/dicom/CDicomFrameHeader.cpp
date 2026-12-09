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


//! @file CDicomFrameHeader.cpp
//! @brief contains the implementation of the class CDicomFrameHeader

#include "CDicomFrameHeader.h"
#include "CDicomFile.h"

#include <QVector>

#include <rtdebug.h>

class CDicomFrameHeaderPrivate
{
  public:
    CDicomFrameHeaderPrivate()
      : frame(-1), dataType(CMedIOVolume::UnknownDataType), intercept(0.0), start(0.0), duration(0.0)
    {
      for(int i=0; i < 3; i++) {
        dimensions[i] = 0;
        for(int j=0; j < 4; j++)
          affine[i][j] = (i == j) ? 1.0 : 0.0;
      }
    }

    short frame;
    int dimensions[3];
    CMedIOVolume::DataType dataType;
    QVector<double> scaleFactors;
    double intercept;
    double affine[3][4];
    double start;
    double duration;
};

CDicomFrameHeader::CDicomFrameHeader(CMedIOData* file, short frame)
  : CMedIOHeader(file), m_pData(new CDicomFrameHeaderPrivate())
{
  m_pData->frame = frame;
}

CDicomFrameHeader::CDicomFrameHeader(const CDicomFrameHeader& src)
  : CMedIOHeader(src), m_pData(new CDicomFrameHeaderPrivate(*src.m_pData))
{
}

CDicomFrameHeader::~CDicomFrameHeader()
{
  delete m_pData;
}

CMedIOHeader& CDicomFrameHeader::operator=(const CMedIOHeader& src)
{
  if(&src != this && src.headerFormat() == CMedIOHeader::DicomFrameHeader)
    *this = static_cast<const CDicomFrameHeader&>(src);
  return *this;
}

CDicomFrameHeader& CDicomFrameHeader::operator=(const CDicomFrameHeader& src)
{
  if(&src != this) {
    copyAttributes(src);
    *m_pData = *src.m_pData;
  }
  return *this;
}

void CDicomFrameHeader::clear()
{
  *m_pData = CDicomFrameHeaderPrivate();
}

bool CDicomFrameHeader::load()
{
  ENTER();
  bool result = false;

  CDicomFile* file = dynamic_cast<CDicomFile*>(medIOData());
  CDicomFrameHeader* header = NULL;
  if(file != NULL && file->readSubHeader(header, m_pData->frame) && header != NULL) {
    CMedIOData* const linked = medIOData();
    *this = *header;
    setMedIOData(linked);
    result = true;
  }
  delete header;

  RETURN(result);
  return result;
}

bool CDicomFrameHeader::save() const
{
  return false;
}

CMedIOHeader::Format CDicomFrameHeader::headerFormat() const
{
  return CMedIOHeader::DicomFrameHeader;
}

bool CDicomFrameHeader::convertFrom(const CMedIOHeader* header1, const CMedIOHeader* header2)
{
  Q_UNUSED(header2);
  if(header1 == NULL || header1->headerFormat() != CMedIOHeader::DicomFrameHeader)
    return false;

  *this = *static_cast<const CDicomFrameHeader*>(header1);
  return true;
}

CMedIOHeader* CDicomFrameHeader::clone() const
{
  return new CDicomFrameHeader(*this);
}

short CDicomFrameHeader::frame() const
{
  return m_pData->frame;
}

void CDicomFrameHeader::setFrame(short frame)
{
  m_pData->frame = frame;
}

int CDicomFrameHeader::dimension(int axis) const
{
  return (axis >= 0 && axis < 3) ? m_pData->dimensions[axis] : 0;
}

void CDicomFrameHeader::setDimensions(int nx, int ny, int nz)
{
  m_pData->dimensions[0] = nx;
  m_pData->dimensions[1] = ny;
  m_pData->dimensions[2] = nz;
  m_pData->scaleFactors.fill(1.0, nz > 0 ? nz : 0);
}

CMedIOVolume::DataType CDicomFrameHeader::dataType() const
{
  return m_pData->dataType;
}

void CDicomFrameHeader::setDataType(CMedIOVolume::DataType type)
{
  m_pData->dataType = type;
}

double CDicomFrameHeader::scaleFactor(int slice) const
{
  return (slice >= 0 && slice < m_pData->scaleFactors.size()) ? m_pData->scaleFactors[slice] : 1.0;
}

void CDicomFrameHeader::setScaleFactor(int slice, double factor)
{
  if(slice >= 0 && slice < m_pData->scaleFactors.size())
    m_pData->scaleFactors[slice] = factor;
}

double CDicomFrameHeader::intercept() const
{
  return m_pData->intercept;
}

void CDicomFrameHeader::setIntercept(double intercept)
{
  m_pData->intercept = intercept;
}

void CDicomFrameHeader::affine(double m[3][4]) const
{
  for(int i=0; i < 3; i++) {
    for(int j=0; j < 4; j++)
      m[i][j] = m_pData->affine[i][j];
  }
}

void CDicomFrameHeader::setAffine(const double m[3][4])
{
  for(int i=0; i < 3; i++) {
    for(int j=0; j < 4; j++)
      m_pData->affine[i][j] = m[i][j];
  }
}

double CDicomFrameHeader::frameStart() const
{
  return m_pData->start;
}

double CDicomFrameHeader::frameDuration() const
{
  return m_pData->duration;
}

void CDicomFrameHeader::setTiming(double start, double duration)
{
  m_pData->start = start;
  m_pData->duration = duration;
}
