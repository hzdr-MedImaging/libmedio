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


//! @file testDicomServer.cpp
//! @brief tests of the acceptor of the DICOM network protocol: the acceptor of an
//!        association (CDicomAssociation), the provider of the Storage and Verification
//!        services (CDicomStorageProvider) and the server (CDicomServer)
//!
//! The expected values are those of network/conversations.json (see
//! testDicomNetwork.cpp and network/generate_fixtures.py): here libmedio plays the
//! acceptor of the conversations of pynetdicom. It has to answer the PDUs of their
//! requestor with the PDUs their acceptor sent, where it decides as that acceptor
//! did, and to store what the requestor sent: the files it makes hold the data sets
//! pynetdicom sent, under the UIDs pydicom reads from the files that were sent. The
//! server is tested over the loopback interface with the client of libmedio, which is
//! tested against pynetdicom itself. Nothing leaves the machine.

#include <QtTest>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtEndian>

#ifdef MEDIO_HAVE_NETWORK
#include <QTcpServer>
#include <QThread>
#endif

#include "CDicomAssociation.h"
#include "CDicomClient.h"
#include "CDicomInstance.h"
#include "CDicomMessage.h"
#include "CDicomNode.h"
#include "CDicomPdu.h"
#include "CDicomServer.h"
#include "CDicomStorageProvider.h"
#include "CMedIOData.h"
#include "CMedIODataFactory.h"

#include "DicomScript.h"

namespace {

QByteArray abortPdu(quint8 source, quint8 reason)
{
  DicomPdu::AbortInfo info;
  info.source = source;
  info.reason = reason;
  return DicomPdu::encodeAbort(info);
}

// the files of a directory and of its sub directories, relative to it, sorted
QStringList filesIn(const QString& directory, const QString& prefix = QString())
{
  QStringList files;
  const QDir dir(directory);
  foreach(const QString& name, dir.entryList(QDir::Files | QDir::Hidden | QDir::System, QDir::Name))
    files.append(prefix + name);
  foreach(const QString& name, dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden, QDir::Name))
    files.append(filesIn(dir.filePath(name), prefix + name + "/"));
  return files;
}

#ifdef MEDIO_HAVE_NETWORK
// a client of libmedio in a thread, which verifies a node or sends files to it
class Sender : public QThread
{
  public:
    Sender(const QString& aeTitle, const CDicomNode& node, const QString& path = QString())
      : result(false), m_aeTitle(aeTitle), m_node(node), m_path(path) { }
    ~Sender() { wait(); }

    bool result;
    QString error;
    QStringList sent;

  protected:
    void run()
    {
      CDicomClient client(m_aeTitle);
      client.setTimeout(20000);
      result = m_path.isEmpty() ? client.echo(m_node) : client.send(m_node, m_path);
      error = client.error();
      sent = client.sentFiles();
    }

  private:
    QString m_aeTitle;
    CDicomNode m_node;
    QString m_path;
};
#endif

} // namespace

class TestDicomServer : public QObject
{
  Q_OBJECT

  private slots:
    void initTestCase();

    void policies();
    void responses();
    void fileHeaders();

    // the acceptor of an association
    void acceptorAssociation_data();
    void acceptorAssociation();
    void requestsNotAccepted_data();
    void requestsNotAccepted();
    void noRequest();
    void contextAnswers();
    void acceptorRelease();

    // the provider of the services
    void providerConversations_data();
    void providerConversations();
    void providerRejections();
    void providerWithoutDirectory();
    void storeStatuses_data();
    void storeStatuses();
    void storedAgain();
    void brokenTransfers();
    void otherMessages();

    // the server
    void server();
    void serverReceives();
    void serverRestrictions();
    void serverWithoutSupport();

  private:
    QJsonArray conversation(const QString& name) const;
    QByteArray pdu(const QString& name, int index) const;
    QJsonObject fields(const QString& name, int index) const;
    static QByteArray fileContent(const QString& fileName);
    static QString dataFile(const QString& name);
    static QByteArray dataSetOf(const QString& fileName);
    // the PDUs of a conversation for its acceptor: those of the requestor come in, those
    // of the acceptor have to go out (anyAnswers: whatever goes out is taken)
    void script(ScriptedDevice& device, const QString& name, int first = 0, int last = -1, bool anyAnswers = false) const;
    // the data sets the requestor of a conversation sent, in their order
    QList<QByteArray> sentDataSets(const QString& name) const;
    // a provider that names itself as the acceptor of the conversations did
    void configure(CDicomStorageProvider& provider) const;
    // the P-DATA-TF PDUs of a message: its command set and its data set
    static QList<QByteArray> messagePdus(const CDicomMessage& message);
    // the status of the response in a P-DATA-TF PDU, -1 if it is none
    static int statusOf(const QByteArray& pdu, int* messageId = NULL, int* commandField = NULL);

    QJsonObject m_conversations;
    QJsonObject m_storedFiles;
    QJsonObject m_instances;
};

void TestDicomServer::initTestCase()
{
  const QJsonObject all = QJsonDocument::fromJson(fileContent(QString(MEDIO_DICOM_NETWORK_DIR) + "/conversations.json")).object();
  m_conversations = all.value("conversations").toObject();
  m_storedFiles = all.value("stored_files").toObject();
  m_instances = all.value("instances").toObject();
  QCOMPARE(m_conversations.size(), 26);
  QCOMPARE(m_instances.size(), 23);
}

QJsonArray TestDicomServer::conversation(const QString& name) const
{
  return m_conversations.value(name).toArray();
}

QByteArray TestDicomServer::pdu(const QString& name, int index) const
{
  return QByteArray::fromHex(conversation(name).at(index).toObject().value("hex").toString().toLatin1());
}

QJsonObject TestDicomServer::fields(const QString& name, int index) const
{
  return conversation(name).at(index).toObject().value("fields").toObject();
}

