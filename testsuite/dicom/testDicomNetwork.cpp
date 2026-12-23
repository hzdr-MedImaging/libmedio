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


//! @file testDicomNetwork.cpp
//! @brief tests of the DICOM network protocol: the PDUs of the Upper Layer protocol
//!        (CDicomPdu.h), the messages (CDicomMessage), associations (CDicomAssociation)
//!        and the client (CDicomClient)
//!
//! The expected values are those of network/conversations.json: the PDUs two
//! application entities of pynetdicom exchanged, and what pynetdicom reads from them
//! (see network/generate_fixtures.py). An association of libmedio is tested against
//! these conversations without a network (ScriptedDevice plays the acceptor), the
//! client over the loopback interface, where a thread of the test plays the acceptor
//! with the PDUs of the conversations (Peer). Nothing leaves the machine.

#include <QtTest>

#include <cstring>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#ifdef MEDIO_HAVE_NETWORK
#include <QSemaphore>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>
#endif

#include "CDicomAssociation.h"
#include "CDicomClient.h"
#include "CDicomDictionary.h"
#include "CDicomInstance.h"
#include "CDicomMessage.h"
#include "CDicomNode.h"
#include "CDicomPdu.h"

namespace {

// the PDU a requestor aborts an association with, as service user and as service provider
QByteArray abortPdu(quint8 source, quint8 reason)
{
  DicomPdu::AbortInfo info;
  info.source = source;
  info.reason = reason;
  return DicomPdu::encodeAbort(info);
}

//---------------------------------------------------------------------------------------------
// The acceptor of an association without a network: a device that gives the bytes of
// the acceptor of a script and checks what the requestor writes. The bytes "arrive" in
// chunks, each when the device is waited for, as the segments of a connection do.
class ScriptedDevice : public QIODevice
{
  public:
    //! what the device does when the requestor waits and the script has nothing for it
    enum End { Lost,      //!< the wait fails at once, as for a connection that is gone
               Silent     //!< the wait takes its time and fails: no answer
             };

    ScriptedDevice() : m_step(0), m_released(0), m_chunk(1 << 30), m_end(Lost), m_wasClosed(false), m_rest(false)
    {
      open(QIODevice::ReadWrite | QIODevice::Unbuffered);
    }

    //! the next PDU of the acceptor
    void acceptor(const QByteArray& pdu) { m_steps.append(Step(false, true, pdu)); }
    //! the next PDU of the requestor, which has to be this one
    void requestor(const QByteArray& pdu) { m_steps.append(Step(true, true, pdu)); }
    //! the next PDU of the requestor, whatever it is: see captured()
    void requestorAny() { m_steps.append(Step(true, false, QByteArray())); }

    //! all PDUs the requestor writes behind the script are taken as they are: see captured()
    void requestorRest() { m_rest = true; }

    void setChunkSize(int bytes) { m_chunk = bytes; }
    void setEnd(End end) { m_end = end; }

    //! the PDUs of the steps requestorAny()
    QList<QByteArray> captured() const { return m_captured; }
    //! what was written that the script does not have
    QStringList problems() const { return m_problems; }
    //! true if all steps were done and all bytes of the acceptor were read
    bool isFinished() const { return m_step == m_steps.size() && m_stream.isEmpty() && m_written.isEmpty(); }
    bool wasClosed() const { return m_wasClosed; }

    bool isSequential() const { return true; }
    qint64 bytesAvailable() const { return m_released; }
    qint64 bytesToWrite() const { return 0; }

    bool waitForReadyRead(int msecs)
    {
      advance();
      if(m_released < m_stream.size()) {
        m_released = qMin(m_stream.size(), m_released + m_chunk);
        return true;
      }
      if(m_end == Silent)
        QTest::qSleep(msecs);
      return false;
    }

    void close()
    {
      m_wasClosed = true;
      QIODevice::close();
    }

  protected:
    qint64 readData(char* data, qint64 maxSize)
    {
      const int count = static_cast<int>(qMin<qint64>(maxSize, m_released));
      memcpy(data, m_stream.constData(), count);
      m_stream.remove(0, count);
      m_released -= count;
      return count;
    }

    qint64 writeData(const char* data, qint64 size)
    {
      m_written.append(data, static_cast<int>(size));
      // the PDUs written so far
      for(;;) {
        quint8 type = 0;
        quint32 length = 0;
        if(DicomPdu::decodeHeader(m_written, type, length) == false ||
           m_written.size() - DicomPdu::HeaderSize < static_cast<int>(length))
          break;
        const QByteArray pdu = m_written.left(DicomPdu::HeaderSize + static_cast<int>(length));
        m_written.remove(0, pdu.size());

        advance();
        if(m_step >= m_steps.size() && m_rest) {
          m_captured.append(pdu);
        } else if(m_step >= m_steps.size() || m_steps[m_step].fromRequestor == false) {
          m_problems.append(QString("unexpected %1: %2").arg(DicomPdu::typeName(type), QString(pdu.toHex())));
        } else {
          if(m_steps[m_step].compare == false)
            m_captured.append(pdu);
          else if(pdu != m_steps[m_step].pdu)
            m_problems.append(QString("step %1: %2 instead of %3").arg(m_step).arg(QString(pdu.toHex()),
                                                                              QString(m_steps[m_step].pdu.toHex())));
          m_step++;
        }
      }
      return size;
    }

  private:
    struct Step {
      Step(bool r, bool c, const QByteArray& p) : fromRequestor(r), compare(c), pdu(p) { }
      bool fromRequestor;
      bool compare;
      QByteArray pdu;
    };

    // the PDUs of the acceptor up to the next one of the requestor are on their way
    void advance()
    {
      while(m_step < m_steps.size() && m_steps[m_step].fromRequestor == false) {
        m_stream.append(m_steps[m_step].pdu);
        m_step++;
      }
    }

    QList<Step> m_steps;
    int m_step;
    QByteArray m_stream;     // bytes of the acceptor that are not read yet
    int m_released;          // ... of which this many have arrived
    QByteArray m_written;    // bytes of the requestor that are no whole PDU yet
    int m_chunk;
    End m_end;
    bool m_wasClosed;
    bool m_rest;
    QList<QByteArray> m_captured;
    QStringList m_problems;
};

#ifdef MEDIO_HAVE_NETWORK
//---------------------------------------------------------------------------------------------
// The acceptor of an association at a port of the loopback interface, in a thread: it
// reads the PDUs of the requestor and answers with those of a script.
class Peer : public QThread
{
  public:
    Peer() : m_port(0), m_closeAtOnce(false), m_chunk(1 << 20) { }
    ~Peer() { wait(); }

    //! the next PDU is one of the requestor, of this type
    void expect(DicomPdu::Type type) { m_steps.append(Step(true, type, QByteArray())); }
    //! the next PDU is this one of the acceptor
    void answer(const QByteArray& pdu) { m_steps.append(Step(false, DicomPdu::Abort, pdu)); }
    //! close the connection as soon as it is made
    void closeAtOnce() { m_closeAtOnce = true; }
    //! send the answers in pieces of this size
    void setChunkSize(int bytes) { m_chunk = bytes; }

    //! start to listen; returns the port, 0 if that failed
    quint16 listen()
    {
      start();
      m_ready.acquire();
      return m_port;
    }

    //! the PDUs read, those behind the script included (after the thread has ended)
    QList<QByteArray> received() const { return m_received; }
    QStringList problems() const { return m_problems; }

  protected:
    void run()
    {
      QTcpServer server;
      if(server.listen(QHostAddress::LocalHost, 0) == false) {
        m_problems.append(QString("cannot listen: %1").arg(server.errorString()));
        m_ready.release();
        return;
      }
      m_port = server.serverPort();
      m_ready.release();

      if(server.waitForNewConnection(20000) == false) {
        m_problems.append("no connection was made");
        return;
      }
      QTcpSocket* socket = server.nextPendingConnection();
      if(m_closeAtOnce) {
        socket->close();
        return;
      }

      foreach(const Step& step, m_steps) {
        if(step.fromRequestor) {
          QByteArray pdu;
          if(readPdu(socket, pdu, 20000) == false) {
            m_problems.append(QString("no %1 was read").arg(DicomPdu::typeName(step.type)));
            break;
          }
          m_received.append(pdu);
          if(static_cast<quint8>(pdu[0]) != step.type) {
            m_problems.append(QString("%1 instead of %2").arg(DicomPdu::typeName(static_cast<quint8>(pdu[0])),
                                                             DicomPdu::typeName(step.type)));
            break;
          }
        } else {
          for(int pos=0; pos < step.pdu.size(); pos += m_chunk) {
            socket->write(step.pdu.mid(pos, m_chunk));
            socket->waitForBytesWritten(20000);
            if(m_chunk < step.pdu.size())
              msleep(1);
          }
        }
      }

      // what the requestor sends until it closes the connection
      QByteArray pdu;
      while(readPdu(socket, pdu, 20000))
        m_received.append(pdu);
      socket->close();
    }

  private:
    struct Step {
      Step(bool r, DicomPdu::Type t, const QByteArray& p) : fromRequestor(r), type(t), pdu(p) { }
      bool fromRequestor;
      DicomPdu::Type type;
      QByteArray pdu;
    };

    static bool readBytes(QTcpSocket* socket, int count, QByteArray& data, int msecs)
    {
      data.clear();
      while(data.size() < count) {
        if(socket->bytesAvailable() <= 0 && socket->waitForReadyRead(msecs) == false)
          return false;
        data.append(socket->read(count - data.size()));
      }
      return true;
    }

    static bool readPdu(QTcpSocket* socket, QByteArray& pdu, int msecs)
    {
      QByteArray header;
      QByteArray body;
      quint8 type = 0;
      quint32 length = 0;
      if(readBytes(socket, DicomPdu::HeaderSize, header, msecs) == false ||
         DicomPdu::decodeHeader(header, type, length) == false || length > 1000000 ||
         readBytes(socket, static_cast<int>(length), body, msecs) == false)
        return false;
      pdu = header + body;
      return true;
    }

    QList<Step> m_steps;
    quint16 m_port;
    QSemaphore m_ready;
    bool m_closeAtOnce;
    int m_chunk;
    QList<QByteArray> m_received;
    QStringList m_problems;
};
#endif // MEDIO_HAVE_NETWORK

} // namespace

class TestDicomNetwork : public QObject
{
  Q_OBJECT

  private slots:
    void initTestCase();

    // the PDUs
    void pduHeader();
    void associatePdus_data();
    void associatePdus();
    void otherPdus();
    void dataPdus();
    void pduTexts();
    void invalidPdus();
    void encodeLimits();

    // the messages
    void commandSets();
    void invalidCommandSets();
    void statusTexts();

    // associations
    void aeTitles();
    void contexts();
    void echoConversation_data();
    void echoConversation();
    void rejectedAssociations();
    void rejectedContext();
    void abortedByPeer();
    void negotiation();
    void fragmentedMessages_data();
    void fragmentedMessages();
    void valuesOfOnePdu();
    void releasedByPeer();
    void releaseCollision();
    void invalidAnswers_data();
    void invalidAnswers();
    void invalidData_data();
    void invalidData();
    void noAnswer();
    void maximumLength();
    void notEstablished();

    // nodes and the client
    void nodes();
    void client();
    void clientEcho_data();
    void clientEcho();
    void clientFailures();
    void clientTimeout();
    void clientWithoutSupport();

  private:
    QJsonArray conversation(const QString& name) const;
    QByteArray pdu(const QString& name, int index) const;
    QJsonObject fields(const QString& name, int index) const;
    // the messages one side of a conversation sent
    struct Sent {
      QByteArray command;
      QByteArray dataSet;
      QJsonObject commandSet;   // their elements as pynetdicom reads them
      QJsonObject dataSetElements;
      int dataSetLength;
    };
    QList<Sent> messages(const QString& name, const QString& from) const;
    // compares the command set of a message and its data set with those of pynetdicom
    QStringList compareMessage(const CDicomMessage& message, const Sent& expected) const;
    // an association with the values of the requestor of a conversation
    void configure(CDicomAssociation& association, const QString& name) const;
    // the script of a conversation
    void script(ScriptedDevice& device, const QString& name, int first = 0, int last = -1) const;

    QJsonObject m_conversations;
};

void TestDicomNetwork::initTestCase()
{
  QFile file(QString(MEDIO_DICOM_NETWORK_DIR) + "/conversations.json");
  QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.fileName()));
  m_conversations = QJsonDocument::fromJson(file.readAll()).object().value("conversations").toObject();
  QCOMPARE(m_conversations.size(), 8);
}

QJsonArray TestDicomNetwork::conversation(const QString& name) const
{
  return m_conversations.value(name).toArray();
}

QByteArray TestDicomNetwork::pdu(const QString& name, int index) const
{
  return QByteArray::fromHex(conversation(name).at(index).toObject().value("hex").toString().toLatin1());
}

QJsonObject TestDicomNetwork::fields(const QString& name, int index) const
{
  return conversation(name).at(index).toObject().value("fields").toObject();
}

