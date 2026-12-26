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


//! @file CDicomMessage.h
//! @brief private: contains the definition of the class CDicomMessage

#ifndef CDICOMMESSAGE_H
#define CDICOMMESSAGE_H

#include <QByteArray>
#include <QString>

#include "CDicomDataSet.h"

//! the elements of the command set of a message (PS3.7 annex E) used by libmedio
namespace DicomCommand {
  const quint32 GroupLength = 0x00000000;                 // (0000,0000) UL
  const quint32 AffectedSOPClassUID = 0x00000002;         // (0000,0002) UI
  const quint32 CommandField = 0x00000100;                // (0000,0100) US
  const quint32 MessageID = 0x00000110;                   // (0000,0110) US
  const quint32 MessageIDBeingRespondedTo = 0x00000120;   // (0000,0120) US
  const quint32 MoveDestination = 0x00000600;             // (0000,0600) AE
  const quint32 Priority = 0x00000700;                    // (0000,0700) US
  const quint32 CommandDataSetType = 0x00000800;          // (0000,0800) US
  const quint32 Status = 0x00000900;                      // (0000,0900) US
  const quint32 AffectedSOPInstanceUID = 0x00001000;      // (0000,1000) UI
  const quint32 NumberOfRemainingSuboperations = 0x00001020;   // (0000,1020) US
  const quint32 NumberOfCompletedSuboperations = 0x00001021;   // (0000,1021) US
  const quint32 NumberOfFailedSuboperations = 0x00001022;      // (0000,1022) US
  const quint32 NumberOfWarningSuboperations = 0x00001023;     // (0000,1023) US

  //! values of the Command Field; a response has the bit 0x8000 of its request
  const quint16 CStoreRQ = 0x0001;
  const quint16 CStoreRSP = 0x8001;
  const quint16 CGetRQ = 0x0010;
  const quint16 CGetRSP = 0x8010;
  const quint16 CFindRQ = 0x0020;
  const quint16 CFindRSP = 0x8020;
  const quint16 CMoveRQ = 0x0021;
  const quint16 CMoveRSP = 0x8021;
  const quint16 CEchoRQ = 0x0030;
  const quint16 CEchoRSP = 0x8030;
  const quint16 CCancelRQ = 0x0FFF;

  //! the value of Priority libmedio sends: medium
  const quint16 PriorityMedium = 0x0000;

  //! the value of the Command Data Set Type of a message without data set
  const quint16 NoDataSet = 0x0101;
  //! the value of the Command Data Set Type libmedio gives a message with data set (any
  //! other value than NoDataSet says so)
  const quint16 WithDataSet = 0x0001;

  const quint16 StatusSuccess = 0x0000;
  //! the statuses of the responses that are followed by more (PS3.4 C.4)
  const quint16 StatusPending = 0xFF00;
  const quint16 StatusPendingWarning = 0xFF01;
  const quint16 StatusCancel = 0xFE00;
  //! statuses a provider of the Storage service answers with (PS3.4 B.2.3), and general ones
  const quint16 StatusOutOfResources = 0xA700;
  const quint16 StatusDataSetDoesNotMatch = 0xA900;
  const quint16 StatusCannotUnderstand = 0xC000;
  const quint16 StatusSOPClassNotSupported = 0x0122;
  const quint16 StatusUnrecognizedOperation = 0x0211;
}

//! UIDs of SOP classes (PS3.6 annex A)
namespace DicomSopClass {
  extern const char* const Verification;    //!< "1.2.840.10008.1.1"
  //! the Study Root Query/Retrieve Information Model (PS3.4 C.6.2)
  extern const char* const StudyRootFind;   //!< "1.2.840.10008.5.1.4.1.2.2.1"
  extern const char* const StudyRootMove;   //!< "1.2.840.10008.5.1.4.1.2.2.2"
  extern const char* const StudyRootGet;    //!< "1.2.840.10008.5.1.4.1.2.2.3"
}

