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


//! @file testDicomQuery.cpp
//! @brief tests of the queries and retrievals of the DICOM network protocol: the
//!        messages, the user of the Query/Retrieve service (CDicomQueryUser: C-FIND,
//!        C-GET, C-MOVE) and the client (CDicomClient::find() and retrieve())
//!
//! The expected values are those of network/conversations.json (see
//! testDicomNetwork.cpp and network/generate_fixtures.py): libmedio plays the requestor
//! of the queries and retrievals of pynetdicom. It has to send the identifiers and
//! messages pynetdicom sent, to understand the matches and to store the instances that
//! came, where the UIDs say that pydicom reads from the files of the archive. The
//! client is tested over the loopback interface against a thread that answers with the
//! PDUs of the conversations. Nothing leaves the machine.

#include <QtTest>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtEndian>

#ifdef MEDIO_HAVE_NETWORK
#include <QSemaphore>
#include <QTcpServer>
#include <QThread>
#endif

#include "CDicomAssociation.h"
#include "CDicomClient.h"
#include "CDicomInstance.h"
#include "CDicomMessage.h"
#include "CDicomNode.h"
#include "CDicomPdu.h"
#include "CDicomQueryUser.h"
#include "CDicomStorageProvider.h"

#include "DicomPeer.h"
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

// what serves the associations of a node during a C-MOVE, for the tests without a node
class NoListener : public CDicomQueryUser::Listener
{
  public:
    NoListener() : calls(0) { }
    bool serve(int) { calls++; return false; }
    int calls;
};

#ifdef MEDIO_HAVE_NETWORK
// A node that sends files to the port a client listens at during a C-MOVE: the client
// of libmedio in a thread, which tries until the port is there.
class MoveSender : public QThread
{
  public:
    MoveSender(quint16 port, const QStringList& files) : result(false), m_port(port), m_files(files) { }
    ~MoveSender() { wait(); }

    bool result;
    QString error;
    QSemaphore done;

  protected:
    void run()
    {
      CDicomClient client("ACCEPTOR");
      client.setTimeout(20000);
      QElapsedTimer timer;
      timer.start();
      do {
        result = client.send(CDicomNode("REQUESTOR", "127.0.0.1", m_port), m_files);
        error = client.error();
        if(result == false)
          msleep(20);
      } while(result == false && error.contains("cannot connect") && timer.elapsed() < 30000);
      done.release();
    }

  private:
    quint16 m_port;
    QStringList m_files;
};
#endif

} // namespace

class TestDicomQuery : public QObject
{
  Q_OBJECT

  private slots:
    void initTestCase();

    void messages();
    void statusTexts();
    void identifiers();
    void retrieveKeys();
    void storageClasses();

    // queries
    void findConversations_data();
    void findConversations();
    void findCancelled();
    void findFailures();

    // retrievals
    void getConversation_data();
    void getConversation();
    void getNothing();
    void getFailures();
    void moveConversation();
    void moveFailures();

    // the client
    void clientFind();
    void clientGet();
    void clientMove();
    void clientFailures();

  private:
    QJsonArray conversation(const QString& name) const;
    QByteArray pdu(const QString& name, int index) const;
    QJsonObject fields(const QString& name, int index) const;
    static QByteArray fileContent(const QString& fileName);
    static QString dataFile(const QString& name);
    static QByteArray dataSetOf(const QString& fileName);
    // an association with the values of the requestor of a conversation, without contexts
    void configure(CDicomAssociation& association, const QString& name) const;
    void script(ScriptedDevice& device, const QString& name, int first = 0, int last = -1) const;
    // the commands and data sets one side of a conversation sent, in their order
    struct Sent {
      QByteArray command;
      QByteArray dataSet;
      QJsonObject commandSet;
      QJsonObject dataSetElements;
      quint8 contextId;
    };
    QList<Sent> messages(const QString& name, const QString& from) const;
    // compares a match of a query with the elements pydicom read of it
    static QStringList compareMatch(const QJsonObject& match, const QJsonObject& expected);
    // the keys of the query of a conversation, as JSON
    static QJsonObject keysOf(const QJsonObject& identifier);
    // the series of the archive that the retrievals of the conversations get
    QJsonObject wantedSeries() const;
    QStringList seriesFiles() const;
    // checks the files a retrieval stored against the files of the series
    void checkRetrieved(const QString& directory, const QStringList& files);
#ifdef MEDIO_HAVE_NETWORK
    void script(Peer& peer, const QString& name, int first = 0, int last = -1) const;
#endif

    QJsonObject m_conversations;
    QJsonObject m_instances;
};

void TestDicomQuery::initTestCase()
{
  const QJsonObject all = QJsonDocument::fromJson(fileContent(QString(MEDIO_DICOM_NETWORK_DIR) + "/conversations.json")).object();
  m_conversations = all.value("conversations").toObject();
  m_instances = all.value("instances").toObject();
  QCOMPARE(m_conversations.size(), 26);
  QCOMPARE(all.value("archive_files").toArray().size(), 16);
}

QJsonArray TestDicomQuery::conversation(const QString& name) const
{
  return m_conversations.value(name).toArray();
}

QByteArray TestDicomQuery::pdu(const QString& name, int index) const
{
  return QByteArray::fromHex(conversation(name).at(index).toObject().value("hex").toString().toLatin1());
}

QJsonObject TestDicomQuery::fields(const QString& name, int index) const
{
  return conversation(name).at(index).toObject().value("fields").toObject();
}

QByteArray TestDicomQuery::fileContent(const QString& fileName)
{
  QFile file(fileName);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QString TestDicomQuery::dataFile(const QString& name)
{
  return QString(MEDIO_DICOM_FIXTURE_DIR) + "/" + name;
}

QByteArray TestDicomQuery::dataSetOf(const QString& fileName)
{
  const QByteArray bytes = fileContent(fileName);
  if(bytes.mid(128, 4) != "DICM")
    return QByteArray();
  const quint32 metaLength = qFromLittleEndian<quint32>(reinterpret_cast<const uchar*>(bytes.constData() + 140));
  return bytes.mid(144 + static_cast<int>(metaLength));
}

void TestDicomQuery::configure(CDicomAssociation& association, const QString& name) const
{
  const QJsonObject rq = fields(name, 0);
  association.setCallingAETitle(rq.value("calling_ae_title").toString().toLatin1());
  association.setCalledAETitle(rq.value("called_ae_title").toString().toLatin1());
  association.setImplementation(rq.value("implementation_class_uid").toString().toLatin1(),
                                rq.value("implementation_version_name").toString().toLatin1());
  association.setMaxLength(static_cast<quint32>(rq.value("maximum_length").toDouble()));
}

void TestDicomQuery::script(ScriptedDevice& device, const QString& name, int first, int last) const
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

#ifdef MEDIO_HAVE_NETWORK
void TestDicomQuery::script(Peer& peer, const QString& name, int first, int last) const
{
  const QJsonArray pdus = conversation(name);
  if(last < 0)
    last = pdus.size() - 1;
  for(int i=first; i <= last; i++) {
    const QByteArray bytes = pdu(name, i);
    if(pdus.at(i).toObject().value("from").toString() == "requestor")
      peer.expect(static_cast<DicomPdu::Type>(bytes[0]));
    else
      peer.answer(bytes);
  }
}
#endif

QList<TestDicomQuery::Sent> TestDicomQuery::messages(const QString& name, const QString& from) const
{
  QList<Sent> list;
  Sent current;
  current.contextId = 0;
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
      current.contextId = values[v].contextId;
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
          complete = true;
        }
      }
      if(complete) {
        list.append(current);
        current = Sent();
        current.contextId = 0;
      }
    }
  }
  return list;
}

QStringList TestDicomQuery::compareMatch(const QJsonObject& match, const QJsonObject& expected)
{
  // the fixture has the values as text: numbers as their digits, nothing as ""
  QStringList errors;
  foreach(const QString& keyword, expected.keys()) {
    if(match.contains(keyword) == false) {
      errors.append(QString("no %1").arg(keyword));
      continue;
    }
    const QJsonValue value = match.value(keyword);
    QString text;
    if(value.isString())
      text = value.toString();
    else if(value.isDouble())
      text = QString::number(value.toDouble(), 'g', 15);
    else if(value.isNull() == false)
      text = QString("(a value of the JSON type %1)").arg(value.type());
    if(text != expected.value(keyword).toString())
      errors.append(QString("%1: '%2' instead of '%3'").arg(keyword, text, expected.value(keyword).toString()));
  }
  if(match.size() != expected.size())
    errors.append(QString("%1 keys instead of %2").arg(match.size()).arg(expected.size()));
  return errors;
}

