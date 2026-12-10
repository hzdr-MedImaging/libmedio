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


//! @file CDicomDictionary.cpp
//! @brief private: the data elements of DICOM (PS3.6)

#include "CDicomDictionary.h"

#include <cstring>

namespace {

struct DicomElementEntry {
  quint32 tag;
  char vr[3];
  quint8 multiple;
  quint32 keyword;
};

struct DicomRepeatingEntry {
  quint32 mask;
  quint32 tag;
  char vr[3];
  quint8 multiple;
  quint32 keyword;
};

#include "CDicomDictionaryData.h"

const int elementCount = static_cast<int>(sizeof(dicomElements) / sizeof(dicomElements[0]));
const int repeatingCount = static_cast<int>(sizeof(dicomRepeatingElements) / sizeof(dicomRepeatingElements[0]));
const int keywordCount = static_cast<int>(sizeof(dicomElementsByKeyword) / sizeof(dicomElementsByKeyword[0]));

} // namespace

namespace DicomDictionary {

Element element(quint32 tag)
{
  Element result;
  result.tag = tag;

  // binary search in the elements, which are in the order of their tags
  int low = 0;
  int high = elementCount - 1;
  while(low <= high) {
    const int mid = low + (high - low) / 2;
    if(dicomElements[mid].tag == tag) {
      result.vr = dicomElements[mid].vr;
      result.keyword = dicomKeywords + dicomElements[mid].keyword;
      result.multiple = dicomElements[mid].multiple != 0;
      result.known = true;
      return result;
    }
    if(dicomElements[mid].tag < tag)
      low = mid + 1;
    else
      high = mid - 1;
  }

  if(isPrivate(tag)) {
    if((tag & 0xFFFF) >= 0x0010 && (tag & 0xFFFF) <= 0x00FF)
      result.vr = "LO";   // private creator
    else if((tag & 0xFFFF) == 0)
      result.vr = "UL";   // group length
    return result;
  }

  for(int i=0; i < repeatingCount; i++) {
    if((tag & dicomRepeatingElements[i].mask) == dicomRepeatingElements[i].tag) {
      result.vr = dicomRepeatingElements[i].vr;
      result.keyword = dicomKeywords + dicomRepeatingElements[i].keyword;
      result.multiple = dicomRepeatingElements[i].multiple != 0;
      result.known = true;
      result.repeating = true;
      return result;
    }
  }

  if((tag & 0xFFFF) == 0)
    result.vr = "UL";     // group length

  return result;
}

QByteArray vr(quint32 tag)
{
  return QByteArray(element(tag).vr);
}

quint32 tagOfKeyword(const QString& keyword)
{
  const QByteArray name = keyword.toLatin1();
  if(name.isEmpty() || QString::fromLatin1(name) != keyword)
    return 0;

  int low = 0;
  int high = keywordCount - 1;
  while(low <= high) {
    const int mid = low + (high - low) / 2;
    const DicomElementEntry& entry = dicomElements[dicomElementsByKeyword[mid]];
    const int order = strcmp(dicomKeywords + entry.keyword, name.constData());
    if(order == 0)
      return entry.tag;
    if(order < 0)
      low = mid + 1;
    else
      high = mid - 1;
  }

  for(int i=0; i < repeatingCount; i++) {
    if(strcmp(dicomKeywords + dicomRepeatingElements[i].keyword, name.constData()) == 0)
      return dicomRepeatingElements[i].tag;
  }

  return 0;
}

} // namespace DicomDictionary
