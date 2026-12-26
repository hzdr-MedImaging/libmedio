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


//! @file CDicomInstance.h
//! @brief private: contains the definition of the class CDicomInstance

#ifndef CDICOMINSTANCE_H
#define CDICOMINSTANCE_H

#include <QByteArray>
#include <QList>
#include <QString>
#include <QVector>

#include "CDicomDataSet.h"

class QIODevice;

class QFile;

//! DICOM tags of the file meta information (PS3.10)
namespace DicomTag {
  const quint32 FileMetaInformationGroupLength = 0x00020000;   // (0002,0000) UL
  const quint32 FileMetaInformationVersion = 0x00020001;       // (0002,0001) OB
  const quint32 MediaStorageSOPClassUID = 0x00020002;          // (0002,0002) UI
  const quint32 MediaStorageSOPInstanceUID = 0x00020003;       // (0002,0003) UI
  const quint32 TransferSyntaxUID = 0x00020010;                // (0002,0010) UI
  const quint32 ImplementationClassUID = 0x00020012;           // (0002,0012) UI
  const quint32 ImplementationVersionName = 0x00020013;        // (0002,0013) SH
  const quint32 SourceApplicationEntityTitle = 0x00020016;     // (0002,0016) AE
}

//! a transfer syntax (PS3.5 10 and annex A)
struct CDicomTransferSyntax
{
  CDicomTransferSyntax() : explicitVR(true), bigEndian(false), deflated(false), encapsulated(false), decodable(true) { }

  //! @brief the transfer syntax of a UID; unknown UIDs are taken as explicit VR little
  //!        endian with encapsulated (compressed) pixel data, as all transfer syntaxes
  //!        but the four without compression are
  static CDicomTransferSyntax ofUID(const QByteArray& uid);

  static const char* const ImplicitVRLittleEndian;           //!< "1.2.840.10008.1.2"
  static const char* const ExplicitVRLittleEndian;           //!< "1.2.840.10008.1.2.1"
  static const char* const DeflatedExplicitVRLittleEndian;   //!< "1.2.840.10008.1.2.1.99"
  static const char* const ExplicitVRBigEndian;              //!< "1.2.840.10008.1.2.2"
  static const char* const RLELossless;                      //!< "1.2.840.10008.1.2.5"
  static const char* const JPEGLossless;                     //!< "1.2.840.10008.1.2.4.57"
  static const char* const JPEGLosslessSV1;                  //!< "1.2.840.10008.1.2.4.70"

  QByteArray uid;
  QString name;        //!< e.g. "JPEG 2000 Image Compression"; the UID for unknown transfer syntaxes
  bool explicitVR;
  bool bigEndian;
  bool deflated;       //!< the data set is compressed with zlib (deflate)
  bool encapsulated;   //!< the pixel data is stored in fragments (compressed)
  bool decodable;      //!< the pixel data is not compressed, or its compression is decoded (CDicomCodec.h)
};

//! @class CDicomInstance
//! @brief a DICOM file (PS3.10): its file meta information, its data set without the
//!        pixel data, and where its pixel data is
//!
//! Read are files with the preamble and the prefix "DICM" in the transfer syntaxes
//! implicit VR little endian, explicit VR little and big endian and deflated explicit
//! VR little endian, and the data sets of the transfer syntaxes with compressed pixel
//! data. Files without preamble and file meta information that start with an element
//! of the group 0008 (or 0002) in little endian byte order are read as data sets in
//! implicit or explicit VR.
//!
//! Compressed pixel data is encapsulated (PS3.5 A.4): an element of undefined length
//! with the Basic Offset Table and the fragments of the frames as items. readFrame()
//! gives the values of a frame of the transfer syntaxes that are decoded (CDicomCodec.h).
//! The fragments of a frame are those from its offset in the Basic Offset Table or the
//! Extended Offset Table (7FE0,0001) on; without these tables every frame has one
//! fragment, a single frame has all fragments, and the frames of JPEG images end with
//! the fragments that end with the marker EOI.
class CDicomInstance
{
  public:
    CDicomInstance();

    //! @brief true if the file is a DICOM file: it has the prefix "DICM" followed by the
    //!        file meta information, or it starts like a data set without them (see above)
    //! @param prefix set to true if the file has the preamble and the prefix "DICM"
    static bool isDicomFile(const QString& fileName, bool* prefix = NULL);

