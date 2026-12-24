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


//! @file CDicomInstance.cpp
//! @brief private: contains the implementation of the class CDicomInstance

#include "CDicomInstance.h"
#include "CDicomCodec.h"
#include "CDicomDictionary.h"
#include "CDicomSeries.h"
#include "MedIOFileMode.h"
#include "MedIOLimits.h"
#include "config.h"

#include <QBuffer>
#include <QFile>
#include <QtEndian>

#include <cstring>

#include <zlib.h>

#include <rtdebug.h>

const char* const CDicomTransferSyntax::ImplicitVRLittleEndian = "1.2.840.10008.1.2";
const char* const CDicomTransferSyntax::ExplicitVRLittleEndian = "1.2.840.10008.1.2.1";
const char* const CDicomTransferSyntax::DeflatedExplicitVRLittleEndian = "1.2.840.10008.1.2.1.99";
const char* const CDicomTransferSyntax::ExplicitVRBigEndian = "1.2.840.10008.1.2.2";
const char* const CDicomTransferSyntax::RLELossless = "1.2.840.10008.1.2.5";
const char* const CDicomTransferSyntax::JPEGLossless = "1.2.840.10008.1.2.4.57";
const char* const CDicomTransferSyntax::JPEGLosslessSV1 = "1.2.840.10008.1.2.4.70";

CDicomTransferSyntax CDicomTransferSyntax::ofUID(const QByteArray& uid)
{
  static const struct { const char* uid; const char* name; } names[] = {
    { "1.2.840.10008.1.2", "Implicit VR Little Endian" },
    { "1.2.840.10008.1.2.1", "Explicit VR Little Endian" },
    { "1.2.840.10008.1.2.1.99", "Deflated Explicit VR Little Endian" },
    { "1.2.840.10008.1.2.1.98", "Encapsulated Uncompressed Explicit VR Little Endian" },
    { "1.2.840.10008.1.2.2", "Explicit VR Big Endian" },
    { "1.2.840.10008.1.2.5", "RLE Lossless" },
    { "1.2.840.10008.1.2.4.50", "JPEG Baseline (Process 1)" },
    { "1.2.840.10008.1.2.4.51", "JPEG Extended (Process 2 and 4)" },
    { "1.2.840.10008.1.2.4.57", "JPEG Lossless, Non-Hierarchical (Process 14)" },
    { "1.2.840.10008.1.2.4.70", "JPEG Lossless, Non-Hierarchical, First-Order Prediction" },
    { "1.2.840.10008.1.2.4.80", "JPEG-LS Lossless Image Compression" },
    { "1.2.840.10008.1.2.4.81", "JPEG-LS Lossy (Near-Lossless) Image Compression" },
    { "1.2.840.10008.1.2.4.90", "JPEG 2000 Image Compression (Lossless Only)" },
    { "1.2.840.10008.1.2.4.91", "JPEG 2000 Image Compression" },
    { "1.2.840.10008.1.2.4.201", "High-Throughput JPEG 2000 Image Compression (Lossless Only)" },
    { "1.2.840.10008.1.2.4.202", "High-Throughput JPEG 2000 with RPCL Options Image Compression (Lossless Only)" },
    { "1.2.840.10008.1.2.4.203", "High-Throughput JPEG 2000 Image Compression" },
  };

  CDicomTransferSyntax syntax;
  syntax.uid = uid;
  syntax.name = QString::fromLatin1(uid);
  for(unsigned i=0; i < sizeof(names) / sizeof(names[0]); i++) {
    if(uid == names[i].uid)
      syntax.name = QString::fromLatin1(names[i].name);
  }

  syntax.explicitVR = (uid != ImplicitVRLittleEndian);
  syntax.bigEndian = (uid == ExplicitVRBigEndian);
  syntax.deflated = (uid == DeflatedExplicitVRLittleEndian);
  syntax.encapsulated = (uid != ImplicitVRLittleEndian && uid != ExplicitVRLittleEndian &&
                         uid != DeflatedExplicitVRLittleEndian && uid != ExplicitVRBigEndian);
  syntax.decodable = (syntax.encapsulated == false || DicomCodec::isSupported(uid));
  return syntax;
}