QByteArray TestDicomServer::fileContent(const QString& fileName)
{
  QFile file(fileName);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QString TestDicomServer::dataFile(const QString& name)
{
  return QString(MEDIO_DICOM_FIXTURE_DIR) + "/" + name;
}

// the data set of a DICOM file with file meta information, as it is in the file
QByteArray TestDicomServer::dataSetOf(const QString& fileName)
{
  const QByteArray bytes = fileContent(fileName);
  if(bytes.mid(128, 4) != "DICM")
    return QByteArray();
  // (the length of the file meta information is the value of its first element)
  const quint32 metaLength = qFromLittleEndian<quint32>(reinterpret_cast<const uchar*>(bytes.constData() + 140));
  return bytes.mid(144 + static_cast<int>(metaLength));
}

void TestDicomServer::script(ScriptedDevice& device, const QString& name, int first, int last, bool anyAnswers) const
{
  const QJsonArray pdus = conversation(name);
  if(last < 0)
    last = pdus.size() - 1;
  for(int i=first; i <= last; i++) {
    if(pdus.at(i).toObject().value("from").toString() == "requestor")
      device.incoming(pdu(name, i));
    else if(anyAnswers)
      device.outgoingAny();
    else
      device.outgoing(pdu(name, i));
  }
}

QList<QByteArray> TestDicomServer::sentDataSets(const QString& name) const
{
  QList<QByteArray> dataSets;
  QByteArray current;
  const QJsonArray pdus = conversation(name);
  for(int i=0; i < pdus.size(); i++) {
    const QJsonObject object = pdus.at(i).toObject();
    if(object.value("type").toString() != "P-DATA-TF" || object.value("from").toString() != "requestor")
      continue;
    QString error;
    QList<DicomPdu::Value> values;
    if(DicomPdu::decodeData(pdu(name, i), values, error) == false)
      continue;
    foreach(const DicomPdu::Value& value, values) {
      if(value.command)
        continue;
      current.append(value.data);
      if(value.last) {
        dataSets.append(current);
        current.clear();
      }
    }
  }
  return dataSets;
}

void TestDicomServer::configure(CDicomStorageProvider& provider) const
{
  const QJsonObject ac = fields("echo", 1);
  provider.setAETitle("ACCEPTOR");
  provider.setImplementation(ac.value("implementation_class_uid").toString().toLatin1(),
                             ac.value("implementation_version_name").toString().toLatin1());
}

QList<QByteArray> TestDicomServer::messagePdus(const CDicomMessage& message)
{
  QList<QByteArray> pdus;
  DicomPdu::Value value;
  value.contextId = message.contextId;
  value.command = true;
  value.last = true;
  value.data = message.encodeCommand();
  pdus.append(DicomPdu::encodeData(QList<DicomPdu::Value>() << value));
  if(message.hasDataSet()) {
    value.command = false;
    value.data = message.dataSet;
    pdus.append(DicomPdu::encodeData(QList<DicomPdu::Value>() << value));
  }
  return pdus;
}

int TestDicomServer::statusOf(const QByteArray& bytes, int* messageId, int* commandField)
{
  QString error;
  QList<DicomPdu::Value> values;
  CDicomMessage message;
  quint16 status = 0;
  quint16 id = 0;
  if(DicomPdu::decodeData(bytes, values, error) == false || values.size() != 1 || values[0].command == false ||
     values[0].last == false || message.decodeCommand(values[0].data, error) == false ||
     message.number(DicomCommand::Status, status) == false)
    return -1;
  message.number(DicomCommand::MessageIDBeingRespondedTo, id);
  if(messageId != NULL)
    *messageId = id;
  if(commandField != NULL)
    *commandField = message.commandField();
  return status;
}

//---------------------------------------------------------------------------------------------

// what a provider accepts
void TestDicomServer::policies()
{
  // the storage SOP classes of the standard
  QVERIFY(CDicomStorageProvider::isStorageClass("1.2.840.10008.5.1.4.1.1.128"));       // PET Image
  QVERIFY(CDicomStorageProvider::isStorageClass("1.2.840.10008.5.1.4.1.1.2"));         // CT Image
  QVERIFY(CDicomStorageProvider::isStorageClass("1.2.840.10008.5.1.4.1.1.4.1"));       // Enhanced MR Image
  QVERIFY(CDicomStorageProvider::isStorageClass("1.2.840.10008.5.1.4.1.1.481.2"));     // RT Dose
  QVERIFY(CDicomStorageProvider::isStorageClass("1.2.840.10008.5.1.4.1.1.88.11"));     // Basic Text SR
  QVERIFY(CDicomStorageProvider::isStorageClass("1.2.840.10008.1.1") == false);        // Verification
  QVERIFY(CDicomStorageProvider::isStorageClass("1.2.840.10008.5.1.4.1.2.2.1") == false);   // Study Root Query/Retrieve - FIND
  QVERIFY(CDicomStorageProvider::isStorageClass("1.2.840.10008.5.1.4.31") == false);   // Modality Worklist - FIND
  QVERIFY(CDicomStorageProvider::isStorageClass("1.2.840.10008.1.20.1") == false);     // Storage Commitment Push Model
  QVERIFY(CDicomStorageProvider::isStorageClass("1.2.840.10008.5.1.4.1.1.") == false);
  QVERIFY(CDicomStorageProvider::isStorageClass("1.2.840.10008.5.1.4.1.1") == false);
  QVERIFY(CDicomStorageProvider::isStorageClass("1.2.840.10008.5.1.4.1.1.x") == false);
  QVERIFY(CDicomStorageProvider::isStorageClass("") == false);
  QVERIFY(CDicomStorageProvider::isStorageClass("1.3.12.2.1107.5.9.1") == false);      // a private SOP class

  // the transfer syntaxes libmedio reads
  QVERIFY(CDicomStorageProvider::isAcceptedSyntax("1.2.840.10008.1.2"));
  QVERIFY(CDicomStorageProvider::isAcceptedSyntax("1.2.840.10008.1.2.1"));
  QVERIFY(CDicomStorageProvider::isAcceptedSyntax("1.2.840.10008.1.2.2"));
  QVERIFY(CDicomStorageProvider::isAcceptedSyntax("1.2.840.10008.1.2.1.99"));
  QVERIFY(CDicomStorageProvider::isAcceptedSyntax("1.2.840.10008.1.2.5"));              // RLE Lossless
  QVERIFY(CDicomStorageProvider::isAcceptedSyntax("1.2.840.10008.1.2.4.57"));           // JPEG Lossless
  QVERIFY(CDicomStorageProvider::isAcceptedSyntax("1.2.840.10008.1.2.4.70"));
  QVERIFY(CDicomStorageProvider::isAcceptedSyntax("1.2.840.10008.1.2.4.90") == false);  // JPEG 2000
  QVERIFY(CDicomStorageProvider::isAcceptedSyntax("1.2.840.10008.1.2.4.50") == false);  // JPEG Baseline
  QVERIFY(CDicomStorageProvider::isAcceptedSyntax("1.2.3") == false);
  QVERIFY(CDicomStorageProvider::isAcceptedSyntax("") == false);

  // the first one proposed that is read
  typedef QList<QByteArray> Syntaxes;
  QCOMPARE(CDicomStorageProvider::chooseSyntax(Syntaxes() << "1.2.840.10008.1.2.1" << "1.2.840.10008.1.2"), QByteArray("1.2.840.10008.1.2.1"));
  QCOMPARE(CDicomStorageProvider::chooseSyntax(Syntaxes() << "1.2.840.10008.1.2" << "1.2.840.10008.1.2.1"), QByteArray("1.2.840.10008.1.2"));
  QCOMPARE(CDicomStorageProvider::chooseSyntax(Syntaxes() << "1.2.840.10008.1.2.4.90" << "1.2.840.10008.1.2.5" << "1.2.840.10008.1.2"),
           QByteArray("1.2.840.10008.1.2.5"));
  QCOMPARE(CDicomStorageProvider::chooseSyntax(Syntaxes() << "1.2.840.10008.1.2.4.90"), QByteArray());
  QCOMPARE(CDicomStorageProvider::chooseSyntax(Syntaxes()), QByteArray());

  // UIDs that are names of files and directories: nothing but digits and dots
  QVERIFY(CDicomStorageProvider::isValidUID("1.2.826.0.1.3680043.8.498.1"));
  QVERIFY(CDicomStorageProvider::isValidUID("2"));
  QVERIFY(CDicomStorageProvider::isValidUID(QByteArray(64, '1')));
  QVERIFY(CDicomStorageProvider::isValidUID(QByteArray(65, '1')) == false);
  const char* const invalid[] = { "", ".", "..", "1..2", ".1", "1.", "../1", "1/2", "1\\2", "1.2 ", " 1.2", "1.2\n", "1.a", "~", "C:" };
  for(unsigned i=0; i < sizeof(invalid) / sizeof(invalid[0]); i++)
    QVERIFY2(CDicomStorageProvider::isValidUID(invalid[i]) == false, invalid[i]);
  QVERIFY(CDicomStorageProvider::isValidUID(QByteArray("1.2\0", 4)) == false);
}

// the responses are those pynetdicom sent
void TestDicomServer::responses()
{
  QString error;
  QList<DicomPdu::Value> values;

  // C-ECHO: success, and the status "refused: SOP class not supported"
  QVERIFY(DicomPdu::decodeData(pdu("echo", 3), values, error));
  QCOMPARE(CDicomMessage::echoResponse(1, 1, 0x0000).encodeCommand().toHex(), values[0].data.toHex());
  QVERIFY(DicomPdu::decodeData(pdu("echo-refused", 3), values, error));
  QCOMPARE(CDicomMessage::echoResponse(1, 1, 0x0122).encodeCommand().toHex(), values[0].data.toHex());

  // C-STORE: the four responses of a conversation, with their presentation contexts,
  // message IDs and statuses
  const QStringList files = m_storedFiles.value("store-series").toVariant().toStringList();
  const quint8 contexts[] = { 1, 3, 5, 5 };
  const quint16 statuses[] = { 0x0000, 0xB000, 0xB007, 0xA700 };
  int response = 0;
  const QJsonArray pdus = conversation("store-series");
  for(int i=0; i < pdus.size(); i++) {
    const QJsonObject object = pdus.at(i).toObject();
    if(object.value("type").toString() != "P-DATA-TF" || object.value("from").toString() != "acceptor")
      continue;
    QVERIFY(DicomPdu::decodeData(pdu("store-series", i), values, error));
    const QJsonObject instance = m_instances.value(files[response]).toObject();
    const CDicomMessage message = CDicomMessage::storeResponse(contexts[response], static_cast<quint16>(response + 1),
                                                               instance.value("sop_class_uid").toString().toLatin1(),
                                                               instance.value("sop_instance_uid").toString().toLatin1(),
                                                               statuses[response]);
    QCOMPARE(int(values[0].contextId), int(message.contextId));
    QCOMPARE(message.encodeCommand().toHex(), values[0].data.toHex());
    QVERIFY(message.hasDataSet() == false);
    QCOMPARE(message.uid(DicomCommand::AffectedSOPInstanceUID), instance.value("sop_instance_uid").toString().toLatin1());
    response++;
  }
  QCOMPARE(response, 4);

  // the UIDs of a command set
  const CDicomMessage request = CDicomMessage::storeRequest(1, 1, "1.2.840.10008.5.1.4.1.1.128", "1.2.3");
  QCOMPARE(request.uid(DicomCommand::AffectedSOPClassUID), QByteArray("1.2.840.10008.5.1.4.1.1.128"));
  QCOMPARE(request.uid(DicomCommand::AffectedSOPInstanceUID), QByteArray("1.2.3"));
  QCOMPARE(request.uid(DicomCommand::Status), QByteArray());
}

// the bytes in front of the data set of a file that is received
void TestDicomServer::fileHeaders()
{
  const QByteArray header = CDicomInstance::fileHeader("1.2.840.10008.5.1.4.1.1.128", "1.2.826.0.1.3680043.8.498.1",
                                                       "1.2.840.10008.1.2.1", "REQUESTOR");
  QCOMPARE(header.left(128), QByteArray(128, '\0'));
  QCOMPARE(header.mid(128, 4), QByteArray("DICM"));
  // File Meta Information Group Length (0002,0000) UL: the bytes behind it
  QCOMPARE(header.mid(132, 8).toHex(), QByteArray("02000000554c0400"));
  QCOMPARE(int(qFromLittleEndian<quint32>(reinterpret_cast<const uchar*>(header.constData() + 140))), header.size() - 144);

  CDicomDataSet::DecodeOptions options;
  options.vr = CDicomDataSet::ExplicitVR;
  CDicomDataSet meta;
  QVERIFY(meta.decode(header.mid(132), options));
  QCOMPARE(meta.size(), 8);
  QCOMPARE(meta.find(DicomTag::FileMetaInformationVersion)->value.toHex(), QByteArray("0001"));
  QCOMPARE(meta.text(DicomTag::MediaStorageSOPClassUID), QString("1.2.840.10008.5.1.4.1.1.128"));
  QCOMPARE(meta.text(DicomTag::MediaStorageSOPInstanceUID), QString("1.2.826.0.1.3680043.8.498.1"));
  QCOMPARE(meta.text(DicomTag::TransferSyntaxUID), QString("1.2.840.10008.1.2.1"));
  QCOMPARE(meta.text(DicomTag::ImplementationClassUID), QString(CDicomInstance::implementationClassUID()));
  QCOMPARE(meta.text(DicomTag::ImplementationVersionName), QString(CDicomInstance::implementationVersionName()));
  QCOMPARE(meta.text(DicomTag::SourceApplicationEntityTitle), QString("REQUESTOR"));
  QCOMPARE(meta.find(DicomTag::SourceApplicationEntityTitle)->vr, QByteArray("AE"));

  // Without a source it is the header of the files libmedio writes: a file written
  // with these UIDs starts with it.
  const QByteArray plain = CDicomInstance::fileHeader("1.2.840.10008.5.1.4.1.1.128", "1.2.826.0.1.3680043.8.498.1",
                                                      "1.2.840.10008.1.2.1");
  QVERIFY(meta.decode(plain.mid(132), options) && meta.size() == 8);     // (the elements of the first one are kept)
  CDicomDataSet withoutSource;
  QVERIFY(withoutSource.decode(plain.mid(132), options));
  QCOMPARE(withoutSource.size(), 7);
  QVERIFY(withoutSource.contains(DicomTag::SourceApplicationEntityTitle) == false);

  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  CDicomInstance instance;
  QVERIFY(instance.read(dataFile("explicit-le.dcm")));
  QString error;
  QVERIFY2(CDicomInstance::write(directory.filePath("written.dcm"), instance.dataSet(), QByteArray(24, '\0'), error), qPrintable(error));
  QVERIFY(fileContent(directory.filePath("written.dcm")).startsWith(plain));
}

//---------------------------------------------------------------------------------------------
// the acceptor of an association

void TestDicomServer::acceptorAssociation_data()
{
  QTest::addColumn<int>("chunk");

  QTest::newRow("at once") << 1000000;
  QTest::newRow("5 bytes") << 5;
  QTest::newRow("1 byte") << 1;
}

// C-ECHO from the other side: libmedio reads what the requestor of pynetdicom sent and
// answers with the PDUs its acceptor sent
void TestDicomServer::acceptorAssociation()
{
  QFETCH(int, chunk);

  ScriptedDevice device;
  device.setChunkSize(chunk);
  script(device, "echo");

  const QJsonObject rq = fields("echo", 0);
  const QJsonObject ac = fields("echo", 1);
  CDicomAssociation association;
  association.setImplementation(ac.value("implementation_class_uid").toString().toLatin1(),
                                ac.value("implementation_version_name").toString().toLatin1());
  QVERIFY2(association.indicate(&device), qPrintable(association.error()));
  QVERIFY(association.isEstablished() == false);

  // the request
  QCOMPARE(QString(association.callingAETitle()), rq.value("calling_ae_title").toString());
  QCOMPARE(QString(association.calledAETitle()), rq.value("called_ae_title").toString());
  QCOMPARE(double(association.peerMaxLength()), rq.value("maximum_length").toDouble());
  QCOMPARE(QString(association.peerImplementationClassUID()), rq.value("implementation_class_uid").toString());
  QCOMPARE(QString(association.peerImplementationVersionName()), rq.value("implementation_version_name").toString());
  const QList<CDicomAssociation::Context> contexts = association.contexts();
  QCOMPARE(contexts.size(), 1);
  QCOMPARE(int(contexts[0].id), 1);
  QCOMPARE(contexts[0].abstractSyntax, QByteArray(DicomSopClass::Verification));
  QCOMPARE(contexts[0].transferSyntaxes, QList<QByteArray>() << "1.2.840.10008.1.2");
  QVERIFY(contexts[0].accepted == false);

  // nothing is exchanged before the request is answered
  CDicomMessage message;
  QVERIFY(association.receive(message) == false);
  QCOMPARE(association.error(), QString("the association is not established"));
  QVERIFY(association.release() == false);

  QVERIFY(association.acceptContext(1, "1.2.840.10008.1.2"));
  QVERIFY2(association.acknowledge(), qPrintable(association.error()));
  QVERIFY(association.isEstablished());
  QVERIFY(association.acknowledge() == false);
  QCOMPARE(association.error(), QString("there is no request of an association to answer"));
  QVERIFY(association.reject(1, 1, 1) == false);
  QVERIFY(association.acceptContext(1, "1.2.840.10008.1.2") == false);
  QVERIFY(association.isEstablished());

  QVERIFY2(association.receive(message), qPrintable(association.error()));
  QCOMPARE(int(message.commandField()), int(DicomCommand::CEchoRQ));
  QCOMPARE(int(message.contextId), 1);
  quint16 id = 0;
  QVERIFY(message.number(DicomCommand::MessageID, id));
  QVERIFY2(association.send(CDicomMessage::echoResponse(message.contextId, id, DicomCommand::StatusSuccess)),
           qPrintable(association.error()));

  // the requestor releases the association
  QVERIFY(association.wasReleased() == false);
  QVERIFY(association.receive(message) == false);
  QCOMPARE(association.error(), QString("the peer released the association"));
  QVERIFY(association.wasReleased());
  QVERIFY(association.isEstablished() == false);
  QVERIFY(device.wasClosed());
  QVERIFY(device.isFinished());
  QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
}

void TestDicomServer::requestsNotAccepted_data()
{
  QTest::addColumn<QByteArray>("request");
  QTest::addColumn<QByteArray>("answer");
  QTest::addColumn<QString>("error");

  QString problem;
  DicomPdu::Associate rq;
  DicomPdu::decodeAssociate(pdu("echo", 0), rq, problem);
  DicomPdu::Reject reject;

  // something else than the request of an association: aborted (AA-1)
  QTest::newRow("A-ASSOCIATE-AC") << pdu("echo", 1) << DicomPdu::encodeAbort(DicomPdu::AbortInfo())
                                  << "the peer sent A-ASSOCIATE-AC instead of the request of an association";
  QTest::newRow("P-DATA-TF") << pdu("echo", 2) << DicomPdu::encodeAbort(DicomPdu::AbortInfo())
                             << "the peer sent P-DATA-TF instead of the request of an association";
  QTest::newRow("A-RELEASE-RQ") << DicomPdu::encodeReleaseRQ() << DicomPdu::encodeAbort(DicomPdu::AbortInfo())
                                << "the peer sent A-RELEASE-RQ instead of the request of an association";
  QTest::newRow("unknown type") << QByteArray::fromHex("7f0000000000") << DicomPdu::encodeAbort(DicomPdu::AbortInfo())
                                << "the peer sent PDU of type 0x7f instead of the request of an association";

  // requests that are rejected (PS3.8 table 9-21)
  QTest::newRow("no items") << QByteArray::fromHex("010000000004" "00010000") << DicomPdu::encodeReject(reject)
                            << "the request of the peer cannot be read: the A-ASSOCIATE-RQ has only 10 bytes";
  DicomPdu::Associate changed = rq;
  changed.protocolVersion = 2;
  reject.source = 2;
  reject.reason = 2;      // protocol version not supported
  QTest::newRow("protocol version") << DicomPdu::encodeAssociate(DicomPdu::AssociateRQ, changed) << DicomPdu::encodeReject(reject)
                                    << "the peer does not use version 1 of the DICOM Upper Layer protocol (protocol version 0x0002)";
  changed = rq;
  changed.applicationContext = "1.2.3.4";
  reject.source = 1;
  reject.reason = 2;      // application context name not supported
  QTest::newRow("application context") << DicomPdu::encodeAssociate(DicomPdu::AssociateRQ, changed) << DicomPdu::encodeReject(reject)
                                       << "the peer requests the application context 1.2.3.4, which is not the one of DICOM";
  changed = rq;
  changed.maxLength = 63;
  reject.reason = 1;      // no reason given
  QTest::newRow("maximum length") << DicomPdu::encodeAssociate(DicomPdu::AssociateRQ, changed) << DicomPdu::encodeReject(reject)
                                  << "the peer receives PDUs of at most 63 bytes, which is too little";
}

// what an acceptor reads instead of a request it can answer
void TestDicomServer::requestsNotAccepted()
{
  QFETCH(QByteArray, request);
  QFETCH(QByteArray, answer);
  QFETCH(QString, error);

  ScriptedDevice device;
  device.incoming(request);
  device.outgoing(answer);

  CDicomAssociation association;
  QVERIFY(association.indicate(&device) == false);
  QCOMPARE(association.error(), error);
  QVERIFY(association.isEstablished() == false);
  QVERIFY(association.contexts().isEmpty());
  QVERIFY(device.wasClosed());
  QVERIFY(device.isFinished());
  QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  QVERIFY(association.acknowledge() == false);
}

// a connection without a request: it is closed without a word after the timeout (AA-2)
void TestDicomServer::noRequest()
{
  for(int c=0; c < 3; c++) {
    ScriptedDevice device;
    device.setEnd(c == 0 ? ScriptedDevice::Lost : ScriptedDevice::Silent);
    if(c == 2)
      device.incoming(pdu("echo", 0).left(100));     // a part of a request

    CDicomAssociation association;
    association.setTimeout(c == 0 ? 60000 : 100);
    QVERIFY(association.indicate(&device) == false);
    if(c == 0)
      QVERIFY2(association.error().startsWith("the connection to the peer was lost"), qPrintable(association.error()));
    else
      QCOMPARE(association.error(), QString("the peer did not answer within 0.1 s"));
    QVERIFY(device.wasClosed());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }

  // no connection, and an association that is used already
  ScriptedDevice device;
  script(device, "echo", 0, 0);
  device.outgoing(abortPdu(0, 0));
  {
    CDicomAssociation association;
    QVERIFY(association.indicate(NULL) == false);
    QCOMPARE(association.error(), QString("there is no connection to the peer"));
    QVERIFY(association.indicate(&device));
    QVERIFY(association.indicate(&device) == false);
    QCOMPARE(association.error(), QString("the association was requested before"));
    QVERIFY(association.request(&device) == false);
    QVERIFY(device.wasClosed() == false);
    // (a request that is not answered is aborted when the association is deleted)
  }
  QVERIFY(device.wasClosed());
  QVERIFY(device.isFinished());
  QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
}

// the answers to the presentation contexts of a request, and a rejection
void TestDicomServer::contextAnswers()
{
  // the request of pynetdicom with four contexts, answered as its acceptor answered it
  {
    ScriptedDevice device;
    device.incoming(pdu("negotiation", 0));
    device.outgoingAny();
    device.incoming(DicomPdu::encodeReleaseRQ());
    device.outgoing(DicomPdu::encodeReleaseRP());

    CDicomAssociation association;
    QVERIFY2(association.indicate(&device), qPrintable(association.error()));
    QCOMPARE(association.contexts().size(), 4);
    QCOMPARE(association.contexts()[1].transferSyntaxes.size(), 3);

    // what cannot be answered
    QVERIFY(association.acceptContext(2, "1.2.840.10008.1.2") == false);              // no such context
    QVERIFY(association.acceptContext(1, "1.2.840.10008.1.2.1") == false);            // not proposed
    QVERIFY(association.acceptContext(1, "") == false);
    QVERIFY(association.rejectContext(9, DicomPdu::PresentationContext::UserRejection) == false);
    QVERIFY(association.rejectContext(1, DicomPdu::PresentationContext::Accepted) == false);

    QVERIFY(association.acceptContext(1, "1.2.840.10008.1.2"));
    QVERIFY(association.acceptContext(3, "1.2.840.10008.1.2.1"));
    // (the third context is neither accepted nor rejected: abstract syntax not supported)
    QVERIFY(association.acceptContext(7, "1.2.840.10008.1.2"));
    QVERIFY(association.rejectContext(7, DicomPdu::PresentationContext::TransferSyntaxesNotSupported));
    QVERIFY2(association.acknowledge(), qPrintable(association.error()));
    QCOMPARE(int(association.acceptedContext("1.2.840.10008.5.1.4.1.1.2")), 3);
    QVERIFY(association.context(7)->accepted == false && association.context(7)->transferSyntax.isEmpty());

    CDicomMessage message;
    QVERIFY(association.receive(message) == false);
    QVERIFY(association.wasReleased());
    QVERIFY(device.isFinished());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));

    // the A-ASSOCIATE-AC: the results and transfer syntaxes of the one of pynetdicom,
    // with the contexts in the order of the request
    QString error;
    DicomPdu::Associate sent;
    DicomPdu::Associate expected;
    QVERIFY2(DicomPdu::decodeAssociate(device.captured().first(), sent, error), qPrintable(error));
    QVERIFY(DicomPdu::decodeAssociate(pdu("negotiation", 1), expected, error));
    QCOMPARE(sent.contexts.size(), expected.contexts.size());
    for(int i=0; i < sent.contexts.size(); i++) {
      QCOMPARE(int(sent.contexts[i].id), 2 * i + 1);
      bool found = false;
      foreach(const DicomPdu::PresentationContext& context, expected.contexts) {
        if(context.id == sent.contexts[i].id) {
          found = true;
          QCOMPARE(int(sent.contexts[i].result), int(context.result));
          if(context.result == DicomPdu::PresentationContext::Accepted)
            QCOMPARE(sent.contexts[i].transferSyntaxes, context.transferSyntaxes);
          // (every context has a transfer syntax, also one that is rejected)
          QCOMPARE(sent.contexts[i].transferSyntaxes.size(), 1);
        }
      }
      QVERIFY(found);
    }
    QCOMPARE(sent.calledAETitle, expected.calledAETitle);
    QCOMPARE(sent.callingAETitle, expected.callingAETitle);
    QCOMPARE(sent.applicationContext, expected.applicationContext);
    QVERIFY(sent.hasMaxLength);
    QCOMPARE(sent.maxLength, quint32(16384));
    QCOMPARE(sent.implementationClassUID, CDicomInstance::implementationClassUID());
    QCOMPARE(sent.implementationVersionName, CDicomInstance::implementationVersionName());
    QVERIFY(sent.roles.isEmpty() && sent.otherItems.isEmpty());
  }

  // rejections: the A-ASSOCIATE-RJ PDUs of pynetdicom
  const char* const names[] = { "rejected-called", "rejected-calling" };
  const quint8 reasons[] = { 7, 3 };
  for(int c=0; c < 2; c++) {
    ScriptedDevice device;
    script(device, names[c]);
    CDicomAssociation association;
    QVERIFY(association.indicate(&device));
    QVERIFY(association.reject(1, 1, reasons[c]));
    QVERIFY(association.isEstablished() == false);
    QVERIFY(device.wasClosed());
    QVERIFY(device.isFinished());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
    QVERIFY(association.acknowledge() == false);
  }
}