void TestDicomNetwork::configure(CDicomAssociation& association, const QString& name) const
{
  const QJsonObject rq = fields(name, 0);
  association.setCallingAETitle(rq.value("calling_ae_title").toString().toLatin1());
  association.setCalledAETitle(rq.value("called_ae_title").toString().toLatin1());
  association.setImplementation(rq.value("implementation_class_uid").toString().toLatin1(),
                                rq.value("implementation_version_name").toString().toLatin1());
  association.setMaxLength(static_cast<quint32>(rq.value("maximum_length").toDouble()));
  foreach(const QJsonValue& value, rq.value("presentation_contexts").toArray()) {
    const QJsonObject context = value.toObject();
    QList<QByteArray> syntaxes;
    foreach(const QJsonValue& syntax, context.value("transfer_syntaxes").toArray())
      syntaxes.append(syntax.toString().toLatin1());
    QCOMPARE(int(association.addContext(context.value("abstract_syntax").toString().toLatin1(), syntaxes)),
             context.value("id").toInt());
  }
}

void TestDicomNetwork::script(ScriptedDevice& device, const QString& name, int first, int last) const
{
  const QJsonArray pdus = conversation(name);
  if(last < 0)
    last = pdus.size() - 1;
  for(int i=first; i <= last; i++) {
    if(pdus.at(i).toObject().value("from").toString() == "requestor")
      device.requestor(pdu(name, i));
    else
      device.acceptor(pdu(name, i));
  }
}

//---------------------------------------------------------------------------------------------
// the PDUs

void TestDicomNetwork::pduHeader()
{
  quint8 type = 0;
  quint32 length = 0;
  QVERIFY(DicomPdu::decodeHeader(QByteArray::fromHex("040012345678"), type, length));
  QCOMPARE(int(type), int(DicomPdu::DataTF));
  QCOMPARE(length, quint32(0x12345678));
  QVERIFY(DicomPdu::decodeHeader(QByteArray::fromHex("0400123456"), type, length) == false);
  QVERIFY(DicomPdu::decodeHeader(QByteArray(), type, length) == false);

  // the types and lengths of all PDUs of the conversations
  int count = 0;
  foreach(const QString& name, m_conversations.keys()) {
    const QJsonArray pdus = conversation(name);
    for(int i=0; i < pdus.size(); i++) {
      const QByteArray bytes = pdu(name, i);
      QVERIFY(DicomPdu::decodeHeader(bytes, type, length));
      QCOMPARE(DicomPdu::typeName(type), pdus.at(i).toObject().value("type").toString());
      QCOMPARE(int(length), bytes.size() - DicomPdu::HeaderSize);
      count++;
    }
  }
  QCOMPARE(count, 47);
  QCOMPARE(DicomPdu::typeName(0x08), QString("PDU of type 0x08"));
}

void TestDicomNetwork::associatePdus_data()
{
  QTest::addColumn<QString>("name");
  QTest::addColumn<int>("index");

  foreach(const QString& name, m_conversations.keys()) {
    const QJsonArray pdus = conversation(name);
    for(int i=0; i < pdus.size(); i++) {
      const QString type = pdus.at(i).toObject().value("type").toString();
      if(type == "A-ASSOCIATE-RQ" || type == "A-ASSOCIATE-AC")
        QTest::newRow(qPrintable(name + " " + type)) << name << i;
    }
  }
}

// A-ASSOCIATE-RQ and A-ASSOCIATE-AC are decoded as pynetdicom decodes them, and encoded
// as pynetdicom encoded them
void TestDicomNetwork::associatePdus()
{
  QFETCH(QString, name);
  QFETCH(int, index);

  const QByteArray bytes = pdu(name, index);
  const QJsonObject expected = fields(name, index);
  const bool request = (static_cast<quint8>(bytes[0]) == DicomPdu::AssociateRQ);

  QString error;
  DicomPdu::Associate associate;
  QVERIFY2(DicomPdu::decodeAssociate(bytes, associate, error), qPrintable(error));

  QCOMPARE(int(associate.protocolVersion), expected.value("protocol_version").toInt());
  QCOMPARE(QString(associate.calledAETitle), expected.value("called_ae_title").toString());
  QCOMPARE(QString(associate.callingAETitle), expected.value("calling_ae_title").toString());
  QCOMPARE(QString(associate.applicationContext), expected.value("application_context").toString());
  QCOMPARE(QString(associate.applicationContext), QString(DicomPdu::ApplicationContext));
  QVERIFY(associate.hasMaxLength);
  QCOMPARE(double(associate.maxLength), expected.value("maximum_length").toDouble());
  QCOMPARE(QString(associate.implementationClassUID), expected.value("implementation_class_uid").toString());
  QCOMPARE(QString(associate.implementationVersionName), expected.value("implementation_version_name").toString());

  const QJsonArray contexts = expected.value("presentation_contexts").toArray();
  QCOMPARE(associate.contexts.size(), contexts.size());
  for(int i=0; i < contexts.size(); i++) {
    const QJsonObject context = contexts.at(i).toObject();
    QCOMPARE(int(associate.contexts[i].id), context.value("id").toInt());
    QCOMPARE(QString(associate.contexts[i].abstractSyntax), context.value("abstract_syntax").toString());
    QCOMPARE(int(associate.contexts[i].result), context.value("result").toInt());
    QStringList syntaxes;
    foreach(const QByteArray& syntax, associate.contexts[i].transferSyntaxes)
      syntaxes.append(QString(syntax));
    QCOMPARE(syntaxes, context.value("transfer_syntaxes").toVariant().toStringList());
  }

  const QJsonArray roles = expected.value("roles").toArray();
  QCOMPARE(associate.roles.size(), roles.size());
  for(int i=0; i < roles.size(); i++) {
    QCOMPARE(QString(associate.roles[i].sopClassUID), roles.at(i).toObject().value("sop_class_uid").toString());
    QCOMPARE(associate.roles[i].scu, roles.at(i).toObject().value("scu").toBool());
    QCOMPARE(associate.roles[i].scp, roles.at(i).toObject().value("scp").toBool());
  }

  const QJsonArray others = expected.value("other_items").toArray();
  QCOMPARE(associate.otherItems.size(), others.size());
  for(int i=0; i < others.size(); i++) {
    QCOMPARE(int(associate.otherItems[i].type), others.at(i).toObject().value("type").toInt());
    QCOMPARE(QString(associate.otherItems[i].data.toHex()), others.at(i).toObject().value("hex").toString());
  }

  // encoded again: the same PDU. pynetdicom writes the other sub-items of the user
  // information as they were given, libmedio in the order of their types: these PDUs
  // have the same length and are decoded as the same.
  const QByteArray encoded = DicomPdu::encodeAssociate(request ? DicomPdu::AssociateRQ : DicomPdu::AssociateAC, associate);
  if(others.isEmpty() && roles.isEmpty()) {
    QCOMPARE(encoded.toHex(), bytes.toHex());
  } else {
    QCOMPARE(encoded.size(), bytes.size());
    DicomPdu::Associate again;
    QVERIFY2(DicomPdu::decodeAssociate(encoded, again, error), qPrintable(error));
    QCOMPARE(again.contexts.size(), associate.contexts.size());
    QCOMPARE(again.roles.size(), associate.roles.size());
    QCOMPARE(again.otherItems.size(), associate.otherItems.size());
    int lastType = 0;
    foreach(const DicomPdu::UserItem& item, again.otherItems) {
      QVERIFY(item.type >= lastType);
      lastType = item.type;
    }
    QCOMPARE(DicomPdu::encodeAssociate(request ? DicomPdu::AssociateRQ : DicomPdu::AssociateAC, again).toHex(),
             encoded.toHex());
  }
}

// A-ASSOCIATE-RJ, A-ABORT, A-RELEASE-RQ and A-RELEASE-RP
void TestDicomNetwork::otherPdus()
{
  int rejects = 0;
  int aborts = 0;
  int releases = 0;
  foreach(const QString& name, m_conversations.keys()) {
    const QJsonArray pdus = conversation(name);
    for(int i=0; i < pdus.size(); i++) {
      const QString type = pdus.at(i).toObject().value("type").toString();
      const QJsonObject expected = fields(name, i);
      const QByteArray bytes = pdu(name, i);
      QString error;
      if(type == "A-ASSOCIATE-RJ") {
        DicomPdu::Reject reject;
        QVERIFY2(DicomPdu::decodeReject(bytes, reject, error), qPrintable(error));
        QCOMPARE(int(reject.result), expected.value("result").toInt());
        QCOMPARE(int(reject.source), expected.value("source").toInt());
        QCOMPARE(int(reject.reason), expected.value("reason").toInt());
        QCOMPARE(DicomPdu::encodeReject(reject).toHex(), bytes.toHex());
        rejects++;
      } else if(type == "A-ABORT") {
        DicomPdu::AbortInfo abort;
        QVERIFY2(DicomPdu::decodeAbort(bytes, abort, error), qPrintable(error));
        QCOMPARE(int(abort.source), expected.value("source").toInt());
        QCOMPARE(int(abort.reason), expected.value("reason").toInt());
        QCOMPARE(DicomPdu::encodeAbort(abort).toHex(), bytes.toHex());
        aborts++;
      } else if(type == "A-RELEASE-RQ") {
        QCOMPARE(DicomPdu::encodeReleaseRQ().toHex(), bytes.toHex());
        releases++;
      } else if(type == "A-RELEASE-RP") {
        QCOMPARE(DicomPdu::encodeReleaseRP().toHex(), bytes.toHex());
        releases++;
      }
    }
  }
  QCOMPARE(rejects, 2);
  QCOMPARE(aborts, 2);
  QCOMPARE(releases, 8);
}

// P-DATA-TF
void TestDicomNetwork::dataPdus()
{
  int count = 0;
  foreach(const QString& name, m_conversations.keys()) {
    const QJsonArray pdus = conversation(name);
    for(int i=0; i < pdus.size(); i++) {
      if(pdus.at(i).toObject().value("type").toString() != "P-DATA-TF")
        continue;
      const QByteArray bytes = pdu(name, i);
      const QJsonArray expected = fields(name, i).value("values").toArray();

      QString error;
      QList<DicomPdu::Value> values;
      QVERIFY2(DicomPdu::decodeData(bytes, values, error), qPrintable(error));
      QCOMPARE(values.size(), expected.size());
      for(int v=0; v < values.size(); v++) {
        const QJsonObject value = expected.at(v).toObject();
        QCOMPARE(int(values[v].contextId), value.value("context_id").toInt());
        QCOMPARE(values[v].command, value.value("command").toBool());
        QCOMPARE(values[v].last, value.value("last").toBool());
        QCOMPARE(values[v].data.size(), value.value("length").toInt());
      }
      QCOMPARE(DicomPdu::encodeData(values).toHex(), bytes.toHex());
      count++;
    }
  }
  // echo: 2, echo-refused: 2, echo-aborted: 1, find: 4 + 12
  QCOMPARE(count, 21);

  // several values in a PDU
  QList<DicomPdu::Value> values;
  DicomPdu::Value value;
  value.contextId = 3;
  value.command = true;
  value.last = true;
  value.data = QByteArray("\x01\x02", 2);
  values.append(value);
  value.contextId = 255;
  value.command = false;
  value.last = false;
  value.data = QByteArray();
  values.append(value);
  const QByteArray encoded = DicomPdu::encodeData(values);
  QCOMPARE(encoded.toHex(), QByteArray("04000000000e0000000403030102" "00000002ff00"));
  QList<DicomPdu::Value> decoded;
  QString error;
  QVERIFY(DicomPdu::decodeData(encoded, decoded, error));
  QCOMPARE(decoded.size(), 2);
  QCOMPARE(int(decoded[1].contextId), 255);
  QVERIFY(decoded[1].command == false && decoded[1].last == false && decoded[1].data.isEmpty());
}