//! @class CDicomMessage
//! @brief a message of the DICOM message service element (DIMSE, PS3.7): a command set,
//!        and with some commands a data set
//!
//! The command set is a data set with the elements of the group 0000 that is always
//! encoded in implicit VR little endian, with the length of the rest of the group as
//! its first element (PS3.7 6.3.1). Its Command Data Set Type says whether a data set
//! follows, which is encoded in the transfer syntax of the presentation context the
//! message is sent in. An association exchanges the messages as fragments
//! (CDicomAssociation::send() and receive()).
class CDicomMessage
{
  public:
    CDicomMessage();

    //! @brief the request of the C-ECHO service (PS3.7 9.3.5), which verifies the
    //!        communication with an application entity
    static CDicomMessage echoRequest(quint8 contextId, quint16 messageId);

    //! @brief the request of the C-STORE service (PS3.7 9.3.1), which stores a SOP
    //!        instance (e.g. an image): its command set, the data set is the instance
    static CDicomMessage storeRequest(quint8 contextId, quint16 messageId, const QByteArray& sopClassUID,
                                      const QByteArray& sopInstanceUID);

    //! @brief the responses of the C-ECHO and C-STORE services, with their status
    static CDicomMessage echoResponse(quint8 contextId, quint16 messageId, quint16 status);
    static CDicomMessage storeResponse(quint8 contextId, quint16 messageId, const QByteArray& sopClassUID,
                                       const QByteArray& sopInstanceUID, quint16 status);

    //! @brief the request of the C-FIND, C-GET or C-MOVE service (PS3.7 9.3.2 to 9.3.4)
    //!        of a SOP class of the Query/Retrieve service: its command set, the data
    //!        set is the identifier with the keys
    //! @param commandField DicomCommand::CFindRQ, CGetRQ or CMoveRQ
    //! @param moveDestination C-MOVE: the AE title of the node the instances are sent to
    static CDicomMessage queryRequest(quint16 commandField, quint8 contextId, quint16 messageId, const QByteArray& sopClassUID,
                                      const QByteArray& moveDestination = QByteArray());
    //! @brief the request to cancel the operation of a message (C-CANCEL, PS3.7 9.3.2.3)
    static CDicomMessage cancelRequest(quint8 contextId, quint16 messageId);

    //! @brief the UID of an element of the command set, without its padding; empty if
    //!        there is none
    QByteArray uid(quint32 tag) const;

    //! @brief the value of an element of the command set with one 16 bit number (US)
    //! @return false (value not changed) if the command set has no such element or its
    //!         value is not one number of 16 bits
    bool number(quint32 tag, quint16& value) const;

    //! @brief Command Field of the command set, 0 if it has none
    quint16 commandField() const;
    //! @brief true if the Command Data Set Type says that the message has a data set
    bool hasDataSet() const;

    //! @brief the command set as it is sent: with its group length, in implicit VR
    //!        little endian
    QByteArray encodeCommand() const;

    //! @brief set the command set from its bytes
    //! @return false if it cannot be decoded, has elements of other groups than 0000,
    //!         has not the length its Command Group Length gives or lacks Command Field
    //!         or Command Data Set Type; @p error says why
    bool decodeCommand(const QByteArray& data, QString& error);

    //! @brief what a general status of a response says (PS3.7 annex C), e.g. "refused:
    //!        SOP class not supported (0x0122)"
    static QString statusText(quint16 status);

    //! @brief what the status of a C-STORE response says (PS3.4 B.2.3), e.g. "refused:
    //!        out of resources (0xa700)"; the general ones as statusText()
    static QString storeStatusText(quint16 status);
    //! @brief true for the statuses of C-STORE that are warnings: the instance was stored
    static bool isStoreWarning(quint16 status);

    //! @brief what the status of a C-FIND, C-GET or C-MOVE response says (PS3.4 C.4),
    //!        e.g. "refused: move destination unknown (0xa801)"; the general ones as
    //!        statusText()
    static QString queryStatusText(quint16 status);
    //! @brief true for the statuses that say that more responses follow
    static bool isPending(quint16 status);

    quint8 contextId;        //!< ID of the presentation context of the message
    CDicomDataSet command;   //!< the command set without its group length
    QByteArray dataSet;      //!< the data set as it is encoded, empty for a message without
};

#endif // CDICOMMESSAGE_H