// an acceptor that releases the association itself
void TestDicomServer::acceptorRelease()
{
  // the requestor confirms
  {
    ScriptedDevice device;
    script(device, "echo", 0, 1);
    device.outgoing(DicomPdu::encodeReleaseRQ());
    device.incoming(DicomPdu::encodeReleaseRP());
    CDicomAssociation association;
    const QJsonObject ac = fields("echo", 1);
    association.setImplementation(ac.value("implementation_class_uid").toString().toLatin1(),
                                  ac.value("implementation_version_name").toString().toLatin1());
    QVERIFY(association.indicate(&device));
    QVERIFY(association.acceptContext(1, "1.2.840.10008.1.2"));
    QVERIFY(association.acknowledge());
    QVERIFY2(association.release(), qPrintable(association.error()));
    QVERIFY(association.wasReleased() == false);
    QVERIFY(device.isFinished());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }
  // Both release at the same time: the acceptor awaits the confirmation of the
  // requestor and then confirms (AR-8, AR-10, AR-4).
  {
    ScriptedDevice device;
    script(device, "echo", 0, 1);
    device.outgoing(DicomPdu::encodeReleaseRQ());
    device.incoming(DicomPdu::encodeReleaseRQ());
    device.incoming(DicomPdu::encodeReleaseRP());
    device.outgoing(DicomPdu::encodeReleaseRP());
    CDicomAssociation association;
    const QJsonObject ac = fields("echo", 1);
    association.setImplementation(ac.value("implementation_class_uid").toString().toLatin1(),
                                  ac.value("implementation_version_name").toString().toLatin1());
    QVERIFY(association.indicate(&device));
    QVERIFY(association.acceptContext(1, "1.2.840.10008.1.2"));
    QVERIFY(association.acknowledge());
    QVERIFY2(association.release(), qPrintable(association.error()));
    QVERIFY(device.wasClosed());
    QVERIFY(device.isFinished());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }
}

