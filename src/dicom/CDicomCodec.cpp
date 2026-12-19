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



//! @file CDicomCodec.cpp
//! @brief private: contains the decoders of the compressed pixel data of DICOM files

#include "CDicomCodec.h"
#include "MedIOLimits.h"

#include <QVector>
#include <QtEndian>

#include <cstring>

namespace {

const char* const RLELossless = "1.2.840.10008.1.2.5";
const char* const JPEGLossless = "1.2.840.10008.1.2.4.57";
const char* const JPEGLosslessSV1 = "1.2.840.10008.1.2.4.70";

// the size of the values of a frame in bytes, -1 if a frame cannot be that large
qint64 frameSize(int rows, int columns, int bytesPerValue)
{
  if(rows < 1 || columns < 1 || (bytesPerValue != 1 && bytesPerValue != 2 && bytesPerValue != 4))
    return -1;
  const qint64 size = static_cast<qint64>(rows) * columns * bytesPerValue;
  return size <= MedIOLimits::MaxByteArraySize ? size : -1;
}

//=============================================================================================
// JPEG, lossless mode of operation with Huffman coding (ITU-T T.81 annex H)

// a Huffman table (T.81 annex C): the code lengths and values of the codes that start
// the next 16 bits of the entropy-coded data
struct HuffmanTable
{
  HuffmanTable() : defined(false) { }

  // BITS: the number of codes of the lengths 1...16; values: the values of the codes,
  // ordered by their length; false if they are no Huffman code
  bool define(const uchar* bits, const uchar* values)
  {
    length.fill(0, 65536);
    value.resize(65536);
    quint32 code = 0;
    int k = 0;
    for(int l=1; l <= 16; l++) {
      for(int i=0; i < bits[l - 1]; i++, k++, code++) {
        if(code >= (1u << l))
          return false;
        const quint32 first = code << (16 - l);
        const quint32 count = 1u << (16 - l);
        memset(length.data() + first, l, count);
        memset(value.data() + first, values[k], count);
      }
      code <<= 1;
    }
    defined = true;
    return true;
  }

  bool defined;
  QVector<quint8> length;   // of the code the 16 bits start with, 0: none
  QVector<quint8> value;
};

// the bits of the entropy-coded data of a scan: a byte FF of the data is followed by a
// byte 00, which is skipped; the data ends in front of a marker
class JpegBits
{
  public:
    JpegBits(const uchar* data, qint64 size, qint64 pos)
      : m_pData(data), m_size(size), m_pos(pos), m_bits(0), m_count(0), m_padding(0)
    {
    }

    // the next n bits (at most 16), without taking them; behind the end of the data the
    // bits are 0
    quint32 peek(int n)
    {
      while(m_count < 16) {
        quint32 byte = 0;
        if(m_pos < m_size && (m_pData[m_pos] != 0xFF || (m_pos + 1 < m_size && m_pData[m_pos + 1] == 0x00))) {
          byte = m_pData[m_pos];
          m_pos += (byte == 0xFF) ? 2 : 1;
        } else {
          m_padding += 8;
        }
        m_bits = (m_bits << 8) | byte;
        m_count += 8;
      }
      return static_cast<quint32>(m_bits >> (m_count - n)) & ((1u << n) - 1);
    }

    // take n of the bits peek() gave; false if the data has no n bits any more
    bool take(int n)
    {
      m_count -= n;
      return m_count >= m_padding;
    }

    // the restart marker RSTm the data of a restart interval ends with: the bits up to
    // it are dropped; false if the marker does not follow
    bool restart()
    {
      m_bits = 0;
      m_count = 0;
      m_padding = 0;
      while(m_pos + 1 < m_size && m_pData[m_pos] == 0xFF && m_pData[m_pos + 1] == 0xFF)
        m_pos++;
      if(m_pos + 1 >= m_size || m_pData[m_pos] != 0xFF || m_pData[m_pos + 1] < 0xD0 || m_pData[m_pos + 1] > 0xD7)
        return false;
      m_pos += 2;
      return true;
    }

