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

#include "CInterfileSinogramCompression.h"
#include "CInterfileKeys.h"
#include "MedIOLimits.h"

#include <QtGlobal>

#include <cmath>
#include <cstring>

namespace {

const int MaxCodeLength = 31;

// the Huffman codes of a plane: for each length the first code, the number of codes and
// the index of their first symbol
struct CodeTable
{
  int lengths;
  quint32 first[MaxCodeLength + 1];
  int count[MaxCodeLength + 1];
  int start[MaxCodeLength + 1];
  const uchar* symbols;
};

// read the table at the start of the bytes of a plane; *used receives its size
bool readTable(const uchar* data, qint64 size, CodeTable& table, qint64* used, QString* reason)
{
  if(size < 1 || data[0] < 1 || data[0] > MaxCodeLength)
  {
    *reason = "invalid number of code lengths";
    return false;
  }
  table.lengths = data[0];
  if(size < 1 + table.lengths)
  {
    *reason = "the code table is incomplete";
    return false;
  }

  int symbols = 0;
  for(int l = 1; l <= table.lengths; l++)
  {
    table.count[l] = data[l];
    table.start[l] = symbols;
    symbols += table.count[l];
  }
  if(symbols < 1 || symbols > 256 || size < 1 + table.lengths + symbols)
  {
    *reason = "the code table is incomplete";
    return false;
  }
  table.symbols = data + 1 + table.lengths;

  // the codes of the longest length count from 0, those of a shorter length continue
  // with the value shifted to their length (rounded up, so that no code is the prefix
  // of another one)
  quint64 code = 0;
  int length = table.lengths;
  for(int l = table.lengths; l >= 1; l--)
  {
    table.first[l] = 0;
    if(table.count[l] == 0)
      continue;
    const int shift = length - l;
    code = (code + (Q_UINT64_C(1) << shift) - 1) >> shift;
    length = l;
    if(code + quint64(table.count[l]) > (Q_UINT64_C(1) << l))
    {
      *reason = "the code table has too many codes";
      return false;
    }
    table.first[l] = quint32(code);
    code += quint64(table.count[l]);
  }

  *used = 1 + table.lengths + symbols;
  return true;
}

// store a value of a plane
bool store(char* plane, qint64 index, quint32 value, int bytesPerValue, bool isSigned)
{
  switch(bytesPerValue)
  {
    case 1:
    {
      if(value > (isSigned ? 0x7fu : 0xffu))
        return false;
      plane[index] = char(uchar(value));
    }
    break;

    case 2:
    {
      if(value > (isSigned ? 0x7fffu : 0xffffu))
        return false;
      const quint16 v = quint16(value);
      memcpy(plane + index * 2, &v, 2);
    }
    break;

    default:
    {
      if(isSigned && value > 0x7fffffffu)
        return false;
      memcpy(plane + index * 4, &value, 4);
    }
    break;
  }

  return true;
}

// decode the bytes of a plane into its values (which are 0 before)
bool decodePlane(const uchar* data, qint64 size, char* plane, qint64 planeSize, int bytesPerValue, bool isSigned,
                 QString* reason)
{
  CodeTable table;
  qint64 used = 0;
  if(readTable(data, size, table, &used, reason) == false)
    return false;

  const uchar* bits = data + used;
  const qint64 bytes = size - used;
  if(bytes < 1)
  {
    *reason = "no coded data";
    return false;
  }

  // the first 3 bits: the position of the last used bit in the last byte
  const qint64 total = (bytes - 1) * 8 + (bits[0] >> 5) + 1;
  if(total < 3)
  {
    *reason = "invalid length of the coded data";
    return false;
  }

  // the decoded bytes are numbers (1 byte, or 0 and 2 bytes), alternately the distance
  // to the next value and the value
  enum State { First, High, Low };
  State state = First;
  bool isValue = false;
  quint32 number = 0;
  qint64 position = -1;

  quint32 code = 0;
  int length = 0;
  for(qint64 bit = 3; bit < total; bit++)
  {
    code = (code << 1) | ((bits[bit >> 3] >> (7 - (bit & 7))) & 1u);
    length++;
    if(length > table.lengths)
    {
      *reason = "invalid code";
      return false;
    }
    if(table.count[length] == 0 || code < table.first[length] ||
       code - table.first[length] >= quint32(table.count[length]))
      continue;

    const uchar symbol = table.symbols[table.start[length] + int(code - table.first[length])];
    code = 0;
    length = 0;

    bool complete = false;
    switch(state)
    {
      case First:
      {
        if(symbol != 0)
        {
          number = symbol;
          complete = true;
        }
        else if(isValue)
        {
          // a value above 255: not supported (see CInterfileSinogramCompression.h)
          *reason = "a value of more than one byte, which is not supported";
          return false;
        }
        else
          state = High;
      }
      break;

      case High:
      {
        number = quint32(symbol) << 8;
        state = Low;
      }
      break;

      case Low:
      {
        number |= symbol;
        state = First;
        complete = true;
      }
      break;
    }
    if(complete == false)
      continue;

    if(isValue)
    {
      if(store(plane, position, number, bytesPerValue, isSigned) == false)
      {
        *reason = QString("the value %1 does not fit the number format").arg(number);
        return false;
      }
    }
    else
    {
      if(number < 1 || position + qint64(number) >= planeSize)
      {
        *reason = "a position outside of the plane";
        return false;
      }
      position += qint64(number);
    }
    isValue = !isValue;
  }

  if(length != 0 || state != First || isValue)
  {
    *reason = "the coded data ends within a value";
    return false;
  }

  return true;
}

} // namespace