//---------------------------------------------------------------------------------------------
// the provider of the services

void TestDicomServer::providerConversations_data()
{
  QTest::addColumn<QString>("name");
  QTest::addColumn<int>("chunk");
  QTest::addColumn<bool>("sameAnswer");     // the A-ASSOCIATE-AC is the one of pynetdicom
  QTest::addColumn<int>("stored");

  // where the acceptor of pynetdicom took what libmedio takes: every PDU is the same
  QTest::newRow("echo") << "echo" << 1000000 << true << 0;
  QTest::newRow("echo, 3 bytes") << "echo" << 3 << true << 0;
  QTest::newRow("store") << "store" << 1000000 << true << 1;
  QTest::newRow("store, 7 bytes") << "store" << 7 << true << 1;
  QTest::newRow("store-rle") << "store-rle" << 1000000 << true << 1;
  // The acceptor of pynetdicom did not take the compression of the file, which libmedio
  // takes as well: another A-ASSOCIATE-AC, and the same messages, which the requestor
  // sent in the context without compression.
  QTest::newRow("store-decoded") << "store-decoded" << 1000000 << false << 1;
  QTest::newRow("store-jpeg") << "store-jpeg" << 1000000 << false << 1;
  QTest::newRow("store-jpeg-frames") << "store-jpeg-frames" << 1000000 << false << 1;
  QTest::newRow("store-jpeg-frames, 13 bytes") << "store-jpeg-frames" << 13 << false << 1;
}