    //! @brief read the file meta information and the data set up to the pixel data
    //! @return false if the file cannot be read, error() gives the reason
    bool read(const QString& fileName);

    //! @brief the pixel data of the file read: the value of the element pixelTag() in
    //!        little endian byte order (a big endian value is swapped as its VR and
    //!        @p bytesPerValue say, which gives the size of the values of an OW element in
    //!        bytes, e.g. 2 for Bits Allocated 16)
    //! @param offset first byte of the pixel data to read: the frames of a multi-frame
    //!        image follow each other in its pixel data
    //! @param length number of bytes to read, -1: up to the end of the pixel data
    //! @return false if the file has no pixel data, the pixel data is encapsulated
    //!         (compressed: see readFrame()) or cannot be read; error() gives the reason
    bool readPixelData(QByteArray& data, int bytesPerValue = 2, qint64 offset = 0, qint64 length = -1);

    //! @brief true if the fragments of the encapsulated pixel data of the file read can
    //!        be assigned to the frames of the image (see above)
    //! @param frames Number of Frames of the image
    //! @param error why they cannot
    bool hasFrames(int frames, QString* error = NULL) const;

    //! @brief a frame of the encapsulated pixel data of the file read, decoded: its
    //!        values row by row as pixel data without compression holds them, in
    //!        little endian byte order
    //! @param frame number of the frame, from 0
    //! @param frames Number of Frames of the image
    //! @param rows, columns of the image
    //! @param bytesPerValue Bits Allocated in bytes
    //! @return false if the pixel data is not encapsulated, its compression is not
    //!         decoded or the frame cannot be read or decoded; error() gives the reason
    bool readFrame(int frame, int frames, int rows, int columns, int bytesPerValue, QByteArray& data);

    //! @brief write a DICOM file: the preamble, the prefix "DICM", the file meta
    //!        information and the data set in explicit VR little endian, with the
    //!        pixel data behind it. No file is left behind if that fails.
    //! @param dataSet the data set without pixel data; its SOP Class UID and SOP
    //!        Instance UID are those of the file meta information
    //! @param pixelData the value of Pixel Data (7FE0,0010) with the VR OW: 16 bit
    //!        values in the byte order of this machine
    //! @param error why the file could not be written
    static bool write(const QString& fileName, const CDicomDataSet& dataSet, const QByteArray& pixelData, QString& error);

    //! @brief write a DICOM file whose pixel data is read from a device, e.g. the frames
    //!        of a multi-frame image that do not fit into the memory at once. No file is
    //!        left behind if that fails; an existing file is replaced when the new one is
    //!        complete.
    //! @param dataSet the data set without pixel data
    //! @param pixels the device to read the value of Pixel Data (7FE0,0010) from, at its
    //!        position: 16 bit values in little endian byte order
    //! @param length the number of bytes of the pixel data (even, at most MaxPixelLength)
    static bool write(const QString& fileName, const CDicomDataSet& dataSet, QIODevice& pixels, qint64 length, QString& error);

    //! @brief write a DICOM file with compressed (encapsulated) pixel data: the data set
    //!        in explicit VR little endian, then the frames as the fragments of the pixel
    //!        data, one fragment per frame, behind a Basic Offset Table (which is empty if
    //!        an offset does not fit its 32 bits). No file is left behind if that fails.
    //! @param transferSyntaxUID of the compression, e.g. CDicomTransferSyntax::RLELossless
    //! @param fragments the device to read the fragments from, at its position: the
    //!        frames one after the other, as the compression made them
    //! @param lengths the number of bytes of the fragment of every frame (even)
    static bool writeEncapsulated(const QString& fileName, const CDicomDataSet& dataSet, const QByteArray& transferSyntaxUID,
                                  QIODevice& fragments, const QVector<qint64>& lengths, QString& error);

    //! @brief the Basic Offset Table of encapsulated pixel data with one fragment per
    //!        frame: the offsets of the fragments as 32 bit values. It is empty if an
    //!        offset does not fit them (more than 4 GiB of fragments): the frames are told
    //!        apart by their fragments then.
    //! @param lengths the number of bytes of the fragment of every frame
    //! @return false for lengths fragments cannot have (none, odd, more than MaxPixelLength)
    static bool basicOffsetTable(const QVector<qint64>& lengths, QByteArray& table);