namespace {

quint16 u16(const QByteArray& d, qint64 pos)
{
  return qFromLittleEndian<quint16>(reinterpret_cast<const uchar*>(d.constData()) + pos);
}

quint32 u32(const QByteArray& d, qint64 pos)
{
  return qFromLittleEndian<quint32>(reinterpret_cast<const uchar*>(d.constData()) + pos);
}

// true if data has the prefix "DICM" behind a preamble of 128 bytes, followed by an
// element of the file meta information
bool hasPrefix(const QByteArray& data)
{
  return data.size() >= 136 && data.mid(128, 4) == "DICM" && u16(data, 132) == 0x0002;
}

// Files without preamble and file meta information: true if data starts with one of
// the first elements of a data set (or of the file meta information) in little endian
// byte order and a plausible value representation or length; explicitVR is set
bool startsLikeDataSet(const QByteArray& data, bool& explicitVR)
{
  if(data.size() < 16)
    return false;

  const quint32 tag = (static_cast<quint32>(u16(data, 0)) << 16) | u16(data, 2);
  static const quint32 first[] = { 0x00020000, 0x00020001, 0x00020002, 0x00080000, 0x00080001, 0x00080005,
                                   0x00080008, 0x00080012, 0x00080013, 0x00080014, 0x00080016, 0x00080018 };
  bool known = false;
  for(unsigned i=0; i < sizeof(first) / sizeof(first[0]); i++)
    known = known || (tag == first[i]);
  if(known == false)
    return false;

  // explicit VR: the VR the data dictionary gives for the element
  const QByteArray vr = data.mid(4, 2);
  if(CDicomDataSet::isKnownVR(vr)) {
    explicitVR = true;
    return vr == DicomDictionary::vr(tag);
  }

  // implicit VR: an even length, followed by an element of the same group
  explicitVR = false;
  const quint32 length = u32(data, 4);
  if(length % 2 != 0 || length > 1024)
    return false;
  return data.size() < 8 + static_cast<qint64>(length) + 2 || u16(data, 8 + length) == (tag >> 16);
}

// the end of the file meta information starting at pos: the elements of the group 0002
// (always explicit VR little endian); -1 if they cannot be read
qint64 endOfMetaInformation(const QByteArray& data, qint64 pos)
{
  while(pos + 8 <= data.size() && u16(data, pos) == 0x0002) {
    const QByteArray vr = data.mid(static_cast<int>(pos + 4), 2);
    if(CDicomDataSet::isKnownVR(vr) == false)
      return -1;
    qint64 length = 0;
    if(CDicomDataSet::hasLongLength(vr)) {
      if(pos + 12 > data.size())
        return -1;
      length = u32(data, pos + 8);
      pos += 12;
    } else {
      length = u16(data, pos + 6);
      pos += 8;
    }
    if(length == 0xFFFFFFFFLL || pos + length > data.size())
      return -1;
    pos += length;
  }
  return pos;
}

// uncompress a deflated data set (RFC 1951, without zlib header); false if it cannot
// be uncompressed or is too large
bool inflateDataSet(const QByteArray& deflated, QByteArray& data)
{
  z_stream stream;
  memset(&stream, 0, sizeof(stream));
  if(inflateInit2(&stream, -MAX_WBITS) != Z_OK)
    return false;

  data.clear();
  stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(deflated.constData()));
  stream.avail_in = static_cast<uInt>(deflated.size());

  bool result = false;
  QByteArray chunk(1 << 20, Qt::Uninitialized);
  for(;;) {
    stream.next_out = reinterpret_cast<Bytef*>(chunk.data());
    stream.avail_out = static_cast<uInt>(chunk.size());
    const int status = inflate(&stream, Z_NO_FLUSH);
    if(status != Z_OK && status != Z_STREAM_END)
      break;
    const int produced = chunk.size() - static_cast<int>(stream.avail_out);
    if(static_cast<qint64>(data.size()) + produced > MedIOLimits::MaxByteArraySize)
      break;
    data.append(chunk.constData(), produced);
    if(status == Z_STREAM_END) {
      result = true;
      break;
    }
    // (a data set may be padded with a zero byte to an even length)
    if(stream.avail_in == 0 && produced == 0)
      break;
  }

  inflateEnd(&stream);
  return result;
}

// the bytes of a file from offset on, memory mapped where possible; the result is only
// valid as long as the file is open and unmapped
class FileBytes
{
  public:
    FileBytes(QFile& file, qint64 offset, qint64 size) : m_file(file), m_pMapped(NULL)
    {
      if(size <= 0)
        return;
      m_pMapped = file.map(offset, size);
      if(m_pMapped != NULL)
        m_bytes = QByteArray::fromRawData(reinterpret_cast<const char*>(m_pMapped), static_cast<int>(size));
      else if(file.seek(offset))
        m_bytes = file.read(size);
    }