  private:
    const uchar* m_pData;
    qint64 m_size;
    qint64 m_pos;
    quint64 m_bits;
    int m_count;      // number of bits in m_bits
    int m_padding;    // of them bits behind the end of the data
};

// half of a difference, rounded down (the arithmetic shift of T.81 H.1.2.1)
inline int half(int x)
{
  return x >= 0 ? x / 2 : -((1 - x) / 2);
}

quint16 be16(const uchar* p)
{
  return qFromBigEndian<quint16>(p);
}

} // namespace

//=============================================================================================

bool DicomCodec::isSupported(const QByteArray& transferSyntaxUID)
{
  return transferSyntaxUID == RLELossless || transferSyntaxUID == JPEGLossless || transferSyntaxUID == JPEGLosslessSV1;
}

bool DicomCodec::encodeRLE(const QByteArray& data, int rows, int columns, int bytesPerValue, QByteArray& frame)
{
  frame.clear();
  if(rows < 1 || columns < 1 || (bytesPerValue != 1 && bytesPerValue != 2 && bytesPerValue != 4) ||
     static_cast<qint64>(data.size()) != static_cast<qint64>(rows) * columns * bytesPerValue)
    return false;

  // the header: the number of segments and the offsets of up to 15 of them
  frame.fill('\0', 64);
  QByteArray row(columns, '\0');
  for(int segment=0; segment < bytesPerValue; segment++) {
    const quint32 offset = static_cast<quint32>(frame.size());
    qToLittleEndian(offset, reinterpret_cast<uchar*>(frame.data()) + 4 + 4 * segment);

    // the bytes of this significance (the most significant ones are the first segment)
    const int byte = bytesPerValue - 1 - segment;
    for(int y=0; y < rows; y++) {
      const char* values = data.constData() + static_cast<qint64>(y) * columns * bytesPerValue + byte;
      for(int x=0; x < columns; x++)
        row[x] = values[static_cast<qint64>(x) * bytesPerValue];

      // PackBits: n + 1 literal bytes after the count n (0 to 127), or a byte that is
      // repeated 1 - n times after the count n (-1 to -127)
      int i = 0;
      while(i < columns) {
        int run = 1;
        while(i + run < columns && run < 128 && row.at(i + run) == row.at(i))
          run++;
        if(run >= 2) {
          frame.append(static_cast<char>(1 - run));
          frame.append(row.at(i));
          i += run;
          continue;
        }
        // literal bytes, up to the next run of three or more equal ones
        const int start = i;
        i++;
        while(i < columns && i - start < 128 &&
              (i + 2 >= columns || row.at(i) != row.at(i + 1) || row.at(i) != row.at(i + 2)))
          i++;
        frame.append(static_cast<char>(i - start - 1));
        frame.append(row.constData() + start, i - start);
      }
    }
    // (a segment has an even number of bytes)
    if(frame.size() % 2 != 0)
      frame.append('\0');
  }
  qToLittleEndian(static_cast<quint32>(bytesPerValue), reinterpret_cast<uchar*>(frame.data()));

  return true;
}

bool DicomCodec::isJPEG(const QByteArray& transferSyntaxUID)
{
  // (JPEG, JPEG-LS, JPEG 2000 and JPEG XL have the UIDs 1.2.840.10008.1.2.4.x; of them
  // the frames of the video formats 100 to 108 are no images)
  if(transferSyntaxUID.startsWith("1.2.840.10008.1.2.4.") == false)
    return false;
  const int number = transferSyntaxUID.mid(20).toInt();
  return number < 100 || number > 108;
}

bool DicomCodec::decode(const QByteArray& transferSyntaxUID, const QByteArray& frame, int rows, int columns,
                        int bytesPerValue, QByteArray& data, QString& error)
{
  if(transferSyntaxUID == RLELossless)
    return decodeRLE(frame, rows, columns, bytesPerValue, data, error);
  if(transferSyntaxUID == JPEGLossless || transferSyntaxUID == JPEGLosslessSV1)
    return decodeJPEGLossless(frame, rows, columns, bytesPerValue, data, error);

  data.clear();
  error = QString("pixel data of the transfer syntax %1 is not decoded").arg(QString::fromLatin1(transferSyntaxUID));
  return false;
}