// what the results, sources and reasons of the standard mean (PS3.8 tables 9-18, 9-21 and 9-26)
void TestDicomNetwork::pduTexts()
{
  DicomPdu::Reject reject;
  reject.result = 1; reject.source = 1; reject.reason = 7;
  QCOMPARE(reject.text(), QString("rejected permanently: called AE title not recognized"));
  reject.reason = 3;
  QCOMPARE(reject.text(), QString("rejected permanently: calling AE title not recognized"));
  reject.reason = 2;
  QCOMPARE(reject.text(), QString("rejected permanently: application context name not supported"));
  reject.reason = 1;
  QCOMPARE(reject.text(), QString("rejected permanently: no reason given"));
  reject.result = 2; reject.source = 3; reject.reason = 1;
  QCOMPARE(reject.text(), QString("rejected transiently: temporary congestion"));
  reject.reason = 2;
  QCOMPARE(reject.text(), QString("rejected transiently: local limit exceeded"));
  reject.result = 1; reject.source = 2; reject.reason = 2;
  QCOMPARE(reject.text(), QString("rejected permanently: protocol version not supported"));
  reject.result = 9; reject.source = 4; reject.reason = 5;
  QCOMPARE(reject.text(), QString("rejected with the result 9: source 4, reason 5"));

  DicomPdu::AbortInfo abort;
  QCOMPARE(abort.text(), QString("aborted by the service user"));
  abort.source = 2;
  QCOMPARE(abort.text(), QString("aborted by the service provider: reason not specified"));
  abort.reason = DicomPdu::AbortInfo::UnrecognizedPdu;
  QCOMPARE(abort.text(), QString("aborted by the service provider: unrecognized PDU"));
  abort.reason = DicomPdu::AbortInfo::UnexpectedPdu;
  QCOMPARE(abort.text(), QString("aborted by the service provider: unexpected PDU"));
  abort.reason = DicomPdu::AbortInfo::UnrecognizedPduParameter;
  QCOMPARE(abort.text(), QString("aborted by the service provider: unrecognized PDU parameter"));
  abort.reason = DicomPdu::AbortInfo::UnexpectedPduParameter;
  QCOMPARE(abort.text(), QString("aborted by the service provider: unexpected PDU parameter"));
  abort.reason = DicomPdu::AbortInfo::InvalidPduParameter;
  QCOMPARE(abort.text(), QString("aborted by the service provider: invalid PDU parameter value"));
  abort.reason = 3;
  QCOMPARE(abort.text(), QString("aborted by the service provider: reason 3"));
  abort.source = 1;
  QCOMPARE(abort.text(), QString("aborted (source 1, reason 3)"));

  QCOMPARE(DicomPdu::PresentationContext::resultText(0), QString("accepted"));
  QCOMPARE(DicomPdu::PresentationContext::resultText(1), QString("rejected by the user"));
  QCOMPARE(DicomPdu::PresentationContext::resultText(2), QString("rejected without a reason"));
  QCOMPARE(DicomPdu::PresentationContext::resultText(3), QString("abstract syntax not supported"));
  QCOMPARE(DicomPdu::PresentationContext::resultText(4), QString("transfer syntaxes not supported"));
  QCOMPARE(DicomPdu::PresentationContext::resultText(7), QString("rejected with the result 7"));
}

// PDUs that are cut off or changed are refused, whatever they hold
void TestDicomNetwork::invalidPdus()
{
  QString error;
  DicomPdu::Associate associate;
  DicomPdu::Reject reject;
  DicomPdu::AbortInfo abort;
  QList<DicomPdu::Value> values;

  // every PDU of the conversations, cut at every length and with its length corrected
  // to the cut: an A-ASSOCIATE PDU is decoded only if the cut is behind its last item
  // (the user information), others only whole
  foreach(const QString& name, m_conversations.keys()) {
    const QJsonArray pdus = conversation(name);
    for(int i=0; i < pdus.size(); i++) {
      const QByteArray bytes = pdu(name, i);
      const quint8 type = static_cast<quint8>(bytes[0]);
      for(int size=0; size < bytes.size(); size++) {
        const QByteArray cut = bytes.left(size);
        // (the length of the header still is the one of the whole PDU)
        QVERIFY(DicomPdu::decodeAssociate(cut, associate, error) == false);
        QVERIFY(DicomPdu::decodeReject(cut, reject, error) == false);
        QVERIFY(DicomPdu::decodeAbort(cut, abort, error) == false);
        QVERIFY(DicomPdu::decodeData(cut, values, error) == false);

        if(size >= DicomPdu::HeaderSize) {
          QByteArray shortened = cut;
          const quint32 length = static_cast<quint32>(size - DicomPdu::HeaderSize);
          shortened[2] = static_cast<char>(length >> 24);
          shortened[3] = static_cast<char>(length >> 16);
          shortened[4] = static_cast<char>(length >> 8);
          shortened[5] = static_cast<char>(length);
          if(type == DicomPdu::AssociateRQ || type == DicomPdu::AssociateAC)
            QVERIFY2(DicomPdu::decodeAssociate(shortened, associate, error) == false, qPrintable(QString::number(size)));
          else if(type == DicomPdu::DataTF)
            QVERIFY(DicomPdu::decodeData(shortened, values, error) == false);
          else
            QVERIFY(DicomPdu::decodeReject(shortened, reject, error) == false &&
                    DicomPdu::decodeAbort(shortened, abort, error) == false);
        }
      }

      // every byte changed: decoded or not, without reading beyond the PDU
      for(int pos=0; pos < bytes.size(); pos++) {
        QByteArray changed = bytes;
        changed[pos] = static_cast<char>(changed[pos] ^ 0xFF);
        DicomPdu::decodeAssociate(changed, associate, error);
        DicomPdu::decodeReject(changed, reject, error);
        DicomPdu::decodeAbort(changed, abort, error);
        DicomPdu::decodeData(changed, values, error);
      }
    }
  }

  // a decoder for each kind of PDU
  QVERIFY(DicomPdu::decodeAssociate(pdu("echo", 2), associate, error) == false);
  QCOMPARE(error, QString("no A-ASSOCIATE-RQ or A-ASSOCIATE-AC"));
  QVERIFY(DicomPdu::decodeData(pdu("echo", 0), values, error) == false);
  QCOMPARE(error, QString("A-ASSOCIATE-RQ instead of P-DATA-TF"));
  QVERIFY(DicomPdu::decodeReject(pdu("echo", 4), reject, error) == false);
  QVERIFY(DicomPdu::decodeAbort(pdu("echo", 5), abort, error) == false);

  // presentation data values
  QVERIFY(DicomPdu::decodeData(QByteArray::fromHex("040000000000"), values, error) == false);
  QCOMPARE(error, QString("the P-DATA-TF has no presentation data value"));
  QVERIFY(DicomPdu::decodeData(QByteArray::fromHex("040000000006" "000000010103"), values, error) == false);   // length 1
  QVERIFY(DicomPdu::decodeData(QByteArray::fromHex("040000000006" "000000030103"), values, error) == false);   // beyond the PDU
  QVERIFY(DicomPdu::decodeData(QByteArray::fromHex("040000000006" "ffffffff0103"), values, error) == false);
  QVERIFY(DicomPdu::decodeData(QByteArray::fromHex("040000000006" "000000020203"), values, error) == false);   // even ID
  QVERIFY2(error.contains("not odd"), qPrintable(error));
  QVERIFY(DicomPdu::decodeData(QByteArray::fromHex("040000000006" "000000020003"), values, error) == false);   // ID 0
  QVERIFY(DicomPdu::decodeData(QByteArray::fromHex("040000000006" "000000020103"), values, error));
  QCOMPARE(values.size(), 1);
  QVERIFY(values[0].data.isEmpty() && values[0].command && values[0].last);

  // an A-ASSOCIATE-AC that accepts a presentation context without or with two transfer syntaxes
  QVERIFY(DicomPdu::decodeAssociate(pdu("echo", 1), associate, error));
  DicomPdu::Associate changed = associate;
  changed.contexts[0].transferSyntaxes.clear();
  QVERIFY(DicomPdu::decodeAssociate(DicomPdu::encodeAssociate(DicomPdu::AssociateAC, changed), associate, error) == false);
  QVERIFY2(error.contains("0 transfer syntaxes instead of one"), qPrintable(error));
  changed.contexts[0].transferSyntaxes << "1.2.840.10008.1.2" << "1.2.840.10008.1.2.1";
  QVERIFY(DicomPdu::decodeAssociate(DicomPdu::encodeAssociate(DicomPdu::AssociateAC, changed), associate, error) == false);
  // ... which a context that is rejected may have
  changed.contexts[0].result = DicomPdu::PresentationContext::TransferSyntaxesNotSupported;
  QVERIFY(DicomPdu::decodeAssociate(DicomPdu::encodeAssociate(DicomPdu::AssociateAC, changed), associate, error));
  changed.contexts[0].transferSyntaxes.clear();
  QVERIFY(DicomPdu::decodeAssociate(DicomPdu::encodeAssociate(DicomPdu::AssociateAC, changed), associate, error));

  // two presentation contexts with the same ID
  QVERIFY(DicomPdu::decodeAssociate(pdu("echo", 0), changed, error));
  changed.contexts.append(changed.contexts[0]);
  QVERIFY(DicomPdu::decodeAssociate(DicomPdu::encodeAssociate(DicomPdu::AssociateRQ, changed), associate, error) == false);
  QVERIFY2(error.contains("two presentation contexts with the ID 1"), qPrintable(error));

  // items that are not known are ignored, here one in front of the application context
  // and a sub-item of a presentation context; UIDs padded with a zero byte are read
  const QByteArray rq = pdu("echo", 0);
  QByteArray extended = rq.left(74) + QByteArray::fromHex("7f000002abcd") + rq.mid(74);
  extended[5] = static_cast<char>(static_cast<quint8>(extended[5]) + 6);
  QVERIFY2(DicomPdu::decodeAssociate(extended, associate, error), qPrintable(error));
  QCOMPARE(associate.contexts.size(), 1);
  QCOMPARE(QString(associate.contexts[0].abstractSyntax), QString("1.2.840.10008.1.1"));
  QCOMPARE(QString(associate.implementationVersionName), QString("REQUESTOR_1"));

  // without application context, presentation context or user information
  QVERIFY(DicomPdu::decodeAssociate(pdu("echo", 0), changed, error));
  QByteArray bare = rq.left(74);
  bare[5] = static_cast<char>(68);
  bare[2] = bare[3] = bare[4] = 0;
  QVERIFY(DicomPdu::decodeAssociate(bare, associate, error) == false);
  QCOMPARE(error, QString("the A-ASSOCIATE-RQ has no application context"));
}

// values that cannot be encoded
void TestDicomNetwork::encodeLimits()
{
  QString error;
  DicomPdu::Associate associate;
  QVERIFY(DicomPdu::decodeAssociate(pdu("echo", 0), associate, error));
  QCOMPARE(DicomPdu::encodeAssociate(DicomPdu::AssociateRQ, associate).toHex(), pdu("echo", 0).toHex());
  QVERIFY(DicomPdu::encodeAssociate(DicomPdu::DataTF, associate).isEmpty());

  DicomPdu::Associate changed = associate;
  changed.calledAETitle = "SEVENTEEN-LETTERS";
  QVERIFY(DicomPdu::encodeAssociate(DicomPdu::AssociateRQ, changed).isEmpty());
  changed.calledAETitle = "SIXTEEN-LETTERS!";
  QVERIFY(DicomPdu::encodeAssociate(DicomPdu::AssociateRQ, changed).isEmpty() == false);
  changed.callingAETitle = "";
  QVERIFY(DicomPdu::encodeAssociate(DicomPdu::AssociateRQ, changed).isEmpty());

  changed = associate;
  changed.contexts[0].id = 2;
  QVERIFY(DicomPdu::encodeAssociate(DicomPdu::AssociateRQ, changed).isEmpty());
  changed.contexts[0].id = 255;
  QVERIFY(DicomPdu::encodeAssociate(DicomPdu::AssociateRQ, changed).isEmpty() == false);
  changed.contexts[0].abstractSyntax = QByteArray(65, '1');
  QVERIFY(DicomPdu::encodeAssociate(DicomPdu::AssociateRQ, changed).isEmpty());
  changed.contexts[0].abstractSyntax = QByteArray(64, '1');
  QVERIFY(DicomPdu::encodeAssociate(DicomPdu::AssociateRQ, changed).isEmpty() == false);
  changed.contexts[0].transferSyntaxes.clear();
  QVERIFY(DicomPdu::encodeAssociate(DicomPdu::AssociateRQ, changed).isEmpty());

  changed = associate;
  changed.implementationClassUID = "";
  QVERIFY(DicomPdu::encodeAssociate(DicomPdu::AssociateRQ, changed).isEmpty());
  changed = associate;
  changed.implementationVersionName = "SEVENTEEN-LETTERS";
  QVERIFY(DicomPdu::encodeAssociate(DicomPdu::AssociateRQ, changed).isEmpty());
  // (the version name is optional)
  changed.implementationVersionName = "";
  QVERIFY(DicomPdu::encodeAssociate(DicomPdu::AssociateRQ, changed).isEmpty() == false);
  changed = associate;
  changed.applicationContext = "";
  QVERIFY(DicomPdu::encodeAssociate(DicomPdu::AssociateRQ, changed).isEmpty());

  // at most 128 presentation contexts
  changed = associate;
  changed.contexts.clear();
  for(int i=0; i < 128; i++) {
    DicomPdu::PresentationContext context = associate.contexts[0];
    context.id = static_cast<quint8>(2 * i + 1);
    changed.contexts.append(context);
  }
  const QByteArray all = DicomPdu::encodeAssociate(DicomPdu::AssociateRQ, changed);
  QVERIFY(all.isEmpty() == false);
  DicomPdu::Associate decoded;
  QVERIFY2(DicomPdu::decodeAssociate(all, decoded, error), qPrintable(error));
  QCOMPARE(decoded.contexts.size(), 128);
  QCOMPARE(int(decoded.contexts.last().id), 255);
  changed.contexts.append(associate.contexts[0]);
  QVERIFY(DicomPdu::encodeAssociate(DicomPdu::AssociateRQ, changed).isEmpty());
}

//---------------------------------------------------------------------------------------------
// the messages