    ~FileBytes()
    {
      if(m_pMapped != NULL)
        m_file.unmap(m_pMapped);
    }

    const QByteArray& bytes() const { return m_bytes; }

  private:
    FileBytes(const FileBytes&);
    FileBytes& operator=(const FileBytes&);

    QFile& m_file;
    uchar* m_pMapped;
    QByteArray m_bytes;
};

} // namespace

//=============================================================================================

CDicomInstance::CDicomInstance()
  : m_pixelTag(0), m_pixelLength(0), m_pixelOffset(0), m_dataSetOffset(0), m_firstFragment(0), m_hasAllFragments(false)
{
}

bool CDicomInstance::isDicomFile(const QString& fileName, bool* prefix)
{
  ENTER();
  bool result = false;
  if(prefix != NULL)
    *prefix = false;

  QFile file(fileName);
  if(fileName.isEmpty() == false && file.open(QIODevice::ReadOnly)) {
    const QByteArray start = file.read(144);
    bool explicitVR = false;
    if(hasPrefix(start)) {
      result = true;
      if(prefix != NULL)
        *prefix = true;
    } else {
      result = startsLikeDataSet(start, explicitVR);
    }
  }

  RETURN(result);
  return result;
}

bool CDicomInstance::read(const QString& fileName)
{
  ENTER();
  bool result = false;

  m_fileName = fileName;
  m_error.clear();
  m_syntax = CDicomTransferSyntax();
  m_meta.clear();
  m_dataSet.clear();
  m_pixelTag = 0;
  m_pixelVR.clear();
  m_pixelLength = 0;
  m_pixelOffset = 0;
  m_dataSetOffset = 0;
  m_fragments.clear();
  m_basicOffsets.clear();
  m_firstFragment = 0;
  m_hasAllFragments = false;
  m_frameStarts.clear();

  QFile file(fileName);
  if(file.open(QIODevice::ReadOnly) == false) {
    m_error = QString("the file cannot be opened: %1").arg(file.errorString());
  } else {
    // (a data set before its pixel data is far smaller than the largest QByteArray)
    const qint64 size = qMin(file.size(), MedIOLimits::MaxByteArraySize);
    FileBytes mapped(file, 0, size);
    const QByteArray& all = mapped.bytes();

    bool explicitVR = true;
    qint64 pos = -1;
    bool hasMeta = false;
    if(all.size() != size) {
      m_error = "the file cannot be read";
    } else if(hasPrefix(all)) {
      pos = 132;
      hasMeta = true;
    } else if(startsLikeDataSet(all, explicitVR)) {
      pos = 0;
      hasMeta = (u16(all, 0) == 0x0002);
    } else {
      m_error = "the file is no DICOM file";
    }

    // the file meta information: explicit VR little endian
    if(pos >= 0 && hasMeta) {
      const qint64 end = endOfMetaInformation(all, pos);
      CDicomDataSet::DecodeOptions options;
      options.vr = CDicomDataSet::ExplicitVR;
      if(end < 0 || m_meta.decode(QByteArray::fromRawData(all.constData() + pos, static_cast<int>(end - pos)), options) == false) {
        m_error = "the file meta information cannot be read";
        pos = -1;
      } else {
        pos = end;
      }
    }

    if(pos >= 0) {
      QByteArray uid = m_meta.find(DicomTag::TransferSyntaxUID) != NULL ? m_meta.find(DicomTag::TransferSyntaxUID)->value : QByteArray();
      while(uid.endsWith('\0') || uid.endsWith(' '))
        uid.chop(1);
      if(uid.isEmpty()) {
        // no transfer syntax: as the data set starts
        bool isExplicit = true;
        const QByteArray start = all.mid(static_cast<int>(pos), 16);
        if(start.size() >= 6)
          isExplicit = CDicomDataSet::isKnownVR(start.mid(4, 2));
        uid = isExplicit ? CDicomTransferSyntax::ExplicitVRLittleEndian : CDicomTransferSyntax::ImplicitVRLittleEndian;
      }
      m_syntax = CDicomTransferSyntax::ofUID(uid);
      m_dataSetOffset = pos;

      QByteArray inflated;
      QByteArray encoded = QByteArray::fromRawData(all.constData() + pos, static_cast<int>(all.size() - pos));
      bool ok = true;
      if(m_syntax.deflated) {
        ok = inflateDataSet(encoded, inflated);
        if(ok == false)
          m_error = "the deflated data set cannot be uncompressed";
        encoded = inflated;
      }

      if(ok) {
        CDicomDataSet::DecodeOptions options;
        options.vr = m_syntax.explicitVR ? CDicomDataSet::ExplicitVR : CDicomDataSet::ImplicitVR;
        options.bigEndian = m_syntax.bigEndian;
        options.maxDepth = 32;
        options.stopAtPixelData = true;
        CDicomDataSet::DecodeResult decoded;
        if(m_dataSet.decode(encoded, options, &decoded) == false) {
          m_error = "the data set cannot be read";
        } else {
          if(decoded.pixelTag != 0) {
            m_pixelTag = decoded.pixelTag;
            m_pixelVR = decoded.pixelVR;
            m_pixelLength = (decoded.pixelLength == 0xFFFFFFFF) ? -1 : static_cast<qint64>(decoded.pixelLength);
            m_pixelOffset = decoded.pixelOffset + (m_syntax.deflated ? 0 : pos);
            if(m_pixelLength < 0 && m_syntax.deflated == false)
              readFragments(file);
          }
          result = true;
        }
      }
    }
  }

  if(result == false)
    D("%s: %s", fileName.toLocal8Bit().constData(), m_error.toLocal8Bit().constData());

  RETURN(result);
  return result;
}