QJsonObject TestDicomQuery::keysOf(const QJsonObject& identifier)
{
  // (the level and the character set are no keys: libmedio adds them)
  QJsonObject keys;
  foreach(const QString& keyword, identifier.keys()) {
    if(keyword == "QueryRetrieveLevel" || keyword == "SpecificCharacterSet")
      continue;
    const QString value = identifier.value(keyword).toString();
    keys[keyword] = value.isEmpty() ? QJsonValue() : QJsonValue(value);
  }
  return keys;
}

QJsonObject TestDicomQuery::wantedSeries() const
{
  const QJsonObject instance = m_instances.value("series/intercepts/IM1.dcm").toObject();
  QJsonObject match;
  match["StudyInstanceUID"] = instance.value("study_instance_uid");
  match["SeriesInstanceUID"] = instance.value("series_instance_uid");
  return match;
}

QStringList TestDicomQuery::seriesFiles() const
{
  return QStringList() << "series/intercepts/IM1.dcm" << "series/intercepts/IM2.dcm" << "series/intercepts/IM3.dcm";
}

void TestDicomQuery::checkRetrieved(const QString& directory, const QStringList& files)
{
  const QStringList names = seriesFiles();
  QCOMPARE(files.size(), names.size());
  QStringList expected;
  for(int i=0; i < names.size(); i++) {
    // where the UIDs say that pydicom reads from the file of the archive
    const QJsonObject instance = m_instances.value(names[i]).toObject();
    const QString relative = instance.value("study_instance_uid").toString() + "/" + instance.value("series_instance_uid").toString() +
                             "/" + instance.value("sop_instance_uid").toString() + ".dcm";
    QCOMPARE(files[i], QDir(directory).filePath(relative));
    expected.append(relative);
    // ... and what: the data set of that file
    QVERIFY(dataSetOf(files[i]) == dataSetOf(dataFile(names[i])));
    CDicomInstance read;
    QVERIFY2(read.read(files[i]), qPrintable(read.error()));
    QCOMPARE(read.metaInformation().text(DicomTag::MediaStorageSOPInstanceUID), instance.value("sop_instance_uid").toString());
    QCOMPARE(read.metaInformation().text(DicomTag::SourceApplicationEntityTitle), QString("ACCEPTOR"));
  }
  expected.sort();
  QCOMPARE(filesIn(directory), expected);
}

//---------------------------------------------------------------------------------------------

// the command sets of the requests are those pynetdicom sent
void TestDicomQuery::messages()
{
  CDicomMessage find = CDicomMessage::queryRequest(DicomCommand::CFindRQ, 1, 1, DicomSopClass::StudyRootFind);
  QCOMPARE(find.encodeCommand().toHex(), messages("find-study", "requestor").first().command.toHex());
  QVERIFY(find.hasDataSet());
  QCOMPARE(int(find.contextId), 1);

  const CDicomMessage get = CDicomMessage::queryRequest(DicomCommand::CGetRQ, 1, 1, DicomSopClass::StudyRootGet);
  QCOMPARE(get.encodeCommand().toHex(), messages("get", "requestor").first().command.toHex());

  const CDicomMessage move = CDicomMessage::queryRequest(DicomCommand::CMoveRQ, 1, 1, DicomSopClass::StudyRootMove, "MOVE-TARGET");
  QCOMPARE(move.encodeCommand().toHex(), messages("move", "requestor").first().command.toHex());
  QCOMPARE(move.command.text(DicomCommand::MoveDestination), QString("MOVE-TARGET"));

  // C-CANCEL: the second message of the requestor of the query that was cancelled
  const QList<Sent> cancelled = messages("find-cancelled", "requestor");
  QCOMPARE(cancelled.size(), 2);
  const CDicomMessage cancel = CDicomMessage::cancelRequest(1, 1);
  QCOMPARE(cancel.encodeCommand().toHex(), cancelled[1].command.toHex());
  QCOMPARE(int(cancel.commandField()), int(DicomCommand::CCancelRQ));
  QVERIFY(cancel.hasDataSet() == false);

  QCOMPARE(QByteArray(DicomSopClass::StudyRootFind), QByteArray("1.2.840.10008.5.1.4.1.2.2.1"));
  QCOMPARE(QByteArray(DicomSopClass::StudyRootMove), QByteArray("1.2.840.10008.5.1.4.1.2.2.2"));
  QCOMPARE(QByteArray(DicomSopClass::StudyRootGet), QByteArray("1.2.840.10008.5.1.4.1.2.2.3"));
}

// what the statuses of the responses say (PS3.4 C.4.1.1.4, C.4.2.1.5, C.4.3.1.4)
void TestDicomQuery::statusTexts()
{
  QCOMPARE(CDicomMessage::queryStatusText(0x0000), QString("success (0x0000)"));
  QCOMPARE(CDicomMessage::queryStatusText(0xA700), QString("refused: out of resources (0xa700)"));
  QCOMPARE(CDicomMessage::queryStatusText(0xA701), QString("refused: out of resources, unable to calculate the number of matches (0xa701)"));
  QCOMPARE(CDicomMessage::queryStatusText(0xA702), QString("refused: out of resources, unable to perform sub-operations (0xa702)"));
  QCOMPARE(CDicomMessage::queryStatusText(0xA801), QString("refused: move destination unknown (0xa801)"));
  QCOMPARE(CDicomMessage::queryStatusText(0xA900), QString("error: the identifier does not match the SOP class (0xa900)"));
  QCOMPARE(CDicomMessage::queryStatusText(0xC000), QString("error: unable to process (0xc000)"));
  QCOMPARE(CDicomMessage::queryStatusText(0xC123), QString("error: unable to process (0xc123)"));
  QCOMPARE(CDicomMessage::queryStatusText(0xB000), QString("warning: sub-operations complete, one or more failures (0xb000)"));
  QCOMPARE(CDicomMessage::queryStatusText(0xFE00), QString("cancelled (0xfe00)"));
  QCOMPARE(CDicomMessage::queryStatusText(0xFF00), QString("pending (0xff00)"));
  QCOMPARE(CDicomMessage::queryStatusText(0xFF01), QString("pending, optional keys are not supported (0xff01)"));
  QCOMPARE(CDicomMessage::queryStatusText(0x0122), QString("refused: SOP class not supported (0x0122)"));

  QVERIFY(CDicomMessage::isPending(0xFF00) && CDicomMessage::isPending(0xFF01));
  QVERIFY(CDicomMessage::isPending(0x0000) == false);
  QVERIFY(CDicomMessage::isPending(0xFE00) == false);
  QVERIFY(CDicomMessage::isPending(0xB000) == false);
}

