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

//! @file CInterfileSinogramCompression.h
//! @brief the compression of sinograms ("%compression := on")
//!
//! ECAT8 sinograms are written compressed
//! ("%compression := on", "%compressor version := 1.1"). The format of the compressor
//! version 1.1 (see also docs/interfile.md):
//!
//! - The data file starts with a directory of the sizes of all planes of all data sets;
//!   the data sets follow at their "data offset in bytes[n]". The directory repeats the
//!   sizes stored with the planes and is not needed for reading.
//! - A data set is a sequence of planes (sinograms), each stored on its own: its size s as
//!   a number (see below), followed by s - 1 bytes. A plane without counts has the size 1.
//! - A number is one byte (1..255), or the byte 0 followed by 2 bytes (big endian).
//! - The bytes of a plane are a Huffman code table and the coded data. The table is the
//!   number n of code lengths (1 byte), the number of codes of each length 1..n (n
//!   bytes) and the coded bytes in the order of their codes (the shortest codes first).
//!   The codes are assigned canonically from the longest ones: the codes of the longest
//!   length count from 0, those of a shorter length continue with the value shifted to
//!   their length.
//! - The coded data is read from the most significant bit of each byte. The first 3 bits
//!   give the position (0..7) of the last used bit in the last byte, the codes follow.
//! - The decoded bytes are pairs of numbers: the distance from the previous count (the
//!   first one: from the position before the first value) and the value. Values that are
//!   not given are 0.
//!
//! Values above 255 (the 3 byte form of a number as value) and negative values are not
//! supported: data sets holding the 3 byte form as a value are rejected.

#ifndef CINTERFILESINOGRAMCOMPRESSION_H
#define CINTERFILESINOGRAMCOMPRESSION_H

#include <QByteArray>
#include <QString>

namespace InterfileSinogramCompression {

//! @brief true for a "%compressor version" that can be read (1.1)
bool isSupportedVersion(const QString& version);

//! @brief decode a compressed data set
//! @param data the bytes of the data set: from its "data offset in bytes[n]" to the
//!        next data set (the end of the file for the last one)
//! @param planes number of planes (sinograms) of the data set
//! @param planeSize number of values of a plane (projections x views)
//! @param bytesPerValue size of a value of the result: 1, 2 or 4
//! @param isSigned whether the values of the result are signed
//! @param result receives planes x planeSize values in the byte order of this machine
//! @param error receives the reason of a failure
//! @return false if the data is not a compressed data set of this size, or holds values
//!         that cannot be read (see above); result is empty then
bool decode(const QByteArray& data, int planes, qint64 planeSize, int bytesPerValue, bool isSigned,
            QByteArray& result, QString* error);

} // namespace InterfileSinogramCompression

#endif // CINTERFILESINOGRAMCOMPRESSION_H