QList<TestDicomNetwork::Sent> TestDicomNetwork::messages(const QString& name, const QString& from) const
{
  QList<Sent> list;
  Sent current;
  current.dataSetLength = 0;
  const QJsonArray pdus = conversation(name);
  for(int i=0; i < pdus.size(); i++) {
    const QJsonObject object = pdus.at(i).toObject();
    if(object.value("type").toString() != "P-DATA-TF" || object.value("from").toString() != from)
      continue;
    QString error;
    QList<DicomPdu::Value> values;
    if(DicomPdu::decodeData(pdu(name, i), values, error) == false)
      continue;
    const QJsonArray expected = object.value("fields").toObject().value("values").toArray();
    for(int v=0; v < values.size(); v++) {
      const QJsonObject value = expected.at(v).toObject();
      bool complete = false;
      if(values[v].command) {
        current.command.append(values[v].data);
        if(values[v].last) {
          current.commandSet = value.value("command_set").toObject();
          complete = (current.commandSet.value("CommandDataSetType").toInt() == 0x0101);
        }
      } else {
        current.dataSet.append(values[v].data);
        if(values[v].last) {
          current.dataSetElements = value.value("data_set").toObject();
          current.dataSetLength = value.value("data_set_length").toInt();
          complete = true;
        }
      }
      if(complete) {
        list.append(current);
        current = Sent();
        current.dataSetLength = 0;
      }
    }
  }
  return list;
}

QStringList TestDicomNetwork::compareMessage(const CDicomMessage& message, const Sent& expected) const
{
  QStringList errors;
  foreach(const QString& keyword, expected.commandSet.keys()) {
    const quint32 tag = DicomDictionary::tagOfKeyword(keyword);
    const QJsonValue value = expected.commandSet.value(keyword);
    if(keyword == "CommandGroupLength") {
      // (the length is no element of the command set of a message)
      if(message.command.contains(tag))
        errors.append("the command set has its group length");
    } else if(message.command.contains(tag) == false) {
      errors.append(QString("no %1").arg(keyword));
    } else if(value.isString()) {
      if(message.command.text(tag) != value.toString())
        errors.append(QString("%1: %2 instead of %3").arg(keyword, message.command.text(tag), value.toString()));
    } else {
      quint16 number = 0;
      if(message.number(tag, number) == false || number != value.toInt())
        errors.append(QString("%1: %2 instead of %3").arg(keyword).arg(number).arg(value.toInt()));
    }
  }
  if(message.command.size() != expected.commandSet.size() - 1)
    errors.append(QString("%1 command elements instead of %2").arg(message.command.size()).arg(expected.commandSet.size() - 1));

  if(message.hasDataSet() != (expected.dataSetLength > 0))
    errors.append("the Command Data Set Type does not fit");
  if(message.dataSet != expected.dataSet || message.dataSet.size() != expected.dataSetLength)
    errors.append(QString("a data set of %1 bytes instead of %2").arg(message.dataSet.size()).arg(expected.dataSetLength));

  CDicomDataSet::DecodeOptions options;
  options.vr = CDicomDataSet::ImplicitVR;
  CDicomDataSet dataSet;
  if(dataSet.decode(message.dataSet, options) == false)
    errors.append("the data set cannot be decoded");
  foreach(const QString& keyword, expected.dataSetElements.keys()) {
    const QString text = dataSet.text(DicomDictionary::tagOfKeyword(keyword));
    if(text != expected.dataSetElements.value(keyword).toString())
      errors.append(QString("%1: %2 instead of %3").arg(keyword, text, expected.dataSetElements.value(keyword).toString()));
  }
  if(dataSet.size() != expected.dataSetElements.size())
    errors.append(QString("%1 elements instead of %2").arg(dataSet.size()).arg(expected.dataSetElements.size()));
  return errors;
}

// the command sets of the conversations are decoded as pynetdicom decodes them, and
// encoded as pynetdicom encoded them
void TestDicomNetwork::commandSets()
{
  int count = 0;
  foreach(const QString& name, m_conversations.keys()) {
    foreach(const QString& from, QStringList() << "requestor" << "acceptor") {
      foreach(const Sent& sent, messages(name, from)) {
        QString error;
        CDicomMessage message;
        QVERIFY2(message.decodeCommand(sent.command, error), qPrintable(error));
        message.dataSet = sent.dataSet;
        const QStringList errors = compareMessage(message, sent);
        QVERIFY2(errors.isEmpty(), qPrintable(name + ": " + errors.join("; ")));
        QCOMPARE(int(message.commandField()), sent.commandSet.value("CommandField").toInt());
        QCOMPARE(message.encodeCommand().toHex(), sent.command.toHex());
        count++;
      }
    }
  }
  // echo: 2, echo-refused: 2, echo-aborted: 1, find: 1 + 3
  QCOMPARE(count, 9);

  // the request of C-ECHO
  const CDicomMessage request = CDicomMessage::echoRequest(1, 1);
  QCOMPARE(int(request.contextId), 1);
  QCOMPARE(request.encodeCommand().toHex(), messages("echo", "requestor").first().command.toHex());
  QCOMPARE(int(request.commandField()), int(DicomCommand::CEchoRQ));
  QVERIFY(request.hasDataSet() == false);
  quint16 value = 0;
  QVERIFY(request.number(DicomCommand::MessageID, value));
  QCOMPARE(int(value), 1);
  QVERIFY(request.number(DicomCommand::Status, value) == false);
  QCOMPARE(int(value), 1);
  // (a UID is no number)
  QVERIFY(request.number(DicomCommand::AffectedSOPClassUID, value) == false);

  const CDicomMessage other = CDicomMessage::echoRequest(5, 0xFFFF);
  QCOMPARE(int(other.contextId), 5);
  QVERIFY(other.number(DicomCommand::MessageID, value));
  QCOMPARE(int(value), 0xFFFF);

  // a group length in the command set is replaced by the one of its elements
  CDicomMessage withLength = request;
  withLength.command.insert(CDicomDataSet::Element(DicomCommand::GroupLength, "UL", QByteArray(4, '\x7f')));
  QCOMPARE(withLength.encodeCommand().toHex(), request.encodeCommand().toHex());

  // a message without command
  const CDicomMessage empty;
  QCOMPARE(int(empty.commandField()), 0);
  QVERIFY(empty.hasDataSet() == false);
}

void TestDicomNetwork::invalidCommandSets()
{
  const QByteArray command = messages("echo", "acceptor").first().command;
  QString error;
  CDicomMessage message;
  QVERIFY(message.decodeCommand(command, error));

  // cut off, or with bytes behind it: the group length tells
  const QString wrongLength("the command set of a message has no Command Group Length, or one that is not its length");
  for(int size=0; size < command.size(); size++) {
    CDicomMessage cut;
    QVERIFY2(cut.decodeCommand(command.left(size), error) == false, qPrintable(QString::number(size)));
    QVERIFY(cut.command.isEmpty());
  }
  QVERIFY(message.decodeCommand(command.left(command.size() - 3), error) == false);
  QCOMPARE(error, wrongLength);
  QVERIFY(message.decodeCommand(QByteArray(), error) == false);
  QCOMPARE(error, wrongLength);
  QVERIFY(message.decodeCommand(command + QByteArray(2, '\0'), error) == false);
  QCOMPARE(error, wrongLength);
  // a value that ends behind the command set
  QVERIFY(message.decodeCommand(command.left(command.size() - 1), error) == false);
  QCOMPARE(error, QString("the command set of a message cannot be decoded"));
  // without group length
  QVERIFY(message.decodeCommand(command.mid(12), error) == false);
  QCOMPARE(error, wrongLength);

  // an element of a data set
  const QByteArray patient = CDicomDataSet::encodeImplicitElement(0x00100020, "LO", "ID");
  QVERIFY(message.decodeCommand(command + patient, error) == false);
  QCOMPARE(error, QString("the command set of a message has the element (0010,0020), which is no command element"));

  // without Command Field, without Command Data Set Type
  CDicomMessage changed;
  QVERIFY(changed.decodeCommand(command, error));
  changed.command.remove(DicomCommand::CommandDataSetType);
  QVERIFY(message.decodeCommand(changed.encodeCommand(), error) == false);
  QCOMPARE(error, QString("the command set of a message has no Command Data Set Type"));
  QVERIFY(changed.decodeCommand(command, error));
  changed.command.remove(DicomCommand::CommandField);
  QVERIFY(message.decodeCommand(changed.encodeCommand(), error) == false);
  QCOMPARE(error, QString("the command set of a message has no Command Field"));
  // a Command Field that is no 16 bit number
  QVERIFY(changed.decodeCommand(command, error));
  changed.command.insert(CDicomDataSet::Element(DicomCommand::CommandField, "US", QByteArray(4, '\1')));
  QVERIFY(message.decodeCommand(changed.encodeCommand(), error) == false);
}

void TestDicomNetwork::statusTexts()
{
  QCOMPARE(CDicomMessage::statusText(0x0000), QString("success (0x0000)"));
  QCOMPARE(CDicomMessage::statusText(0x0122), QString("refused: SOP class not supported (0x0122)"));
  QCOMPARE(CDicomMessage::statusText(0x0124), QString("refused: not authorized (0x0124)"));
  QCOMPARE(CDicomMessage::statusText(0x0110), QString("processing failure (0x0110)"));
  QCOMPARE(CDicomMessage::statusText(0x0210), QString("duplicate invocation (0x0210)"));
  QCOMPARE(CDicomMessage::statusText(0x0211), QString("unrecognized operation (0x0211)"));
  QCOMPARE(CDicomMessage::statusText(0x0212), QString("mistyped argument (0x0212)"));
  QCOMPARE(CDicomMessage::statusText(0xFE00), QString("cancelled (0xfe00)"));
  QCOMPARE(CDicomMessage::statusText(0xFF00), QString("pending (0xff00)"));
  QCOMPARE(CDicomMessage::statusText(0xA700), QString("status (0xa700)"));
}

//---------------------------------------------------------------------------------------------
// associations

void TestDicomNetwork::aeTitles()
{
  QString error;
  QVERIFY(CDicomAssociation::isValidAETitle("A"));
  QVERIFY(CDicomAssociation::isValidAETitle("SIXTEEN-LETTERS!", &error));
  QVERIFY(CDicomAssociation::isValidAETitle("my pacs_1"));
  // (spaces around the title do not count)
  QVERIFY(CDicomAssociation::isValidAETitle("  SIXTEEN-LETTERS!  "));
  QVERIFY(error.isEmpty());

  QVERIFY(CDicomAssociation::isValidAETitle("", &error) == false);
  QCOMPARE(error, QString("it is empty"));
  QVERIFY(CDicomAssociation::isValidAETitle("    ", &error) == false);
  QCOMPARE(error, QString("it is empty"));
  QVERIFY(CDicomAssociation::isValidAETitle("SEVENTEEN-LETTERS", &error) == false);
  QCOMPARE(error, QString("it has 17 characters, at most 16 are possible"));
  QVERIFY(CDicomAssociation::isValidAETitle("A\\B", &error) == false);
  QCOMPARE(error, QString("it has a character that is not allowed (position 2)"));
  QVERIFY(CDicomAssociation::isValidAETitle("AB\n", &error) == false);
  QCOMPARE(error, QString("it has a character that is not allowed (position 3)"));
  QVERIFY(CDicomAssociation::isValidAETitle("A\tB") == false);
  QVERIFY(CDicomAssociation::isValidAETitle(QString::fromUtf8("M\xc3\xbcller")) == false);
  QVERIFY(CDicomAssociation::isValidAETitle(QString("A") + QChar(0x7F)) == false);
}

void TestDicomNetwork::contexts()
{
  CDicomAssociation association;
  const QList<QByteArray> syntaxes = QList<QByteArray>() << "1.2.840.10008.1.2.1" << "1.2.840.10008.1.2";
  QCOMPARE(int(association.addContext("", syntaxes)), 0);
  QCOMPARE(int(association.addContext("1.2.840.10008.1.1", QList<QByteArray>())), 0);
  for(int i=0; i < 128; i++)
    QCOMPARE(int(association.addContext("1.2.840.10008.1.1", syntaxes)), 2 * i + 1);
  QCOMPARE(int(association.addContext("1.2.840.10008.1.1", syntaxes)), 0);

  const QList<CDicomAssociation::Context> contexts = association.contexts();
  QCOMPARE(contexts.size(), 128);
  QCOMPARE(int(contexts.last().id), 255);
  QCOMPARE(contexts.last().transferSyntaxes, syntaxes);
  QVERIFY(contexts.last().accepted == false);
  QVERIFY(association.context(255) != NULL);
  QVERIFY(association.context(2) == NULL);
  QVERIFY(association.context(0) == NULL);
  QCOMPARE(int(association.acceptedContext("1.2.840.10008.1.1")), 0);

  // the defaults
  QCOMPARE(association.maxLength(), quint32(16384));
  QCOMPARE(association.timeout(), 30000);
  association.setTimeout(0);
  QCOMPARE(association.timeout(), 30000);
  association.setTimeout(250);
  QCOMPARE(association.timeout(), 250);
  association.setCallingAETitle("  ME ");
  QCOMPARE(association.callingAETitle(), QByteArray("ME"));
  QVERIFY(association.isEstablished() == false);
  QCOMPARE(association.peerMaxLength(), quint32(0));
}

void TestDicomNetwork::echoConversation_data()
{
  QTest::addColumn<int>("chunk");

  // the bytes of the acceptor arrive at once, in pieces, one by one
  QTest::newRow("at once") << 1000000;
  QTest::newRow("7 bytes") << 7;
  QTest::newRow("1 byte") << 1;
}