    //! the most bytes the pixel data of a file can have without compression: the length
    //! of an element is a 32 bit number, whose largest value stands for an undefined length
    static const qint64 MaxPixelLength = Q_INT64_C(0xFFFFFFFE);

    //! @brief the bytes in front of the data set of a DICOM file: the preamble, the prefix
    //!        "DICM" and the file meta information (PS3.10 7.1) in explicit VR little
    //!        endian, as write() makes them
    //! @param sourceAETitle the AE title of the application entity the data set was
    //!        received from (Source Application Entity Title (0002,0016)); empty: none
    static QByteArray fileHeader(const QByteArray& sopClassUID, const QByteArray& sopInstanceUID,
                                 const QByteArray& transferSyntaxUID, const QByteArray& sourceAETitle = QByteArray());

    //! @brief the UID of the implementation that write() gives in the file meta
    //!        information, and its name ("LIBMEDIO_" and the version)
    static QByteArray implementationClassUID();
    static QByteArray implementationVersionName();

    QString fileName() const;
    QString error() const;

    //! @brief the transfer syntax of the data set (implicit or explicit VR little endian,
    //!        as the data starts, for files without file meta information)
    const CDicomTransferSyntax& transferSyntax() const;
    //! @brief the file meta information (group 0002), empty for files without
    const CDicomDataSet& metaInformation() const;
    //! @brief the data set without pixel data
    const CDicomDataSet& dataSet() const;

    //! @brief offset of the data set in the file: behind its file meta information
    qint64 dataSetOffset() const;
    //! @brief the whole data set of the file read as it is encoded there, with its pixel
    //!        data; a deflated data set uncompressed
    //! @return false if it cannot be read or does not fit the memory; error() gives the reason
    bool readEncodedDataSet(QByteArray& data);

    //! @brief the pixel data element of the data set: Pixel Data (7FE0,0010), Float Pixel
    //!        Data (7FE0,0008) or Double Float Pixel Data (7FE0,0009); 0 if it has none
    quint32 pixelTag() const;
    //! @brief length of the pixel data in bytes, -1 for encapsulated pixel data
    qint64 pixelLength() const;
    //! @brief offset of the pixel data in the file (deflated files: in the data set)
    qint64 pixelOffset() const;
    //! @brief number of fragments of encapsulated pixel data (without the Basic Offset Table)
    int fragments() const;
    //! @brief true if the file holds the fragments of its encapsulated pixel data up to
    //!        the delimiter that ends them
    bool hasAllFragments() const;

  private:
    // writes a file, with or without encapsulated pixel data
    static bool writeFile(const QString& fileName, const CDicomDataSet& dataSet, const QByteArray& transferSyntaxUID,
                          QIODevice& pixels, qint64 pixelLength, const QVector<qint64>* lengths, QString& error);

    // the fragments of encapsulated pixel data: fills m_fragments, m_basicOffsets, ...
    void readFragments(QFile& file);
    // the first fragment of every frame: m_frameStarts
    bool assignFragments(int frames, QString& error) const;

    QString m_fileName;
    QString m_error;
    CDicomTransferSyntax m_syntax;
    CDicomDataSet m_meta;
    CDicomDataSet m_dataSet;
    quint32 m_pixelTag;
    QByteArray m_pixelVR;
    qint64 m_pixelLength;
    qint64 m_pixelOffset;
    qint64 m_dataSetOffset;   //!< offset of the data set in the file

    struct Fragment {
      qint64 offset;          // of its bytes in the file (its item starts 8 bytes in front of them)
      qint64 length;
    };
    QList<Fragment> m_fragments;
    QList<qint64> m_basicOffsets;         //!< the Basic Offset Table: of every frame the offset of its first fragment
    qint64 m_firstFragment;               //!< offset of the item of the first fragment, which the offsets count from
    bool m_hasAllFragments;
    mutable QVector<int> m_frameStarts;   //!< the first fragment of the frames the fragments were assigned to
};

#endif // CDICOMINSTANCE_H
