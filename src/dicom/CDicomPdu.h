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


//! @file CDicomPdu.h
//! @brief private: the protocol data units of the DICOM Upper Layer protocol

#ifndef CDICOMPDU_H
#define CDICOMPDU_H

#include <QByteArray>
#include <QList>
#include <QString>

//! @brief the protocol data units (PDUs) of the DICOM Upper Layer protocol for TCP/IP
//!        (PS3.8 9.3), which the application entities of a network exchange over a
//!        connection: the seven kinds of PDUs are encoded and decoded here, without
//!        any input and output (see CDicomAssociation for their exchange)
//!
//! A PDU starts with its type (one byte), a reserved byte and the length of the rest as
//! a 32 bit number in big endian byte order, as all numbers of the PDUs are (the
//! fragments of the messages in the P-DATA-TF PDUs are encoded as their transfer
//! syntax says, see CDicomMessage).
//!
//! - A-ASSOCIATE-RQ and A-ASSOCIATE-AC negotiate an association: the application entity
//!   titles, the application context, the presentation contexts (RQ: an abstract syntax,
//!   i.e. a SOP class, with the transfer syntaxes proposed for it; AC: the result and
//!   the transfer syntax accepted) and the user information (PS3.7 annex D): the
//!   largest PDU the sender receives, its implementation class UID and version name,
//!   the roles of the SOP classes. Other sub-items of the user information (extended
//!   negotiation, user identity, ...) are kept as they are; items that are not known
//!   are ignored when a PDU is decoded.
//! - A-ASSOCIATE-RJ rejects an association, with result, source and reason.
//! - P-DATA-TF carries presentation data values (PDVs): the fragments of the command
//!   and of the data set of a message, with the ID of their presentation context.
//! - A-RELEASE-RQ and A-RELEASE-RP end an association, A-ABORT aborts it.
//!
//! The decoders take a whole PDU (with its header) and check every length against the
//! bytes that are there: data from a network is not trusted.
namespace DicomPdu {

enum Type { AssociateRQ = 0x01,
            AssociateAC = 0x02,
            AssociateRJ = 0x03,
            DataTF = 0x04,
            ReleaseRQ = 0x05,
            ReleaseRP = 0x06,
            Abort = 0x07
};

//! the bytes in front of the variable part of a PDU: type, reserved, length
const int HeaderSize = 6;

//! the DICOM application context name (PS3.7 annex A.2.1): "1.2.840.10008.3.1.1.1"
extern const char* const ApplicationContext;

//! the largest number of presentation contexts of an association: their IDs are the odd
//! numbers from 1 to 255
const int MaxContexts = 128;

//! @brief a presentation context: of an A-ASSOCIATE-RQ the abstract syntax and the
//!        transfer syntaxes proposed, of an A-ASSOCIATE-AC the result and, if it is
//!        accepted, the transfer syntax
struct PresentationContext
{
  //! the results of an A-ASSOCIATE-AC (PS3.8 table 9-18)
  enum Result { Accepted = 0,
                UserRejection = 1,
                NoReason = 2,
                AbstractSyntaxNotSupported = 3,
                TransferSyntaxesNotSupported = 4
  };

  PresentationContext() : id(0), result(Accepted) { }

  quint8 id;                            //!< an odd number from 1 to 255
  quint8 result;                        //!< A-ASSOCIATE-AC only
  QByteArray abstractSyntax;            //!< A-ASSOCIATE-RQ only: the UID of the SOP class
  QList<QByteArray> transferSyntaxes;   //!< UIDs; A-ASSOCIATE-AC: the one accepted (without meaning for other results)

  //! what a result says, e.g. "abstract syntax not supported"
  static QString resultText(quint8 result);
};

//! the roles an application entity takes for a SOP class (SCP/SCU role selection, PS3.7 D.3.3.4)
struct RoleSelection
{
  RoleSelection() : scu(false), scp(false) { }

  QByteArray sopClassUID;
  bool scu;
  bool scp;
};

//! a sub-item of the user information that is not decoded, as it is
struct UserItem
{
  UserItem() : type(0) { }