// the identifier of a request: the data set pynetdicom sent for the same keys
void TestDicomQuery::identifiers()
{
  QString error;
  QByteArray encoded;

  // (explicit VR; text with an umlaut: ISO_IR 100)
  Sent sent = messages("find-study", "requestor").first();
  QVERIFY2(CDicomQueryUser::identifier(CDicomQueryUser::Study, keysOf(sent.dataSetElements), false, encoded, error), qPrintable(error));
  QCOMPARE(encoded.toHex(), sent.dataSet.toHex());
  QCOMPARE(sent.dataSetElements.value("PatientName").toString(), QString::fromUtf8("M\xc3\xbcller*"));
  QCOMPARE(sent.dataSetElements.value("SpecificCharacterSet").toString(), QString("ISO_IR 100"));

  // (the answer of the acceptor was implicit VR)
  sent = messages("find-series", "requestor").first();
  QVERIFY(CDicomQueryUser::identifier(CDicomQueryUser::Series, keysOf(sent.dataSetElements), true, encoded, error));
  QCOMPARE(encoded.toHex(), sent.dataSet.toHex());
  // the same keys in explicit VR: the identifier of the query that was cancelled
  QVERIFY(CDicomQueryUser::identifier(CDicomQueryUser::Series, keysOf(sent.dataSetElements), false, encoded, error));
  QCOMPARE(encoded.toHex(), messages("find-cancelled", "requestor").first().dataSet.toHex());

  // of a retrieval
  sent = messages("get", "requestor").first();
  QVERIFY(CDicomQueryUser::identifier(CDicomQueryUser::Series, keysOf(sent.dataSetElements), false, encoded, error));
  QCOMPARE(encoded.toHex(), sent.dataSet.toHex());
  QCOMPARE(messages("move", "requestor").first().dataSet.toHex(), sent.dataSet.toHex());

  // a key without value is null, or an empty string; values that are numbers
  QJsonObject keys;
  keys["StudyInstanceUID"] = "1.2.3";
  keys["SeriesInstanceUID"] = QJsonValue();
  keys["SeriesNumber"] = 5;
  QByteArray withNull;
  QVERIFY(CDicomQueryUser::identifier(CDicomQueryUser::Series, keys, true, withNull, error));
  keys["SeriesInstanceUID"] = "";
  QVERIFY(CDicomQueryUser::identifier(CDicomQueryUser::Series, keys, true, encoded, error));
  QCOMPARE(encoded, withNull);
  CDicomDataSet::DecodeOptions options;
  options.vr = CDicomDataSet::ImplicitVR;
  CDicomDataSet decoded;
  QVERIFY(decoded.decode(encoded, options));
  QCOMPARE(decoded.size(), 4);
  QCOMPARE(decoded.text(0x00080052), QString("SERIES"));
  QCOMPARE(decoded.text(0x00200011), QString("5"));
  QVERIFY(decoded.find(0x0020000E)->value.isEmpty());
  QVERIFY(decoded.contains(DicomTag::SpecificCharacterSet) == false);

  // the levels
  QCOMPARE(CDicomQueryUser::levelName(CDicomQueryUser::Study), QByteArray("STUDY"));
  QCOMPARE(CDicomQueryUser::levelName(CDicomQueryUser::Series), QByteArray("SERIES"));
  QCOMPARE(CDicomQueryUser::levelName(CDicomQueryUser::Image), QByteArray("IMAGE"));
  QVERIFY(CDicomQueryUser::identifier(CDicomQueryUser::Image, QJsonObject(), false, encoded, error));
  CDicomDataSet image;
  QVERIFY(image.decode(encoded));
  QCOMPARE(image.size(), 1);
  QCOMPARE(image.text(0x00080052), QString("IMAGE"));

  // text beyond Latin-1: UTF-8 (ISO_IR 192)
  keys = QJsonObject();
  keys["PatientName"] = QString::fromUtf8("\xe5\xb1\xb1\xe7\x94\xb0*");
  QVERIFY(CDicomQueryUser::identifier(CDicomQueryUser::Study, keys, false, encoded, error));
  CDicomDataSet utf8;
  QVERIFY(utf8.decode(encoded));
  QCOMPARE(utf8.text(DicomTag::SpecificCharacterSet), QString("ISO_IR 192"));
  QCOMPARE(utf8.text(0x00100010), QString::fromUtf8("\xe5\xb1\xb1\xe7\x94\xb0*"));

  // what is no key
  keys = QJsonObject();
  keys["NoSuchKeyword"] = "x";
  QVERIFY(CDicomQueryUser::identifier(CDicomQueryUser::Study, keys, false, encoded, error) == false);
  QCOMPARE(error, QString("NoSuchKeyword cannot be a key of a query"));
  QVERIFY(encoded.isEmpty());
  keys = QJsonObject();
  keys["PatientID"] = "1";
  keys["Rows"] = "many";
  QVERIFY(CDicomQueryUser::identifier(CDicomQueryUser::Study, keys, false, encoded, error) == false);
  QCOMPARE(error, QString("Rows cannot be a key of a query"));
}

// what a retrieval gets: a study, a series or an image, by its UIDs
void TestDicomQuery::retrieveKeys()
{
  QString error;
  CDicomQueryUser::Level level = CDicomQueryUser::Image;
  QJsonObject keys;

  // a match of a query, with keys that are not used
  QJsonObject match;
  match["StudyInstanceUID"] = "1.2.3";
  match["PatientName"] = "DOE^JOHN";
  match["StudyDate"] = "20261201";
  QVERIFY(CDicomQueryUser::retrieveKeys(match, level, keys, error));
  QCOMPARE(int(level), int(CDicomQueryUser::Study));
  QCOMPARE(keys.size(), 1);
  QCOMPARE(keys.value("StudyInstanceUID").toString(), QString("1.2.3"));

  match["SeriesInstanceUID"] = "1.2.3.4";
  QVERIFY(CDicomQueryUser::retrieveKeys(match, level, keys, error));
  QCOMPARE(int(level), int(CDicomQueryUser::Series));
  QCOMPARE(keys.size(), 2);
  match["SOPInstanceUID"] = "1.2.3.4.5";
  QVERIFY(CDicomQueryUser::retrieveKeys(match, level, keys, error));
  QCOMPARE(int(level), int(CDicomQueryUser::Image));
  QCOMPARE(keys.size(), 3);
  QCOMPARE(keys.value("SOPInstanceUID").toString(), QString("1.2.3.4.5"));

  // what names nothing
  QVERIFY(CDicomQueryUser::retrieveKeys(QJsonObject(), level, keys, error) == false);
  QCOMPARE(error, QString("what is retrieved needs the Study Instance UID of its study"));
  QVERIFY(keys.isEmpty());
  match = QJsonObject();
  match["SeriesInstanceUID"] = "1.2.3.4";
  QVERIFY(CDicomQueryUser::retrieveKeys(match, level, keys, error) == false);
  match["StudyInstanceUID"] = "1.2.*";
  QVERIFY(CDicomQueryUser::retrieveKeys(match, level, keys, error) == false);
  match["StudyInstanceUID"] = "1.2.3";
  match["SeriesInstanceUID"] = "../4";
  QVERIFY(CDicomQueryUser::retrieveKeys(match, level, keys, error) == false);
  QCOMPARE(error, QString("'../4' is no Series Instance UID"));
  match.remove("SeriesInstanceUID");
  match["SOPInstanceUID"] = "1.2.3.4.5";
  QVERIFY(CDicomQueryUser::retrieveKeys(match, level, keys, error) == false);
  QCOMPARE(error, QString("an image is retrieved with the Series Instance UID of its series"));
  match["SeriesInstanceUID"] = "1.2.3.4";
  match["SOPInstanceUID"] = "five";
  QVERIFY(CDicomQueryUser::retrieveKeys(match, level, keys, error) == false);
  QCOMPARE(error, QString("'five' is no SOP Instance UID"));
}

// the storage SOP classes proposed for C-GET
void TestDicomQuery::storageClasses()
{
  const QList<QByteArray> classes = CDicomQueryUser::storageClasses();
  QCOMPARE(classes.size(), 40);
  foreach(const QByteArray& uid, classes) {
    QVERIFY2(CDicomStorageProvider::isStorageClass(uid), uid.constData());
    QCOMPARE(classes.count(uid), 1);
  }
  QVERIFY(classes.contains("1.2.840.10008.5.1.4.1.1.128"));     // PET Image Storage
  QVERIFY(classes.contains("1.2.840.10008.5.1.4.1.1.2"));       // CT Image Storage
  QVERIFY(classes.contains("1.2.840.10008.5.1.4.1.1.4"));       // MR Image Storage
  QVERIFY(classes.contains("1.2.840.10008.5.1.4.1.1.130"));     // Enhanced PET Image Storage
  QVERIFY(classes.contains("1.2.840.10008.5.1.4.1.1.481.2"));   // RT Dose Storage

  // the transfer syntaxes: those a provider of libmedio accepts
  const QList<QByteArray> syntaxes = CDicomQueryUser::storageSyntaxes();
  QCOMPARE(syntaxes.size(), 5);
  QCOMPARE(syntaxes[0], QByteArray("1.2.840.10008.1.2.1"));
  QCOMPARE(syntaxes[1], QByteArray("1.2.840.10008.1.2"));
  foreach(const QByteArray& uid, syntaxes)
    QVERIFY2(CDicomStorageProvider::isAcceptedSyntax(uid), uid.constData());

  // the presentation contexts of a retrieval: at most those an association has
  CDicomAssociation association;
  CDicomQueryUser::addRetrieveContexts(association, true, true);
  QCOMPARE(association.contexts().size(), 42);
  QCOMPARE(association.contexts()[0].abstractSyntax, QByteArray(DicomSopClass::StudyRootGet));
  QCOMPARE(association.contexts()[1].abstractSyntax, QByteArray(DicomSopClass::StudyRootMove));
  QCOMPARE(association.contexts()[2].abstractSyntax, classes[0]);
  QCOMPARE(association.contexts()[2].transferSyntaxes, syntaxes);
  CDicomAssociation moveOnly;
  CDicomQueryUser::addRetrieveContexts(moveOnly, false, true);
  QCOMPARE(moveOnly.contexts().size(), 1);
  CDicomAssociation find;
  CDicomQueryUser::addFindContext(find);
  QCOMPARE(find.contexts().size(), 1);
  QCOMPARE(find.contexts()[0].abstractSyntax, QByteArray(DicomSopClass::StudyRootFind));
}

