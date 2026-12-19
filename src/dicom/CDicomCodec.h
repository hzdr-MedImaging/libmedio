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



//! @file CDicomCodec.h
//! @brief private: decoders of the compressed pixel data of DICOM files, and the encoder of RLE Lossless

#ifndef CDICOMCODEC_H
#define CDICOMCODEC_H

#include <QByteArray>
#include <QString>

//! @brief the decoders of compressed (encapsulated) pixel data, PS3.5 8.2 and annex A.4
//!
//! Decoded are the frames of grey scale images (one sample per pixel) of the transfer
//! syntaxes
//!
//! - RLE Lossless (PS3.5 annex G): the bytes of the values in segments of their own,
//!   compressed with the PackBits scheme;
//! - JPEG Lossless, Non-Hierarchical (Process 14), with and without the restriction to
//!   the first-order prediction (Selection Value 1): the lossless mode of operation
//!   with Huffman coding of ITU-T T.81 annex H (start of frame SOF3), samples of 2 to 16
//!   bits, all predictors, point transforms and restart intervals of whole lines. With a
//!   point transform Pt the first sample of the scan and of every restart interval is
//!   predicted as 2^(P-Pt-1), as T.81 H.1.2.1 says and DCMTK codes it.
//!
//! The other transfer syntaxes with compressed pixel data (the other JPEG processes,
//! JPEG-LS, JPEG 2000, ...) are not decoded.
//!
//! A decoder gets the frame as its fragments hold it, and gives its values as the pixel
//! data of the transfer syntaxes without compression holds them: row by row, every
//! value in the bytes of Bits Allocated, in little endian byte order.
namespace DicomCodec {
  //! @brief true if the pixel data of the transfer syntax with this UID can be decoded
  bool isSupported(const QByteArray& transferSyntaxUID);

  //! @brief true if the frames of the transfer syntax are JPEG images, which end with
  //!        the marker EOI: that tells the frames apart in fragments without offset table
  bool isJPEG(const QByteArray& transferSyntaxUID);

  //! @brief decode a frame of the pixel data of a transfer syntax that isSupported()
  //! @param frame the bytes of the fragments of the frame
  //! @param rows, columns of the image
  //! @param bytesPerValue Bits Allocated in bytes: 1, 2 or 4
  //! @param data set to the rows x columns values of the frame
  //! @param error why the frame cannot be decoded
  bool decode(const QByteArray& transferSyntaxUID, const QByteArray& frame, int rows, int columns,
              int bytesPerValue, QByteArray& data, QString& error);

  //! @brief decode a frame of RLE Lossless
  bool decodeRLE(const QByteArray& frame, int rows, int columns, int bytesPerValue, QByteArray& data, QString& error);

  //! @brief encode a frame as RLE Lossless (PS3.5 annex G): a segment for every byte of the
  //!        values, the most significant one first, each row compressed with the PackBits
  //!        scheme on its own; the frame has an even number of bytes
  //! @param data the rows x columns values of the frame, in little endian byte order
  //! @param bytesPerValue Bits Allocated in bytes: 1, 2 or 4
  //! @param frame set to the frame as a fragment of the pixel data holds it
  //! @return false if the data is not that of such a frame
  bool encodeRLE(const QByteArray& data, int rows, int columns, int bytesPerValue, QByteArray& frame);

  //! @brief decode a frame of JPEG Lossless (Process 14)
  bool decodeJPEGLossless(const QByteArray& frame, int rows, int columns, int bytesPerValue, QByteArray& data, QString& error);
}

#endif // CDICOMCODEC_H