// C-ECHO: libmedio sends the PDUs pynetdicom sent, and understands those it received
void TestDicomNetwork::echoConversation()
{
  QFETCH(int, chunk);

  ScriptedDevice device;
  device.setChunkSize(chunk);
  script(device, "echo");

  CDicomAssociation association;
  configure(association, "echo");
  QVERIFY2(association.request(&device), qPrintable(association.error()));
  QVERIFY(association.isEstablished());
  QVERIFY(association.error().isEmpty());
  QCOMPARE(int(association.acceptedContext(DicomSopClass::Verification)), 1);
  QCOMPARE(int(association.acceptedContext("1.2.840.10008.5.1.4.1.1.2")), 0);
  QVERIFY(association.context(1)->accepted);
  QCOMPARE(association.context(1)->transferSyntax, QByteArray("1.2.840.10008.1.2"));
  const QJsonObject ac = fields("echo", 1);
  QCOMPARE(double(association.peerMaxLength()), ac.value("maximum_length").toDouble());
  QCOMPARE(QString(association.peerImplementationClassUID()), ac.value("implementation_class_uid").toString());
  QCOMPARE(QString(association.peerImplementationVersionName()), ac.value("implementation_version_name").toString());

  QVERIFY2(association.send(CDicomMessage::echoRequest(1, 1)), qPrintable(association.error()));
  CDicomMessage response;
  QVERIFY2(association.receive(response), qPrintable(association.error()));
  const QStringList errors = compareMessage(response, messages("echo", "acceptor").first());
  QVERIFY2(errors.isEmpty(), qPrintable(errors.join("; ")));
  QCOMPARE(int(response.contextId), 1);
  QCOMPARE(int(response.commandField()), int(DicomCommand::CEchoRSP));

  QVERIFY(device.wasClosed() == false);
  QVERIFY2(association.release(), qPrintable(association.error()));
  QVERIFY(association.isEstablished() == false);
  QVERIFY(association.error().isEmpty());
  QVERIFY(device.wasClosed());
  QVERIFY(device.isFinished());
  QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
}

void TestDicomNetwork::rejectedAssociations()
{
  {
    ScriptedDevice device;
    script(device, "rejected-called");
    CDicomAssociation association;
    configure(association, "rejected-called");
    QVERIFY(association.request(&device) == false);
    QCOMPARE(association.error(), QString("the association was rejected permanently: called AE title not recognized"));
    QVERIFY(association.isEstablished() == false);
    QVERIFY(device.wasClosed());
    QVERIFY(device.isFinished());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
    // nothing more can be done with it
    QVERIFY(association.send(CDicomMessage::echoRequest(1, 1)) == false);
    QVERIFY(association.release() == false);
    association.abort();
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }
  {
    ScriptedDevice device;
    script(device, "rejected-calling");
    CDicomAssociation association;
    configure(association, "rejected-calling");
    QVERIFY(association.request(&device) == false);
    QCOMPARE(association.error(), QString("the association was rejected permanently: calling AE title not recognized"));
    QVERIFY(device.wasClosed());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }
}

// an association whose only presentation context is rejected: it is established, and
// released (pynetdicom aborts it instead)
void TestDicomNetwork::rejectedContext()
{
  ScriptedDevice device;
  script(device, "no-verification", 0, 1);
  device.requestor(DicomPdu::encodeReleaseRQ());
  device.acceptor(DicomPdu::encodeReleaseRP());

  CDicomAssociation association;
  configure(association, "no-verification");
  QVERIFY2(association.request(&device), qPrintable(association.error()));
  QVERIFY(association.isEstablished());
  QCOMPARE(int(association.acceptedContext(DicomSopClass::Verification)), 0);
  QVERIFY(association.context(1)->accepted == false);
  QCOMPARE(int(association.context(1)->result), int(DicomPdu::PresentationContext::AbstractSyntaxNotSupported));
  QVERIFY(association.context(1)->transferSyntax.isEmpty());

  // no message can be sent in it
  QVERIFY(association.send(CDicomMessage::echoRequest(1, 1)) == false);
  QCOMPARE(association.error(), QString("the message has no accepted presentation context (ID 1)"));
  QVERIFY(association.isEstablished());

  QVERIFY2(association.release(), qPrintable(association.error()));
  QVERIFY(device.isFinished());
  QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
}

void TestDicomNetwork::abortedByPeer()
{
  ScriptedDevice device;
  script(device, "echo-aborted");

  CDicomAssociation association;
  configure(association, "echo-aborted");
  QVERIFY2(association.request(&device), qPrintable(association.error()));
  QVERIFY(association.send(CDicomMessage::echoRequest(1, 1)));
  CDicomMessage response;
  response.contextId = 9;
  QVERIFY(association.receive(response) == false);
  QCOMPARE(association.error(), QString("the association was aborted by the service user"));
  QCOMPARE(int(response.contextId), 0);
  QVERIFY(association.isEstablished() == false);
  QVERIFY(device.wasClosed());
  QVERIFY(device.isFinished());
  QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));

  // an abort of the service provider, as the answer to the request of the association
  ScriptedDevice second;
  script(second, "echo", 0, 0);
  second.acceptor(abortPdu(2, DicomPdu::AbortInfo::UnexpectedPdu));
  CDicomAssociation other;
  configure(other, "echo");
  QVERIFY(other.request(&second) == false);
  QCOMPARE(other.error(), QString("the association was aborted by the service provider: unexpected PDU"));
  QVERIFY(second.wasClosed());
  QVERIFY2(second.problems().isEmpty(), qPrintable(second.problems().join("\n")));
}

// several presentation contexts, of which the acceptor accepts some
void TestDicomNetwork::negotiation()
{
  ScriptedDevice device;
  // (the A-ASSOCIATE-RQ of pynetdicom has role selections and other sub-items, which
  // libmedio does not send)
  device.requestorAny();
  script(device, "negotiation", 1);

  CDicomAssociation association;
  configure(association, "negotiation");
  QVERIFY2(association.request(&device), qPrintable(association.error()));

  const QList<CDicomAssociation::Context> contexts = association.contexts();
  QCOMPARE(contexts.size(), 4);
  QVERIFY(contexts[0].accepted);
  QCOMPARE(contexts[0].transferSyntax, QByteArray("1.2.840.10008.1.2"));
  // (the second of the three transfer syntaxes proposed)
  QVERIFY(contexts[1].accepted);
  QCOMPARE(contexts[1].transferSyntax, QByteArray("1.2.840.10008.1.2.1"));
  QVERIFY(contexts[2].accepted == false);
  QCOMPARE(int(contexts[2].result), int(DicomPdu::PresentationContext::AbstractSyntaxNotSupported));
  QVERIFY(contexts[3].accepted == false);
  QCOMPARE(int(contexts[3].result), int(DicomPdu::PresentationContext::TransferSyntaxesNotSupported));
  QVERIFY(contexts[3].transferSyntax.isEmpty());
  QCOMPARE(int(association.acceptedContext("1.2.840.10008.1.1")), 1);
  QCOMPARE(int(association.acceptedContext("1.2.840.10008.5.1.4.1.1.2")), 3);
  QCOMPARE(int(association.acceptedContext("1.2.840.10008.5.1.4.1.1.4")), 0);
  QCOMPARE(int(association.acceptedContext("1.2.840.10008.5.1.4.1.1.128")), 0);
  QCOMPARE(association.peerMaxLength(), quint32(65536));

  QVERIFY2(association.release(), qPrintable(association.error()));
  QVERIFY(device.isFinished());
  QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));

  // what libmedio requested: the contexts and the user information of pynetdicom
  // without the sub-items it does not send
  QCOMPARE(device.captured().size(), 1);
  QString error;
  DicomPdu::Associate sent;
  DicomPdu::Associate expected;
  QVERIFY2(DicomPdu::decodeAssociate(device.captured().first(), sent, error), qPrintable(error));
  QVERIFY(DicomPdu::decodeAssociate(pdu("negotiation", 0), expected, error));
  expected.roles.clear();
  expected.otherItems.clear();
  QCOMPARE(device.captured().first().toHex(), DicomPdu::encodeAssociate(DicomPdu::AssociateRQ, expected).toHex());
  QCOMPARE(sent.contexts.size(), 4);
  QCOMPARE(sent.contexts[1].transferSyntaxes.size(), 3);

  // a message whose fragments come in two presentation contexts
  ScriptedDevice second;
  second.requestorAny();
  second.acceptor(pdu("negotiation", 1));
  const QByteArray command = messages("echo", "acceptor").first().command;
  QList<DicomPdu::Value> values;
  DicomPdu::Value value;
  value.contextId = 1;
  value.command = true;
  value.data = command.left(20);
  values.append(value);
  value.contextId = 3;
  value.last = true;
  value.data = command.mid(20);
  values.append(value);
  second.acceptor(DicomPdu::encodeData(values));
  second.requestor(abortPdu(2, DicomPdu::AbortInfo::UnexpectedPduParameter));

  CDicomAssociation other;
  configure(other, "negotiation");
  QVERIFY2(other.request(&second), qPrintable(other.error()));
  CDicomMessage message;
  QVERIFY(other.receive(message) == false);
  QCOMPARE(other.error(), QString("the peer sent the fragments of a message in the presentation contexts 1 and 3"));
  QVERIFY(second.wasClosed());
  QVERIFY(second.isFinished());
  QVERIFY2(second.problems().isEmpty(), qPrintable(second.problems().join("\n")));
}

void TestDicomNetwork::fragmentedMessages_data()
{
  QTest::addColumn<int>("chunk");

  QTest::newRow("at once") << 1000000;
  QTest::newRow("13 bytes") << 13;
  QTest::newRow("1 byte") << 1;
}

// messages with data sets and PDUs of at most 64 bytes: the command sets and the data
// sets are sent in the fragments pynetdicom sent, and those received are put together
void TestDicomNetwork::fragmentedMessages()
{
  QFETCH(int, chunk);

  ScriptedDevice device;
  device.setChunkSize(chunk);
  script(device, "find");

  CDicomAssociation association;
  configure(association, "find");
  QVERIFY2(association.request(&device), qPrintable(association.error()));
  QCOMPARE(association.peerMaxLength(), quint32(64));
  const quint8 context = association.acceptedContext("1.2.840.10008.5.1.4.1.2.2.1");
  QCOMPARE(int(context), 1);

  // the request as pynetdicom made it
  const QList<Sent> requests = messages("find", "requestor");
  QCOMPARE(requests.size(), 1);
  QString error;
  CDicomMessage request;
  request.contextId = context;
  QVERIFY(request.decodeCommand(requests.first().command, error));
  request.dataSet = requests.first().dataSet;
  QVERIFY(request.hasDataSet());
  QVERIFY2(association.send(request), qPrintable(association.error()));

  // two responses with a data set, and the last one without
  const QList<Sent> responses = messages("find", "acceptor");
  QCOMPARE(responses.size(), 3);
  for(int i=0; i < responses.size(); i++) {
    CDicomMessage response;
    QVERIFY2(association.receive(response), qPrintable(association.error()));
    const QStringList errors = compareMessage(response, responses[i]);
    QVERIFY2(errors.isEmpty(), qPrintable(errors.join("; ")));
    QCOMPARE(response.hasDataSet(), i < 2);
    QCOMPARE(response.dataSet.size(), i < 2 ? 136 : 0);
    quint16 status = 0;
    QVERIFY(response.number(DicomCommand::Status, status));
    QCOMPARE(int(status), i < 2 ? 0xFF00 : 0x0000);
  }

  QVERIFY2(association.release(), qPrintable(association.error()));
  QVERIFY(device.isFinished());
  QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
}

// All fragments of several messages in one P-DATA-TF PDU, and a message that ends in
// the middle of a PDU: a sender may only put fragments of one message into a PDU (PS3.8
// annex E), libmedio reads them however they come.
void TestDicomNetwork::valuesOfOnePdu()
{
  // the fragments of the three responses of the conversation
  QList<DicomPdu::Value> values;
  const QJsonArray pdus = conversation("find");
  for(int i=0; i < pdus.size(); i++) {
    const QJsonObject object = pdus.at(i).toObject();
    if(object.value("type").toString() == "P-DATA-TF" && object.value("from").toString() == "acceptor") {
      QString error;
      QList<DicomPdu::Value> some;
      QVERIFY(DicomPdu::decodeData(pdu("find", i), some, error));
      values.append(some);
    }
  }
  QCOMPARE(values.size(), 12);

  for(int split=0; split <= values.size(); split += 3) {
    ScriptedDevice device;
    script(device, "find", 0, 5);
    if(split > 0)
      device.acceptor(DicomPdu::encodeData(values.mid(0, split)));
    if(split < values.size())
      device.acceptor(DicomPdu::encodeData(values.mid(split)));
    device.requestor(DicomPdu::encodeReleaseRQ());
    device.acceptor(DicomPdu::encodeReleaseRP());

    CDicomAssociation association;
    configure(association, "find");
    QVERIFY2(association.request(&device), qPrintable(association.error()));
    const QList<Sent> requests = messages("find", "requestor");
    QString error;
    CDicomMessage request;
    request.contextId = 1;
    QVERIFY(request.decodeCommand(requests.first().command, error));
    request.dataSet = requests.first().dataSet;
    QVERIFY2(association.send(request), qPrintable(association.error()));

    const QList<Sent> responses = messages("find", "acceptor");
    for(int i=0; i < responses.size(); i++) {
      CDicomMessage response;
      QVERIFY2(association.receive(response), qPrintable(association.error()));
      const QStringList errors = compareMessage(response, responses[i]);
      QVERIFY2(errors.isEmpty(), qPrintable(QString("split %1, response %2: %3").arg(split).arg(i).arg(errors.join("; "))));
    }
    QVERIFY2(association.release(), qPrintable(association.error()));
    QVERIFY(device.isFinished());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }
}