//---------------------------------------------------------------------------------------------
// queries

void TestDicomQuery::findConversations_data()
{
  QTest::addColumn<QString>("name");
  QTest::addColumn<int>("level");
  QTest::addColumn<int>("chunk");
  QTest::addColumn<int>("found");

  QTest::newRow("find-study") << "find-study" << int(CDicomQueryUser::Study) << 1000000 << 1;
  QTest::newRow("find-series") << "find-series" << int(CDicomQueryUser::Series) << 1000000 << 3;
  QTest::newRow("find-series, 9 bytes") << "find-series" << int(CDicomQueryUser::Series) << 9 << 3;
  QTest::newRow("find-nothing") << "find-nothing" << int(CDicomQueryUser::Series) << 1000000 << 0;
  QTest::newRow("find-failed") << "find-failed" << int(CDicomQueryUser::Series) << 1000000 << -1;
}

// Queries: libmedio sends what pynetdicom sent for the same keys (the request of the
// association, the command set, the identifier) and gives the matches as pydicom reads them.
void TestDicomQuery::findConversations()
{
  QFETCH(QString, name);
  QFETCH(int, level);
  QFETCH(int, chunk);
  QFETCH(int, found);

  ScriptedDevice device;
  device.setChunkSize(chunk);
  script(device, name);

  CDicomAssociation association;
  configure(association, name);
  CDicomQueryUser::addFindContext(association);
  QVERIFY2(association.request(&device), qPrintable(association.error()));
  QVERIFY(CDicomQueryUser::canFind(association));

  const QJsonObject keys = keysOf(messages(name, "requestor").first().dataSetElements);
  QString error;
  QList<QJsonObject> matches;
  matches.append(QJsonObject());
  CDicomQueryUser query;
  const bool result = query.find(association, static_cast<CDicomQueryUser::Level>(level), keys, 0, matches, error);

  if(found < 0) {
    QVERIFY(result == false);
    QCOMPARE(error, QString("the node did not answer the query: refused: out of resources (0xa700)"));
    QVERIFY(matches.isEmpty());
  } else {
    QVERIFY2(result, qPrintable(error));
    QCOMPARE(matches.size(), found);
    // (the last response of the acceptor is the one without match)
    const QList<Sent> responses = messages(name, "acceptor");
    QCOMPARE(responses.size(), found + 1);
    for(int i=0; i < found; i++) {
      const QStringList errors = compareMatch(matches[i], responses[i].dataSetElements);
      QVERIFY2(errors.isEmpty(), qPrintable(QString("match %1: %2").arg(i).arg(errors.join("; "))));
    }
  }
  // the association is still there for the next query
  QVERIFY(association.isEstablished());
  QVERIFY2(association.release(), qPrintable(association.error()));
  QVERIFY(device.isFinished());
  QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));

  if(name == "find-series") {
    // values as they are in the section "DICOM" of the attributes: text, and numbers
    QCOMPARE(matches[0].value("Modality").toString(), QString("CT"));
    QVERIFY(matches[0].value("SeriesNumber").isDouble());
    QCOMPARE(matches[0].value("SeriesNumber").toInt(), 5);
    QCOMPARE(matches[2].value("SeriesDescription").toString(), QString("Oblique PET"));
    QCOMPARE(matches[2].value("QueryRetrieveLevel").toString(), QString("SERIES"));
  }
}

// A query with a limit: when the limit is reached, libmedio cancels the query as
// pynetdicom did after the first match, and reads on to the answer of the acceptor.
void TestDicomQuery::findCancelled()
{
  const QJsonObject keys = keysOf(messages("find-cancelled", "requestor").first().dataSetElements);
  {
    ScriptedDevice device;
    script(device, "find-cancelled");
    CDicomAssociation association;
    configure(association, "find-cancelled");
    CDicomQueryUser::addFindContext(association);
    QVERIFY(association.request(&device));
    QString error;
    QList<QJsonObject> matches;
    CDicomQueryUser query;
    QVERIFY2(query.find(association, CDicomQueryUser::Series, keys, 1, matches, error), qPrintable(error));
    QCOMPARE(matches.size(), 1);
    QCOMPARE(matches[0].value("SeriesInstanceUID").toString(), QString("1.2.826.0.1.3680043.8.498.100.5"));
    QVERIFY(association.release());
    QVERIFY(device.isFinished());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }

  // matches that are on their way when the query is cancelled are not taken; an
  // acceptor that ends with success instead of "cancelled" is fine as well
  {
    ScriptedDevice device;
    script(device, "find-series", 0, 5);                 // the first match, and the second one
    device.requestor(pdu("find-cancelled", 6));          // C-CANCEL
    script(device, "find-series", 6);
    CDicomAssociation association;
    configure(association, "find-series");
    CDicomQueryUser::addFindContext(association);
    QVERIFY(association.request(&device));
    QString error;
    QList<QJsonObject> matches;
    CDicomQueryUser query;
    QVERIFY2(query.find(association, CDicomQueryUser::Series, keys, 1, matches, error), qPrintable(error));
    QCOMPARE(matches.size(), 1);
    QVERIFY(association.release());
    QVERIFY(device.isFinished());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }

  // a limit that is not reached: nothing is cancelled
  {
    ScriptedDevice device;
    script(device, "find-series");
    CDicomAssociation association;
    configure(association, "find-series");
    CDicomQueryUser::addFindContext(association);
    QVERIFY(association.request(&device));
    QString error;
    QList<QJsonObject> matches;
    CDicomQueryUser query;
    QVERIFY(query.find(association, CDicomQueryUser::Series, keys, 4, matches, error));
    QCOMPARE(matches.size(), 3);
    QVERIFY(association.release());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }
}