bool CDicomInstance::readPixelData(QByteArray& data, int bytesPerValue, qint64 offset, qint64 length)
{
  ENTER();
  bool result = false;
  data.clear();
  m_error.clear();

  if(length < 0)
    length = m_pixelLength - offset;

  if(m_pixelTag == 0) {
    m_error = "the file has no pixel data";
  } else if(m_pixelLength < 0 && m_syntax.decodable) {
    m_error = QString("the pixel data is compressed (%1): it is read frame by frame").arg(m_syntax.name);
  } else if(m_pixelLength < 0) {
    m_error = QString("the pixel data is compressed (%1), which is not supported").arg(m_syntax.name);
  } else if(offset < 0 || length < 0 || offset > m_pixelLength - length) {
    m_error = QString("the pixel data has %1 bytes: it has no %2 bytes at %3").arg(m_pixelLength).arg(length).arg(offset);
  } else if(length > MedIOLimits::MaxByteArraySize) {
    m_error = "the pixel data is too large";
  } else {
    QFile file(m_fileName);
    if(file.open(QIODevice::ReadOnly) == false) {
      m_error = QString("the file cannot be opened: %1").arg(file.errorString());
    } else if(m_syntax.deflated) {
      QByteArray inflated;
      if(file.seek(m_dataSetOffset) && inflateDataSet(file.readAll(), inflated) &&
         m_pixelOffset + offset + length <= inflated.size()) {
        data = inflated.mid(static_cast<int>(m_pixelOffset + offset), static_cast<int>(length));
        result = true;
      }
    } else if(file.seek(m_pixelOffset + offset)) {
      data = file.read(length);
      result = (data.size() == length);
    }
    if(result == false && m_error.isEmpty())
      m_error = "the pixel data cannot be read";
  }

  // big endian: the numbers are swapped (OB holds bytes)
  if(result && m_syntax.bigEndian && m_pixelVR != "OB") {
    const int size = (m_pixelVR == "OW") ? bytesPerValue : CDicomDataSet::numberSize(m_pixelVR);
    if(size > 1 && data.size() % size == 0) {
      char* p = data.data();
      for(int i=0; i < data.size(); i += size) {
        for(int a=0, b=size-1; a < b; a++, b--)
          qSwap(p[i + a], p[i + b]);
      }
    }
  }

  if(result == false)
    data.clear();

  RETURN(result);
  return result;
}

QByteArray CDicomInstance::implementationClassUID()
{
  // (a UID made of a UUID, PS3.5 B.2)
  return QByteArray("2.25.92037326356538344172636027520177309733");
}

QByteArray CDicomInstance::implementationVersionName()
{
  return (QByteArray("LIBMEDIO_") + PROJECT_VERSION).left(16);
}