// The provider answers the requestor of pynetdicom as its acceptor did, and stores what
// was sent: a file with the data set that was sent, under the UIDs pydicom reads from
// the file the requestor sent.
void TestDicomServer::providerConversations()
{
  QFETCH(QString, name);
  QFETCH(int, chunk);
  QFETCH(bool, sameAnswer);
  QFETCH(int, stored);

  QTemporaryDir directory;
  QVERIFY(directory.isValid());

  ScriptedDevice device;
  device.setChunkSize(chunk);
  if(sameAnswer) {
    script(device, name);
  } else {
    script(device, name, 0, 0);
    device.outgoingAny();
    script(device, name, 2);
  }

  CDicomStorageProvider provider;
  configure(provider);
  provider.setDirectory(directory.path());
  QVERIFY2(provider.serve(&device), qPrintable(provider.error()));
  QVERIFY(provider.error().isEmpty());
  QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  QVERIFY(device.isFinished());
  QVERIFY(device.wasClosed());
  QCOMPARE(provider.callingAETitle(), QByteArray("REQUESTOR"));
  QCOMPARE(provider.echoes(), name == "echo" ? 1 : 0);

  const QList<CDicomStorageProvider::Stored> files = provider.stored();
  QCOMPARE(files.size(), stored);
  const QStringList names = m_storedFiles.value(name).toVariant().toStringList();
  const QList<QByteArray> dataSets = sentDataSets(name);
  QCOMPARE(dataSets.size(), stored);

  QStringList expectedFiles;
  for(int i=0; i < files.size(); i++) {
    // where: <Study Instance UID>/<Series Instance UID>/<SOP Instance UID>.dcm
    const QJsonObject instance = m_instances.value(names[i]).toObject();
    const QString relative = instance.value("study_instance_uid").toString() + "/" + instance.value("series_instance_uid").toString() +
                             "/" + instance.value("sop_instance_uid").toString() + ".dcm";
    QCOMPARE(files[i].fileName, directory.filePath(relative));
    QCOMPARE(files[i].seriesDirectory, QFileInfo(directory.filePath(relative)).path());
    QCOMPARE(QString(files[i].sopInstanceUID), instance.value("sop_instance_uid").toString());
    QCOMPARE(QString(files[i].sopClassUID), instance.value("sop_class_uid").toString());
    expectedFiles.append(relative);

    // what: the data set that was sent, behind file meta information that says what it is
    const QByteArray content = fileContent(files[i].fileName);
    QVERIFY(content.endsWith(dataSets[i]));
    QCOMPARE(dataSetOf(files[i].fileName).toHex(), dataSets[i].toHex());
    CDicomInstance read;
    QVERIFY2(read.read(files[i].fileName), qPrintable(read.error()));
    QCOMPARE(read.metaInformation().text(DicomTag::MediaStorageSOPClassUID), instance.value("sop_class_uid").toString());
    QCOMPARE(read.metaInformation().text(DicomTag::MediaStorageSOPInstanceUID), instance.value("sop_instance_uid").toString());
    QCOMPARE(read.metaInformation().text(DicomTag::TransferSyntaxUID), QString(files[i].transferSyntaxUID));
    QCOMPARE(read.metaInformation().text(DicomTag::SourceApplicationEntityTitle), QString("REQUESTOR"));
    QCOMPARE(read.transferSyntax().uid, files[i].transferSyntaxUID);
  }
  // nothing else is in the directory
  QCOMPARE(filesIn(directory.path()), expectedFiles);

  if(name == "store") {
    // (the file that was sent as it is)
    QCOMPARE(files[0].transferSyntaxUID, QByteArray("1.2.840.10008.1.2.1"));
    QVERIFY(dataSetOf(files[0].fileName) == dataSetOf(dataFile("explicit-le.dcm")));
  } else if(name == "store-rle") {
    QCOMPARE(files[0].transferSyntaxUID, QByteArray("1.2.840.10008.1.2.5"));
    QVERIFY(dataSetOf(files[0].fileName) == dataSetOf(dataFile("rle.dcm")));
  } else if(name == "store-decoded") {
    // (the acceptor took both contexts: RLE Lossless, and explicit VR, in which
    // the decompressed data set of the conversation came)
    QString error;
    DicomPdu::Associate ac;
    QVERIFY(DicomPdu::decodeAssociate(device.captured().first(), ac, error));
    QCOMPARE(ac.contexts.size(), 2);
    QCOMPARE(int(ac.contexts[0].result), 0);
    QCOMPARE(ac.contexts[0].transferSyntaxes, QList<QByteArray>() << "1.2.840.10008.1.2.5");
    QCOMPARE(int(ac.contexts[1].result), 0);
    QCOMPARE(ac.contexts[1].transferSyntaxes, QList<QByteArray>() << "1.2.840.10008.1.2.1");
    QCOMPARE(files[0].transferSyntaxUID, QByteArray("1.2.840.10008.1.2.1"));
  }
}

// associations that are rejected for their AE titles, as the acceptor of pynetdicom did
void TestDicomServer::providerRejections()
{
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  {
    ScriptedDevice device;
    script(device, "rejected-called");
    CDicomStorageProvider provider;
    configure(provider);
    provider.setDirectory(directory.path());
    provider.setCalledAETitleRequired(true);
    QVERIFY(provider.serve(&device) == false);
    QCOMPARE(provider.error(), QString("the association of REQUESTOR was rejected: it calls the AE title UNKNOWN, not ACCEPTOR"));
    QCOMPARE(provider.callingAETitle(), QByteArray("REQUESTOR"));
    QVERIFY(device.isFinished() && device.wasClosed());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }
  {
    ScriptedDevice device;
    script(device, "rejected-calling");
    CDicomStorageProvider provider;
    configure(provider);
    provider.setDirectory(directory.path());
    provider.setCallers(QList<QByteArray>() << "SOMEONE-ELSE" << " AND-ANOTHER ");
    QVERIFY(provider.serve(&device) == false);
    QCOMPARE(provider.error(), QString("the association of REQUESTOR was rejected: its AE title is none of those that are accepted"));
    QVERIFY(device.isFinished() && device.wasClosed());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }
  // the same requests are accepted where the titles fit, or are not looked at
  {
    ScriptedDevice device;
    script(device, "echo");
    CDicomStorageProvider provider;
    configure(provider);
    provider.setCalledAETitleRequired(true);
    provider.setCallers(QList<QByteArray>() << "SOMEONE-ELSE" << "REQUESTOR");
    QVERIFY2(provider.serve(&device), qPrintable(provider.error()));
    QVERIFY(device.isFinished());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }
  {
    ScriptedDevice device;
    script(device, "rejected-called", 0, 0);
    device.outgoingAny();
    device.incoming(DicomPdu::encodeReleaseRQ());
    device.outgoing(DicomPdu::encodeReleaseRP());
    CDicomStorageProvider provider;
    configure(provider);
    QVERIFY2(provider.serve(&device), qPrintable(provider.error()));
    QVERIFY(device.isFinished());
  }
  // a directory that cannot be created: rejected transiently
  {
    QVERIFY(QFile::copy(dataFile("not-dicom.bin"), directory.filePath("file")));
    DicomPdu::Reject reject;
    reject.result = 2;
    ScriptedDevice device;
    script(device, "store", 0, 0);
    device.outgoing(DicomPdu::encodeReject(reject));
    CDicomStorageProvider provider;
    configure(provider);
    provider.setDirectory(directory.filePath("file/below"));
    QVERIFY(provider.serve(&device) == false);
    QCOMPARE(provider.error(), QString("the association of REQUESTOR was rejected: the directory %1 cannot be created")
                               .arg(directory.filePath("file/below")));
    QVERIFY(device.isFinished() && device.wasClosed());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }
}