// the acceptor releases the association while a message is awaited
void TestDicomNetwork::releasedByPeer()
{
  ScriptedDevice device;
  script(device, "echo", 0, 2);
  device.acceptor(DicomPdu::encodeReleaseRQ());
  device.requestor(DicomPdu::encodeReleaseRP());

  CDicomAssociation association;
  configure(association, "echo");
  QVERIFY(association.request(&device));
  QVERIFY(association.send(CDicomMessage::echoRequest(1, 1)));
  CDicomMessage response;
  QVERIFY(association.receive(response) == false);
  QCOMPARE(association.error(), QString("the peer released the association"));
  QVERIFY(association.isEstablished() == false);
  QVERIFY(device.wasClosed());
  QVERIFY(device.isFinished());
  QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
}

void TestDicomNetwork::releaseCollision()
{
  // both release at the same time: the requestor of the association confirms first
  {
    ScriptedDevice device;
    script(device, "echo", 0, 1);
    device.requestor(DicomPdu::encodeReleaseRQ());
    device.acceptor(DicomPdu::encodeReleaseRQ());
    device.requestor(DicomPdu::encodeReleaseRP());
    device.acceptor(DicomPdu::encodeReleaseRP());

    CDicomAssociation association;
    configure(association, "echo");
    QVERIFY(association.request(&device));
    QVERIFY2(association.release(), qPrintable(association.error()));
    QVERIFY(device.wasClosed());
    QVERIFY(device.isFinished());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }
  // data the acceptor sent before it read the release
  {
    ScriptedDevice device;
    script(device, "echo", 0, 1);
    device.requestor(DicomPdu::encodeReleaseRQ());
    device.acceptor(pdu("echo", 3));
    device.acceptor(pdu("echo", 3));
    device.acceptor(DicomPdu::encodeReleaseRP());

    CDicomAssociation association;
    configure(association, "echo");
    QVERIFY(association.request(&device));
    QVERIFY2(association.release(), qPrintable(association.error()));
    QVERIFY(device.isFinished());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }
  // the acceptor aborts instead of confirming, or answers with something else
  {
    ScriptedDevice device;
    script(device, "echo", 0, 1);
    device.requestor(DicomPdu::encodeReleaseRQ());
    device.acceptor(abortPdu(0, 0));

    CDicomAssociation association;
    configure(association, "echo");
    QVERIFY(association.request(&device));
    QVERIFY(association.release() == false);
    QCOMPARE(association.error(), QString("the association was aborted by the service user"));
    QVERIFY(device.wasClosed());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }
  {
    ScriptedDevice device;
    script(device, "echo", 0, 1);
    device.requestor(DicomPdu::encodeReleaseRQ());
    device.acceptor(pdu("echo", 1));
    device.requestor(abortPdu(2, DicomPdu::AbortInfo::UnexpectedPdu));

    CDicomAssociation association;
    configure(association, "echo");
    QVERIFY(association.request(&device));
    QVERIFY(association.release() == false);
    QCOMPARE(association.error(), QString("the peer sent an unexpected A-ASSOCIATE-AC"));
    QVERIFY(device.isFinished());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }
}

void TestDicomNetwork::invalidAnswers_data()
{
  QTest::addColumn<QByteArray>("answer");
  QTest::addColumn<int>("reason");     // of the A-ABORT of the requestor
  QTest::addColumn<QString>("error");

  QString problem;
  DicomPdu::Associate ac;
  DicomPdu::decodeAssociate(pdu("echo", 1), ac, problem);

  QTest::newRow("A-RELEASE-RP") << DicomPdu::encodeReleaseRP() << int(DicomPdu::AbortInfo::UnexpectedPdu)
                                << "the peer sent an unexpected A-RELEASE-RP";
  QTest::newRow("A-RELEASE-RQ") << DicomPdu::encodeReleaseRQ() << int(DicomPdu::AbortInfo::UnexpectedPdu)
                                << "the peer sent an unexpected A-RELEASE-RQ";
  QTest::newRow("P-DATA-TF") << pdu("echo", 3) << int(DicomPdu::AbortInfo::UnexpectedPdu)
                             << "the peer sent an unexpected P-DATA-TF";
  QTest::newRow("A-ASSOCIATE-RQ") << pdu("echo", 0) << int(DicomPdu::AbortInfo::UnexpectedPdu)
                                  << "the peer sent an unexpected A-ASSOCIATE-RQ";
  QTest::newRow("unknown type") << QByteArray::fromHex("080000000002abcd") << int(DicomPdu::AbortInfo::UnrecognizedPdu)
                                << "the peer sent a PDU of type 0x08";
  QTest::newRow("too long") << QByteArray::fromHex("020000100001") << int(DicomPdu::AbortInfo::InvalidPduParameter)
                            << "the peer sent a A-ASSOCIATE-AC of 1048577 bytes, at most 1048576 bytes are read";
  QTest::newRow("no items") << QByteArray::fromHex("020000000004" "00010000") << int(DicomPdu::AbortInfo::InvalidPduParameter)
                            << "the answer of the peer cannot be read: the A-ASSOCIATE-AC has only 10 bytes";

  DicomPdu::Associate changed = ac;
  changed.protocolVersion = 2;
  QTest::newRow("protocol version") << DicomPdu::encodeAssociate(DicomPdu::AssociateAC, changed)
                                    << int(DicomPdu::AbortInfo::InvalidPduParameter)
                                    << "the peer does not use version 1 of the DICOM Upper Layer protocol (protocol version 0x0002)";
  changed = ac;
  changed.contexts[0].id = 3;
  QTest::newRow("context not proposed") << DicomPdu::encodeAssociate(DicomPdu::AssociateAC, changed)
                                        << int(DicomPdu::AbortInfo::InvalidPduParameter)
                                        << "the peer answered the presentation context 3, which was not proposed";
  changed = ac;
  changed.contexts[0].transferSyntaxes[0] = "1.2.840.10008.1.2.1";
  QTest::newRow("syntax not proposed") << DicomPdu::encodeAssociate(DicomPdu::AssociateAC, changed)
                                       << int(DicomPdu::AbortInfo::InvalidPduParameter)
                                       << "the peer accepted the presentation context 1 with the transfer syntax "
                                          "1.2.840.10008.1.2.1, which was not proposed";
  changed = ac;
  changed.maxLength = 63;
  QTest::newRow("maximum length") << DicomPdu::encodeAssociate(DicomPdu::AssociateAC, changed)
                                  << int(DicomPdu::AbortInfo::InvalidPduParameter)
                                  << "the peer receives PDUs of at most 63 bytes, which is too little";
}

// answers to the request of an association that the protocol does not allow: the
// association is aborted
void TestDicomNetwork::invalidAnswers()
{
  QFETCH(QByteArray, answer);
  QFETCH(int, reason);
  QFETCH(QString, error);

  ScriptedDevice device;
  script(device, "echo", 0, 0);
  device.acceptor(answer);
  device.requestor(abortPdu(2, static_cast<quint8>(reason)));

  CDicomAssociation association;
  configure(association, "echo");
  QVERIFY(association.request(&device) == false);
  QCOMPARE(association.error(), error);
  QVERIFY(association.isEstablished() == false);
  QVERIFY(device.wasClosed());
  QVERIFY(device.isFinished());
  QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
}

void TestDicomNetwork::invalidData_data()
{
  QTest::addColumn<QByteArray>("answer");
  QTest::addColumn<int>("reason");
  QTest::addColumn<QString>("error");

  const QByteArray command = messages("echo", "acceptor").first().command;
  QString problem;
  CDicomMessage response;
  response.decodeCommand(command, problem);

  DicomPdu::Value value;
  value.contextId = 1;
  value.command = true;
  value.last = true;
  value.data = command;

  DicomPdu::Value changed = value;
  changed.contextId = 3;
  QTest::newRow("context not accepted") << DicomPdu::encodeData(QList<DicomPdu::Value>() << changed)
                                        << int(DicomPdu::AbortInfo::InvalidPduParameter)
                                        << "the peer sent data in the presentation context 3, which is not accepted";
  changed = value;
  changed.command = false;
  QTest::newRow("data set first") << DicomPdu::encodeData(QList<DicomPdu::Value>() << changed)
                                  << int(DicomPdu::AbortInfo::UnexpectedPduParameter)
                                  << "the peer sent a data set without a command";
  changed = value;
  changed.data = command.left(command.size() - 3);
  QTest::newRow("command cut off") << DicomPdu::encodeData(QList<DicomPdu::Value>() << changed)
                                   << int(DicomPdu::AbortInfo::InvalidPduParameter)
                                   << "the command set of a message has no Command Group Length, or one that is not its length";
  changed = value;
  changed.data = command + CDicomDataSet::encodeImplicitElement(0x00100020, "LO", "ID");
  QTest::newRow("no command element") << DicomPdu::encodeData(QList<DicomPdu::Value>() << changed)
                                      << int(DicomPdu::AbortInfo::InvalidPduParameter)
                                      << "the command set of a message has the element (0010,0020), which is no command element";

  // a command that announces a data set, followed by a command
  CDicomMessage with = response;
  with.command.setUnsigned(DicomCommand::CommandDataSetType, DicomCommand::WithDataSet);
  changed = value;
  changed.data = with.encodeCommand();
  QTest::newRow("command instead of data set") << DicomPdu::encodeData(QList<DicomPdu::Value>() << changed << value)
                                               << int(DicomPdu::AbortInfo::UnexpectedPduParameter)
                                               << "the peer sent a command in the data set of a message";

  QTest::newRow("A-ASSOCIATE-AC") << pdu("echo", 1) << int(DicomPdu::AbortInfo::UnexpectedPdu)
                                  << "the peer sent an unexpected A-ASSOCIATE-AC";
  QTest::newRow("A-RELEASE-RP") << DicomPdu::encodeReleaseRP() << int(DicomPdu::AbortInfo::UnexpectedPdu)
                                << "the peer sent an unexpected A-RELEASE-RP";
  QTest::newRow("unknown type") << QByteArray::fromHex("ff0000000000") << int(DicomPdu::AbortInfo::UnrecognizedPdu)
                                << "the peer sent a PDU of type 0xff";
  QTest::newRow("no value") << QByteArray::fromHex("040000000000") << int(DicomPdu::AbortInfo::InvalidPduParameter)
                            << "the peer sent data that cannot be read: the P-DATA-TF has no presentation data value";
  QTest::newRow("value beyond the PDU") << QByteArray::fromHex("040000000006" "000000090103")
                                        << int(DicomPdu::AbortInfo::InvalidPduParameter)
                                        << "the peer sent data that cannot be read: a presentation data value of the "
                                           "P-DATA-TF has a length of 9 bytes, with 2 bytes left";
  QTest::newRow("too long") << QByteArray::fromHex("040000100001") << int(DicomPdu::AbortInfo::InvalidPduParameter)
                            << "the peer sent a P-DATA-TF of 1048577 bytes, at most 1048576 bytes are read";
}

// what the acceptor may not send instead of the response to a request: the association
// is aborted
void TestDicomNetwork::invalidData()
{
  QFETCH(QByteArray, answer);
  QFETCH(int, reason);
  QFETCH(QString, error);

  ScriptedDevice device;
  script(device, "echo", 0, 2);
  device.acceptor(answer);
  device.requestor(abortPdu(2, static_cast<quint8>(reason)));

  CDicomAssociation association;
  configure(association, "echo");
  QVERIFY(association.request(&device));
  QVERIFY(association.send(CDicomMessage::echoRequest(1, 1)));
  CDicomMessage response;
  QVERIFY(association.receive(response) == false);
  QCOMPARE(association.error(), error);
  QVERIFY(response.command.isEmpty() && response.dataSet.isEmpty());
  QVERIFY(association.isEstablished() == false);
  QVERIFY(device.wasClosed());
  QVERIFY(device.isFinished());
  QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
}