void TestDicomQuery::findFailures()
{
  const QJsonObject keys = keysOf(messages("find-series", "requestor").first().dataSetElements);
  QString error;
  QList<QJsonObject> matches;

  // an association that is not established, and a node that does not offer queries
  {
    CDicomAssociation association;
    CDicomQueryUser query;
    QVERIFY(query.find(association, CDicomQueryUser::Series, keys, 0, matches, error) == false);
    QCOMPARE(error, QString("the association is not established"));

    DicomPdu::Associate ac;
    QVERIFY(DicomPdu::decodeAssociate(pdu("find-study", 1), ac, error));
    ac.contexts[0].result = DicomPdu::PresentationContext::AbstractSyntaxNotSupported;
    ScriptedDevice device;
    script(device, "find-study", 0, 0);
    device.acceptor(DicomPdu::encodeAssociate(DicomPdu::AssociateAC, ac));
    device.requestor(DicomPdu::encodeReleaseRQ());
    device.acceptor(DicomPdu::encodeReleaseRP());
    CDicomAssociation other;
    configure(other, "find-study");
    CDicomQueryUser::addFindContext(other);
    QVERIFY(other.request(&device));
    QVERIFY(CDicomQueryUser::canFind(other) == false);
    QVERIFY(query.find(other, CDicomQueryUser::Series, keys, 0, matches, error) == false);
    QCOMPARE(error, QString("the node does not offer queries (the Study Root Query/Retrieve Information Model - FIND)"));
    QVERIFY(other.release());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }

  // keys that are none: nothing is sent
  {
    ScriptedDevice device;
    script(device, "find-study", 0, 1);
    device.requestor(DicomPdu::encodeReleaseRQ());
    device.acceptor(DicomPdu::encodeReleaseRP());
    CDicomAssociation association;
    configure(association, "find-study");
    CDicomQueryUser::addFindContext(association);
    QVERIFY(association.request(&device));
    QJsonObject wrong;
    wrong["NoSuchKeyword"] = "x";
    CDicomQueryUser query;
    QVERIFY(query.find(association, CDicomQueryUser::Study, wrong, 0, matches, error) == false);
    QCOMPARE(error, QString("NoSuchKeyword cannot be a key of a query"));
    QVERIFY(association.release());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }

  // 0: a response to another message; 1: a pending response without identifier;
  // 2: another command: the association is aborted
  for(int c=0; c < 3; c++) {
    const Sent pending = messages("find-series", "acceptor").first();
    CDicomMessage response;
    QVERIFY(response.decodeCommand(pending.command, error));
    response.contextId = 1;
    if(c == 0) {
      response.command.setUnsigned(DicomCommand::MessageIDBeingRespondedTo, 9);
      response.dataSet = pending.dataSet;
    } else if(c == 1) {
      response.command.setUnsigned(DicomCommand::CommandDataSetType, DicomCommand::NoDataSet);
    } else {
      response.command.setUnsigned(DicomCommand::CommandField, DicomCommand::CEchoRSP);
      response.command.setUnsigned(DicomCommand::CommandDataSetType, DicomCommand::NoDataSet);
    }
    DicomPdu::Value value;
    value.contextId = 1;
    value.command = true;
    value.last = true;
    value.data = response.encodeCommand();

    ScriptedDevice device;
    script(device, "find-series", 0, 3);
    device.acceptor(DicomPdu::encodeData(QList<DicomPdu::Value>() << value));
    if(c == 0) {
      value.command = false;
      value.data = response.dataSet;
      device.acceptor(DicomPdu::encodeData(QList<DicomPdu::Value>() << value));
    }
    device.requestor(abortPdu(0, 0));
    CDicomAssociation association;
    configure(association, "find-series");
    CDicomQueryUser::addFindContext(association);
    QVERIFY(association.request(&device));
    CDicomQueryUser query;
    QVERIFY(query.find(association, CDicomQueryUser::Series, keys, 0, matches, error) == false);
    if(c == 1)
      QCOMPARE(error, QString("the node answered the query with a match that cannot be read"));
    else
      QCOMPARE(error, QString("the node answered the query with another message (Command Field 0x%1)").arg(c == 0 ? "8020" : "8030"));
    QVERIFY(matches.isEmpty());
    QVERIFY(association.isEstablished() == false);
    QVERIFY(device.isFinished());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }

  // the acceptor aborts in the middle of the matches: none is given
  {
    ScriptedDevice device;
    script(device, "find-series", 0, 5);
    device.acceptor(abortPdu(2, 0));
    CDicomAssociation association;
    configure(association, "find-series");
    CDicomQueryUser::addFindContext(association);
    QVERIFY(association.request(&device));
    CDicomQueryUser query;
    QVERIFY(query.find(association, CDicomQueryUser::Series, keys, 0, matches, error) == false);
    QCOMPARE(error, QString("the association was aborted by the service provider: reason not specified"));
    QVERIFY(matches.isEmpty());
  }
}

//---------------------------------------------------------------------------------------------
// retrievals

void TestDicomQuery::getConversation_data()
{
  QTest::addColumn<int>("chunk");

  QTest::newRow("at once") << 1000000;
  QTest::newRow("17 bytes") << 17;
}

// C-GET: libmedio proposes what the requestor of pynetdicom proposed (the service, and
// the storage SOP classes with itself as their provider), sends its request and
// answers the C-STORE requests of the acceptor as that requestor did. The instances are
// stored where their UIDs say.
void TestDicomQuery::getConversation()
{
  QFETCH(int, chunk);

  QTemporaryDir directory;
  QVERIFY(directory.isValid());

  ScriptedDevice device;
  device.setChunkSize(chunk);
  // (pynetdicom writes the sub-items of the user information in another order)
  device.requestorAny();
  script(device, "get", 1);

  CDicomAssociation association;
  configure(association, "get");
  CDicomQueryUser::addRetrieveContexts(association, true, false);
  QVERIFY2(association.request(&device), qPrintable(association.error()));
  QVERIFY(CDicomQueryUser::canGet(association));
  QVERIFY(CDicomQueryUser::canMove(association) == false);

  // the request of the association: the one of pynetdicom, as libmedio encodes it
  QString error;
  DicomPdu::Associate expected;
  QVERIFY(DicomPdu::decodeAssociate(pdu("get", 0), expected, error));
  QCOMPARE(expected.contexts.size(), 41);
  QCOMPARE(expected.roles.size(), 40);
  QCOMPARE(device.captured().first().toHex(), DicomPdu::encodeAssociate(DicomPdu::AssociateRQ, expected).toHex());
  QCOMPARE(device.captured().first().size(), pdu("get", 0).size());
  foreach(const DicomPdu::RoleSelection& role, expected.roles)
    QVERIFY(role.scu == false && role.scp);
  // (the acceptor agreed to the roles)
  QCOMPARE(association.acceptedRoles().size(), 40);
  QVERIFY(association.acceptedRoles().first().scp);

  CDicomQueryUser query;
  QVERIFY2(query.get(association, wantedSeries(), directory.path(), "ACCEPTOR", error), qPrintable(error));
  QCOMPARE(query.completed(), 3);
  QCOMPARE(query.failed(), 0);
  QCOMPARE(query.warnings(), 0);
  QVERIFY(association.isEstablished());
  QVERIFY2(association.release(), qPrintable(association.error()));
  QVERIFY(device.isFinished());
  QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));

  QStringList files;
  foreach(const CDicomStorageProvider::Stored& stored, query.stored()) {
    files.append(stored.fileName);
    QCOMPARE(stored.transferSyntaxUID, QByteArray("1.2.840.10008.1.2.1"));
    QCOMPARE(stored.sopClassUID, QByteArray("1.2.840.10008.5.1.4.1.1.2"));
  }
  checkRetrieved(directory.path(), files);
}

// a series the archive does not have: the retrieval is answered, with no instance
void TestDicomQuery::getNothing()
{
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  ScriptedDevice device;
  device.requestorAny();
  script(device, "get-nothing", 1);

  CDicomAssociation association;
  configure(association, "get-nothing");
  CDicomQueryUser::addRetrieveContexts(association, true, false);
  QVERIFY(association.request(&device));

  QJsonObject match = wantedSeries();
  match["SeriesInstanceUID"] = "1.2.826.0.1.3680043.8.498.999";
  QString error;
  CDicomQueryUser query;
  QVERIFY2(query.get(association, match, directory.path(), "ACCEPTOR", error), qPrintable(error));
  QVERIFY(query.stored().isEmpty());
  QCOMPARE(query.completed(), 0);
  QVERIFY(association.release());
  QVERIFY(device.isFinished());
  QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  QCOMPARE(filesIn(directory.path()), QStringList());
}