// RLE Lossless (PS3.5 annex G): a header of 16 values of 32 bits, the number of segments
// and their offsets, followed by the segments. A segment holds one byte of every value,
// the most significant byte first, as runs of the PackBits scheme: a byte n of 0...127 is
// followed by n+1 bytes, a byte n of 129...255 by one byte to repeat 257-n times.
bool DicomCodec::decodeRLE(const QByteArray& frame, int rows, int columns, int bytesPerValue, QByteArray& data, QString& error)
{
  data.clear();
  error.clear();

  const qint64 size = frameSize(rows, columns, bytesPerValue);
  if(size < 0) {
    error = QString("no frame of %1 x %2 values of %3 bytes can be decoded").arg(columns).arg(rows).arg(bytesPerValue);
    return false;
  }
  if(frame.size() < 64) {
    error = QString("the RLE compressed frame has %1 bytes, less than its header").arg(frame.size());
    return false;
  }

  const uchar* p = reinterpret_cast<const uchar*>(frame.constData());
  const quint32 segments = qFromLittleEndian<quint32>(p);
  if(segments != static_cast<quint32>(bytesPerValue)) {
    error = QString("the RLE compressed frame has %1 segments instead of %2, one for every byte of the values of a grey scale image")
            .arg(segments).arg(bytesPerValue);
    return false;
  }

  const qint64 values = static_cast<qint64>(rows) * columns;
  data = QByteArray(static_cast<int>(size), '\0');
  char* out = data.data();
  for(int s=0; s < bytesPerValue && error.isEmpty(); s++) {
    const qint64 start = qFromLittleEndian<quint32>(p + 4 + 4 * s);
    const qint64 end = (s + 1 < bytesPerValue) ? qFromLittleEndian<quint32>(p + 8 + 4 * s) : frame.size();
    if(start < 64 || end < start || end > frame.size()) {
      error = QString("segment %1 of the RLE compressed frame is not within the frame (offset %2)").arg(s + 1).arg(start);
      break;
    }

    // (little endian: the first segment holds the last byte of the values)
    char* target = out + (bytesPerValue - 1 - s);
    qint64 pos = start;
    qint64 done = 0;
    while(done < values && pos < end) {
      const int n = p[pos++];
      if(n < 128) {
        // n+1 bytes as they are (bytes behind the last value are ignored)
        const qint64 count = qMin<qint64>(n + 1, values - done);
        if(pos + n + 1 > end)
          break;
        for(qint64 i=0; i < count; i++)
          target[(done + i) * bytesPerValue] = static_cast<char>(p[pos + i]);
        pos += n + 1;
        done += count;
      } else if(n > 128) {
        if(pos >= end)
          break;
        const qint64 count = qMin<qint64>(257 - n, values - done);
        const char byte = static_cast<char>(p[pos++]);
        for(qint64 i=0; i < count; i++)
          target[(done + i) * bytesPerValue] = byte;
        done += count;
      }
    }
    if(done < values)
      error = QString("segment %1 of the RLE compressed frame holds %2 values instead of %3").arg(s + 1).arg(done).arg(values);
  }

  if(error.isEmpty() == false)
    data.clear();
  return error.isEmpty();
}

