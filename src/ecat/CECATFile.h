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

#ifndef CECATFILE_H
#define CECATFILE_H

#include <QFile>
#include <QString>

#ifndef __MEDIO_PRIVATE__
#include <CMedIOData>
#include <CECATMainHeader>
#include <CECATSubHeader>
#else
#include <CMedIOData.h>
#include <CECATMainHeader.h>
#include <CECATSubHeader.h>
#endif

// forward declarations
class CECATFilePrivate;
class CECATDirectory;

class CECATFile : public CMedIOData
{
  public:
    enum ECATFormat  { Undefined=0, ECAT7, ECAT6 };

    // constructors
    CECATFile(const QString& filename,
              CECATMainHeader::Type fileType = CECATMainHeader::Unknown);
    CECATFile(CECATMainHeader::Type fileType = CECATMainHeader::Unknown);
    ~CECATFile();
    
    // static methods for the MedIOData interface
    static bool isOfType(const QString& fileName);
    static CMedIOData* createFromFile(const QString& fileName);

    // runtime type information
    CMedIOData::Format dataFormat() const;
  
    // the file open/close methods
    bool open(QIODevice::OpenModeFlag mode);
    void close(void);
    //! @brief closes the file; a new file that is being written is removed (see
    //!        CMedIOData::abort())
    void abort();

    ECATFormat format(void) const;
    CECATMainHeader::Type fileType(void);
    bool setFileType(CECATMainHeader::Type fileType);

    // methods to query some information on the subHeader type
    CECATSubHeader::Type subHeaderType(void);
    CECATSubHeader::Type subHeaderType(CECATMainHeader::Type fileType);

    // methods to calculate the real amount
    // of frame/plane/gate numbers carried in the directory
    // (0 while the file is not open: it has no directory yet).
    short maxFrame(void) const;
    short minFrame(void) const;
    short numFrames(void) const;
    short maxPlane(void) const;
    short minPlane(void) const;
    short numPlanes(void) const;
    short maxGate(void) const;
    short minGate(void) const;
    short numGates(void) const;
    short maxBedPos(void) const;
    short minBedPos(void) const;
    short numBedPos(void) const;
    short maxData(void) const;
    short minData(void) const;
    short numData(void) const;

    // format independent matrix access of CMedIOData (in the representation of other formats)
    using CMedIOData::readMainHeader;
    using CMedIOData::readMatrix;
    using CMedIOData::writeMatrix;

    // interface methods to read out specific data from the ECAT files
    bool readMainHeader(CECATMainHeader*& mainHeader);
    bool readSubHeader(CECATSubHeader*& subHeader,
                       short frame=-1, short plane=-1, short gate=-1, short bed=-1, short data=-1);
    bool readMatrix(QByteArray*& matrixData,
                    short frame=-1, short plane=-1, short gate=-1, short bed=-1, short data=-1);
    bool readMatrix(char*& matrixData, unsigned int& len,
                    short frame=-1, short plane=-1, short gate=-1, short bed=-1, short data=-1);
    bool readMatrix(QByteArray*& matrixData, CECATSubHeader*& subHeader,
                    short frame=-1, short plane=-1, short gate=-1, short bed=-1, short data=-1);
    bool readMatrix(char*& matrixData, unsigned int& len, CECATSubHeader*& subHeader,
                    short frame=-1, short plane=-1, short gate=-1, short bed=-1, short data=-1);

    // methods to write out headers/data to the file (writeMainHeader() of CMedIOData
    // takes a main header of any header class)
    using CMedIOData::writeMainHeader;
    bool writeMainHeader(CECATMainHeader& mainHeader);
    bool writeSubHeader(const CECATSubHeader& subHeader,
                        short frame=-1, short plane=-1, short gate=-1, short bed=-1, short data=-1);
    bool writeMatrix(const QByteArray& matrixData,
                     short frame=-1, short plane=-1, short gate=-1, short bed=-1, short data=-1);
    bool writeMatrix(const char* matrixData, unsigned int size,
                     short frame=-1, short plane=-1, short gate=-1, short bed=-1, short data=-1);
    bool writeMatrix(const QByteArray& matrixData, const CECATSubHeader& subHeader,
                     short frame=-1, short plane=-1, short gate=-1, short bed=-1, short data=-1);
    bool writeMatrix(const char* matrixData, unsigned int size, const CECATSubHeader& subHeader,
                     short frame=-1, short plane=-1, short gate=-1, short bed=-1, short data=-1);    
    bool writeMatrix(const QByteArray& matrixData, CECATSubHeader::Data_Type type, 
                     short frame=-1, short plane=-1, short gate=-1, short bed=-1, short data=-1);
    bool writeMatrix(const char* matrixData, unsigned int size, CECATSubHeader::Data_Type type,
                     short frame=-1, short plane=-1, short gate=-1, short bed=-1, short data=-1);

    // same as CMedIOData::writeMatrix() with a format; declared here so that
    // calls with a CECATSubHeader are not ambiguous with the methods above
    bool writeMatrix(const QByteArray& matrixData, const CECATSubHeader& subHeader,
                     CMedIOData::Format format, short frame=-1, const CMedIOHeader* mainHeader=NULL);
    bool writeMatrix(const char* matrixData, unsigned int size, const CECATSubHeader& subHeader,
                     CMedIOData::Format format, short frame=-1, const CMedIOHeader* mainHeader=NULL);

    // methods to generate some objects just for convienence
    CECATMainHeader* createEmptyMainHeader(void);
    CECATSubHeader*  createEmptySubHeader(void);

    // more advanced methods to access the directory list of an ECAT file
    CECATDirectory* directory(void) const;

    // internal methods to sync specific data with our headers
    void mainHeaderWritten(const CECATMainHeader& mainHeader);
    bool reWriteMainHeader(void);

  private:
    CECATFilePrivate*  m_pData;
};

#endif // CECATFILE_H
