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


//! @file CDicomMainHeader.cpp
//! @brief contains the implementation of the class CDicomMainHeader

#include "CDicomMainHeader.h"
#include "CDicomFile.h"

#include <rtdebug.h>

class CDicomMainHeaderPrivate
{
  public:
    CDicomMainHeaderPrivate() : numFrames(0), numSlices(0) { }

    int numFrames;
    int numSlices;
    QString modality;
    QString sopClassUID;
};

CDicomMainHeader::CDicomMainHeader(CMedIOData* file)
  : CMedIOHeader(file), m_pData(new CDicomMainHeaderPrivate())
{
}

CDicomMainHeader::CDicomMainHeader(const CDicomMainHeader& src)
  : CMedIOHeader(src), m_pData(new CDicomMainHeaderPrivate(*src.m_pData))
{
}

CDicomMainHeader::~CDicomMainHeader()
{
  delete m_pData;
}

CMedIOHeader& CDicomMainHeader::operator=(const CMedIOHeader& src)
{
  if(&src != this && src.headerFormat() == CMedIOHeader::DicomMainHeader)
    *this = static_cast<const CDicomMainHeader&>(src);
  return *this;
}

CDicomMainHeader& CDicomMainHeader::operator=(const CDicomMainHeader& src)
{
  if(&src != this) {
    copyAttributes(src);
    *m_pData = *src.m_pData;
  }
  return *this;
}

void CDicomMainHeader::clear()
{
  *m_pData = CDicomMainHeaderPrivate();
}

bool CDicomMainHeader::load()
{
  ENTER();
  bool result = false;

  CDicomFile* file = dynamic_cast<CDicomFile*>(medIOData());
  CDicomMainHeader* header = NULL;
  if(file != NULL && file->readMainHeader(header) && header != NULL) {
    CMedIOData* const linked = medIOData();
    *this = *header;
    setMedIOData(linked);
    result = true;
  }
  delete header;

  RETURN(result);
  return result;
}

bool CDicomMainHeader::save() const
{
  return false;
}

CMedIOHeader::Format CDicomMainHeader::headerFormat() const
{
  return CMedIOHeader::DicomMainHeader;
}

bool CDicomMainHeader::convertFrom(const CMedIOHeader* header1, const CMedIOHeader* header2)
{
  Q_UNUSED(header2);
  if(header1 == NULL || header1->headerFormat() != CMedIOHeader::DicomMainHeader)
    return false;

  *this = *static_cast<const CDicomMainHeader*>(header1);
  return true;
}

CMedIOHeader* CDicomMainHeader::clone() const
{
  return new CDicomMainHeader(*this);
}

int CDicomMainHeader::numFrames() const
{
  return m_pData->numFrames;
}

void CDicomMainHeader::setNumFrames(int frames)
{
  m_pData->numFrames = frames;
}

int CDicomMainHeader::numSlices() const
{
  return m_pData->numSlices;
}

void CDicomMainHeader::setNumSlices(int slices)
{
  m_pData->numSlices = slices;
}

QString CDicomMainHeader::modality() const
{
  return m_pData->modality;
}

void CDicomMainHeader::setModality(const QString& modality)
{
  m_pData->modality = modality;
}

QString CDicomMainHeader::sopClassUID() const
{
  return m_pData->sopClassUID;
}

void CDicomMainHeader::setSopClassUID(const QString& uid)
{
  m_pData->sopClassUID = uid;
}
