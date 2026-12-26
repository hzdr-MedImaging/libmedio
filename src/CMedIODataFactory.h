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

//! @file CMedIODataFactory.h
//! @brief contains definition of the class CMedIODataFactory

#ifndef CMEDIODATAFACTORY_H
#define CMEDIODATAFACTORY_H

#ifndef __MEDIO_PRIVATE__
#include <CMedIOData>
#else
#include <CMedIOData.h>
#endif

#include <QString>

//! @class CMedIODataFactory
//! @brief factory class allowing construction of CMedIOData objects 
//! @bug no bugs reported
//! @warning still in development
//!
//! This class is a factory which allows easy construction of different 
//! CMedIOData objects. All kinds of medical data which are implemented
//! can be instancieted by this class.
class CMedIODataFactory
{
  public:
    //! @brief identifies fileformat and returns the type of it
    //!
    //! A directory is a DICOM series (CMedIOData::DICOM) if it holds at least one DICOM
    //! file, as is each of its files (see CDicomFile). The location of a series at a
    //! DICOM node of the network ("dicom://...", see CDicomLocation) is DICOM as well;
    //! the node is not asked.
    static CMedIOData::Format identify(const QString& fileName);

    //! @brief identifies fileformat and constructs CMedIOData object
    //! @param file: filename where medical data is located (DICOM: the directory of a
    //!        series or one of its files, or the location of a series at a node of the
    //!        network, "dicom://<AE title>@<host>[:<port>]/<study UID>/<series UID>":
    //!        the series is retrieved from the node when the object is opened, see
    //!        CDicomFile)
    //! @return CMedIOData object if format is known otherwise NULL
    static CMedIOData* create(const QString& fileName);

    //-------------------------------------------------------------------------------------
    // New files of the writable formats (ECAT7, NIfTI, Philips, Interfile, HDF5, DICOM series)

    //! @brief format of a new file, taken from the extension of its name (any letter case):
    //!        ".v" ECAT, ".nii", ".nii.gz", ".hdr" and ".hdr.gz" NIFTI, ".img" and ".syn" Philips,
    //!        ".hv" Interfile, ".h5", ".hdf5" and ".hdf" HDF5, ".mnc" HDF5 (a MINC 2 file),
    //!        ".dcm" DICOM (a multi-frame image: all images of a series in one file);
    //!        the location of a DICOM node ("dicom://<AE title>@<host>[:<port>]") is DICOM
    //! @return Unknown for other names, also for the directory of a DICOM series, whose
    //!         name tells no format; identify() determines the format of an existing
    //!         file from its content
    static CMedIOData::Format formatOfFileName(const QString& fileName);

    //! @brief constructs a CMedIOData object to write a new file
    //! @param fileName name of the file
    //! @param format ECAT: ECAT7 image volumes (CECATMainHeader::ECAT7_Volume16), NIFTI:
    //!        NIfTI-1, as single file or header/image pair depending on the name (see
    //!        CNIFTIFile), Philips: an image file, a Syntegra file for names ending with
    //!        ".syn", Interfile: the header with this name and the data file <name>.v (as STIR,
    //!        see CInterfileFile), HDF5: an image of the layout of docs/hdf5.md (see CHDF5File;
    //!        it can only be opened with HDF5 support), DICOM: a series of PET images in the
    //!        directory of this name, one file per slice, or, for a name with the extension
    //!        ".dcm", in one file as a multi-frame image (see CDicomFile; images of other
    //!        modalities are refused when their main header is written), or, for the
    //!        location of a DICOM node, a series that is sent to the node when it is
    //!        complete; Unknown: the format of formatOfFileName()
    //! @return the new object (not opened, to be deleted by the caller), NULL if the format
    //!         is unknown or cannot be written
    //!
    //! Check with CMedIOData::fileNames() that none of the files exists before the file is
    //! opened for writing, write the main header with CMedIOData::writeMainHeader() and the
    //! frames with CMedIOData::writeVolume(), and remove the files with
    //! CMedIOData::removeFiles() if writing fails. The directory of a DICOM series has no
    //! files before it is complete: check whether its name exists.
    static CMedIOData* createForWriting(const QString& fileName,
                                        CMedIOData::Format format = CMedIOData::Unknown);

    //-------------------------------------------------------------------------------------
    // Names of the formats, as used by the language bindings (Python, R)

    //! @brief name of a format: "unknown", "ecat", "micropet", "philips", "philipsbin",
    //!        "nifti", "interfile", "hdf5" or "dicom" (a string literal)
    static const char* formatName(CMedIOData::Format format);

    //! @brief format of a name, in any letter case: names starting with "e" are ECAT, with
    //!        "n" NIFTI, with "philipsbin" PhilipsBin, with other "p" Philips, with "c" or "m"
    //!        ConcordeMicropet, with "i" Interfile, with "h" HDF5, with "d" DICOM and with "u" Unknown, so
    //!        that the names of formatName() and abbreviations like "NIfTI" or "micropet" are accepted
    //! @return false (format unchanged) for other names
    static bool formatFromName(const QString& name, CMedIOData::Format& format);
};

#endif