QByteArray CDicomInstance::fileHeader(const QByteArray& sopClassUID, const QByteArray& sopInstanceUID,
                                      const QByteArray& transferSyntaxUID, const QByteArray& sourceAETitle)
{
  // the file meta information: explicit VR little endian, with the length of its group
  CDicomDataSet meta;
  meta.insert(CDicomDataSet::Element(DicomTag::FileMetaInformationVersion, "OB", QByteArray("\0\1", 2)));
  meta.insert(CDicomDataSet::Element(DicomTag::MediaStorageSOPClassUID, "UI", sopClassUID));
  meta.insert(CDicomDataSet::Element(DicomTag::MediaStorageSOPInstanceUID, "UI", sopInstanceUID));
  meta.insert(CDicomDataSet::Element(DicomTag::TransferSyntaxUID, "UI", transferSyntaxUID));
  meta.insert(CDicomDataSet::Element(DicomTag::ImplementationClassUID, "UI", implementationClassUID()));
  meta.insert(CDicomDataSet::Element(DicomTag::ImplementationVersionName, "SH", implementationVersionName()));
  if(sourceAETitle.isEmpty() == false)
    meta.insert(CDicomDataSet::Element(DicomTag::SourceApplicationEntityTitle, "AE", sourceAETitle));
  const QByteArray group = meta.encode();

  uchar length[4];
  qToLittleEndian(static_cast<quint32>(group.size()), length);

  QByteArray header(128, '\0');
  header.append("DICM");
  header.append(CDicomDataSet::encodeElement(DicomTag::FileMetaInformationGroupLength, "UL",
                                             QByteArray(reinterpret_cast<const char*>(length), 4)));
  header.append(group);
  return header;
}

bool CDicomInstance::write(const QString& fileName, const CDicomDataSet& dataSet, const QByteArray& pixelData, QString& error)
{
  ENTER();

#if Q_BYTE_ORDER == Q_BIG_ENDIAN
  QByteArray pixels = pixelData;
  for(int i=0; i + 1 < pixels.size(); i += 2)
    qSwap(pixels.data()[i], pixels.data()[i + 1]);
#else
  QByteArray pixels = pixelData;
#endif
  QBuffer buffer(&pixels);
  const bool result = buffer.open(QIODevice::ReadOnly) && write(fileName, dataSet, buffer, pixels.size(), error);

  RETURN(result);
  return result;
}

bool CDicomInstance::write(const QString& fileName, const CDicomDataSet& dataSet, QIODevice& pixels, qint64 pixelLength, QString& error)
{
  return writeFile(fileName, dataSet, CDicomTransferSyntax::ExplicitVRLittleEndian, pixels, pixelLength, NULL, error);
}

bool CDicomInstance::writeEncapsulated(const QString& fileName, const CDicomDataSet& dataSet, const QByteArray& transferSyntaxUID,
                                       QIODevice& fragments, const QVector<qint64>& lengths, QString& error)
{
  return writeFile(fileName, dataSet, transferSyntaxUID, fragments, 0, &lengths, error);
}

// The Basic Offset Table of encapsulated pixel data (PS3.5 A.4): for the fragment of every
// frame its offset from the first byte behind the table, i.e. the bytes of the fragments
// before it and of their item headers (8 bytes each), as 32 bit values in little endian.
bool CDicomInstance::basicOffsetTable(const QVector<qint64>& lengths, QByteArray& table)
{
  table.clear();
  qint64 offset = 0;
  bool fits = true;
  for(int n=0; n < lengths.size(); n++) {
    const qint64 size = lengths.at(n);
    if(size <= 0 || size % 2 != 0 || size > MaxPixelLength) {
      table.clear();
      return false;
    }
    uchar value[4];
    qToLittleEndian(static_cast<quint32>(offset & Q_INT64_C(0xFFFFFFFF)), value);
    table.append(reinterpret_cast<const char*>(value), 4);
    fits = fits && offset <= Q_INT64_C(0xFFFFFFFF);
    offset += 8 + size;
  }
  if(fits == false)
    table.clear();
  return lengths.isEmpty() == false;
}