// without a directory a provider only verifies: the contexts of the Storage service are
// rejected, as are those of all other services in any case
void TestDicomServer::providerWithoutDirectory()
{
  const char* const names[] = { "store", "find", "negotiation" };
  for(int c=0; c < 4; c++) {
    QTemporaryDir directory;
    const QString name = names[qMin(c, 2)];
    ScriptedDevice device;
    script(device, name, 0, 0);
    device.outgoingAny();
    device.incoming(DicomPdu::encodeReleaseRQ());
    device.outgoing(DicomPdu::encodeReleaseRP());

    CDicomStorageProvider provider;
    configure(provider);
    // (the last case: the contexts of the negotiation with a directory)
    if(c == 3)
      provider.setDirectory(directory.path());
    QVERIFY2(provider.serve(&device), qPrintable(provider.error()));
    QVERIFY(provider.stored().isEmpty());
    QVERIFY(device.isFinished());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));

    QString error;
    DicomPdu::Associate ac;
    QVERIFY(DicomPdu::decodeAssociate(device.captured().first(), ac, error));
    if(c < 2) {
      QCOMPARE(ac.contexts.size(), 1);
      QCOMPARE(int(ac.contexts[0].result), int(DicomPdu::PresentationContext::AbstractSyntaxNotSupported));
    } else {
      // Verification; CT Image Storage with RLE Lossless, explicit and implicit VR; MR Image
      // Storage; PET Image Storage with JPEG 2000 and implicit VR
      QCOMPARE(ac.contexts.size(), 4);
      QCOMPARE(int(ac.contexts[0].result), 0);
      QCOMPARE(ac.contexts[0].transferSyntaxes, QList<QByteArray>() << "1.2.840.10008.1.2");
      for(int i=1; i < 4; i++)
        QCOMPARE(int(ac.contexts[i].result), c == 3 ? 0 : int(DicomPdu::PresentationContext::AbstractSyntaxNotSupported));
      if(c == 3) {
        // the first transfer syntax proposed that libmedio reads
        QCOMPARE(ac.contexts[1].transferSyntaxes, QList<QByteArray>() << "1.2.840.10008.1.2.5");
        QCOMPARE(ac.contexts[2].transferSyntaxes, QList<QByteArray>() << "1.2.840.10008.1.2.1");
        QCOMPARE(ac.contexts[3].transferSyntaxes, QList<QByteArray>() << "1.2.840.10008.1.2");
      }
    }
  }

  // a context of the Storage service with JPEG 2000 only: transfer syntaxes not supported
  QString error;
  DicomPdu::Associate rq;
  QVERIFY(DicomPdu::decodeAssociate(pdu("store", 0), rq, error));
  rq.contexts[0].transferSyntaxes = QList<QByteArray>() << "1.2.840.10008.1.2.4.90";
  QTemporaryDir directory;
  ScriptedDevice device;
  device.incoming(DicomPdu::encodeAssociate(DicomPdu::AssociateRQ, rq));
  device.outgoingAny();
  device.incoming(DicomPdu::encodeReleaseRQ());
  device.outgoing(DicomPdu::encodeReleaseRP());
  CDicomStorageProvider provider;
  provider.setDirectory(directory.path());
  QVERIFY(provider.serve(&device));
  DicomPdu::Associate ac;
  QVERIFY(DicomPdu::decodeAssociate(device.captured().first(), ac, error));
  QCOMPARE(int(ac.contexts[0].result), int(DicomPdu::PresentationContext::TransferSyntaxesNotSupported));
}

void TestDicomServer::storeStatuses_data()
{
  QTest::addColumn<QByteArray>("sopClassUID");
  QTest::addColumn<QByteArray>("sopInstanceUID");
  QTest::addColumn<QByteArray>("dataSet");
  QTest::addColumn<bool>("blocked");
  QTest::addColumn<int>("status");

  const QByteArray pet("1.2.840.10008.5.1.4.1.1.128");
  const QByteArray instance("1.2.826.0.1.3680043.8.498.1");
  const QByteArray dataSet = dataSetOf(dataFile("explicit-le.dcm"));

  QTest::newRow("stored") << pet << instance << dataSet << false << 0x0000;
  // (the SOP class of the presentation context is PET Image Storage)
  QTest::newRow("another SOP class") << QByteArray("1.2.840.10008.5.1.4.1.1.2") << instance << dataSet << false << 0x0122;
  QTest::newRow("no SOP class") << QByteArray() << instance << dataSet << false << 0x0122;
  QTest::newRow("another instance") << pet << QByteArray("1.2.826.0.1.3680043.8.498.77") << dataSet << false << 0xA900;
  QTest::newRow("no instance UID") << pet << QByteArray() << dataSet << false << 0xC000;
  // an instance UID that would lead out of the directory
  QTest::newRow("instance UID with a path") << pet << QByteArray("../../../outside") << dataSet << false << 0xC000;
  QTest::newRow("no data set") << pet << instance << QByteArray("this is no DICOM data set, whatever it is.") << false << 0xC000;
  QTest::newRow("data set cut off") << pet << instance << dataSet.left(301) << false << 0xC000;
  // utf8.dcm has no Study and Series Instance UID
  QTest::newRow("no study") << pet << QByteArray("1.2.826.0.1.3680043.8.498.10") << dataSetOf(dataFile("utf8.dcm")) << false << 0xC000;
  // a data set of CT Image Storage
  QTest::newRow("data set of another SOP class") << pet << QByteArray("1.2.826.0.1.3680043.8.498.100.5.1")
                                                 << dataSetOf(dataFile("series/intercepts/IM1.dcm")) << false << 0xA900;
  // the directory of the study cannot be made: a file has its name
  QTest::newRow("out of resources") << pet << instance << dataSet << true << 0xA700;
}

// what a provider answers to C-STORE requests it does not store: nothing of them is
// left in the directory, and the association goes on
void TestDicomServer::storeStatuses()
{
  QFETCH(QByteArray, sopClassUID);
  QFETCH(QByteArray, sopInstanceUID);
  QFETCH(QByteArray, dataSet);
  QFETCH(bool, blocked);
  QFETCH(int, status);

  QTemporaryDir top;
  QVERIFY(top.isValid());
  // (a directory below, so that a file "outside" would be in the temporary directory)
  QVERIFY(QDir(top.path()).mkpath("a/b/in"));
  const QString directory = top.filePath("a/b/in");
  QStringList expectedFiles;
  if(blocked) {
    QVERIFY(QFile::copy(dataFile("not-dicom.bin"), directory + "/1.2.826.0.1.3680043.8.498.2"));
    expectedFiles << "1.2.826.0.1.3680043.8.498.2";
  }

  // the request, then one that is stored, in the presentation context of the conversation
  CDicomMessage request = CDicomMessage::storeRequest(1, 7, sopClassUID, sopInstanceUID);
  request.dataSet = dataSet;
  CDicomMessage good = CDicomMessage::storeRequest(1, 8, "1.2.840.10008.5.1.4.1.1.128", "1.2.826.0.1.3680043.8.498.1");
  good.dataSet = dataSetOf(dataFile("explicit-le.dcm"));

  ScriptedDevice device;
  script(device, "store", 0, 1);
  foreach(const QByteArray& bytes, messagePdus(request))
    device.incoming(bytes);
  device.outgoingAny();
  if(blocked == false) {
    foreach(const QByteArray& bytes, messagePdus(good))
      device.incoming(bytes);
    device.outgoingAny();
  }
  device.incoming(DicomPdu::encodeReleaseRQ());
  device.outgoing(DicomPdu::encodeReleaseRP());

  CDicomStorageProvider provider;
  configure(provider);
  provider.setDirectory(directory);
  QVERIFY2(provider.serve(&device), qPrintable(provider.error()));
  QVERIFY(device.isFinished());
  QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));

  // the responses: the message ID and the UIDs of the request, and the status
  int id = 0;
  int field = 0;
  QCOMPARE(statusOf(device.captured().at(0), &id, &field), status);
  QCOMPARE(id, 7);
  QCOMPARE(field, int(DicomCommand::CStoreRSP));
  QCOMPARE(device.captured().at(0).toHex(),
           messagePdus(CDicomMessage::storeResponse(1, 7, sopClassUID, sopInstanceUID, static_cast<quint16>(status))).first().toHex());

  const QString stored = "1.2.826.0.1.3680043.8.498.2/1.2.826.0.1.3680043.8.498.3/1.2.826.0.1.3680043.8.498.1.dcm";
  if(blocked == false) {
    QCOMPARE(statusOf(device.captured().at(1), &id), 0);
    QCOMPARE(id, 8);
    expectedFiles << stored;
  }
  QCOMPARE(provider.stored().size(), (status == 0 ? 1 : 0) + (blocked ? 0 : 1));
  // only what was stored is there, in the directory and around it
  QCOMPARE(filesIn(directory), expectedFiles);
  QStringList all;
  foreach(const QString& name, expectedFiles)
    all.append("a/b/in/" + name);
  QCOMPARE(filesIn(top.path()), all);
}