void TestDicomQuery::getFailures()
{
  QString error;
  // the last response of the conversation, with other statuses and numbers
  const Sent last = messages("get", "acceptor").last();
  struct Case { quint16 status; quint16 failed; const char* error; };
  const Case cases[] = {
    { 0xB000, 1, "the node did not complete the retrieval: warning: sub-operations complete, one or more failures (0xb000) "
                 "(3 instances sent, 1 failed)" },
    { 0x0000, 2, "the node could not send all instances (3 instances sent, 2 failed)" },
    { 0xA702, 0, "the node did not complete the retrieval: refused: out of resources, unable to perform sub-operations (0xa702) "
                 "(3 instances sent, 0 failed)" },
    { 0xFE00, 0, "the node did not complete the retrieval: cancelled (0xfe00) (3 instances sent, 0 failed)" },
  };
  for(unsigned c=0; c < sizeof(cases) / sizeof(cases[0]); c++) {
    CDicomMessage response;
    QVERIFY(response.decodeCommand(last.command, error));
    response.command.setUnsigned(DicomCommand::Status, cases[c].status);
    response.command.setUnsigned(DicomCommand::NumberOfFailedSuboperations, cases[c].failed);
    DicomPdu::Value value;
    value.contextId = 1;
    value.command = true;
    value.last = true;
    value.data = response.encodeCommand();

    QTemporaryDir directory;
    ScriptedDevice device;
    device.requestorAny();
    script(device, "get", 1, 15);
    device.acceptor(DicomPdu::encodeData(QList<DicomPdu::Value>() << value));
    script(device, "get", 17);
    CDicomAssociation association;
    configure(association, "get");
    CDicomQueryUser::addRetrieveContexts(association, true, false);
    QVERIFY(association.request(&device));
    CDicomQueryUser query;
    QVERIFY(query.get(association, wantedSeries(), directory.path(), "ACCEPTOR", error) == false);
    QCOMPARE(error, QString(cases[c].error));
    // what came is there
    QCOMPARE(query.stored().size(), 3);
    QCOMPARE(query.failed(), int(cases[c].failed));
    QVERIFY(association.release());
    QVERIFY(device.isFinished());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }

  // a node that does not offer C-GET
  {
    DicomPdu::Associate ac;
    QVERIFY(DicomPdu::decodeAssociate(pdu("get", 1), ac, error));
    ac.contexts[0].result = DicomPdu::PresentationContext::AbstractSyntaxNotSupported;
    QTemporaryDir directory;
    ScriptedDevice device;
    device.requestorAny();
    device.acceptor(DicomPdu::encodeAssociate(DicomPdu::AssociateAC, ac));
    device.requestor(DicomPdu::encodeReleaseRQ());
    device.acceptor(DicomPdu::encodeReleaseRP());
    CDicomAssociation association;
    configure(association, "get");
    CDicomQueryUser::addRetrieveContexts(association, true, false);
    QVERIFY(association.request(&device));
    QVERIFY(CDicomQueryUser::canGet(association) == false);
    CDicomQueryUser query;
    QVERIFY(query.get(association, wantedSeries(), directory.path(), "ACCEPTOR", error) == false);
    QCOMPARE(error, QString("the node does not offer retrievals with C-GET (the Study Root Query/Retrieve Information Model - GET)"));
    QVERIFY(association.release());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }

  // what is asked for names nothing: no request is sent
  {
    QTemporaryDir directory;
    ScriptedDevice device;
    device.requestorAny();
    script(device, "get", 1, 1);
    script(device, "get", 17);
    CDicomAssociation association;
    configure(association, "get");
    CDicomQueryUser::addRetrieveContexts(association, true, false);
    QVERIFY(association.request(&device));
    CDicomQueryUser query;
    QVERIFY(query.get(association, QJsonObject(), directory.path(), "ACCEPTOR", error) == false);
    QCOMPARE(error, QString("what is retrieved needs the Study Instance UID of its study"));
    QVERIFY(association.release());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }

  // The connection is lost in the data set of the second instance: the first one is
  // there, and nothing of the second.
  {
    QTemporaryDir directory;
    ScriptedDevice device;
    device.requestorAny();
    script(device, "get", 1, 8);
    device.acceptor(pdu("get", 9).left(300));
    device.requestor(abortPdu(0, 0));
    CDicomAssociation association;
    configure(association, "get");
    association.setTimeout(60000);
    CDicomQueryUser::addRetrieveContexts(association, true, false);
    QVERIFY(association.request(&device));
    CDicomQueryUser query;
    QVERIFY(query.get(association, wantedSeries(), directory.path(), "ACCEPTOR", error) == false);
    QVERIFY2(error.startsWith("the connection to the peer was lost"), qPrintable(error));
    QCOMPARE(query.stored().size(), 1);
    QCOMPARE(filesIn(directory.path()).size(), 1);
    QVERIFY(association.isEstablished() == false);
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }

  // another message than a response or an instance: aborted
  {
    QTemporaryDir directory;
    DicomPdu::Value value;
    value.contextId = 1;
    value.command = true;
    value.last = true;
    value.data = CDicomMessage::echoRequest(1, 9).encodeCommand();
    ScriptedDevice device;
    device.requestorAny();
    script(device, "get", 1, 3);
    device.acceptor(DicomPdu::encodeData(QList<DicomPdu::Value>() << value));
    device.requestor(abortPdu(0, 0));
    CDicomAssociation association;
    configure(association, "get");
    CDicomQueryUser::addRetrieveContexts(association, true, false);
    QVERIFY(association.request(&device));
    CDicomQueryUser query;
    QVERIFY(query.get(association, wantedSeries(), directory.path(), "ACCEPTOR", error) == false);
    QCOMPARE(error, QString("the node answered the retrieval with another message (Command Field 0x0030)"));
    QVERIFY(device.isFinished());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }
}

// C-MOVE: libmedio sends what pynetdicom sent, with the destination, and follows the
// responses of the acceptor to the last one. (The instances come over associations of
// the node, which are those of a storage provider: see testDicomServer.cpp.)
void TestDicomQuery::moveConversation()
{
  ScriptedDevice device;
  device.setChunkSize(11);
  script(device, "move");

  CDicomAssociation association;
  configure(association, "move");
  CDicomQueryUser::addRetrieveContexts(association, false, true);
  QVERIFY2(association.request(&device), qPrintable(association.error()));
  QVERIFY(CDicomQueryUser::canMove(association));
  QVERIFY(CDicomQueryUser::canGet(association) == false);

  QString error;
  NoListener listener;
  CDicomQueryUser query;
  QVERIFY2(query.move(association, wantedSeries(), "MOVE-TARGET", listener, 30000, error), qPrintable(error));
  QCOMPARE(query.completed(), 3);
  QCOMPARE(query.failed(), 0);
  // the listener was asked for associations while the responses came, and at the end
  QVERIFY(listener.calls >= 4);
  QVERIFY(association.isEstablished());
  QVERIFY2(association.release(), qPrintable(association.error()));
  QVERIFY(device.isFinished());
  QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
}

void TestDicomQuery::moveFailures()
{
  QString error;

  // a destination the node does not know
  {
    ScriptedDevice device;
    script(device, "move-unknown");
    CDicomAssociation association;
    configure(association, "move-unknown");
    CDicomQueryUser::addRetrieveContexts(association, false, true);
    QVERIFY(association.request(&device));
    NoListener listener;
    CDicomQueryUser query;
    QVERIFY(query.move(association, wantedSeries(), "NOBODY", listener, 30000, error) == false);
    QCOMPARE(error, QString("the node did not complete the retrieval: refused: move destination unknown (0xa801)"));
    QVERIFY(association.release());
    QVERIFY(device.isFinished());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }

  // a node that neither answers nor sends: the retrieval is given up, the association aborted
  {
    ScriptedDevice device;
    device.setEnd(ScriptedDevice::Silent);
    script(device, "move", 0, 3);
    device.requestor(abortPdu(0, 0));
    CDicomAssociation association;
    configure(association, "move");
    CDicomQueryUser::addRetrieveContexts(association, false, true);
    QVERIFY(association.request(&device));
    NoListener listener;
    CDicomQueryUser query;
    QElapsedTimer timer;
    timer.start();
    QVERIFY(query.move(association, wantedSeries(), "MOVE-TARGET", listener, 300, error) == false);
    QCOMPARE(error, QString("the node neither sent the instances nor answered within 0.3 s"));
    QVERIFY(timer.elapsed() >= 300);
    QVERIFY(association.isEstablished() == false);
    QVERIFY(device.isFinished());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }

  // a node that does not offer C-MOVE
  {
    DicomPdu::Associate ac;
    QVERIFY(DicomPdu::decodeAssociate(pdu("move", 1), ac, error));
    ac.contexts[0].result = DicomPdu::PresentationContext::AbstractSyntaxNotSupported;
    ScriptedDevice device;
    script(device, "move", 0, 0);
    device.acceptor(DicomPdu::encodeAssociate(DicomPdu::AssociateAC, ac));
    device.requestor(DicomPdu::encodeReleaseRQ());
    device.acceptor(DicomPdu::encodeReleaseRP());
    CDicomAssociation association;
    configure(association, "move");
    CDicomQueryUser::addRetrieveContexts(association, false, true);
    QVERIFY(association.request(&device));
    NoListener listener;
    CDicomQueryUser query;
    QVERIFY(query.move(association, wantedSeries(), "MOVE-TARGET", listener, 30000, error) == false);
    QCOMPARE(error, QString("the node does not offer retrievals with C-MOVE (the Study Root Query/Retrieve Information Model - MOVE)"));
    QCOMPARE(listener.calls, 0);
    QVERIFY(association.release());
    QVERIFY2(device.problems().isEmpty(), qPrintable(device.problems().join("\n")));
  }
}

//---------------------------------------------------------------------------------------------
// the client

