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


//! @file CDicomAssociation.h
//! @brief private: contains the definition of the class CDicomAssociation

#ifndef CDICOMASSOCIATION_H
#define CDICOMASSOCIATION_H

#include <QByteArray>
#include <QList>
#include <QString>

#include "CDicomMessage.h"
#include "CDicomPdu.h"

class QIODevice;

//! @class CDicomAssociation
//! @brief an association of the DICOM Upper Layer protocol (PS3.8), over a connection
//!        that is already made: the application entity that requests it, or the one
//!        that accepts it
//!
//! An association is the conversation of two application entities over one transport
//! connection, which carries only this association: the requestor proposes
//! presentation contexts (a SOP class with transfer syntaxes), the acceptor accepts or
//! rejects each of them and the association as a whole, then messages (CDicomMessage)
//! are exchanged in the contexts accepted, and the requestor releases the association.
//!
//! The class works on any QIODevice that is open for reading and writing (a QTcpSocket
//! that is connected, see CDicomClient): it needs no event loop and no threads, every
//! method returns when it is done or when the peer did not answer within the timeout.
//! The connection ends with the association: the device is closed when the association
//! was released, rejected or aborted.
//!
//! Of the state machine of the protocol (PS3.8 9.2) the class has the states of a
//! requestor: idle (Sta1) until request(), which sends the A-ASSOCIATE-RQ and awaits
//! the answer (Sta5); established (Sta6), where send() and receive() exchange messages
//! in P-DATA-TF PDUs; release() sends the A-RELEASE-RQ and awaits the A-RELEASE-RP
//! (Sta7), answering a release the peer requested at the same time (Sta9, Sta11); then
//! closed. Whatever the protocol does not allow in a state aborts the association with
//! an A-ABORT (source: service provider) and is the error().
//!
//! An acceptor reads the request with indicate() (Sta2), decides on the presentation
//! contexts proposed (Sta3: acceptContext(), rejectContext()) and answers with
//! acknowledge(), which establishes the association, or with reject(). It usually
//! leaves the release to the requestor: receive() confirms a release the peer
//! requests and returns false, with wasReleased() true.
//!
//! Limits, as the data of a peer is not trusted: an A-ASSOCIATE-AC, A-ASSOCIATE-RJ or
//! other PDU of at most MaxPduLength bytes is read (a P-DATA-TF PDU may be as long as
//! the maximum length announced, if that is more), and the command set and the data set
//! of a message have at most MaxCommandLength and MaxDataSetLength bytes. A peer that
//! sends P-DATA-TF PDUs longer than the maximum length announced is tolerated up to
//! these limits, with a warning.
class CDicomAssociation
{
  public:
    //! a presentation context proposed, and the answer of the acceptor
    struct Context {
      Context() : id(0), accepted(false), result(DicomPdu::PresentationContext::NoReason) { }

      quint8 id;
      QByteArray abstractSyntax;            //!< UID of the SOP class
      QList<QByteArray> transferSyntaxes;   //!< the UIDs proposed
      bool accepted;
      quint8 result;                        //!< DicomPdu::PresentationContext::Result
      QByteArray transferSyntax;            //!< the one accepted
    };

    //! the roles the requestor of an association proposes for a SOP class (SCP/SCU role
    //! selection, PS3.7 D.3.3.4); without, the requestor is the user (SCU) of a SOP class
    struct Role {
      Role() : scu(true), scp(false) { }

      QByteArray sopClassUID;
      bool scu;
      bool scp;
    };

    //! the largest P-DATA-TF PDU announced to the peer by default
    static const quint32 DefaultMaxLength = 16384;
    //! the smallest maximum length a peer can announce: an association with a smaller one is aborted
    static const quint32 MinPeerMaxLength = 64;
    //! the largest P-DATA-TF PDU that is sent, also to a peer that announced no limit
    static const quint32 MaxSentLength = 131072;
    //! limits of what is read, see above
    static const quint32 MaxPduLength = 1048576;
    static const int MaxCommandLength = 1048576;
    static const int MaxDataSetLength = 1073741824;
    //! default of the timeout in milliseconds
    static const int DefaultTimeout = 30000;

    CDicomAssociation();
    //! aborts an association that is established, or requested by a peer and not answered
    ~CDicomAssociation();

    //! @brief the application entity titles: 1 to 16 characters, see isValidAETitle()
    void setCallingAETitle(const QByteArray& title);
    void setCalledAETitle(const QByteArray& title);
    QByteArray callingAETitle() const;
    QByteArray calledAETitle() const;