// a peer that does not answer, and a connection that is lost: the association is
// aborted (which a lost connection does not carry any more) and closed
void TestDicomNetwork::noAnswer()
{
  for(int end=0; end < 2; end++) {
    const bool silent = (end == 1);
    const QString expected = silent ? QString("the peer did not answer within 0.1 s")
                                    : QString("the connection to the peer was lost (");

    // 0: no answer to the request of the association, 1: no response to a message,
    // 2: no confirmation of the release, 3: a PDU that does not arrive completely
    for(int stage=0; stage < 4; stage++) {
      ScriptedDevice device;
      device.setEnd(silent ? ScriptedDevice::Silent : ScriptedDevice::Lost);
      if(stage == 0)
        script(device, "echo", 0, 0);
      else if(stage == 1)
        script(device, "echo", 0, 2);
      else if(stage == 2)
        script(device, "echo", 0, 4);
      else {
        script(device, "echo", 0, 2);
        device.acceptor(pdu("echo", 3).left(40));
      }
      device.requestor(abortPdu(0, 0));

      // (a lost connection is told from a peer that does not answer by the time the
      // wait took: with a long timeout a slow machine cannot mix them up)
      CDicomAssociation association;
      configure(association, "echo");
      association.setTimeout(silent ? 100 : 60000);
      QElapsedTimer timer;
      timer.start();
      bool done = association.request(&device);
      if(stage > 0) {
        QVERIFY(done);
        QVERIFY(association.send(CDicomMessage::echoRequest(1, 1)));
        CDicomMessage response;
        done = association.receive(response);
        if(stage == 2) {
          QVERIFY(done);
          done = association.release();
        }
      }
      QVERIFY(done == false);
      const QString error = association.error();
      if(stage == 2)
        QVERIFY2(error.startsWith("the release of the association was not confirmed: " + expected), qPrintable(error));
      else
        QVERIFY2(error.startsWith(expected), qPrintable(error));
      // a wait that is over at once is no timeout
      if(silent)
        QVERIFY(timer.elapsed() >= 90);
      else
        QVERIFY(timer.elapsed() < 30000);
      QVERIFY(association.isEstablished() == false);
      QVERIFY(device.wasClosed());
      QVERIFY2(device.isFinished(), qPrintable(QString("stage %1").arg(stage)));
      QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
    }
  }
}

// the largest PDUs: what is sent fits the maximum length of the peer, and what is
// received may be longer than the maximum length announced, up to a limit
void TestDicomNetwork::maximumLength()
{
  QString error;
  DicomPdu::Associate ac;
  QVERIFY(DicomPdu::decodeAssociate(pdu("echo", 1), ac, error));

  struct Case { bool has; quint32 peer; int fragment; };
  const Case cases[] = { { true, 64, 58 },             // maximum length - 6
                         { true, 65, 58 },             // an even number of bytes
                         { true, 100000, 99994 },
                         { true, 0, 131066 },          // no limit: the limit of libmedio
                         { false, 0, 131066 },         // (no maximum length sub-item at all)
                         { true, 0xFFFFFFFFu, 131066 } };
  for(unsigned c=0; c < sizeof(cases) / sizeof(cases[0]); c++) {
    DicomPdu::Associate changed = ac;
    changed.hasMaxLength = cases[c].has;
    changed.maxLength = cases[c].peer;

    ScriptedDevice device;
    script(device, "echo", 0, 0);
    device.acceptor(DicomPdu::encodeAssociate(DicomPdu::AssociateAC, changed));
    device.requestorRest();

    CDicomAssociation association;
    configure(association, "echo");
    QVERIFY2(association.request(&device), qPrintable(association.error()));
    QCOMPARE(association.peerMaxLength(), cases[c].peer);

    // a message with a data set of 300002 bytes
    CDicomMessage message = CDicomMessage::echoRequest(1, 7);
    message.command.setUnsigned(DicomCommand::CommandDataSetType, DicomCommand::WithDataSet);
    message.dataSet.resize(300002);
    for(int i=0; i < message.dataSet.size(); i++)
      message.dataSet[i] = static_cast<char>(i * 7 + i / 251);
    QVERIFY2(association.send(message), qPrintable(association.error()));

    QByteArray command;
    QByteArray dataSet;
    int dataPdus = 0;
    foreach(const QByteArray& sent, device.captured()) {
      QList<DicomPdu::Value> values;
      QVERIFY2(DicomPdu::decodeData(sent, values, error), qPrintable(error));
      QCOMPARE(values.size(), 1);
      QCOMPARE(int(values[0].contextId), 1);
      QVERIFY(values[0].data.size() % 2 == 0);
      QVERIFY(values[0].data.size() <= cases[c].fragment);
      if(cases[c].has && cases[c].peer != 0)
        QVERIFY(static_cast<quint32>(sent.size() - DicomPdu::HeaderSize) <= cases[c].peer);
      if(values[0].command) {
        QVERIFY(dataSet.isEmpty());
        command.append(values[0].data);
      } else {
        // all fragments but the last one are as long as they can be
        QVERIFY(values[0].last || values[0].data.size() == cases[c].fragment);
        QCOMPARE(values[0].last, dataSet.size() + values[0].data.size() == message.dataSet.size());
        dataSet.append(values[0].data);
        dataPdus++;
      }
    }
    QCOMPARE(command.toHex(), message.encodeCommand().toHex());
    QVERIFY(dataSet == message.dataSet);
    QCOMPARE(dataPdus, (message.dataSet.size() + cases[c].fragment - 1) / cases[c].fragment);
    association.abort();
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }

  // The acceptor of the conversation answers the C-ECHO request with a PDU of 84 bytes.
  // A requestor that announced 64 bytes takes it all the same (with a warning).
  {
    ScriptedDevice device;
    device.requestorAny();
    script(device, "echo", 1);
    CDicomAssociation association;
    configure(association, "echo");
    association.setMaxLength(64);
    QVERIFY(association.request(&device));
    QVERIFY(association.send(CDicomMessage::echoRequest(1, 1)));
    CDicomMessage response;
    QVERIFY2(association.receive(response), qPrintable(association.error()));
    QCOMPARE(int(response.commandField()), int(DicomCommand::CEchoRSP));
    QVERIFY(association.release());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));

    DicomPdu::Associate rq;
    QVERIFY(DicomPdu::decodeAssociate(device.captured().first(), rq, error));
    QVERIFY(rq.hasMaxLength);
    QCOMPARE(rq.maxLength, quint32(64));
  }

  // A requestor that announced more than the limit of 1 MiB gets PDUs of that length,
  // and not longer ones. The data set of a message is put together from them.
  {
    const quint32 announced = 2 * 1048576;
    DicomPdu::Value value;
    value.contextId = 1;
    value.command = true;
    value.last = true;
    CDicomMessage with = CDicomMessage::echoRequest(1, 1);
    with.command.setUnsigned(DicomCommand::CommandDataSetType, DicomCommand::WithDataSet);
    value.data = with.encodeCommand();
    const QByteArray command = DicomPdu::encodeData(QList<DicomPdu::Value>() << value);
    value.command = false;
    value.last = false;
    value.data = QByteArray(static_cast<int>(announced) - DicomPdu::ValueHeaderSize, 'x');
    const QByteArray longest = DicomPdu::encodeData(QList<DicomPdu::Value>() << value);
    QCOMPARE(longest.size() - DicomPdu::HeaderSize, int(announced));
    value.last = true;
    value.data = QByteArray(10, 'y');
    const QByteArray last = DicomPdu::encodeData(QList<DicomPdu::Value>() << value);

    ScriptedDevice device;
    device.requestorAny();
    device.acceptor(pdu("echo", 1));
    device.acceptor(command);
    device.acceptor(longest);
    device.acceptor(last);
    // ... and one more message, whose data set comes in a PDU that is too long
    device.acceptor(command);
    device.acceptor(QByteArray::fromHex("040000200001"));
    device.requestor(abortPdu(2, DicomPdu::AbortInfo::InvalidPduParameter));

    CDicomAssociation association;
    configure(association, "echo");
    association.setMaxLength(announced);
    QVERIFY(association.request(&device));
    CDicomMessage message;
    QVERIFY2(association.receive(message), qPrintable(association.error()));
    QCOMPARE(message.dataSet.size(), int(announced) - DicomPdu::ValueHeaderSize + 10);
    QVERIFY(message.dataSet.startsWith("xxxx") && message.dataSet.endsWith("xyyyyyyyyyy"));
    QVERIFY(association.receive(message) == false);
    QCOMPARE(association.error(), QString("the peer sent a P-DATA-TF of 2097153 bytes, at most 2097152 bytes are read"));
    QVERIFY(message.dataSet.isEmpty());
    QVERIFY(device.isFinished());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }
}

// what cannot be done with an association that is not, or no more, established
void TestDicomNetwork::notEstablished()
{
  CDicomMessage message;
  {
    CDicomAssociation association;
    configure(association, "echo");
    QVERIFY(association.send(CDicomMessage::echoRequest(1, 1)) == false);
    QCOMPARE(association.error(), QString("the association is not established"));
    QVERIFY(association.receive(message) == false);
    QCOMPARE(association.error(), QString("the association is not established"));
    QVERIFY(association.release() == false);
    QCOMPARE(association.error(), QString("the association is not established"));
    association.abort();

    // no connection
    QVERIFY(association.request(NULL) == false);
    QCOMPARE(association.error(), QString("there is no connection to the peer"));
    ScriptedDevice closed;
    closed.close();
    QVERIFY(association.request(&closed) == false);
    QCOMPARE(association.error(), QString("there is no connection to the peer"));
    QBuffer readOnly;
    readOnly.open(QIODevice::ReadOnly);
    QVERIFY(association.request(&readOnly) == false);
    QCOMPARE(association.error(), QString("there is no connection to the peer"));
  }
  // AE titles that cannot be, and no presentation context: nothing is sent
  {
    ScriptedDevice device;
    CDicomAssociation association;
    association.setCalledAETitle("ACCEPTOR");
    QVERIFY(association.request(&device) == false);
    QCOMPARE(association.error(), QString("'' cannot be the AE title of the requestor: it is empty"));
    association.setCallingAETitle("REQUESTOR");
    association.setCalledAETitle("SEVENTEEN-LETTERS");
    QVERIFY(association.request(&device) == false);
    QCOMPARE(association.error(), QString("'SEVENTEEN-LETTERS' cannot be the AE title of the peer: it has 17 characters, "
                                          "at most 16 are possible"));
    association.setCalledAETitle("ACCEPTOR");
    QVERIFY(association.request(&device) == false);
    QCOMPARE(association.error(), QString("no presentation context is proposed"));
    QVERIFY(device.wasClosed() == false);
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));

    // a UID that cannot be encoded
    QCOMPARE(int(association.addContext(QByteArray(65, '1'), QList<QByteArray>() << "1.2.840.10008.1.2")), 1);
    QVERIFY(association.request(&device) == false);
    QVERIFY2(association.error().startsWith("the association cannot be requested"), qPrintable(association.error()));
    QVERIFY(device.wasClosed());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }
  // an association is requested once; messages need a command and a data set that fits it
  {
    ScriptedDevice device;
    script(device, "echo", 0, 1);
    device.requestor(abortPdu(0, 0));
    {
      CDicomAssociation association;
      configure(association, "echo");
      QVERIFY(association.request(&device));
      QVERIFY(association.request(&device) == false);
      QCOMPARE(association.error(), QString("the association was requested before"));
      QCOMPARE(int(association.addContext("1.2.840.10008.1.1", QList<QByteArray>() << "1.2.840.10008.1.2")), 0);
      QVERIFY(association.isEstablished());

      CDicomMessage empty;
      empty.contextId = 1;
      QVERIFY(association.send(empty) == false);
      QCOMPARE(association.error(), QString("the message has no command"));
      CDicomMessage echo = CDicomMessage::echoRequest(1, 1);
      echo.dataSet = QByteArray(4, '\0');
      QVERIFY(association.send(echo) == false);
      QCOMPARE(association.error(), QString("the Command Data Set Type of the message does not fit its data set"));
      echo = CDicomMessage::echoRequest(3, 1);
      QVERIFY(association.send(echo) == false);
      QCOMPARE(association.error(), QString("the message has no accepted presentation context (ID 3)"));
      QVERIFY(association.isEstablished());
      QVERIFY(device.wasClosed() == false);
      // (the association is aborted when it is deleted)
    }
    QVERIFY(device.wasClosed());
    QVERIFY(device.isFinished());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }
}

//---------------------------------------------------------------------------------------------
// nodes and the client