// writes a file with pixel data without compression (lengths is NULL: pixelLength bytes
// of the device) or with encapsulated pixel data (the fragments of the frames, with
// these lengths, one after the other in the device)
bool CDicomInstance::writeFile(const QString& fileName, const CDicomDataSet& dataSet, const QByteArray& transferSyntaxUID,
                               QIODevice& pixels, qint64 pixelLength, const QVector<qint64>* lengths, QString& error)
{
  ENTER();
  bool result = false;
  error.clear();

  const CDicomDataSet::Element* sopClass = dataSet.find(DicomTag::SOPClassUID);
  const CDicomDataSet::Element* sopInstance = dataSet.find(DicomTag::SOPInstanceUID);
  const QByteArray encoded = dataSet.encode();

  if(sopClass == NULL || sopClass->value.isEmpty() || sopInstance == NULL || sopInstance->value.isEmpty()) {
    error = "the data set has no SOP Class UID or SOP Instance UID";
  } else if(lengths == NULL &&
            (pixelLength < 0 || pixelLength % 2 != 0 || pixelLength > MaxPixelLength || dataSet.contains(DicomTag::PixelData))) {
    error = "invalid pixel data";
  } else if(lengths != NULL && (lengths->isEmpty() || dataSet.contains(DicomTag::PixelData))) {
    error = "invalid pixel data";
  } else {
    const QByteArray header = fileHeader(sopClass->value, sopInstance->value, transferSyntaxUID);
    uchar length[4];

    // the element of the pixel data: the VR OW has a length of 4 bytes
    QByteArray pixelHeader = CDicomDataSet::encodeElement(DicomTag::PixelData, "OW", QByteArray());
    qToLittleEndian(static_cast<quint32>(pixelLength), length);
    pixelHeader.replace(pixelHeader.size() - 4, 4, reinterpret_cast<const char*>(length), 4);
    if(lengths != NULL) {
      // Encapsulated pixel data (PS3.5 A.4): the VR OB with an undefined length, then the
      // Basic Offset Table as first item, with the offset of the fragment of every frame
      // from the first byte behind the table. It is left empty if an offset does not fit
      // its 32 bits: the frames are told apart by their fragments, one per frame.
      pixelHeader = CDicomDataSet::encodeElement(DicomTag::PixelData, "OB", QByteArray());
      pixelHeader.replace(pixelHeader.size() - 4, 4, "\xFF\xFF\xFF\xFF", 4);
      QByteArray table;
      if(basicOffsetTable(*lengths, table) == false)
        error = "invalid pixel data";
      qToLittleEndian(static_cast<quint32>(table.size()), length);
      pixelHeader.append("\xFE\xFF\x00\xE0", 4);
      pixelHeader.append(reinterpret_cast<const char*>(length), 4);
      pixelHeader.append(table);
    }

    // The file is written under another name in its directory and gets its name when
    // it is complete: an existing file is kept until then, and nothing is left if
    // writing fails. It is created like every new file, with the access rights the umask
    // gives; one that replaces a file takes the rights of that file, whether it was
    // writable or not (QSaveFile refuses to replace a file that is not writable).
    QFile file(MedIOFileMode::unusedName(fileName, ".tmp"));
    if(error.isEmpty() == false) {
      // (invalid fragments)
    } else if(file.fileName().isEmpty() || file.open(QIODevice::WriteOnly) == false) {
      error = QString("the file cannot be created: %1").arg(file.errorString());
    } else {
      result = file.write(header) == header.size() && file.write(encoded) == encoded.size() &&
               file.write(pixelHeader) == pixelHeader.size();
      // the pixel data in blocks: all of it, or fragment by fragment, each an item
      const int parts = (lengths != NULL) ? lengths->size() : 1;
      qint64 remaining = 0;
      QByteArray block;
      for(int part=0; part < parts && result; part++) {
        remaining = (lengths != NULL) ? lengths->at(part) : pixelLength;
        if(lengths != NULL) {
          qToLittleEndian(static_cast<quint32>(remaining), length);
          result = file.write("\xFE\xFF\x00\xE0", 4) == 4 && file.write(reinterpret_cast<const char*>(length), 4) == 4;
        }
        while(result && remaining > 0) {
          block = pixels.read(qMin(remaining, Q_INT64_C(1) << 22));
          if(block.isEmpty()) {
            error = QString("the pixel data cannot be read: %1").arg(pixels.errorString());
            result = false;
          } else {
            result = file.write(block) == block.size();
            remaining -= block.size();
          }
        }
      }
      // (the end of the fragments)
      if(result && lengths != NULL)
        result = file.write("\xFE\xFF\xDD\xE0\x00\x00\x00\x00", 8) == 8;
      result = result && file.flush();
      if(result == false && error.isEmpty())
        error = QString("the file cannot be written: %1").arg(file.errorString());
      file.close();
      if(result && MedIOFileMode::replace(fileName, file.fileName()) == false) {
        error = QString("the file cannot be written: it cannot replace %1").arg(fileName);
        result = false;
      }
      if(result == false)
        file.remove();
    }
  }

  RETURN(result);
  return result;
}

QString CDicomInstance::fileName() const
{
  return m_fileName;
}

QString CDicomInstance::error() const
{
  return m_error;
}

const CDicomTransferSyntax& CDicomInstance::transferSyntax() const
{
  return m_syntax;
}

const CDicomDataSet& CDicomInstance::metaInformation() const
{
  return m_meta;
}