// an instance that is sent again replaces its file
void TestDicomServer::storedAgain()
{
  QTemporaryDir directory;
  QVERIFY(directory.isValid());

  // the instance of explicit-le.dcm, then the same instance with the data set of the file
  // in implicit VR... in another context it would be; here: with an element more
  const QByteArray first = dataSetOf(dataFile("explicit-le.dcm"));
  const QByteArray second = first + QByteArray::fromHex("fcfffcff4f42000004000000" "00000000");
  CDicomMessage request = CDicomMessage::storeRequest(1, 1, "1.2.840.10008.5.1.4.1.1.128", "1.2.826.0.1.3680043.8.498.1");

  ScriptedDevice device;
  script(device, "store", 0, 1);
  request.dataSet = first;
  foreach(const QByteArray& bytes, messagePdus(request))
    device.incoming(bytes);
  device.outgoingAny();
  request.dataSet = second;
  foreach(const QByteArray& bytes, messagePdus(request))
    device.incoming(bytes);
  device.outgoingAny();
  device.incoming(DicomPdu::encodeReleaseRQ());
  device.outgoing(DicomPdu::encodeReleaseRP());

  CDicomStorageProvider provider;
  configure(provider);
  provider.setDirectory(directory.path());
  QVERIFY2(provider.serve(&device), qPrintable(provider.error()));
  QCOMPARE(statusOf(device.captured().at(0)), 0);
  QCOMPARE(statusOf(device.captured().at(1)), 0);

  // both were stored, in one file: the second one
  const QList<CDicomStorageProvider::Stored> stored = provider.stored();
  QCOMPARE(stored.size(), 2);
  QCOMPARE(stored[0].fileName, stored[1].fileName);
  QCOMPARE(filesIn(directory.path()).size(), 1);
  QVERIFY(dataSetOf(stored[0].fileName) == second);
}

// associations that end in the middle of a data set: nothing of it is left
void TestDicomServer::brokenTransfers()
{
  CDicomMessage request = CDicomMessage::storeRequest(1, 1, "1.2.840.10008.5.1.4.1.1.128", "1.2.826.0.1.3680043.8.498.1");
  DicomPdu::Value command;
  command.contextId = 1;
  command.command = true;
  command.last = true;
  command.data = request.encodeCommand();
  DicomPdu::Value part;
  part.contextId = 1;
  part.data = dataSetOf(dataFile("explicit-le.dcm")).left(400);

  // 0: the node aborts, 1: the connection is lost, 2: the node sends nothing more,
  // 3: the node sends a command in the data set
  for(int c=0; c < 4; c++) {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    ScriptedDevice device;
    script(device, "store", 0, 1);
    device.incoming(DicomPdu::encodeData(QList<DicomPdu::Value>() << command));
    device.incoming(DicomPdu::encodeData(QList<DicomPdu::Value>() << part));
    if(c == 0) {
      device.incoming(abortPdu(0, 0));
    } else if(c == 3) {
      device.incoming(DicomPdu::encodeData(QList<DicomPdu::Value>() << command));
      device.outgoing(abortPdu(2, DicomPdu::AbortInfo::UnexpectedPduParameter));
    } else {
      device.setEnd(c == 1 ? ScriptedDevice::Lost : ScriptedDevice::Silent);
      device.outgoing(abortPdu(0, 0));
    }

    CDicomStorageProvider provider;
    configure(provider);
    provider.setDirectory(directory.path());
    provider.setTimeout(c == 2 ? 100 : 60000);
    QVERIFY(provider.serve(&device) == false);
    const QString error = provider.error();
    if(c == 0)
      QCOMPARE(error, QString("the association of REQUESTOR ended: the association was aborted by the service user"));
    else if(c == 1)
      QVERIFY2(error.startsWith("the association of REQUESTOR ended: the connection to the peer was lost"), qPrintable(error));
    else if(c == 2)
      QCOMPARE(error, QString("the association of REQUESTOR ended: the peer did not answer within 0.1 s"));
    else
      QCOMPARE(error, QString("the association of REQUESTOR ended: the peer sent a command in the data set of a message"));
    QVERIFY(provider.stored().isEmpty());
    QVERIFY(device.isFinished() && device.wasClosed());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
    QCOMPARE(filesIn(directory.path()), QStringList());
  }
}

// other messages than the requests of the two services
void TestDicomServer::otherMessages()
{
  QTemporaryDir directory;
  QVERIFY(directory.isValid());

  // A request of another service (C-FIND, with a data set) in a context of the Storage
  // service: unrecognized operation. Then the association goes on with a C-ECHO in the
  // same context... which is no context of the Verification SOP class, but answered.
  {
    CDicomMessage find;
    find.contextId = 1;
    find.command.insert(CDicomDataSet::Element(DicomCommand::AffectedSOPClassUID, "UI", "1.2.840.10008.5.1.4.1.2.2.1"));
    find.command.setUnsigned(DicomCommand::CommandField, 0x0020);
    find.command.setUnsigned(DicomCommand::MessageID, 5);
    find.command.setUnsigned(DicomCommand::CommandDataSetType, DicomCommand::WithDataSet);
    find.dataSet = CDicomDataSet::encodeImplicitElement(0x00100020, "LO", "ID");

    ScriptedDevice device;
    script(device, "store", 0, 1);
    foreach(const QByteArray& bytes, messagePdus(find))
      device.incoming(bytes);
    device.outgoingAny();
    device.incoming(messagePdus(CDicomMessage::echoRequest(1, 6)).first());
    device.outgoing(messagePdus(CDicomMessage::echoResponse(1, 6, 0)).first());
    device.incoming(DicomPdu::encodeReleaseRQ());
    device.outgoing(DicomPdu::encodeReleaseRP());

    CDicomStorageProvider provider;
    configure(provider);
    provider.setDirectory(directory.path());
    QVERIFY2(provider.serve(&device), qPrintable(provider.error()));
    QVERIFY(device.isFinished());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
    int id = 0;
    int field = 0;
    QCOMPARE(statusOf(device.captured().first(), &id, &field), 0x0211);
    QCOMPARE(id, 5);
    QCOMPARE(field, 0x8020);
    QCOMPARE(provider.echoes(), 1);
  }

  // a response to nothing: the association is aborted
  {
    ScriptedDevice device;
    script(device, "store", 0, 1);
    device.incoming(messagePdus(CDicomMessage::echoResponse(1, 1, 0)).first());
    device.outgoing(abortPdu(0, 0));
    CDicomStorageProvider provider;
    configure(provider);
    provider.setDirectory(directory.path());
    QVERIFY(provider.serve(&device) == false);
    QCOMPARE(provider.error(), QString("REQUESTOR sent a response (Command Field 0x8030) to no request"));
    QVERIFY(device.isFinished() && device.wasClosed());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }
  QCOMPARE(filesIn(directory.path()), QStringList());
}

//---------------------------------------------------------------------------------------------
// the server

void TestDicomServer::server()
{
  CDicomServer server;
  QCOMPARE(server.aeTitle(), QString("LIBMEDIO"));
  QCOMPARE(server.timeout(), 30000);
  QCOMPARE(int(CDicomServer::DefaultPort), 11112);
  QVERIFY(server.directory().isEmpty());
  QVERIFY(server.isCalledAETitleRequired() == false);
  QVERIFY(server.callers().isEmpty());
  QVERIFY(server.isListening() == false);
  QCOMPARE(int(server.port()), 0);
  QVERIFY(server.error().isEmpty());

  server.setAETitle(" STORE ");
  QCOMPARE(server.aeTitle(), QString("STORE"));
  server.setTimeout(-1);
  QCOMPARE(server.timeout(), 30000);
  server.setTimeout(500);
  QCOMPARE(server.timeout(), 500);
  server.setCallers(QStringList() << " A " << "B");
  QCOMPARE(server.callers(), QStringList() << "A" << "B");
  server.setCalledAETitleRequired(true);
  QVERIFY(server.isCalledAETitleRequired());
  server.setDirectory("/some/where");
  QCOMPARE(server.directory(), QString("/some/where"));

  // a server that does not listen
  QVERIFY(server.waitForAssociation(10) == false);
  QVERIFY(server.serve() == false);
  QCOMPARE(server.error(), CDicomServer::hasSupport() ? QString("the server does not listen")
                                                      : QString("this build of libmedio has no network support"));
  server.close();

  // what a server cannot listen with: nothing is opened
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  CDicomServer invalid("SEVENTEEN-LETTERS");
  QVERIFY(invalid.listen(0, "127.0.0.1") == false);
  QCOMPARE(invalid.error(), QString("'SEVENTEEN-LETTERS' cannot be the AE title of the server: it has 17 characters, "
                                    "at most 16 are possible"));
  CDicomServer callers("STORE");
  callers.setCallers(QStringList() << "GOOD" << "BAD\\TITLE");
  QVERIFY(callers.listen(0, "127.0.0.1") == false);
  QCOMPARE(callers.error(), QString("'BAD\\TITLE' cannot be the AE title of a node: it has a character that is not allowed (position 4)"));
  QVERIFY(QFile::copy(dataFile("not-dicom.bin"), directory.filePath("file")));
  CDicomServer blocked("STORE");
  blocked.setDirectory(directory.filePath("file/below"));
  QVERIFY(blocked.listen(0, "127.0.0.1") == false);
  QCOMPARE(blocked.error(), QString("the directory %1 cannot be created").arg(directory.filePath("file/below")));
  QVERIFY(blocked.isListening() == false);

#ifdef MEDIO_HAVE_NETWORK
  CDicomServer first("STORE");
  first.setDirectory(directory.filePath("new/in"));
  QVERIFY(first.listen(0, "no address") == false);
  QCOMPARE(first.error(), QString("'no address' is no address to listen at"));
  QVERIFY2(first.listen(0, "127.0.0.1"), qPrintable(first.error()));
  QVERIFY(first.isListening());
  QVERIFY(first.port() != 0);
  QVERIFY(first.error().isEmpty());
  // (the directory is made)
  QVERIFY(QFileInfo(directory.filePath("new/in")).isDir());
  QVERIFY(first.listen(0, "127.0.0.1") == false);
  QCOMPARE(first.error(), QString("the server listens already, at the port %1").arg(first.port()));

  // a port that is taken
  CDicomServer second("STORE");
  QVERIFY(second.listen(first.port(), "127.0.0.1") == false);
  QVERIFY2(second.error().startsWith(QString("cannot listen at the port %1: ").arg(first.port())), qPrintable(second.error()));

  // no node connects
  QElapsedTimer timer;
  timer.start();
  QVERIFY(first.waitForAssociation(100) == false);
  QVERIFY(timer.elapsed() >= 90);

  const quint16 port = first.port();
  first.close();
  QVERIFY(first.isListening() == false);
  QCOMPARE(int(first.port()), 0);
  // (the port is free again)
  QVERIFY2(second.listen(port, "127.0.0.1"), qPrintable(second.error()));
#endif
}