// JPEG lossless (ITU-T T.81): the markers in front of the scan give the size and the
// precision of the samples (SOF3), the Huffman tables (DHT), the restart interval (DRI)
// and, in the scan header (SOS), the predictor and the point transform. In the scan
// every sample is coded as the difference to its prediction from the samples to the
// left (Ra), above (Rb) and above to the left (Rc): the Huffman code of the number of
// bits of the difference, followed by these bits.
bool DicomCodec::decodeJPEGLossless(const QByteArray& frame, int rows, int columns, int bytesPerValue, QByteArray& data, QString& error)
{
  data.clear();
  error.clear();

  const qint64 size = frameSize(rows, columns, bytesPerValue);
  if(size < 0) {
    error = QString("no frame of %1 x %2 values of %3 bytes can be decoded").arg(columns).arg(rows).arg(bytesPerValue);
    return false;
  }

  const uchar* p = reinterpret_cast<const uchar*>(frame.constData());
  const qint64 end = frame.size();
  if(end < 4 || p[0] != 0xFF || p[1] != 0xD8) {
    error = "the frame is no JPEG image (it does not start with the marker SOI)";
    return false;
  }

  HuffmanTable tables[4];
  int precision = 0;
  int component = -1;
  int restartInterval = 0;
  bool hasFrameHeader = false;
  qint64 scan = -1;           // start of the entropy-coded data
  int predictor = 0;
  int pointTransform = 0;
  int table = 0;

  qint64 pos = 2;
  while(error.isEmpty() && scan < 0) {
    // the next marker: FF, any number of fill bytes FF, the marker
    if(pos + 2 > end || p[pos] != 0xFF) {
      error = "the JPEG image has no scan (a marker is expected in front of it)";
      break;
    }
    while(pos + 1 < end && p[pos + 1] == 0xFF)
      pos++;
    if(pos + 2 > end) {
      error = "the JPEG image ends in front of its scan";
      break;
    }
    const int marker = p[pos + 1];
    pos += 2;

    // markers without parameters
    if(marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7))
      continue;
    if(marker == 0xD8 || marker == 0xD9) {
      error = "the JPEG image has no scan";
      break;
    }

    if(pos + 2 > end || be16(p + pos) < 2 || pos + be16(p + pos) > end) {
      error = "the JPEG image ends within the segment of a marker";
      break;
    }
    const qint64 length = be16(p + pos);
    const uchar* segment = p + pos + 2;
    const qint64 segmentSize = length - 2;

    if(marker == 0xC3) {
      // start of frame, lossless: P, Y, X, Nf and the components (C, H/V, Tq)
      if(segmentSize < 6 || segmentSize < 6 + 3 * segment[5]) {
        error = "the frame header of the JPEG image is too short";
      } else if(hasFrameHeader) {
        error = "the JPEG image has two frame headers";
      } else if(segment[5] != 1) {
        error = QString("the JPEG image has %1 components: it is no grey scale image").arg(segment[5]);
      } else {
        precision = segment[0];
        const int height = be16(segment + 1);
        const int width = be16(segment + 3);
        component = segment[6];
        hasFrameHeader = true;
        if(precision < 2 || precision > 16)
          error = QString("the JPEG image has samples of %1 bits, a lossless JPEG image has 2 to 16").arg(precision);
        else if(precision > 8 * bytesPerValue)
          error = QString("the JPEG image has samples of %1 bits, more than the %2 bits allocated for a value").arg(precision).arg(8 * bytesPerValue);
        else if(width != columns || height != rows)
          error = QString("the JPEG image has %1 x %2 samples, the frame %3 x %4").arg(width).arg(height).arg(columns).arg(rows);
      }
    } else if((marker >= 0xC0 && marker <= 0xCF) && marker != 0xC4 && marker != 0xC8 && marker != 0xCC) {
      // the start of frame of another process (baseline, extended, progressive, arithmetic coding, ...)
      error = QString("the JPEG image is not coded in the lossless mode with Huffman coding (start of frame marker FF%1)")
              .arg(QString::number(marker, 16).toUpper());
    } else if(marker == 0xC4) {
      // Huffman tables: class and identifier, the number of codes of 1...16 bits, the values
      qint64 at = 0;
      while(at < segmentSize && error.isEmpty()) {
        int count = 0;
        for(int i=0; at + 17 <= segmentSize && i < 16; i++)
          count += segment[at + 1 + i];
        const int id = segment[at] & 0x0F;
        if(at + 17 > segmentSize || at + 17 + count > segmentSize || id > 3 || count > 256)
          error = "a Huffman table of the JPEG image is too short";
        else if((segment[at] >> 4) == 0 && tables[id].define(segment + at + 1, segment + at + 17) == false)
          error = "a Huffman table of the JPEG image is no Huffman code";
        at += 17 + count;
      }
    } else if(marker == 0xDD) {
      if(segmentSize < 2)
        error = "the restart interval of the JPEG image is too short";
      else
        restartInterval = be16(segment);
    } else if(marker == 0xDA) {
      // start of scan: Ns, the components (Cs, Td/Ta), Ss (the predictor), Se, Ah/Al (the point transform)
      if(hasFrameHeader == false) {
        error = "the JPEG image has no frame header in front of its scan";
      } else if(segmentSize < 6 || segment[0] != 1) {
        error = "the scan header of the JPEG image is not that of a grey scale image";
      } else {
        predictor = segment[3];
        pointTransform = segment[5] & 0x0F;
        table = segment[2] >> 4;
        if(segment[1] != component)
          error = "the scan of the JPEG image is not that of the component of its frame";
        else if(predictor < 1 || predictor > 7)
          error = QString("the JPEG image has the predictor %1, a lossless JPEG image has 1 to 7").arg(predictor);
        else if(table > 3 || tables[table].defined == false)
          error = QString("the JPEG image has no Huffman table %1 for its scan").arg(table);
        else if(pointTransform >= precision)
          error = QString("the JPEG image has the point transform %1 for samples of %2 bits").arg(pointTransform).arg(precision);
        else if(restartInterval % columns != 0)
          error = QString("the JPEG image has a restart interval of %1 samples, which are no whole lines of %2 samples")
                  .arg(restartInterval).arg(columns);
        else
          scan = pos + length;
      }
    }
    pos += length;
  }

  if(error.isEmpty() == false)
    return false;

  // the scan
  const HuffmanTable& huffman = tables[table];
  const quint8* codeLength = huffman.length.constData();
  const quint8* codeValue = huffman.value.constData();
  JpegBits bits(p, end, scan);
  QVector<quint16> lines(2 * columns, 0);
  quint16* above = lines.data();
  quint16* line = lines.data() + columns;
  const int initial = 1 << (precision - pointTransform - 1);
  const int restartRows = restartInterval / columns;

  data = QByteArray(static_cast<int>(size), '\0');
  uchar* out = reinterpret_cast<uchar*>(data.data());
  bool ok = true;
  for(int y=0; y < rows && ok; y++) {
    // the first line of the scan and of every restart interval
    bool first = (y == 0);
    if(restartRows > 0 && y > 0 && y % restartRows == 0) {
      if(bits.restart() == false) {
        error = QString("the restart marker in front of line %1 of the JPEG image is missing").arg(y + 1);
        ok = false;
        break;
      }
      first = true;
    }

    for(int x=0; x < columns; x++) {
      // the difference: the Huffman code of its number of bits, then its bits
      const quint32 code = bits.peek(16);
      const int n = codeValue[code];
      if(codeLength[code] == 0 || n > 16 || bits.take(codeLength[code]) == false) {
        ok = false;
        break;
      }
      int difference = 0;
      if(n == 16) {
        difference = 32768;
      } else if(n > 0) {
        difference = static_cast<int>(bits.peek(n));
        if(bits.take(n) == false) {
          ok = false;
          break;
        }
        if(difference < (1 << (n - 1)))
          difference -= (1 << n) - 1;
      }

      int prediction = 0;
      if(x == 0) {
        prediction = first ? initial : above[0];
      } else if(first) {
        prediction = line[x - 1];
      } else {
        const int a = line[x - 1], b = above[x], c = above[x - 1];
        switch(predictor) {
          case 1:  prediction = a; break;
          case 2:  prediction = b; break;
          case 3:  prediction = c; break;
          case 4:  prediction = a + b - c; break;
          case 5:  prediction = a + half(b - c); break;
          case 6:  prediction = b + half(a - c); break;
          default: prediction = (a + b) / 2; break;
        }
      }
      line[x] = static_cast<quint16>((prediction + difference) & 0xFFFF);
    }

    if(ok) {
      uchar* target = out + static_cast<qint64>(y) * columns * bytesPerValue;
      for(int x=0; x < columns; x++) {
        const quint32 value = static_cast<quint32>(line[x]) << pointTransform;
        target[x * bytesPerValue] = static_cast<uchar>(value & 0xFF);
        if(bytesPerValue > 1)
          target[x * bytesPerValue + 1] = static_cast<uchar>((value >> 8) & 0xFF);
        if(bytesPerValue > 2)
          target[x * bytesPerValue + 2] = static_cast<uchar>((value >> 16) & 0xFF);
      }
      qSwap(above, line);
    } else if(error.isEmpty()) {
      error = QString("the scan of the JPEG image cannot be decoded (line %1 of %2)").arg(y + 1).arg(rows);
    }
  }

  if(ok == false)
    data.clear();
  return ok;
}