    //! @brief true if a text can be an application entity title (VR AE, PS3.5 6.2): 1 to
    //!        16 characters of the default character repertoire without backslash and
    //!        control characters, not only spaces. Spaces at its ends do not count.
    //! @param error why it cannot
    static bool isValidAETitle(const QString& title, QString* error = NULL);

    //! @brief the largest P-DATA-TF PDU the peer may send (0: no limit); DefaultMaxLength
    //!        unless set
    void setMaxLength(quint32 length);
    quint32 maxLength() const;

    //! @brief how long an answer of the peer is waited for, and for the peer to take data
    //!        sent, in milliseconds; DefaultTimeout unless set
    void setTimeout(int msecs);
    int timeout() const;

    //! @brief the implementation class UID and version name sent to the peer; those of
    //!        the files libmedio writes unless set (CDicomInstance::implementationClassUID())
    void setImplementation(const QByteArray& classUID, const QByteArray& versionName);

    //! @brief propose a presentation context, before request()
    //! @param transferSyntaxes the UIDs of the transfer syntaxes, the preferred ones first
    //! @return its ID, 0 if it cannot be added (no syntax, DicomPdu::MaxContexts contexts,
    //!         or the association was requested already)
    quint8 addContext(const QByteArray& abstractSyntax, const QList<QByteArray>& transferSyntaxes);

    //! @brief propose the roles of the requestor for a SOP class, before request(): e.g.
    //!        the provider (SCP) of a storage SOP class, so that the acceptor can send
    //!        instances over the association (C-GET)
    void addRole(const QByteArray& sopClassUID, bool scu, bool scp);
    //! @brief the roles the acceptor answered in its A-ASSOCIATE-AC, as it sees them: scp
    //!        true means that the requestor may be the provider of the SOP class
    QList<Role> acceptedRoles() const;

    //! @brief request the association: send the A-ASSOCIATE-RQ and read the answer
    //! @param device the connection, open for reading and writing; it is not deleted and
    //!        has to exist as long as the association
    //! @return false if the association was not established: the peer rejected or
    //!         aborted it, did not answer or answered with something else, or the
    //!         connection was lost; error() says what happened and the device is closed.
    //!         An association is also established if the acceptor accepted none of the
    //!         presentation contexts, see acceptedContext().
    bool request(QIODevice* device);

    //! @brief accept an association: read its request, the A-ASSOCIATE-RQ, from a
    //!        connection a requestor has made. Then callingAETitle(), calledAETitle(),
    //!        contexts() and the peer...() values are those of the request, and the
    //!        association awaits acknowledge() or reject().
    //! @return false if no request was read: nothing or something else arrived in time,
    //!         the request cannot be decoded (the association is rejected then) or the
    //!         connection was lost; error() says what happened and the device is closed
    bool indicate(QIODevice* device);

    //! @brief accept a presentation context of the request read with one of the transfer
    //!        syntaxes proposed for it, or reject it (a context that is neither accepted
    //!        nor rejected is rejected with "abstract syntax not supported")
    //! @return false if there is no such context, or the transfer syntax is not proposed
    bool acceptContext(quint8 id, const QByteArray& transferSyntax);
    bool rejectContext(quint8 id, quint8 result);

    //! @brief answer the request read with an A-ASSOCIATE-AC that has the answers to its
    //!        presentation contexts: the association is established
    bool acknowledge();

    //! @brief answer the request read with an A-ASSOCIATE-RJ (see DicomPdu::Reject) and
    //!        close the connection
    bool reject(quint8 result, quint8 source, quint8 reason);

    bool isEstablished() const;
    //! @brief true if the peer released the association, which receive() has confirmed
    bool wasReleased() const;

    //! @brief the presentation contexts proposed, with the answers after request()
    QList<Context> contexts() const;
    //! @brief the ID of the first accepted presentation context of an abstract syntax,
    //!        0 if there is none
    quint8 acceptedContext(const QByteArray& abstractSyntax) const;
    //! @brief the presentation context of an ID, NULL if there is none
    const Context* context(quint8 id) const;

    //! @brief what the acceptor said of itself in the A-ASSOCIATE-AC
    quint32 peerMaxLength() const;      //!< largest P-DATA-TF PDU it receives, 0: no limit
    QByteArray peerImplementationClassUID() const;
    QByteArray peerImplementationVersionName() const;

    //! @brief send a message in its presentation context, which has to be an accepted
    //!        one: the command set, then the data set if the message has one, as
    //!        fragments that fit the maximum length of the peer
    //! @return false if the message cannot be sent; unless the message itself is the
    //!         reason (no accepted context, no command set), the association is closed
    bool send(const CDicomMessage& message);