// the server receives what the client of libmedio sends
void TestDicomServer::serverReceives()
{
#ifndef MEDIO_HAVE_NETWORK
  QSKIP("built without network support");
#else
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  CDicomServer server("STORE");
  server.setDirectory(directory.path());
  QVERIFY2(server.listen(0, "127.0.0.1"), qPrintable(server.error()));
  const CDicomNode node("STORE", "127.0.0.1", server.port());

  // a verification
  {
    Sender sender("WORKSTATION", node);
    sender.start();
    QVERIFY(server.waitForAssociation(30000));
    QVERIFY2(server.serve(), qPrintable(server.error()));
    QVERIFY(sender.wait(30000));
    QVERIFY2(sender.result, qPrintable(sender.error));
    QCOMPARE(server.callingAETitle(), QString("WORKSTATION"));
    QVERIFY(server.receivedFiles().isEmpty() && server.receivedSeries().isEmpty());
    QVERIFY(server.error().isEmpty());
  }

  // a series: the files of its directory, which arrive as they are
  const QString series = dataFile("series/pet-oblique");
  const QStringList names = QDir(series).entryList(QDir::Files, QDir::Name);
  QCOMPARE(names.size(), 8);
  {
    Sender sender("WORKSTATION", node, series);
    sender.start();
    // (serve() waits for the node itself)
    QVERIFY2(server.serve(), qPrintable(server.error()));
    QVERIFY(sender.wait(30000));
    QVERIFY2(sender.result, qPrintable(sender.error));
    QCOMPARE(sender.sent.size(), 8);

    const QStringList files = server.receivedFiles();
    QCOMPARE(files.size(), 8);
    QCOMPARE(server.receivedSeries().size(), 1);
    const QString received = server.receivedSeries().first();
    QCOMPARE(filesIn(directory.path()).size(), 8);
    for(int i=0; i < files.size(); i++) {
      // in the order they were sent: the order of the names of the files
      QCOMPARE(QFileInfo(files[i]).path(), received);
      QVERIFY(dataSetOf(files[i]) == dataSetOf(series + "/" + names[i]));
      CDicomInstance instance;
      QVERIFY(instance.read(files[i]));
      QCOMPARE(instance.metaInformation().text(DicomTag::SourceApplicationEntityTitle), QString("WORKSTATION"));
    }

    // the directory of the series is a series: the one that was sent
    QScopedPointer<CMedIOData> original(CMedIODataFactory::create(series));
    QScopedPointer<CMedIOData> copy(CMedIODataFactory::create(received));
    QVERIFY(original.isNull() == false && copy.isNull() == false);
    QVERIFY(original->open(QIODevice::ReadOnly));
    QVERIFY(copy->open(QIODevice::ReadOnly));
    QCOMPARE(copy->dataFormat(), CMedIOData::DICOM);
    QCOMPARE(copy->frameNumbers(), original->frameNumbers());
    QVERIFY(copy->frameNumbers().isEmpty() == false);
  }

  // The same series again: its files are replaced. Then a file of another series.
  {
    Sender sender("WORKSTATION", node, series);
    sender.start();
    QVERIFY2(server.serve(), qPrintable(server.error()));
    QVERIFY(sender.wait(30000));
    QCOMPARE(server.receivedFiles().size(), 8);
    QCOMPARE(filesIn(directory.path()).size(), 8);
  }
  {
    Sender sender("OTHER", node, dataFile("rle.dcm"));
    sender.start();
    QVERIFY2(server.serve(), qPrintable(server.error()));
    QVERIFY(sender.wait(30000));
    QVERIFY2(sender.result, qPrintable(sender.error));
    QCOMPARE(server.callingAETitle(), QString("OTHER"));
    QCOMPARE(server.receivedFiles().size(), 1);
    // (compressed with RLE Lossless, which the server takes: as it is)
    QVERIFY(dataSetOf(server.receivedFiles().first()) == dataSetOf(dataFile("rle.dcm")));
    QCOMPARE(filesIn(directory.path()).size(), 9);
  }
  // JPEG 2000 is not taken, and cannot be decompressed by the client: nothing is sent
  {
    Sender sender("OTHER", node, dataFile("jpeg2000.dcm"));
    sender.start();
    QVERIFY2(server.serve(), qPrintable(server.error()));
    QVERIFY(sender.wait(30000));
    QVERIFY(sender.result == false);
    QVERIFY2(sender.error.contains("the node does not accept the SOP class 1.2.840.10008.5.1.4.1.1.128"), qPrintable(sender.error));
    QVERIFY(server.receivedFiles().isEmpty());
    QCOMPARE(filesIn(directory.path()).size(), 9);
  }
#endif
}

// nodes that are not accepted
void TestDicomServer::serverRestrictions()
{
#ifndef MEDIO_HAVE_NETWORK
  QSKIP("built without network support");
#else
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  CDicomServer server("STORE");
  server.setDirectory(directory.path());
  server.setCallers(QStringList() << "WORKSTATION");
  server.setCalledAETitleRequired(true);
  QVERIFY2(server.listen(0, "127.0.0.1"), qPrintable(server.error()));

  {
    // a node that is not one of the callers
    Sender sender("STRANGER", CDicomNode("STORE", "127.0.0.1", server.port()), dataFile("explicit-le.dcm"));
    sender.start();
    QVERIFY(server.serve() == false);
    QCOMPARE(server.error(), QString("the association of STRANGER was rejected: its AE title is none of those that are accepted"));
    QCOMPARE(server.callingAETitle(), QString("STRANGER"));
    QVERIFY(sender.wait(30000));
    QVERIFY(sender.result == false);
    QVERIFY2(sender.error.endsWith("the association was rejected permanently: calling AE title not recognized"), qPrintable(sender.error));
  }
  {
    // a node that calls another AE title
    Sender sender("WORKSTATION", CDicomNode("ARCHIVE", "127.0.0.1", server.port()));
    sender.start();
    QVERIFY(server.serve() == false);
    QCOMPARE(server.error(), QString("the association of WORKSTATION was rejected: it calls the AE title ARCHIVE, not STORE"));
    QVERIFY(sender.wait(30000));
    QVERIFY2(sender.error.endsWith("the association was rejected permanently: called AE title not recognized"), qPrintable(sender.error));
  }
  {
    Sender sender("WORKSTATION", CDicomNode("STORE", "127.0.0.1", server.port()), dataFile("explicit-le.dcm"));
    sender.start();
    QVERIFY2(server.serve(), qPrintable(server.error()));
    QVERIFY(sender.wait(30000));
    QVERIFY2(sender.result, qPrintable(sender.error));
    QCOMPARE(server.receivedFiles().size(), 1);
  }
  QCOMPARE(filesIn(directory.path()).size(), 1);

  // a connection without a request: the server gives up after its timeout
  server.setTimeout(200);
  QTcpSocket socket;
  socket.connectToHost("127.0.0.1", server.port());
  QVERIFY(socket.waitForConnected(30000));
  QVERIFY(server.waitForAssociation(30000));
  QVERIFY(server.serve() == false);
  QCOMPARE(server.error(), QString("the peer did not answer within 0.2 s"));
  QVERIFY(server.callingAETitle().isEmpty());
#endif
}

// a build without network support has the class, and says what it lacks
void TestDicomServer::serverWithoutSupport()
{
#ifdef MEDIO_HAVE_NETWORK
  QVERIFY(CDicomServer::hasSupport());
#else
  QVERIFY(CDicomServer::hasSupport() == false);
  CDicomServer server;
  QVERIFY(server.listen(0, "127.0.0.1") == false);
  QCOMPARE(server.error(), QString("this build of libmedio has no network support"));
  QVERIFY(server.isListening() == false);
  QVERIFY(server.waitForAssociation(10) == false);
  QVERIFY(server.serve() == false);
#endif
}

QTEST_GUILESS_MAIN(TestDicomServer)
#include "testDicomServer.moc"