const CDicomDataSet& CDicomInstance::dataSet() const
{
  return m_dataSet;
}

quint32 CDicomInstance::pixelTag() const
{
  return m_pixelTag;
}

qint64 CDicomInstance::pixelLength() const
{
  return m_pixelLength;
}

qint64 CDicomInstance::pixelOffset() const
{
  return m_pixelOffset;
}

qint64 CDicomInstance::dataSetOffset() const
{
  return m_dataSetOffset;
}

bool CDicomInstance::readEncodedDataSet(QByteArray& data)
{
  ENTER();
  bool result = false;
  data.clear();
  m_error.clear();

  QFile file(m_fileName);
  if(file.open(QIODevice::ReadOnly) == false) {
    m_error = QString("the file cannot be opened: %1").arg(file.errorString());
  } else if(file.size() - m_dataSetOffset > MedIOLimits::MaxByteArraySize) {
    m_error = "the data set is too large";
  } else if(file.seek(m_dataSetOffset) == false) {
    m_error = "the file cannot be read";
  } else {
    const QByteArray encoded = file.readAll();
    if(encoded.size() != file.size() - m_dataSetOffset) {
      m_error = "the file cannot be read";
    } else if(m_syntax.deflated == false) {
      data = encoded;
      result = true;
    } else if(inflateDataSet(encoded, data)) {
      result = true;
    } else {
      data.clear();
      m_error = "the deflated data set cannot be uncompressed";
    }
  }

  RETURN(result);
  return result;
}

int CDicomInstance::fragments() const
{
  return m_fragments.size();
}

bool CDicomInstance::hasAllFragments() const
{
  return m_hasAllFragments;
}

// Encapsulated pixel data (PS3.5 A.4): items (FFFE,E000) up to the sequence delimitation
// item (FFFE,E0DD). The first item holds the Basic Offset Table, which may be empty, the
// others the fragments.
void CDicomInstance::readFragments(QFile& file)
{
  ENTER();

  const qint64 size = file.size();
  qint64 at = m_pixelOffset;
  bool first = true;
  while(m_hasAllFragments == false) {
    uchar header[8];
    if(at + 8 > size || file.seek(at) == false || file.read(reinterpret_cast<char*>(header), 8) != 8)
      break;
    const quint32 tag = (static_cast<quint32>(qFromLittleEndian<quint16>(header)) << 16) | qFromLittleEndian<quint16>(header + 2);
    const qint64 length = qFromLittleEndian<quint32>(header + 4);
    if(tag == DicomTag::SequenceDelimitation) {
      m_hasAllFragments = true;
    } else if(tag != DicomTag::Item || length == 0xFFFFFFFFLL || at + 8 + length > size) {
      break;
    } else if(first) {
      // the offsets of the frames, values of 32 bits (a table that cannot be read is no table)
      if(length % 4 == 0 && length <= 64 * 1024 * 1024) {
        const QByteArray table = file.read(length);
        for(int i=0; table.size() == length && i + 4 <= table.size(); i += 4)
          m_basicOffsets.append(u32(table, i));
      }
      m_firstFragment = at + 8 + length;
      first = false;
    } else {
      Fragment fragment;
      fragment.offset = at + 8;
      fragment.length = length;
      m_fragments.append(fragment);
    }
    at += 8 + length;
  }

  LEAVE();
}