void TestDicomQuery::clientFind()
{
#ifndef MEDIO_HAVE_NETWORK
  QSKIP("built without network support");
#else
  const QJsonObject keys = keysOf(messages("find-series", "requestor").first().dataSetElements);

  // the series of a study
  {
    Peer peer;
    peer.setChunkSize(7);
    script(peer, "find-series");
    const quint16 port = peer.listen();
    QVERIFY(port != 0);
    CDicomClient client("REQUESTOR");
    QList<QJsonObject> matches;
    QVERIFY2(client.find(CDicomNode("ACCEPTOR", "127.0.0.1", port), CDicomClient::Series, keys, matches), qPrintable(client.error()));
    QVERIFY(client.error().isEmpty());
    QCOMPARE(matches.size(), 3);
    const QList<Sent> responses = messages("find-series", "acceptor");
    for(int i=0; i < 3; i++) {
      const QStringList errors = compareMatch(matches[i], responses[i].dataSetElements);
      QVERIFY2(errors.isEmpty(), qPrintable(errors.join("; ")));
    }
    QVERIFY(peer.wait(30000));
    QVERIFY2(peer.problems().isEmpty(), qPrintable(peer.problems().join("\n")));
    // the command set and the identifier of the conversation
    QCOMPARE(peer.received().size(), 4);
    QCOMPARE(peer.received()[1].toHex(), pdu("find-series", 2).toHex());
    QCOMPARE(peer.received()[2].toHex(), pdu("find-series", 3).toHex());
  }
  // with a limit: cancelled after the first match
  {
    Peer peer;
    script(peer, "find-cancelled");
    const quint16 port = peer.listen();
    QVERIFY(port != 0);
    CDicomClient client("REQUESTOR");
    QList<QJsonObject> matches;
    QVERIFY2(client.find(CDicomNode("ACCEPTOR", "127.0.0.1", port), CDicomClient::Series, keys, matches, 1), qPrintable(client.error()));
    QCOMPARE(matches.size(), 1);
    QVERIFY(peer.wait(30000));
    QVERIFY2(peer.problems().isEmpty(), qPrintable(peer.problems().join("\n")));
    QCOMPARE(peer.received()[3].toHex(), pdu("find-cancelled", 6).toHex());
  }
  // no match is no failure; a failure of the node is one
  {
    Peer peer;
    script(peer, "find-nothing");
    quint16 port = peer.listen();
    CDicomClient client("REQUESTOR");
    QList<QJsonObject> matches;
    matches.append(QJsonObject());
    const QJsonObject nothing = keysOf(messages("find-nothing", "requestor").first().dataSetElements);
    QVERIFY2(client.find(CDicomNode("ACCEPTOR", "127.0.0.1", port), CDicomClient::Series, nothing, matches), qPrintable(client.error()));
    QVERIFY(matches.isEmpty());
    QVERIFY(peer.wait(30000));

    Peer failing;
    script(failing, "find-failed");
    port = failing.listen();
    QVERIFY(client.find(CDicomNode("ACCEPTOR", "127.0.0.1", port), CDicomClient::Series, keys, matches) == false);
    QCOMPARE(client.error(), QString("ACCEPTOR@127.0.0.1:%1: the node did not answer the query: refused: out of resources (0xa700)").arg(port));
    QVERIFY(failing.wait(30000));
    QVERIFY2(failing.problems().isEmpty(), qPrintable(failing.problems().join("\n")));
  }
#endif
}

void TestDicomQuery::clientGet()
{
#ifndef MEDIO_HAVE_NETWORK
  QSKIP("built without network support");
#else
  // a series, with C-GET
  {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Peer peer;
    peer.setChunkSize(101);
    script(peer, "get");
    const quint16 port = peer.listen();
    QVERIFY(port != 0);

    CDicomClient client("REQUESTOR");
    QCOMPARE(int(client.retrieveMethod()), int(CDicomClient::Automatic));
    client.setRetrieveMethod(CDicomClient::Get);
    QVERIFY2(client.retrieve(CDicomNode("ACCEPTOR", "127.0.0.1", port), wantedSeries(), directory.filePath("in")),
             qPrintable(client.error()));
    QVERIFY(client.error().isEmpty());
    QVERIFY(peer.wait(30000));
    QVERIFY2(peer.problems().isEmpty(), qPrintable(peer.problems().join("\n")));

    checkRetrieved(directory.filePath("in"), client.retrievedFiles());
    QCOMPARE(client.retrievedSeries().size(), 1);
    QCOMPARE(client.retrievedSeries().first(), QFileInfo(client.retrievedFiles().first()).path());
  }
  // a series the node does not have
  {
    QTemporaryDir directory;
    Peer peer;
    script(peer, "get-nothing");
    const quint16 port = peer.listen();
    CDicomClient client("REQUESTOR");
    client.setRetrieveMethod(CDicomClient::Get);
    QJsonObject match = wantedSeries();
    match["SeriesInstanceUID"] = "1.2.826.0.1.3680043.8.498.999";
    QVERIFY(client.retrieve(CDicomNode("ACCEPTOR", "127.0.0.1", port), match, directory.filePath("new")) == false);
    QCOMPARE(client.error(), QString("ACCEPTOR@127.0.0.1:%1: the node sent no instance: it has none with these UIDs").arg(port));
    QVERIFY(client.retrievedFiles().isEmpty() && client.retrievedSeries().isEmpty());
    // the directory that was made for the retrieval is not left behind
    QVERIFY(QFileInfo::exists(directory.filePath("new")) == false);
    QVERIFY(QFileInfo(directory.path()).isDir());
    QVERIFY(peer.wait(30000));
    QVERIFY2(peer.problems().isEmpty(), qPrintable(peer.problems().join("\n")));
  }
  // a node that only offers C-MOVE, asked for C-GET
  {
    QTemporaryDir directory;
    QString error;
    DicomPdu::Associate ac;
    QVERIFY(DicomPdu::decodeAssociate(pdu("get", 1), ac, error));
    ac.contexts[0].result = DicomPdu::PresentationContext::AbstractSyntaxNotSupported;
    Peer peer;
    peer.expect(DicomPdu::AssociateRQ);
    peer.answer(DicomPdu::encodeAssociate(DicomPdu::AssociateAC, ac));
    peer.expect(DicomPdu::ReleaseRQ);
    peer.answer(DicomPdu::encodeReleaseRP());
    const quint16 port = peer.listen();
    CDicomClient client("REQUESTOR");
    client.setRetrieveMethod(CDicomClient::Get);
    QVERIFY(client.retrieve(CDicomNode("ACCEPTOR", "127.0.0.1", port), wantedSeries(), directory.path()) == false);
    QCOMPARE(client.error(), QString("ACCEPTOR@127.0.0.1:%1: the node does not offer retrievals with C-GET").arg(port));
    QVERIFY(peer.wait(30000));
    QVERIFY2(peer.problems().isEmpty(), qPrintable(peer.problems().join("\n")));
  }
#endif
}