void TestDicomNetwork::nodes()
{
  CDicomNode empty;
  QVERIFY(empty.aeTitle().isEmpty() && empty.host().isEmpty());
  QCOMPARE(int(empty.port()), 104);
  QString error;
  QVERIFY(empty.isValid(&error) == false);
  QCOMPARE(error, QString("'' cannot be an AE title: it is empty"));

  CDicomNode node(" PACS ", " pacs.example.org ");
  QCOMPARE(node.aeTitle(), QString("PACS"));
  QCOMPARE(node.host(), QString("pacs.example.org"));
  QCOMPARE(int(node.port()), int(CDicomNode::DefaultPort));
  QVERIFY(node.isValid(&error));
  QCOMPARE(node.toString(), QString("PACS@pacs.example.org:104"));

  node.setPort(11112);
  node.setHost("2001:db8::1");
  QCOMPARE(node.toString(), QString("PACS@[2001:db8::1]:11112"));
  node.setHost("192.0.2.7");
  QCOMPARE(node.toString(), QString("PACS@192.0.2.7:11112"));

  // copies are nodes of their own
  CDicomNode copy(node);
  CDicomNode assigned;
  assigned = node;
  node.setAETitle("OTHER");
  node.setPort(1);
  QCOMPARE(copy.toString(), QString("PACS@192.0.2.7:11112"));
  QCOMPARE(assigned.toString(), QString("PACS@192.0.2.7:11112"));
  QCOMPARE(node.toString(), QString("OTHER@192.0.2.7:1"));
  assigned = assigned;
  QCOMPARE(assigned.aeTitle(), QString("PACS"));

  // what makes a node not valid
  node.setHost("");
  QVERIFY(node.isValid(&error) == false);
  QCOMPARE(error, QString("the node has no host"));
  node.setHost("host");
  node.setPort(0);
  QVERIFY(node.isValid(&error) == false);
  QCOMPARE(error, QString("the node has no port"));
  node.setPort(104);
  node.setAETitle("A\\B");
  QVERIFY(node.isValid(&error) == false);
  QCOMPARE(error, QString("'A\\B' cannot be an AE title: it has a character that is not allowed (position 2)"));
  QVERIFY(node.isValid() == false);
  node.setAETitle("SEVENTEEN-LETTERS");
  QVERIFY(node.isValid() == false);
  node.setAETitle("SIXTEEN-LETTERS!");
  QVERIFY(node.isValid());

  QVERIFY(CDicomNode::isValidAETitle("PACS"));
  QVERIFY(CDicomNode::isValidAETitle("", &error) == false);
  QCOMPARE(error, QString("it is empty"));
}

void TestDicomNetwork::client()
{
  CDicomClient client;
  QCOMPARE(client.aeTitle(), QString("LIBMEDIO"));
  QCOMPARE(client.timeout(), 30000);
  QCOMPARE(client.timeout(), int(CDicomClient::DefaultTimeout));
  QVERIFY(client.error().isEmpty());

  client.setAETitle(" ME ");
  QCOMPARE(client.aeTitle(), QString("ME"));
  client.setTimeout(1500);
  QCOMPARE(client.timeout(), 1500);
  client.setTimeout(0);
  QCOMPARE(client.timeout(), 30000);
  client.setTimeout(-5);
  QCOMPARE(client.timeout(), 30000);

  CDicomClient named("WORKSTATION");
  QCOMPARE(named.aeTitle(), QString("WORKSTATION"));

  // a client or a node that is not valid: nothing is connected
  CDicomClient invalid("A\\B");
  QVERIFY(invalid.echo(CDicomNode("PACS", "127.0.0.1", 104)) == false);
  QCOMPARE(invalid.error(), QString("'A\\B' cannot be the AE title of the client: it has a character that is not "
                                    "allowed (position 2)"));
  QVERIFY(named.echo(CDicomNode("", "127.0.0.1", 104)) == false);
  QCOMPARE(named.error(), QString("'' cannot be an AE title: it is empty"));
  QVERIFY(named.echo(CDicomNode("PACS", "", 104)) == false);
  QCOMPARE(named.error(), QString("the node has no host"));
  QVERIFY(named.echo(CDicomNode("PACS", "127.0.0.1", 0)) == false);
  QCOMPARE(named.error(), QString("the node has no port"));
}

void TestDicomNetwork::clientEcho_data()
{
  QTest::addColumn<QString>("host");
  QTest::addColumn<int>("chunk");

  QTest::newRow("address") << "127.0.0.1" << 1000000;
  QTest::newRow("in pieces") << "127.0.0.1" << 3;
  QTest::newRow("name") << "localhost" << 1000000;
}

// C-ECHO with an acceptor that answers as the one of pynetdicom did
void TestDicomNetwork::clientEcho()
{
#ifndef MEDIO_HAVE_NETWORK
  QSKIP("built without network support");
#else
  QFETCH(QString, host);
  QFETCH(int, chunk);

  Peer peer;
  peer.setChunkSize(chunk);
  peer.expect(DicomPdu::AssociateRQ);
  peer.answer(pdu("echo", 1));
  peer.expect(DicomPdu::DataTF);
  peer.answer(pdu("echo", 3));
  peer.expect(DicomPdu::ReleaseRQ);
  peer.answer(pdu("echo", 5));
  const quint16 port = peer.listen();
  QVERIFY2(port != 0, qPrintable(peer.problems().join("\n")));

  CDicomClient client("REQUESTOR");
  QVERIFY2(client.echo(CDicomNode("ACCEPTOR", host, port)), qPrintable(client.error()));
  QVERIFY(client.error().isEmpty());
  QVERIFY(peer.wait(30000));
  QVERIFY2(peer.problems().isEmpty(), qPrintable(peer.problems().join("\n")));

  // what the client sent: the A-ASSOCIATE-RQ of the conversation, with the
  // implementation of libmedio; the C-ECHO request and the release as they are
  const QList<QByteArray> received = peer.received();
  QCOMPARE(received.size(), 3);
  QString error;
  DicomPdu::Associate expected;
  QVERIFY(DicomPdu::decodeAssociate(pdu("echo", 0), expected, error));
  expected.implementationClassUID = CDicomInstance::implementationClassUID();
  expected.implementationVersionName = CDicomInstance::implementationVersionName();
  QCOMPARE(received[0].toHex(), DicomPdu::encodeAssociate(DicomPdu::AssociateRQ, expected).toHex());
  QCOMPARE(received[1].toHex(), pdu("echo", 2).toHex());
  QCOMPARE(received[2].toHex(), pdu("echo", 4).toHex());
#endif
}

void TestDicomNetwork::clientFailures()
{
#ifndef MEDIO_HAVE_NETWORK
  QSKIP("built without network support");
#else
  // nothing listens at the port
  {
    quint16 port = 0;
    {
      QTcpServer server;
      QVERIFY(server.listen(QHostAddress::LocalHost, 0));
      port = server.serverPort();
    }
    CDicomClient client("REQUESTOR");
    QVERIFY(client.echo(CDicomNode("ACCEPTOR", "127.0.0.1", port)) == false);
    QVERIFY2(client.error().startsWith(QString("ACCEPTOR@127.0.0.1:%1: cannot connect: ").arg(port)), qPrintable(client.error()));
  }
  // the association is rejected
  {
    Peer peer;
    peer.expect(DicomPdu::AssociateRQ);
    peer.answer(pdu("rejected-called", 1));
    const quint16 port = peer.listen();
    QVERIFY(port != 0);
    CDicomClient client("REQUESTOR");
    QVERIFY(client.echo(CDicomNode("UNKNOWN", "127.0.0.1", port)) == false);
    QCOMPARE(client.error(), QString("UNKNOWN@127.0.0.1:%1: the association was rejected permanently: "
                                     "called AE title not recognized").arg(port));
    QVERIFY(peer.wait(30000));
    QVERIFY2(peer.problems().isEmpty(), qPrintable(peer.problems().join("\n")));
    QCOMPARE(peer.received().size(), 1);
  }
  // the Verification SOP class is not accepted: the association is released
  {
    Peer peer;
    peer.expect(DicomPdu::AssociateRQ);
    peer.answer(pdu("no-verification", 1));
    peer.expect(DicomPdu::ReleaseRQ);
    peer.answer(DicomPdu::encodeReleaseRP());
    const quint16 port = peer.listen();
    QVERIFY(port != 0);
    CDicomClient client("REQUESTOR");
    QVERIFY(client.echo(CDicomNode("ACCEPTOR", "127.0.0.1", port)) == false);
    QCOMPARE(client.error(), QString("ACCEPTOR@127.0.0.1:%1: the node does not accept the Verification SOP class "
                                     "(abstract syntax not supported)").arg(port));
    QVERIFY(peer.wait(30000));
    QVERIFY2(peer.problems().isEmpty(), qPrintable(peer.problems().join("\n")));
    QCOMPARE(peer.received().size(), 2);
  }
  // a response with another status than success: the association is released
  {
    Peer peer;
    peer.expect(DicomPdu::AssociateRQ);
    peer.answer(pdu("echo-refused", 1));
    peer.expect(DicomPdu::DataTF);
    peer.answer(pdu("echo-refused", 3));
    peer.expect(DicomPdu::ReleaseRQ);
    peer.answer(pdu("echo-refused", 5));
    const quint16 port = peer.listen();
    QVERIFY(port != 0);
    CDicomClient client("REQUESTOR");
    QVERIFY(client.echo(CDicomNode("ACCEPTOR", "127.0.0.1", port)) == false);
    QCOMPARE(client.error(), QString("ACCEPTOR@127.0.0.1:%1: the node answered the C-ECHO request with the status "
                                     "refused: SOP class not supported (0x0122)").arg(port));
    QVERIFY(peer.wait(30000));
    QVERIFY2(peer.problems().isEmpty(), qPrintable(peer.problems().join("\n")));
    QCOMPARE(peer.received().size(), 3);
  }
  // the node aborts the association
  {
    Peer peer;
    peer.expect(DicomPdu::AssociateRQ);
    peer.answer(pdu("echo-aborted", 1));
    peer.expect(DicomPdu::DataTF);
    peer.answer(pdu("echo-aborted", 3));
    const quint16 port = peer.listen();
    QVERIFY(port != 0);
    CDicomClient client("REQUESTOR");
    QVERIFY(client.echo(CDicomNode("ACCEPTOR", "127.0.0.1", port)) == false);
    QCOMPARE(client.error(), QString("ACCEPTOR@127.0.0.1:%1: the association was aborted by the service user").arg(port));
    QVERIFY(peer.wait(30000));
    QVERIFY2(peer.problems().isEmpty(), qPrintable(peer.problems().join("\n")));
  }
  // The response to another request: the second request of a client has the message ID
  // 2, the response of the conversation answers the message 1. The association is aborted.
  {
    CDicomClient client("REQUESTOR");
    for(int i=0; i < 2; i++) {
      Peer peer;
      peer.expect(DicomPdu::AssociateRQ);
      peer.answer(pdu("echo", 1));
      peer.expect(DicomPdu::DataTF);
      peer.answer(pdu("echo", 3));
      if(i == 0) {
        peer.expect(DicomPdu::ReleaseRQ);
        peer.answer(pdu("echo", 5));
      }
      const quint16 port = peer.listen();
      QVERIFY(port != 0);
      const bool result = client.echo(CDicomNode("ACCEPTOR", "127.0.0.1", port));
      QVERIFY(peer.wait(30000));
      QVERIFY2(peer.problems().isEmpty(), qPrintable(peer.problems().join("\n")));
      if(i == 0) {
        QVERIFY2(result, qPrintable(client.error()));
        QVERIFY(client.error().isEmpty());
      } else {
        QVERIFY(result == false);
        QCOMPARE(client.error(), QString("ACCEPTOR@127.0.0.1:%1: the node answered the C-ECHO request with another "
                                         "message (Command Field 0x8030)").arg(port));
        QCOMPARE(peer.received().size(), 3);
        QCOMPARE(peer.received().last().toHex(), abortPdu(0, 0).toHex());
      }
    }
  }
  // the node closes the connection as soon as it is made
  {
    Peer peer;
    peer.closeAtOnce();
    const quint16 port = peer.listen();
    QVERIFY(port != 0);
    CDicomClient client("REQUESTOR");
    QVERIFY(client.echo(CDicomNode("ACCEPTOR", "127.0.0.1", port)) == false);
    const QString error = client.error();
    QVERIFY2(error.contains("the connection to the peer was lost") || error.contains("cannot send to the peer") ||
             error.contains("cannot read from the peer"), qPrintable(error));
    QVERIFY(peer.wait(30000));
  }
#endif
}

// a node that accepts the connection and does not answer: the client gives up after
// its timeout and aborts
void TestDicomNetwork::clientTimeout()
{
#ifndef MEDIO_HAVE_NETWORK
  QSKIP("built without network support");
#else
  Peer peer;
  peer.expect(DicomPdu::AssociateRQ);
  const quint16 port = peer.listen();
  QVERIFY(port != 0);

  CDicomClient client("REQUESTOR");
  client.setTimeout(300);
  QElapsedTimer timer;
  timer.start();
  QVERIFY(client.echo(CDicomNode("ACCEPTOR", "127.0.0.1", port)) == false);
  QVERIFY(timer.elapsed() >= 250);
  QCOMPARE(client.error(), QString("ACCEPTOR@127.0.0.1:%1: the peer did not answer within 0.3 s").arg(port));
  QVERIFY(peer.wait(30000));
  QVERIFY2(peer.problems().isEmpty(), qPrintable(peer.problems().join("\n")));
  QCOMPARE(peer.received().size(), 2);
  QCOMPARE(peer.received().last().toHex(), abortPdu(0, 0).toHex());
#endif
}

// a build without network support has the classes, and says what it lacks
void TestDicomNetwork::clientWithoutSupport()
{
#ifdef MEDIO_HAVE_NETWORK
  QVERIFY(CDicomClient::hasSupport());
#else
  QVERIFY(CDicomClient::hasSupport() == false);
  CDicomClient client;
  QVERIFY(client.echo(CDicomNode("PACS", "127.0.0.1", 104)) == false);
  QCOMPARE(client.error(), QString("this build of libmedio has no network support"));
#endif
}

QTEST_GUILESS_MAIN(TestDicomNetwork)
#include "testDicomNetwork.moc"