    //! @brief send a message whose data set is given piece by piece, e.g. as it is read
    //!        from a file: sendCommand() sends the command set of a message that
    //!        announces a data set, sendData() takes the next bytes of the data set
    //!        (and sends those that fill fragments), endData() sends the rest as the
    //!        last fragment. Nothing else is sent in between.
    //! @return false if that cannot be done or sent, as send()
    bool sendCommand(const CDicomMessage& message);
    bool sendData(const QByteArray& data);
    bool endData();

    //! @brief read the next message of the peer
    //! @param dataSet where the data set of the message is written as it arrives, e.g. a
    //!        file: the message has no data set then, and data sets of any size are read.
    //!        If it cannot be written, the rest of the data set is read and left out
    //!        (see dataSetWritten()), so that the message can be answered.
    //! @return false if none was read: the peer did not answer, aborted or released the
    //!         association, the connection was lost or what was read is no message. The
    //!         association is closed then.
    bool receive(CDicomMessage& message, QIODevice* dataSet = NULL);
    //! @brief read a message in two steps: receiveCommand() reads its command set, and
    //!        if that announces a data set (CDicomMessage::hasDataSet()), receiveDataSet()
    //!        reads it, into the memory or into a device that is chosen when the command
    //!        is known, e.g. a file with the name the command gives
    //! @return false as receive()
    bool receiveCommand(CDicomMessage& message);
    //! @param data where the data set is put, NULL: nowhere
    //! @param device where the data set is written as it arrives, NULL: nowhere
    bool receiveDataSet(QByteArray* data, QIODevice* device = NULL);

    //! @brief false if the data set of the message read last could not be written
    //!        completely to the device it was read into
    bool dataSetWritten() const;
    //! @brief number of bytes of the data set of the message read last
    qint64 dataSetLength() const;

    //! @brief wait until a PDU of the peer has arrived, or begins to arrive
    //! @param msecs how long
    //! @return true if receive() has something to read (a message, or the end of the
    //!         association); false if nothing arrived, or the association is not established
    bool waitForMessage(int msecs);

    //! @brief release the association: send the A-RELEASE-RQ and await the A-RELEASE-RP
    //! @return false if the association is not established or the peer did not confirm
    //!         the release (it is aborted then). The association is closed in any case.
    bool release();

    //! @brief abort the association with an A-ABORT (source: service user); nothing is
    //!        done for an association that is not established
    void abort();

    QString error() const;

  private:
    CDicomAssociation(const CDicomAssociation&);
    CDicomAssociation& operator=(const CDicomAssociation&);

    enum State { Idle = 0,
                 Indicated,       // an acceptor has read the request and has to answer it
                 Established,
                 Closed
               };

    bool writePdu(const QByteArray& pdu);
    bool readBytes(qint64 count, QByteArray& data);
    bool readPdu(quint8& type, QByteArray& pdu);
    bool sendFragments(quint8 contextId, bool command, const QByteArray& data);
    bool nextValue(DicomPdu::Value& value);
    // the most bytes of a fragment sent to the peer
    int fragmentSize() const;
    // send an A-ABORT and close the connection; the error stays as it is
    void abortBy(quint8 source, quint8 reason);
    // abort as service provider, with the error; returns false
    bool fail(DicomPdu::AbortInfo::Reason reason, const QString& error);
    // a PDU that ends the association or is not allowed while a message is awaited
    bool closedBy(quint8 type, const QByteArray& pdu);
    void closeDevice();

    QIODevice* m_pDevice;
    State m_state;
    QString m_error;
    int m_timeout;
    quint32 m_maxLength;
    QByteArray m_callingAETitle;
    QByteArray m_calledAETitle;
    QByteArray m_implementationClassUID;
    QByteArray m_implementationVersionName;
    QList<Context> m_contexts;
    QList<Role> m_roles;               //!< the roles proposed
    QList<Role> m_acceptedRoles;
    quint32 m_peerMaxLength;
    QByteArray m_peerImplementationClassUID;
    QByteArray m_peerImplementationVersionName;
    QList<DicomPdu::Value> m_values;   //!< presentation data values read that belong to the next message
    bool m_bAcceptor;                  //!< the association was requested by the peer
    bool m_bReleased;                  //!< ... and released by it
    bool m_bDataSetWritten;
    qint64 m_dataSetLength;
    quint8 m_dataContext;              //!< presentation context of the data set that is being sent, 0 if none is
    QByteArray m_dataBuffer;           //!< ... and its bytes that are not sent yet
    quint8 m_readContext;              //!< presentation context of the data set that is to be read, 0 if none is
};

#endif // CDICOMASSOCIATION_H
