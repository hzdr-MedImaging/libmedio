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


//! @file CDicomDictionary.h
//! @brief private: the data elements of DICOM (PS3.6)

#ifndef CDICOMDICTIONARY_H
#define CDICOMDICTIONARY_H

#include <QByteArray>
#include <QString>

//! The data dictionary of DICOM (PS3.6): the value representation, the keyword and the
//! value multiplicity of the standard data elements, incl. the retired ones and those
//! of repeating groups (e.g. the overlays (60xx,eeee)). The table is generated from
//! the data dictionary of pydicom, see scripts/generate_dicom_dictionary.py.
//!
//! CMedIOHeaderDictionary lists the attributes libmedio converts between the formats;
//! this dictionary is needed to read data sets in implicit VR and to name the other
//! elements of a DICOM file.
namespace DicomDictionary {

//! a data element of the dictionary
struct Element {
  Element() : tag(0), vr("UN"), keyword(""), multiple(false), known(false), repeating(false) { }

  quint32 tag;
  const char* vr;        //!< value representation of the element in implicit VR, e.g. "DS"
  const char* keyword;   //!< e.g. "PatientWeight"; "" if the element has none
  bool multiple;         //!< the value multiplicity is not 1
  bool known;            //!< an element of the dictionary (not a private or unknown one)
  bool repeating;        //!< an element of a repeating group, whose keyword is the one of all its groups
};

//! @brief the element of a tag. Elements that are not in the dictionary: group lengths
//!        (gggg,0000) are UL, private creators (odd group, element 0010 to 00FF) LO and
//!        all others UN, without keyword.
Element element(quint32 tag);

//! @brief value representation of the element of a tag (see element())
QByteArray vr(quint32 tag);

//! @brief tag of the element with a keyword (elements of repeating groups: of the first
//!        group), 0 if there is none
quint32 tagOfKeyword(const QString& keyword);

//! @brief true for the tags of private elements (odd group)
inline bool isPrivate(quint32 tag) { return ((tag >> 16) & 1) != 0; }

} // namespace DicomDictionary

#endif // CDICOMDICTIONARY_H