namespace InterfileSinogramCompression {

bool isSupportedVersion(const QString& version)
{
  double value = 0.0;
  return CInterfileKeys::toDouble(version, &value) && std::fabs(value - 1.1) < 1e-6;
}

bool decode(const QByteArray& data, int planes, qint64 planeSize, int bytesPerValue, bool isSigned,
            QByteArray& result, QString* error)
{
  result.clear();

  QString reason;
  bool ok = false;
  if(planes < 1 || planeSize < 1 || (bytesPerValue != 1 && bytesPerValue != 2 && bytesPerValue != 4))
    reason = "invalid size of the data set";
  else if(planeSize > MedIOLimits::MaxByteArraySize / bytesPerValue / planes)
    reason = "the data set is too large";
  else
  {
    const qint64 planeBytes = planeSize * bytesPerValue;
    result = QByteArray(int(planeBytes * planes), '\0');

    const uchar* bytes = reinterpret_cast<const uchar*>(data.constData());
    const qint64 size = data.size();
    qint64 position = 0;
    ok = true;
    for(int plane = 0; ok && plane < planes; plane++)
    {
      // the size of the plane: a number, counting itself as 1 byte
      qint64 planeLength = 0;
      if(position < size && bytes[position] != 0)
      {
        planeLength = bytes[position];
        position += 1;
      }
      else if(position + 3 <= size)
      {
        planeLength = (qint64(bytes[position + 1]) << 8) | bytes[position + 2];
        position += 3;
      }
      planeLength -= 1;

      if(planeLength < 0 || position + planeLength > size)
      {
        reason = QString("plane %1: invalid size").arg(plane + 1);
        ok = false;
      }
      else if(planeLength > 0)
      {
        QString planeReason;
        ok = decodePlane(bytes + position, planeLength, result.data() + plane * planeBytes, planeSize,
                         bytesPerValue, isSigned, &planeReason);
        if(ok == false)
          reason = QString("plane %1: %2").arg(plane + 1).arg(planeReason);
        position += planeLength;
      }
    }

    if(ok && position != size)
    {
      reason = QString("%1 bytes after the last plane").arg(size - position);
      ok = false;
    }
  }

  if(ok == false)
  {
    result.clear();
    if(error)
      *error = reason;
  }

  return ok;
}

} // namespace InterfileSinogramCompression