void TestDicomQuery::clientMove()
{
#ifndef MEDIO_HAVE_NETWORK
  QSKIP("built without network support");
#else
  QStringList files;
  foreach(const QString& name, seriesFiles())
    files.append(dataFile(name));

  // 0: C-MOVE is asked for; 1: the method is automatic and the node offers C-MOVE only
  for(int c=0; c < 2; c++) {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    // a free port for the instances
    quint16 movePort = 0;
    {
      QTcpServer server;
      QVERIFY(server.listen(QHostAddress::LocalHost, 0));
      movePort = server.serverPort();
    }
    // the node sends the instances when it has the request, and answers when they are sent
    MoveSender sender(movePort, files);

    Peer peer;
    peer.expect(DicomPdu::AssociateRQ);
    if(c == 0) {
      peer.answer(pdu("move", 1));
    } else {
      // the contexts of C-GET (1) and C-MOVE (3): only the second one is accepted
      QString error;
      DicomPdu::Associate ac;
      QVERIFY(DicomPdu::decodeAssociate(pdu("move", 1), ac, error));
      DicomPdu::PresentationContext get;
      get.id = 1;
      get.result = DicomPdu::PresentationContext::AbstractSyntaxNotSupported;
      ac.contexts[0].id = 3;
      ac.contexts.prepend(get);
      peer.answer(DicomPdu::encodeAssociate(DicomPdu::AssociateAC, ac));
    }
    peer.expect(DicomPdu::DataTF);
    peer.expect(DicomPdu::DataTF);
    peer.waitFor(&sender.done);
    for(int i=4; i <= 7; i++) {
      QByteArray bytes = pdu("move", i);
      // (the presentation context ID of the value of the P-DATA-TF PDU)
      if(c == 1)
        bytes[10] = 3;
      peer.answer(bytes);
    }
    peer.expect(DicomPdu::ReleaseRQ);
    peer.answer(DicomPdu::encodeReleaseRP());
    const quint16 port = peer.listen();
    QVERIFY(port != 0);

    CDicomClient client("REQUESTOR");
    QCOMPARE(int(client.movePort()), 11112);
    client.setMovePort(movePort);
    if(c == 0)
      client.setRetrieveMethod(CDicomClient::Move);
    sender.start();
    QVERIFY2(client.retrieve(CDicomNode("ACCEPTOR", "127.0.0.1", port), wantedSeries(), directory.path()), qPrintable(client.error()));
    QVERIFY(sender.wait(30000));
    QVERIFY2(sender.result, qPrintable(sender.error));
    QVERIFY(peer.wait(30000));
    QVERIFY2(peer.problems().isEmpty(), qPrintable(peer.problems().join("\n")));

    checkRetrieved(directory.path(), client.retrievedFiles());
    QCOMPARE(client.retrievedSeries().size(), 1);

    // the request named the client as the destination
    QString error;
    QList<DicomPdu::Value> values;
    CDicomMessage request;
    QVERIFY(DicomPdu::decodeData(peer.received()[1], values, error));
    QVERIFY(request.decodeCommand(values[0].data, error));
    QCOMPARE(int(request.commandField()), int(DicomCommand::CMoveRQ));
    QCOMPARE(request.command.text(DicomCommand::MoveDestination), QString("REQUESTOR"));
    if(c == 0)
      QCOMPARE(peer.received()[2].toHex(), pdu("move", 3).toHex());
  }

  // A node that reports instances as sent that do not arrive: it has another address
  // for the AE title of the client.
  {
    QTemporaryDir directory;
    quint16 movePort = 0;
    {
      QTcpServer server;
      QVERIFY(server.listen(QHostAddress::LocalHost, 0));
      movePort = server.serverPort();
    }
    Peer peer;
    script(peer, "move");
    const quint16 port = peer.listen();
    CDicomClient client("REQUESTOR");
    client.setRetrieveMethod(CDicomClient::Move);
    client.setMovePort(movePort);
    QVERIFY(client.retrieve(CDicomNode("ACCEPTOR", "127.0.0.1", port), wantedSeries(), directory.path()) == false);
    QCOMPARE(client.error(), QString("ACCEPTOR@127.0.0.1:%1: the node reports 3 instances sent, of which 0 arrived here: is the AE title "
                                     "REQUESTOR entered at the node with the address of this host and the port %2?").arg(port).arg(movePort));
    QVERIFY(client.retrievedFiles().isEmpty());
    QVERIFY(peer.wait(30000));
    QVERIFY2(peer.problems().isEmpty(), qPrintable(peer.problems().join("\n")));
  }

  // the port for the instances is taken: the node is not asked
  {
    QTemporaryDir directory;
    QTcpServer taken;
    QVERIFY(taken.listen(QHostAddress::Any, 0));
    Peer peer;
    peer.expect(DicomPdu::AssociateRQ);
    peer.answer(pdu("move", 1));
    peer.expect(DicomPdu::ReleaseRQ);
    peer.answer(DicomPdu::encodeReleaseRP());
    const quint16 port = peer.listen();
    CDicomClient client("REQUESTOR");
    client.setRetrieveMethod(CDicomClient::Move);
    client.setMovePort(taken.serverPort());
    QVERIFY(client.retrieve(CDicomNode("ACCEPTOR", "127.0.0.1", port), wantedSeries(), directory.path()) == false);
    QVERIFY2(client.error().startsWith(QString("ACCEPTOR@127.0.0.1:%1: cannot listen at the port %2 for the instances of a retrieval "
                                               "with C-MOVE: ").arg(port).arg(taken.serverPort())), qPrintable(client.error()));
    QVERIFY(peer.wait(30000));
    QVERIFY2(peer.problems().isEmpty(), qPrintable(peer.problems().join("\n")));
  }

  // the destination is not known to the node
  {
    QTemporaryDir directory;
    quint16 movePort = 0;
    {
      QTcpServer server;
      QVERIFY(server.listen(QHostAddress::LocalHost, 0));
      movePort = server.serverPort();
    }
    Peer peer;
    script(peer, "move-unknown");
    const quint16 port = peer.listen();
    CDicomClient client("NOBODY");
    client.setRetrieveMethod(CDicomClient::Move);
    client.setMovePort(movePort);
    QVERIFY(client.retrieve(CDicomNode("ACCEPTOR", "127.0.0.1", port), wantedSeries(), directory.path()) == false);
    QCOMPARE(client.error(), QString("ACCEPTOR@127.0.0.1:%1: the node did not complete the retrieval: refused: move destination "
                                     "unknown (0xa801)").arg(port));
    QVERIFY(peer.wait(30000));
    // (the request of the conversation, whose requestor had another AE title)
    QCOMPARE(peer.received()[1].toHex(), pdu("move-unknown", 2).toHex());
  }
#endif
}

// what a client does not ask a node for: nothing is connected (the node does not exist)
void TestDicomQuery::clientFailures()
{
  const CDicomNode node("ACCEPTOR", "127.0.0.1", 1);
  CDicomClient client("REQUESTOR");
  client.setTimeout(5000);
  QTemporaryDir directory;
  QVERIFY(directory.isValid());

  // keys that are none
  QList<QJsonObject> matches;
  QJsonObject keys;
  keys["NoSuchKeyword"] = "x";
  QVERIFY(client.find(node, CDicomClient::Study, keys, matches) == false);
  QCOMPARE(client.error(), QString("NoSuchKeyword cannot be a key of a query"));

  // what names nothing, and a directory that cannot be made
  QVERIFY(client.retrieve(node, QJsonObject(), directory.path()) == false);
  QCOMPARE(client.error(), QString("what is retrieved needs the Study Instance UID of its study"));
  QVERIFY(client.retrieve(node, wantedSeries(), QString()) == false);
  QCOMPARE(client.error(), QString("a retrieval needs the directory to store the instances in"));
  QVERIFY(QFile::copy(dataFile("not-dicom.bin"), directory.filePath("file")));
  QVERIFY(client.retrieve(node, wantedSeries(), directory.filePath("file/below")) == false);
  QCOMPARE(client.error(), QString("the directory %1 cannot be created").arg(directory.filePath("file/below")));

  // a node that is not valid
  keys = QJsonObject();
  keys["PatientID"] = "1";
  QVERIFY(client.find(CDicomNode("", "127.0.0.1", 104), CDicomClient::Study, keys, matches) == false);
  QCOMPARE(client.error(), QString("'' cannot be an AE title: it is empty"));
  QVERIFY(client.retrieve(CDicomNode("PACS", "", 104), wantedSeries(), directory.path()) == false);
  QCOMPARE(client.error(), QString("the node has no host"));
  // (a directory that exists stays, one that would be new is not made for nothing)
  QVERIFY(QFileInfo(directory.path()).isDir());
  QVERIFY(client.retrieve(CDicomNode("PACS", "", 104), wantedSeries(), directory.filePath("new")) == false);
  QVERIFY(QFileInfo::exists(directory.filePath("new")) == false);

  // the settings
  client.setRetrieveMethod(CDicomClient::Move);
  QCOMPARE(int(client.retrieveMethod()), int(CDicomClient::Move));
  client.setMovePort(104);
  QCOMPARE(int(client.movePort()), 104);
  QCOMPARE(int(CDicomClient::DefaultMovePort), 11112);

#ifdef MEDIO_HAVE_NETWORK
  // nothing listens at the port
  quint16 port = 0;
  {
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0));
    port = server.serverPort();
  }
  QVERIFY(client.find(CDicomNode("ACCEPTOR", "127.0.0.1", port), CDicomClient::Study, keys, matches) == false);
  QVERIFY2(client.error().startsWith(QString("ACCEPTOR@127.0.0.1:%1: cannot connect: ").arg(port)), qPrintable(client.error()));
  QVERIFY(client.retrieve(CDicomNode("ACCEPTOR", "127.0.0.1", port), wantedSeries(), directory.path()) == false);
  QVERIFY2(client.error().startsWith(QString("ACCEPTOR@127.0.0.1:%1: cannot connect: ").arg(port)), qPrintable(client.error()));
#else
  QVERIFY(client.find(node, CDicomClient::Study, keys, matches) == false);
  QCOMPARE(client.error(), QString("this build of libmedio has no network support"));
  QVERIFY(client.retrieve(node, wantedSeries(), directory.path()) == false);
  QCOMPARE(client.error(), QString("this build of libmedio has no network support"));
#endif
}

QTEST_GUILESS_MAIN(TestDicomQuery)
#include "testDicomQuery.moc"