bool CDicomInstance::assignFragments(int frames, QString& error) const
{
  ENTER();
  error.clear();

  const int count = m_fragments.size();
  if(m_pixelLength >= 0 || m_pixelTag == 0) {
    error = "has no compressed pixel data";
  } else if(frames < 1 || count < frames) {
    error = QString("has compressed pixel data of %1 fragments, too few for its %2 frames").arg(count).arg(frames);
  } else if(m_frameStarts.size() != frames) {
    QVector<int> starts;
    if(frames == 1) {
      starts.append(0);
    } else {
      // the offset tables: the Basic Offset Table and the Extended Offset Table, values of
      // 64 bits. A table counts if every offset is the start of a fragment.
      QList<qint64> extended;
      const CDicomDataSet::Element* e = m_dataSet.find(DicomTag::ExtendedOffsetTable);
      for(int i=0; e != NULL && i + 8 <= e->value.size(); i += 8)
        extended.append(static_cast<qint64>(qFromLittleEndian<quint64>(reinterpret_cast<const uchar*>(e->value.constData()) + i)));
      for(int t=0; t < 2 && starts.isEmpty(); t++) {
        const QList<qint64>& offsets = (t == 0) ? m_basicOffsets : extended;
        if(offsets.size() != frames)
          continue;
        int fragment = 0;
        for(int f=0; f < frames; f++) {
          while(fragment < count && m_fragments[fragment].offset - 8 - m_firstFragment < offsets[f])
            fragment++;
          if(fragment >= count || m_fragments[fragment].offset - 8 - m_firstFragment != offsets[f] ||
             (f > 0 && fragment == starts.last()))
            break;
          starts.append(fragment);
        }
        if(starts.size() != frames || starts.first() != 0)
          starts.clear();
      }

      if(starts.isEmpty() && count == frames) {
        for(int f=0; f < frames; f++)
          starts.append(f);
      }

      if(starts.isEmpty() && DicomCodec::isJPEG(m_syntax.uid)) {
        // JPEG images end with the marker EOI (FF D9), a fragment of odd length with a byte 00 behind it
        QFile file(m_fileName);
        bool ended = true;
        const bool isOpen = file.open(QIODevice::ReadOnly);
        for(int i=0; isOpen && i < count; i++) {
          if(ended)
            starts.append(i);
          const Fragment& fragment = m_fragments[i];
          const qint64 tail = qMin<qint64>(3, fragment.length);
          QByteArray last;
          if(file.seek(fragment.offset + fragment.length - tail))
            last = file.read(tail);
          ended = last.endsWith("\xFF\xD9") || last == QByteArray("\xFF\xD9\x00", 3);
        }
        if(starts.size() != frames || ended == false)
          starts.clear();
      }
    }

    if(starts.isEmpty())
      error = QString("has compressed pixel data of %1 fragments that cannot be assigned to its %2 frames: "
                      "it has no offset table of the frames").arg(count).arg(frames);
    else
      m_frameStarts = starts;
  }

  RETURN(error.isEmpty());
  return error.isEmpty();
}

bool CDicomInstance::hasFrames(int frames, QString* error) const
{
  QString reason;
  const bool result = assignFragments(frames, reason);
  if(error != NULL)
    *error = reason;
  return result;
}

bool CDicomInstance::readFrame(int frame, int frames, int rows, int columns, int bytesPerValue, QByteArray& data)
{
  ENTER();
  bool result = false;
  data.clear();
  m_error.clear();

  QString reason;
  if(m_pixelTag == 0) {
    m_error = "the file has no pixel data";
  } else if(m_pixelLength >= 0) {
    m_error = "the pixel data is not compressed";
  } else if(m_syntax.decodable == false || m_pixelTag != DicomTag::PixelData) {
    m_error = QString("the pixel data is compressed (%1), which is not supported").arg(m_syntax.name);
  } else if(m_hasAllFragments == false) {
    m_error = "the file ends within its pixel data";
  } else if(assignFragments(frames, reason) == false) {
    m_error = QString("the file %1").arg(reason);
  } else if(frame < 0 || frame >= frames) {
    m_error = QString("the image has no frame %1").arg(frame + 1);
  } else {
    const int first = m_frameStarts[frame];
    const int end = (frame + 1 < frames) ? m_frameStarts[frame + 1] : m_fragments.size();
    qint64 length = 0;
    for(int i=first; i < end; i++)
      length += m_fragments[i].length;

    QFile file(m_fileName);
    QByteArray compressed;
    if(length > MedIOLimits::MaxByteArraySize) {
      m_error = "the compressed frame is too large";
    } else if(file.open(QIODevice::ReadOnly) == false) {
      m_error = QString("the file cannot be opened: %1").arg(file.errorString());
    } else {
      bool ok = true;
      compressed.reserve(static_cast<int>(length));
      for(int i=first; i < end && ok; i++) {
        const QByteArray bytes = file.seek(m_fragments[i].offset) ? file.read(m_fragments[i].length) : QByteArray();
        ok = (bytes.size() == m_fragments[i].length);
        compressed.append(bytes);
      }
      if(ok == false) {
        m_error = "the pixel data cannot be read";
      } else if(DicomCodec::decode(m_syntax.uid, compressed, rows, columns, bytesPerValue, data, reason) == false) {
        m_error = (frames > 1) ? QString("frame %1: %2").arg(frame + 1).arg(reason) : reason;
      } else {
        result = true;
      }
    }
  }

  if(result == false)
    D("%s: %s", m_fileName.toLocal8Bit().constData(), m_error.toLocal8Bit().constData());

  RETURN(result);
  return result;
}