  quint8 type;
  QByteArray data;
};

//! A-ASSOCIATE-RQ and A-ASSOCIATE-AC
struct Associate
{
  Associate() : protocolVersion(1), hasMaxLength(false), maxLength(0) { }

  quint16 protocolVersion;             //!< bit 0: version 1
  QByteArray calledAETitle;            //!< without the spaces around it
  QByteArray callingAETitle;
  QByteArray applicationContext;
  QList<PresentationContext> contexts;
  bool hasMaxLength;                   //!< the user information has the maximum length sub-item
  quint32 maxLength;                   //!< largest length of a P-DATA-TF PDU the sender receives, 0: no limit
  QByteArray implementationClassUID;
  QByteArray implementationVersionName;
  QList<RoleSelection> roles;
  QList<UserItem> otherItems;          //!< the other sub-items of the user information
};

//! A-ASSOCIATE-RJ (PS3.8 table 9-21)
struct Reject
{
  Reject() : result(1), source(1), reason(1) { }

  quint8 result;    //!< 1: permanent, 2: transient
  quint8 source;    //!< 1: service user, 2: service provider (ACSE), 3: service provider (presentation)
  quint8 reason;

  //! e.g. "rejected permanently: called AE title not recognized"
  QString text() const;
};

//! A-ABORT (PS3.8 table 9-26)
struct AbortInfo
{
  //! the reasons a service provider gives
  enum Reason { NotSpecified = 0,
                UnrecognizedPdu = 1,
                UnexpectedPdu = 2,
                UnrecognizedPduParameter = 4,
                UnexpectedPduParameter = 5,
                InvalidPduParameter = 6
  };

  AbortInfo() : source(0), reason(0) { }

  quint8 source;    //!< 0: service user, 2: service provider
  quint8 reason;    //!< of a service provider

  //! e.g. "aborted by the service provider: unexpected PDU"
  QString text() const;
};

//! a presentation data value: a fragment of the command or of the data set of a message
struct Value
{
  Value() : contextId(0), command(false), last(false) { }

  quint8 contextId;
  bool command;      //!< a fragment of the command (not of the data set)
  bool last;         //!< the last fragment of the command or of the data set
  QByteArray data;
};

//! the bytes a presentation data value has in a P-DATA-TF PDU in front of its fragment:
//! its length, the ID of the presentation context and the message control header
const int ValueHeaderSize = 6;

//! @brief type and length of a PDU
//! @param header the first HeaderSize bytes of the PDU
//! @param length the number of bytes that follow the header
//! @return false if @p header is too short
bool decodeHeader(const QByteArray& header, quint8& type, quint32& length);

//! @brief an A-ASSOCIATE-RQ or A-ASSOCIATE-AC PDU; the sub-items of the user information
//!        in the order of their types
//! @param type AssociateRQ or AssociateAC
//! @return an empty array for values that cannot be encoded: an AE title or a UID that
//!         is empty or too long, the ID of a presentation context that is not odd, a
//!         presentation context of an A-ASSOCIATE-RQ without abstract or transfer syntax
QByteArray encodeAssociate(Type type, const Associate& associate);

//! @brief decode an A-ASSOCIATE-RQ or A-ASSOCIATE-AC PDU
//! @param pdu the whole PDU
//! @return false if the PDU is not one of these or cannot be decoded, @p error says why
bool decodeAssociate(const QByteArray& pdu, Associate& associate, QString& error);

QByteArray encodeReject(const Reject& reject);
bool decodeReject(const QByteArray& pdu, Reject& reject, QString& error);

//! @brief a P-DATA-TF PDU with presentation data values
QByteArray encodeData(const QList<Value>& values);
//! @brief decode a P-DATA-TF PDU: @p values are those of the PDU
bool decodeData(const QByteArray& pdu, QList<Value>& values, QString& error);

QByteArray encodeReleaseRQ();
QByteArray encodeReleaseRP();

QByteArray encodeAbort(const AbortInfo& abort);
bool decodeAbort(const QByteArray& pdu, AbortInfo& abort, QString& error);

//! "A-ASSOCIATE-RQ", ...; "PDU of type 0x.." for types that are not known
QString typeName(quint8 type);

} // namespace DicomPdu

#endif // CDICOMPDU_H
