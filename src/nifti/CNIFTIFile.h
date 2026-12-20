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

#ifndef CNIFTIFILE_H
#define CNIFTIFILE_H

// Qt libraries 
#include <QFile>
#include <QString>

#ifndef __MEDIO_PRIVATE__
#include <CMedIOData>
#include <CNIFTIMainHeader>

#else
#include <CMedIOData.h>
#include <CNIFTIMainHeader.h>

#endif


// forward declarations
class CNIFTIFilePrivate;

class CNIFTIFile : public CMedIOData { // CNIFTIFile class inherits from CMedIOData class, which is a base class for medical data formats

    public:
        enum NIFTIFormat  { Undefined=0, NIFTI1, NIFTI2 }; // enum to define the NIfTI file format version

//=============================================================================================
    //constructors
        CNIFTIFile(const QString& filename,
                  CNIFTIMainHeader::Type fileType = CNIFTIMainHeader::Unknown);
        CNIFTIFile(CNIFTIMainHeader::Type fileType = CNIFTIMainHeader::Unknown);
        
    //destructor
        ~CNIFTIFile();

//=============================================================================================
    // static methods for the MedIOData interface
         // static methods can be used without creating an instance of the class, 
         // they are used to check if a file is of the correct type and to create an instance of the class from a file 
        static bool isOfType(const QString& fileName); // to check if a file is of the correct type
        static CMedIOData* createFromFile(const QString& fileName); // to create an instance of the class from a file

//=============================================================================================

    // runtime type information
        CMedIOData::Format dataFormat() const; // dataFormat() (pure virtual function defined in the CMedIOData class) that returns the format of the data 
    // the file (PET scan files) open/close methods
        bool open(QIODevice::OpenModeFlag mode);
        void close(void);
        //! @brief closes the file; a new file that is being written is removed, both files
        //!        of a header/image pair (see CMedIOData::abort())
        void abort();
    // Getter for the format of the file
        CNIFTIFile::NIFTIFormat format(void) const;
    // Getter for the type of the file
        CNIFTIMainHeader::Type fileType(void) const;
    // Setter for the type of the file
        bool setFileType(CNIFTIMainHeader::Type fileType);
    // header/image file pair (.hdr/.img, .hdr.gz/.img.gz) instead of a single
    // file (.nii, .nii.gz); determined by the file name passed to the constructor
        bool isPair(void) const;
    // file holding the main header and its extensions (.hdr/.nii) and file holding
    // the voxel data (.img/.nii); both are the same file for single files
        QString headerFileName(void) const;
        QString imageFileName(void) const;
    
//=============================================================================================

    // NIfTI does not have subheaders, so these methods are not applicable --> NIfTI only has a main header


//=============================================================================================

    // NIfTI does not have frames, planes, or gates, so these methods are not applicable

 
//=============================================================================================

    // Member Function to read out and write specific METADATA from the NIfTI files --> I/O

    // format independent matrix access of CMedIOData (in the representation of other formats)
    using CMedIOData::readMainHeader;
    using CMedIOData::readMatrix;
    using CMedIOData::writeMatrix;

    // readHeader() reads the main header of the NIfTI file and returns a pointer to a CNIFTIMainHeader object
        bool readMainHeader(CNIFTIMainHeader*& MainHeader);

    // voxel data reading methods, which read the voxel data from the NIfTI file and return a pointer to a QByteArray 
    // or char array containing the voxel data
        bool readMatrix(QByteArray*& matrixData);
        bool readMatrix(char*& matrixData, unsigned int& len);

    // methods to write out headers/data to the file.
    // writeMainHeader() is the same as MainHeader.save() for a header of this
    // file: it writes the header and stores its attributes (see
    // CMedIOHeader::attributes()) as JSON and DICOM header extensions, readable
    // by nibabel and PMOD, and sets descrip as PMOD writes it ("<patient name>
    // [<study type>] <study description>") unless it was set to something else
        using CMedIOData::writeMainHeader;
        bool writeMainHeader(CNIFTIMainHeader& MainHeader);

        bool writeMatrix(const QByteArray& matrixData);
        bool writeMatrix(const char* matrixData, unsigned int size);

    // voxel data of one 3D volume (frame 1 = first volume, further dimensions
    // dim[5..7] count as further volumes) in the voxel order and datatype of
    // the file, in the byte order of this machine. writeMatrix(): the main
    // header has to be written first; the volumes can be written in any order.
        bool readMatrix(QByteArray*& matrixData, short frame);
        bool writeMatrix(const QByteArray& matrixData, short frame);

    // as writeMatrix(matrixData, frame), storing the start time and duration
    // (s) of the volume (dim[4]) in the metadata header extensions (JSON:
    // FrameTimesStart/FrameDuration, DICOM: frame timing of PMOD), as the
    // NIfTI header can only describe equally spaced volumes (toffset,
    // pixdim[4]). Fails without writing if the timing cannot be stored (e.g.
    // other header extensions than the metadata, or volumes of dim[5..7]).
        bool writeMatrix(const QByteArray& matrixData, short frame, double frameStart, double frameDuration);

//=============================================================================================

    // methods to generate some objects just for convienence
        CNIFTIMainHeader* createEmptyHeader(void);

        // internal methods to sync specific data with our headers
        void mainHeaderWritten(const CNIFTIMainHeader& MainHeader);
        bool reWriteMainHeader(void);
 
//=============================================================================================

    private:
        CNIFTIFilePrivate*  m_pData; // m_pData is a pointer to the private class data of the CNIFTIFile class (pointer to implementation) 
                                     // used to hide the implementation details of the class from the user 

};

#endif // CNIFTIFILE_H