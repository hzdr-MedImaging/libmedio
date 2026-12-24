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


//! @file testDicomLocation.cpp
//! @brief tests of the locations of series at DICOM nodes of the network (CDicomLocation),
//!        the settings of the environment for them (CDicomClient::setFromEnvironment())
//!        and series that are read from and written to them (CDicomFile, CMedIODataFactory)
//!
//! A series is read from a thread that answers as the acceptor of pynetdicom did in the
//! conversation "get" of network/conversations.json (see testDicomQuery.cpp): what is
//! opened has to be the series of the fixture files it sent. A series is written to a
//! server of libmedio, which has to receive the series that was written. The loopback
//! interface is used; nothing leaves the machine.

#include <QtTest>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#ifdef MEDIO_HAVE_NETWORK
#include <QTcpServer>
#include <QThread>
#endif

#include "CDicomClient.h"
#include "CDicomFile.h"
#include "CDicomLocation.h"
#include "CDicomPdu.h"
#include "CDicomServer.h"
#include "CMedIODataFactory.h"
#include "CMedIOHeader.h"
#include "CMedIOVolume.h"

#include "DicomPeer.h"

namespace {

const char* const Variables[] = { "MEDIO_DICOM_AETITLE", "MEDIO_DICOM_TIMEOUT", "MEDIO_DICOM_RETRIEVE", "MEDIO_DICOM_MOVE_PORT",
                                  "MEDIO_DICOM_TLS_CERT", "MEDIO_DICOM_TLS_KEY", "MEDIO_DICOM_TLS_CA", "MEDIO_DICOM_TLS_VERIFY" };

// the tests do not depend on what the environment of the machine sets
void clearEnvironment()
{
  for(unsigned i=0; i < sizeof(Variables) / sizeof(Variables[0]); i++)
    qunsetenv(Variables[i]);
}

QString dataFile(const QString& name)
{
  return QString(MEDIO_DICOM_FIXTURE_DIR) + "/" + name;
}

const char* const Study = "1.2.826.0.1.3680043.8.498.100";

#ifdef MEDIO_HAVE_NETWORK
// writes the series of a directory as a new series to a location, in a thread
class Writer : public QThread
{
  public:
    Writer(const QString& source, const QString& target, bool abort = false)
      : result(false), frames(0), m_source(source), m_target(target), m_abort(abort) { }
    ~Writer() { wait(); }

    bool result;
    QString error;
    int frames;
    QStringList fileNames;

  protected:
    void run()
    {
      QScopedPointer<CMedIOData> in(CMedIODataFactory::create(m_source));
      QScopedPointer<CMedIOData> out(CMedIODataFactory::createForWriting(m_target));
      if(in.isNull() || out.isNull() || in->open(QIODevice::ReadOnly) == false) {
        error = QString("cannot open the source");
        return;
      }
      CDicomFile* series = static_cast<CDicomFile*>(out.data());
      series->client().setAETitle("WRITER");
      series->client().setTimeout(20000);
      CMedIOHeader* header = NULL;
      if(out->open(QIODevice::WriteOnly) == false || in->readMainHeader(header, CMedIOData::DICOM) == false) {
        error = series->openError();
        delete header;
        return;
      }
      bool written = out->writeMainHeader(*header);
      delete header;
      foreach(short frame, in->frameNumbers()) {
        CMedIOVolume volume;
        written = written && in->readVolume(volume, frame) && out->writeVolume(volume, static_cast<short>(++frames));
      }
      fileNames = out->fileNames();
      if(m_abort) {
        out->abort();
        result = written;
      } else {
        result = written && series->finish();
      }
      error = series->openError();
    }

  private:
    QString m_source;
    QString m_target;
    bool m_abort;
};
#endif

} // namespace

class TestDicomLocation : public QObject
{
  Q_OBJECT

  private slots:
    void initTestCase();
    void init();
    void cleanup();

    void locations_data();
    void locations();
    void noLocations_data();
    void noLocations();
    void copies();
    void environment();
    void environmentErrors_data();
    void environmentErrors();
    void factory();
    void notOpened();

    void readSeries();
    void studyWithSeveralSeries();
    void readFailures();
    void writeSeries();
    void writeFailures();

  private:
    QJsonArray conversation(const QString& name) const;
    QByteArray pdu(const QString& name, int index) const;
#ifdef MEDIO_HAVE_NETWORK
    void script(Peer& peer, const QString& name) const;
#endif

    // the temporary directories of the series this test has opened
    QStringList temporaryDirectories() const;

    QJsonObject m_conversations;
    QTemporaryDir m_temporary;
    bool m_isolated;   // the temporary directories of the series are in m_temporary
};

QStringList TestDicomLocation::temporaryDirectories() const
{
  return m_isolated ? QDir(m_temporary.path()).entryList(QStringList() << "medio-dicom-*", QDir::Dirs) : QStringList();
}

void TestDicomLocation::initTestCase()
{
  // The series of nodes are in temporary directories: the test has those of its own,
  // so that it sees what is left of them, whatever else runs on the machine. Where the
  // system does not take the directory from the environment of the program, what is
  // left is seen for the series that are read only (their directories are known).
  QVERIFY(m_temporary.isValid());
  foreach(const char* variable, QList<const char*>() << "TMPDIR" << "TMP" << "TEMP")
    qputenv(variable, QDir::toNativeSeparators(m_temporary.path()).toLocal8Bit());
  m_isolated = (QDir(QDir::tempPath()).canonicalPath() == QDir(m_temporary.path()).canonicalPath());
  if(m_isolated == false)
    qWarning("the temporary directory cannot be set for this program: %s is used", qPrintable(QDir::tempPath()));

  QFile file(QString(MEDIO_DICOM_NETWORK_DIR) + "/conversations.json");
  QVERIFY(file.open(QIODevice::ReadOnly));
  m_conversations = QJsonDocument::fromJson(file.readAll()).object().value("conversations").toObject();
  QCOMPARE(m_conversations.size(), 26);
}

void TestDicomLocation::init()
{
  clearEnvironment();
}

void TestDicomLocation::cleanup()
{
  clearEnvironment();
  // no series has left its temporary directory behind
  QCOMPARE(temporaryDirectories(), QStringList());
}

QJsonArray TestDicomLocation::conversation(const QString& name) const
{
  return m_conversations.value(name).toArray();
}

QByteArray TestDicomLocation::pdu(const QString& name, int index) const
{
  return QByteArray::fromHex(conversation(name).at(index).toObject().value("hex").toString().toLatin1());
}

#ifdef MEDIO_HAVE_NETWORK
void TestDicomLocation::script(Peer& peer, const QString& name) const
{
  const QJsonArray pdus = conversation(name);
  for(int i=0; i < pdus.size(); i++) {
    const QByteArray bytes = pdu(name, i);
    if(pdus.at(i).toObject().value("from").toString() == "requestor")
      peer.expect(static_cast<DicomPdu::Type>(bytes[0]));
    else
      peer.answer(bytes);
  }
}
#endif

//---------------------------------------------------------------------------------------------

void TestDicomLocation::locations_data()
{
  QTest::addColumn<QString>("text");
  QTest::addColumn<QString>("node");
  QTest::addColumn<bool>("tls");
  QTest::addColumn<QStringList>("uids");
  QTest::addColumn<QString>("normalized");

  QTest::newRow("a node") << "dicom://PACS@pacs.example.org" << "PACS@pacs.example.org:104" << false << QStringList()
                          << "dicom://PACS@pacs.example.org:104";
  QTest::newRow("a node with a port") << "dicom://PACS@pacs.example.org:11112/" << "PACS@pacs.example.org:11112" << false
                                      << QStringList() << "dicom://PACS@pacs.example.org:11112";
  QTest::newRow("a study") << "dicom://PACS@10.0.0.1:104/1.2.3" << "PACS@10.0.0.1:104" << false << (QStringList() << "1.2.3")
                           << "dicom://PACS@10.0.0.1:104/1.2.3";
  QTest::newRow("a series") << "dicom://PACS@pacs.example.org/1.2.3/1.2.3.4" << "PACS@pacs.example.org:104" << false
                            << (QStringList() << "1.2.3" << "1.2.3.4") << "dicom://PACS@pacs.example.org:104/1.2.3/1.2.3.4";
  QTest::newRow("an image") << " DICOM://PACS@pacs.example.org:104/1.2.3/1.2.3.4/1.2.3.4.5/ " << "PACS@pacs.example.org:104" << false
                            << (QStringList() << "1.2.3" << "1.2.3.4" << "1.2.3.4.5")
                            << "dicom://PACS@pacs.example.org:104/1.2.3/1.2.3.4/1.2.3.4.5";
  QTest::newRow("TLS") << "dicoms://PACS@pacs.example.org/1.2.3/1.2.3.4" << "dicoms://PACS@pacs.example.org:2762" << true
                       << (QStringList() << "1.2.3" << "1.2.3.4") << "dicoms://PACS@pacs.example.org:2762/1.2.3/1.2.3.4";
  QTest::newRow("IPv6") << "dicom://PACS@[2001:db8::1]:11112/1.2.3" << "PACS@[2001:db8::1]:11112" << false << (QStringList() << "1.2.3")
                        << "dicom://PACS@[2001:db8::1]:11112/1.2.3";
  QTest::newRow("an AE title with a space") << "dicom://MY PACS@host/1.2" << "MY PACS@host:104" << false << (QStringList() << "1.2")
                                            << "dicom://MY PACS@host:104/1.2";
}

void TestDicomLocation::locations()
{
  QFETCH(QString, text);
  QFETCH(QString, node);
  QFETCH(bool, tls);
  QFETCH(QStringList, uids);
  QFETCH(QString, normalized);

  QVERIFY(CDicomLocation::isLocation(text));
  const CDicomLocation location(text);
  QVERIFY2(location.isValid(), qPrintable(location.error()));
  QVERIFY(location.error().isEmpty());
  QVERIFY(location.node().isValid());
  QCOMPARE(location.node().toString(), node);
  QCOMPARE(location.node().usesTls(), tls);
  QCOMPARE(location.studyInstanceUID(), uids.value(0));
  QCOMPARE(location.seriesInstanceUID(), uids.value(1));
  QCOMPARE(location.sopInstanceUID(), uids.value(2));
  QCOMPARE(location.hasStudy(), uids.isEmpty() == false);
  QCOMPARE(location.toString(), normalized);
  QCOMPARE(CDicomLocation(normalized).toString(), normalized);

  // what a retrieval takes
  const QJsonObject match = location.match();
  QCOMPARE(match.size(), uids.size());
  QCOMPARE(match.value("StudyInstanceUID").toString(), uids.value(0));
  QCOMPARE(match.value("SeriesInstanceUID").toString(), uids.value(1));
  QCOMPARE(match.value("SOPInstanceUID").toString(), uids.value(2));
}

void TestDicomLocation::noLocations_data()
{
  QTest::addColumn<QString>("text");
  QTest::addColumn<bool>("looksLikeOne");
  QTest::addColumn<QString>("error");

  const QString form = ": give it as dicom://<AE title>@<host>[:<port>][/<study UID>[/<series UID>[/<instance UID>]]]";
  QTest::newRow("a directory") << "/data/series" << false << "'/data/series' is no location of a DICOM node" + form;
  QTest::newRow("a node as text") << "PACS@pacs.example.org:104" << false << "'PACS@pacs.example.org:104' is no location of a DICOM node" + form;
  QTest::newRow("another scheme") << "https://pacs.example.org/1.2.3" << false
                                  << "'https://pacs.example.org/1.2.3' is no location of a DICOM node" + form;
  QTest::newRow("nothing") << "" << false << "'' is no location of a DICOM node" + form;
  QTest::newRow("the scheme only") << "dicom://" << true << "'dicom://' is no location of a DICOM node" + form;
  QTest::newRow("no AE title") << "dicom://pacs.example.org/1.2.3" << true
                               << "'dicom://pacs.example.org/1.2.3' is no location of a DICOM node" + form;
  QTest::newRow("no host") << "dicom://PACS@/1.2.3" << true << "'dicom://PACS@/1.2.3' is no location of a DICOM node" + form;
  QTest::newRow("a port that is none") << "dicom://PACS@host:port/1.2.3" << true
                                       << "'dicom://PACS@host:port/1.2.3' is no location of a DICOM node" + form;
  QTest::newRow("a study that is no UID") << "dicom://PACS@host/study" << true << "'study' is no Study Instance UID";
  QTest::newRow("a path") << "dicom://PACS@host/1.2.3/../4" << true << "'..' is no Series Instance UID";
  QTest::newRow("no series between") << "dicom://PACS@host/1.2.3//1.2.3.4.5" << true << "'' is no Series Instance UID";
  QTest::newRow("an instance that is no UID") << "dicom://PACS@host/1.2.3/1.2.3.4/1.2.3.4.5a" << true
                                              << "'1.2.3.4.5a' is no SOP Instance UID";
  QTest::newRow("a query") << "dicom://PACS@host/1.2.3?level=series" << true << "'1.2.3?level=series' is no Study Instance UID";
  QTest::newRow("too much") << "dicom://PACS@host/1.2/3.4/5.6/7.8" << true
                            << "'dicom://PACS@host/1.2/3.4/5.6/7.8' names more than a study, a series and an instance";
}

void TestDicomLocation::noLocations()
{
  QFETCH(QString, text);
  QFETCH(bool, looksLikeOne);
  QFETCH(QString, error);

  QCOMPARE(CDicomLocation::isLocation(text), looksLikeOne);
  const CDicomLocation location(text);
  QVERIFY(location.isValid() == false);
  QCOMPARE(location.error(), error);
  QVERIFY(location.node().isValid() == false);
  QVERIFY(location.hasStudy() == false && location.studyInstanceUID().isEmpty() && location.match().isEmpty());
  QVERIFY(location.toString().isEmpty());
}

void TestDicomLocation::copies()
{
  CDicomLocation empty;
  QVERIFY(empty.isValid() == false);
  QCOMPARE(empty.error(), QString("no location is given"));

  const CDicomLocation location("dicoms://PACS@pacs.example.org/1.2.3/1.2.3.4");
  CDicomLocation copy(location);
  QCOMPARE(copy.toString(), location.toString());
  empty = copy;
  QVERIFY(empty.isValid());
  QCOMPARE(empty.seriesInstanceUID(), QString("1.2.3.4"));
  copy = CDicomLocation("nothing");
  QVERIFY(copy.isValid() == false);
  QVERIFY(empty.isValid() && location.isValid());
  CDicomLocation& same = empty;
  empty = same;
  QCOMPARE(empty.toString(), location.toString());
}

// the settings of the environment
void TestDicomLocation::environment()
{
  // nothing set: nothing changes
  CDicomClient client("MYSELF");
  client.setTimeout(1234);
  client.setMovePort(4000);
  client.setRetrieveMethod(CDicomClient::Get);
  QString error("unchanged");
  QVERIFY(client.setFromEnvironment(&error));
  QCOMPARE(error, QString("unchanged"));
  QCOMPARE(client.aeTitle(), QString("MYSELF"));
  QCOMPARE(client.timeout(), 1234);
  QCOMPARE(int(client.movePort()), 4000);
  QCOMPARE(int(client.retrieveMethod()), int(CDicomClient::Get));
  QVERIFY(client.tls().hasCertificate() == false && client.tls().authoritiesFile().isEmpty());

  qputenv("MEDIO_DICOM_AETITLE", "WORKSTATION 1");
  qputenv("MEDIO_DICOM_TIMEOUT", " 2.5 ");
  qputenv("MEDIO_DICOM_RETRIEVE", "Move");
  qputenv("MEDIO_DICOM_MOVE_PORT", "11113");
  qputenv("MEDIO_DICOM_TLS_CERT", "/keys/me.crt");
  qputenv("MEDIO_DICOM_TLS_KEY", "/keys/me.key");
  qputenv("MEDIO_DICOM_TLS_CA", "/keys/ca.pem");
  qputenv("MEDIO_DICOM_TLS_VERIFY", "none");
  QVERIFY2(client.setFromEnvironment(&error), qPrintable(error));
  QCOMPARE(client.aeTitle(), QString("WORKSTATION 1"));
  QCOMPARE(client.timeout(), 2500);
  QCOMPARE(int(client.retrieveMethod()), int(CDicomClient::Move));
  QCOMPARE(int(client.movePort()), 11113);
  QCOMPARE(client.tls().certificateFile(), QString("/keys/me.crt"));
  QCOMPARE(client.tls().keyFile(), QString("/keys/me.key"));
  QCOMPARE(client.tls().authoritiesFile(), QString("/keys/ca.pem"));
  QCOMPARE(int(client.tls().peerVerification()), int(CDicomTls::VerifyNone));

  // a variable that is empty leaves its setting; the others are taken
  qputenv("MEDIO_DICOM_AETITLE", "");
  qputenv("MEDIO_DICOM_RETRIEVE", "auto");
  qputenv("MEDIO_DICOM_TLS_VERIFY", "PEER");
  qunsetenv("MEDIO_DICOM_TLS_CERT");
  qunsetenv("MEDIO_DICOM_TLS_KEY");
  QVERIFY(client.setFromEnvironment());
  QCOMPARE(client.aeTitle(), QString("WORKSTATION 1"));
  QCOMPARE(int(client.retrieveMethod()), int(CDicomClient::Automatic));
  QCOMPARE(int(client.tls().peerVerification()), int(CDicomTls::VerifyPeer));
  QCOMPARE(client.tls().certificateFile(), QString("/keys/me.crt"));

  // the client of a series of a location has them
  CDicomFile file("dicom://PACS@127.0.0.1:1/1.2.3/1.2.3.4");
  QVERIFY(file.isRemote());
  QCOMPARE(file.client().aeTitle(), QString("LIBMEDIO"));
  QCOMPARE(file.client().timeout(), 2500);
  QCOMPARE(int(file.client().movePort()), 11113);
  QCOMPARE(file.client().tls().authoritiesFile(), QString("/keys/ca.pem"));
  // (the file of a directory has a client as well, which it does not use)
  CDicomFile local(dataFile("series/intercepts"));
  QVERIFY(local.isRemote() == false);
  QVERIFY(local.localDirectory().isEmpty());
}

void TestDicomLocation::environmentErrors_data()
{
  QTest::addColumn<QByteArray>("variable");
  QTest::addColumn<QByteArray>("value");
  QTest::addColumn<QString>("error");

  QTest::newRow("AE title") << QByteArray("MEDIO_DICOM_AETITLE") << QByteArray("AN AE TITLE THAT IS TOO LONG")
                            << "MEDIO_DICOM_AETITLE: 'AN AE TITLE THAT IS TOO LONG' cannot be an AE title: it has 28 characters, at most 16 are possible";
  QTest::newRow("timeout") << QByteArray("MEDIO_DICOM_TIMEOUT") << QByteArray("soon")
                           << "MEDIO_DICOM_TIMEOUT: 'soon' is no number of seconds (more than 0, at most 86400)";
  QTest::newRow("timeout 0") << QByteArray("MEDIO_DICOM_TIMEOUT") << QByteArray("0")
                             << "MEDIO_DICOM_TIMEOUT: '0' is no number of seconds (more than 0, at most 86400)";
  QTest::newRow("method") << QByteArray("MEDIO_DICOM_RETRIEVE") << QByteArray("copy")
                          << "MEDIO_DICOM_RETRIEVE: 'copy' is no method (auto, get or move)";
  QTest::newRow("port") << QByteArray("MEDIO_DICOM_MOVE_PORT") << QByteArray("70000")
                        << "MEDIO_DICOM_MOVE_PORT: '70000' is no port (1 to 65535)";
  QTest::newRow("port text") << QByteArray("MEDIO_DICOM_MOVE_PORT") << QByteArray("dicom")
                             << "MEDIO_DICOM_MOVE_PORT: 'dicom' is no port (1 to 65535)";
  QTest::newRow("verify") << QByteArray("MEDIO_DICOM_TLS_VERIFY") << QByteArray("sometimes")
                          << "MEDIO_DICOM_TLS_VERIFY: 'sometimes' is none of auto, peer and none";
  QTest::newRow("certificate without key") << QByteArray("MEDIO_DICOM_TLS_CERT") << QByteArray("/keys/me.crt")
      << "MEDIO_DICOM_TLS_CERT and MEDIO_DICOM_TLS_KEY: the certificate and its private key are given together";
  QTest::newRow("key without certificate") << QByteArray("MEDIO_DICOM_TLS_KEY") << QByteArray("/keys/me.key")
      << "MEDIO_DICOM_TLS_CERT and MEDIO_DICOM_TLS_KEY: the certificate and its private key are given together";
}

// a value that is not valid: no setting is changed, and a series of a location is not opened
void TestDicomLocation::environmentErrors()
{
  QFETCH(QByteArray, variable);
  QFETCH(QByteArray, value);
  QFETCH(QString, error);

  qputenv("MEDIO_DICOM_TIMEOUT", "5");
  qputenv(variable.constData(), value);
  CDicomClient client("MYSELF");
  QString problem;
  QVERIFY(client.setFromEnvironment(&problem) == false);
  QCOMPARE(problem, error);
  QCOMPARE(client.aeTitle(), QString("MYSELF"));
  QCOMPARE(client.timeout(), int(CDicomClient::DefaultTimeout));
  QVERIFY(client.setFromEnvironment() == false);

  CDicomFile file("dicom://PACS@127.0.0.1:1/1.2.3/1.2.3.4");
  QVERIFY(file.open(QIODevice::ReadOnly) == false);
  QCOMPARE(file.openError(), error);
  CDicomFile target("dicom://PACS@127.0.0.1:1");
  QVERIFY(target.open(QIODevice::WriteOnly) == false);
  QCOMPARE(target.openError(), error);
}

// locations in the factory: nothing is connected before a series is opened
void TestDicomLocation::factory()
{
  const QString series = "dicom://PACS@127.0.0.1:1/1.2.3/1.2.3.4";
  const QString node = "dicoms://PACS@127.0.0.1:1";
  QCOMPARE(int(CMedIODataFactory::identify(series)), int(CMedIOData::DICOM));
  QCOMPARE(int(CMedIODataFactory::identify(node)), int(CMedIOData::DICOM));
  QCOMPARE(int(CMedIODataFactory::formatOfFileName(node)), int(CMedIOData::DICOM));
  QCOMPARE(int(CMedIODataFactory::formatOfFileName(series)), int(CMedIOData::DICOM));
  // (the name of a file that looks a little like one)
  QCOMPARE(int(CMedIODataFactory::formatOfFileName("dicom:/PACS@host")), int(CMedIOData::Unknown));
  QCOMPARE(int(CMedIODataFactory::identify("dicom:/PACS@host")), int(CMedIOData::Unknown));

  QScopedPointer<CMedIOData> in(CMedIODataFactory::create(series));
  QVERIFY(in.isNull() == false);
  QCOMPARE(int(in->dataFormat()), int(CMedIOData::DICOM));
  QVERIFY(in->isOpen() == false);
  QVERIFY(static_cast<CDicomFile*>(in.data())->isRemote());
  QCOMPARE(in->fileName(), series);
  // a location has no files
  QCOMPARE(in->fileNames(), QStringList());
  QVERIFY(in->removeFiles());

  QScopedPointer<CMedIOData> out(CMedIODataFactory::createForWriting(node));
  QVERIFY(out.isNull() == false);
  QCOMPARE(int(out->dataFormat()), int(CMedIOData::DICOM));
  QVERIFY(static_cast<CDicomFile*>(out.data())->isRemote());
  QCOMPARE(out->fileNames(), QStringList());
  out.reset(CMedIODataFactory::createForWriting(node, CMedIOData::DICOM));
  QVERIFY(out.isNull() == false);
  // a node takes DICOM only
  out.reset(CMedIODataFactory::createForWriting(node, CMedIOData::NIFTI));
  QVERIFY(out.isNull());
  out.reset(CMedIODataFactory::createForWriting(node, CMedIOData::ECAT));
  QVERIFY(out.isNull());

  // a series of a directory is none of a node
  in.reset(CMedIODataFactory::create(dataFile("series/intercepts")));
  QVERIFY(in.isNull() == false);
  QVERIFY(static_cast<CDicomFile*>(in.data())->isRemote() == false);
  QCOMPARE(in->fileNames(), QStringList() << dataFile("series/intercepts"));
}

// what is not opened, without a connection
void TestDicomLocation::notOpened()
{
  struct Case { const char* location; bool write; const char* error; };
  const Case cases[] = {
    { "dicom://PACS@127.0.0.1:1", false,
      "the location names the node only: a series is read with the UIDs of its study and of the series "
      "(dicom://<AE title>@<host>[:<port>]/<study UID>/<series UID>)" },
    { "dicom://PACS@127.0.0.1:1/study", false, "'study' is no Study Instance UID" },
    { "dicom://127.0.0.1/1.2.3", false,
      "'dicom://127.0.0.1/1.2.3' is no location of a DICOM node: give it as "
      "dicom://<AE title>@<host>[:<port>][/<study UID>[/<series UID>[/<instance UID>]]]" },
    { "dicom://PACS@127.0.0.1:1/1.2.3", true,
      "a new series is sent to a node: give the location of the node, without UIDs (dicom://<AE title>@<host>[:<port>])" },
    { "dicom://PACS@127.0.0.1:1/1.2.3/1.2.3.4", true,
      "a new series is sent to a node: give the location of the node, without UIDs (dicom://<AE title>@<host>[:<port>])" },
    { "dicom://PACS@:1", true,
      "'dicom://PACS@:1' is no location of a DICOM node: give it as "
      "dicom://<AE title>@<host>[:<port>][/<study UID>[/<series UID>[/<instance UID>]]]" },
  };
  for(unsigned c=0; c < sizeof(cases) / sizeof(cases[0]); c++) {
    CDicomFile file(cases[c].location);
    QVERIFY(file.open(cases[c].write ? QIODevice::WriteOnly : QIODevice::ReadOnly) == false);
    QCOMPARE(file.openError(), QString(cases[c].error));
    QVERIFY(file.isOpen() == false);
    QVERIFY(file.localDirectory().isEmpty());
    QCOMPARE(file.numFrames(), 0);
  }

  // the series of a study at a node that is not there, or of what is no study
  QVERIFY(CDicomFile::seriesOf("dicom://PACS@127.0.0.1:1/1.2.3").isEmpty());
  QVERIFY(CDicomFile::seriesOf("dicom://PACS@127.0.0.1:1").isEmpty());
  QVERIFY(CDicomFile::seriesOf("dicom://nowhere").isEmpty());

#ifndef MEDIO_HAVE_NETWORK
  // without network support nothing is retrieved, and nothing is written to be sent
  CDicomFile series("dicom://PACS@127.0.0.1:1/1.2.3/1.2.3.4");
  QVERIFY(series.open(QIODevice::ReadOnly) == false);
  QCOMPARE(series.openError(), QString("this build of libmedio has no network support"));
  CDicomFile target("dicom://PACS@127.0.0.1:1");
  QVERIFY(target.open(QIODevice::WriteOnly) == false);
  QCOMPARE(target.openError(), QString("this build of libmedio has no network support"));
#endif
}

//---------------------------------------------------------------------------------------------

// A series is read from a node: it is retrieved when it is opened, and it is the series
// of the files the node sent.
void TestDicomLocation::readSeries()
{
#ifndef MEDIO_HAVE_NETWORK
  QSKIP("built without network support");
#else
  // the series as it is read from the directory of the files
  CDicomFile reference(dataFile("series/intercepts"));
  QVERIFY2(reference.open(QIODevice::ReadOnly), qPrintable(reference.openError()));
  CMedIOVolume expected;
  QVERIFY(reference.readVolume(expected, 1));

  Peer peer;
  peer.setChunkSize(257);
  script(peer, "get");
  const quint16 port = peer.listen();
  QVERIFY(port != 0);
  const QString location = QString("dicom://ACCEPTOR@127.0.0.1:%1/%2/%2.5").arg(port).arg(Study);

  qputenv("MEDIO_DICOM_AETITLE", "REQUESTOR");
  qputenv("MEDIO_DICOM_RETRIEVE", "get");
  QScopedPointer<CMedIOData> data(CMedIODataFactory::create(location));
  QVERIFY(data.isNull() == false);
  CDicomFile* series = static_cast<CDicomFile*>(data.data());
  QVERIFY(series->localDirectory().isEmpty());
  QVERIFY2(data->open(QIODevice::ReadOnly), qPrintable(series->openError()));
  QVERIFY(peer.wait(30000));
  QVERIFY2(peer.problems().isEmpty(), qPrintable(peer.problems().join("\n")));
  // (the request of the conversation: the AE title and the method of the environment)
  QCOMPARE(peer.received()[1].toHex(), pdu("get", 2).toHex());
  QCOMPARE(peer.received()[2].toHex(), pdu("get", 3).toHex());

  QVERIFY(data->isOpen());
  QCOMPARE(data->fileName(), location);
  QCOMPARE(series->seriesInstanceUID(), QString(Study) + ".5");
  QCOMPARE(series->numFrames(), reference.numFrames());
  QCOMPARE(data->frameNumbers(), reference.frameNumbers());
  CMedIOVolume volume;
  QVERIFY(data->readVolume(volume, 1));
  QCOMPARE(volume.dimension(0), expected.dimension(0));
  QCOMPARE(volume.dimension(2), 3);
  QCOMPARE(int(volume.dataType()), int(expected.dataType()));
  QVERIFY(volume.data() == expected.data());
  QVERIFY(volume.hasSameGeometry(expected));
  QCOMPARE(volume.intercept(), expected.intercept());
  QCOMPARE(volume.scaleFactor(2), expected.scaleFactor(2));
  QJsonObject attributes;
  QVERIFY(data->readAttributes(attributes));
  QJsonObject referenceAttributes;
  QVERIFY(reference.readAttributes(referenceAttributes));
  QCOMPARE(attributes, referenceAttributes);

  // the files are in a temporary directory, which goes with the series
  const QString directory = series->localDirectory();
  QVERIFY(directory.isEmpty() == false && QFileInfo(directory).isDir());
  QCOMPARE(series->seriesFileNames().size(), 3);
  QCOMPARE(data->fileNames(), series->seriesFileNames());
  foreach(const QString& fileName, series->seriesFileNames())
    QVERIFY2(fileName.startsWith(directory + "/") && QFile::exists(fileName), qPrintable(fileName));
  if(m_isolated)
    QCOMPARE(temporaryDirectories().size(), 1);
  data->close();
  QVERIFY(QFileInfo::exists(directory) == false);
  QVERIFY(series->localDirectory().isEmpty());
  QVERIFY(data->isOpen() == false);
  QCOMPARE(data->fileNames(), QStringList());

  // ... also when the object is deleted while the series is open
  {
    Peer again;
    script(again, "get");
    const quint16 other = again.listen();
    QString kept;
    {
      CDicomFile file(QString("dicom://ACCEPTOR@127.0.0.1:%1/%2/%2.5").arg(other).arg(Study));
      QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.openError()));
      kept = file.localDirectory();
      QVERIFY(QFileInfo(kept).isDir());
    }
    QVERIFY(QFileInfo::exists(kept) == false);
    QVERIFY(again.wait(30000));
  }
#endif
}

// A location that names a study: the node is asked for its series. With several, none
// is opened, and the error names them; seriesOf() lists them.
void TestDicomLocation::studyWithSeveralSeries()
{
#ifndef MEDIO_HAVE_NETWORK
  QSKIP("built without network support");
#else
  qputenv("MEDIO_DICOM_AETITLE", "REQUESTOR");
  {
    Peer peer;
    script(peer, "find-series");
    const quint16 port = peer.listen();
    CDicomFile file(QString("dicom://ACCEPTOR@127.0.0.1:%1/%2").arg(port).arg(Study));
    QVERIFY(file.open(QIODevice::ReadOnly) == false);
    QCOMPARE(file.openError(), QString("the study has 3 series: give one of them: %1.1 (PT, Oblique PET); %1.2 (CT, Tilted CT); "
                                       "%1.5 (CT, Different intercepts)").arg(Study));
    QVERIFY(file.localDirectory().isEmpty());
    QVERIFY(peer.wait(30000));
    QVERIFY2(peer.problems().isEmpty(), qPrintable(peer.problems().join("\n")));
  }
  {
    Peer peer;
    script(peer, "find-series");
    const quint16 port = peer.listen();
    const QList<CDicomFile::Series> series = CDicomFile::seriesOf(QString("dicom://ACCEPTOR@127.0.0.1:%1/%2").arg(port).arg(Study));
    QVERIFY(peer.wait(30000));
    // (in the order of their numbers; the matches of pynetdicom of the conversation)
    QCOMPARE(series.size(), 3);
    QCOMPARE(series[0].instanceUID, QString(Study) + ".1");
    QCOMPARE(series[0].modality, QString("PT"));
    QCOMPARE(series[0].description, QString("Oblique PET"));
    QCOMPARE(series[0].number, 1);
    QCOMPARE(series[1].number, 2);
    QCOMPARE(series[2].instanceUID, QString(Study) + ".5");
    QCOMPARE(series[2].modality, QString("CT"));
    QCOMPARE(series[2].number, 5);
    // (the node of the conversation does not tell how many images a series has)
    QCOMPARE(series[2].images, 0);
  }
  // the series chosen is retrieved without a query
  {
    Peer peer;
    script(peer, "get");
    const quint16 port = peer.listen();
    CDicomFile file(QString("dicom://ACCEPTOR@127.0.0.1:%1/%2").arg(port).arg(Study));
    file.client().setRetrieveMethod(CDicomClient::Get);
    file.setSeriesInstanceUID(QString(Study) + ".5");
    QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.openError()));
    QCOMPARE(file.seriesFileNames().size(), 3);
    QVERIFY(peer.wait(30000));
    QCOMPARE(peer.received()[2].toHex(), pdu("get", 3).toHex());
  }
  // a study the node has no series of
  {
    Peer peer;
    script(peer, "find-nothing");
    const quint16 port = peer.listen();
    CDicomFile file(QString("dicom://ACCEPTOR@127.0.0.1:%1/1.2.826.0.1.3680043.8.498.999").arg(port));
    QVERIFY(file.open(QIODevice::ReadOnly) == false);
    QCOMPARE(file.openError(), QString("ACCEPTOR@127.0.0.1:%1: the node has no series of the study 1.2.826.0.1.3680043.8.498.999").arg(port));
    QVERIFY(peer.wait(30000));
  }
#endif
}

void TestDicomLocation::readFailures()
{
#ifndef MEDIO_HAVE_NETWORK
  QSKIP("built without network support");
#else
  // a series the node does not have
  {
    Peer peer;
    script(peer, "get-nothing");
    const quint16 port = peer.listen();
    CDicomFile file(QString("dicom://ACCEPTOR@127.0.0.1:%1/%2/1.2.826.0.1.3680043.8.498.999").arg(port).arg(Study));
    file.client().setRetrieveMethod(CDicomClient::Get);
    QVERIFY(file.open(QIODevice::ReadOnly) == false);
    QCOMPARE(file.openError(), QString("ACCEPTOR@127.0.0.1:%1: the node sent no instance: it has none with these UIDs").arg(port));
    QVERIFY(file.isOpen() == false);
    QVERIFY(peer.wait(30000));
  }
  // a node that is not there
  {
    quint16 port = 0;
    {
      QTcpServer free;
      QVERIFY(free.listen(QHostAddress::LocalHost, 0));
      port = free.serverPort();
    }
    QScopedPointer<CMedIOData> data(CMedIODataFactory::create(QString("dicom://PACS@127.0.0.1:%1/1.2.3/1.2.3.4").arg(port)));
    QVERIFY(data->open(QIODevice::ReadOnly) == false);
    QVERIFY2(static_cast<CDicomFile*>(data.data())->openError().startsWith(QString("PACS@127.0.0.1:%1: cannot connect: ").arg(port)),
             qPrintable(static_cast<CDicomFile*>(data.data())->openError()));
    QVERIFY(CDicomFile::seriesOf(QString("dicom://PACS@127.0.0.1:%1/1.2.3").arg(port)).isEmpty());
  }
  // An image of a series is a series that cannot be opened as a volume here: one slice
  // of three is one, and it is read
  {
    Peer peer;
    // (the acceptor of the conversation sends the three images whatever is asked for)
    script(peer, "get");
    const quint16 port = peer.listen();
    CDicomFile file(QString("dicom://ACCEPTOR@127.0.0.1:%1/%2/%2.5/%2.5.1").arg(port).arg(Study));
    file.client().setRetrieveMethod(CDicomClient::Get);
    QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.openError()));
    QVERIFY(peer.wait(30000));
    // the identifier named the image
    QString error;
    QList<DicomPdu::Value> values;
    QVERIFY(DicomPdu::decodeData(peer.received()[2], values, error));
    QVERIFY(values[0].data.contains("IMAGE") && values[0].data.contains((QByteArray(Study) + ".5.1")));
  }
#endif
}

// A new series is written to a node: it is sent when it is complete, and the node has
// the series that was written.
void TestDicomLocation::writeSeries()
{
#ifndef MEDIO_HAVE_NETWORK
  QSKIP("built without network support");
#else
  const QString source = dataFile("series/pet-oblique");
  CDicomFile reference(source);
  QVERIFY2(reference.open(QIODevice::ReadOnly), qPrintable(reference.openError()));
  // (a dynamic series: two frames with four slices each)
  QCOMPARE(reference.numFrames(), 2);

  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  CDicomServer server("STORE");
  server.setDirectory(directory.path());
  QVERIFY2(server.listen(0, "127.0.0.1"), qPrintable(server.error()));
  const QString location = QString("dicom://STORE@127.0.0.1:%1").arg(server.port());

  {
    Writer writer(source, location);
    writer.start();
    QVERIFY(server.waitForAssociation(60000));
    QVERIFY2(server.serve(), qPrintable(server.error()));
    QVERIFY(writer.wait(30000));
    QVERIFY2(writer.result, qPrintable(writer.error));
    QCOMPARE(writer.frames, 2);
    // (a series of a node has no files)
    QCOMPARE(writer.fileNames, QStringList());
    QCOMPARE(server.callingAETitle(), QString("WRITER"));
    QCOMPARE(server.receivedFiles().size(), 8);
    QCOMPARE(server.receivedSeries().size(), 1);

    // what arrived is the series: its values and where they are
    CDicomFile received(server.receivedSeries().first());
    QVERIFY2(received.open(QIODevice::ReadOnly), qPrintable(received.openError()));
    QCOMPARE(received.numFrames(), 2);
    for(short frame=1; frame <= 2; frame++) {
      CMedIOVolume expected;
      QVERIFY(reference.readVolume(expected, frame));
      CMedIOVolume volume;
      QVERIFY(received.readVolume(volume, frame));
      QCOMPARE(volume.dimension(0), expected.dimension(0));
      QCOMPARE(volume.dimension(1), expected.dimension(1));
      QCOMPARE(volume.dimension(2), 4);
      QVERIFY(volume.hasSameGeometry(expected));
      QCOMPARE(volume.frameStart(), expected.frameStart());
      QCOMPARE(volume.frameDuration(), expected.frameDuration());
      for(qint64 i=0; i < expected.voxelCount(); i++)
        QVERIFY2(qAbs(volume.value(i) - expected.value(i)) <= 1e-4 * qMax(1.0, qAbs(expected.value(i))), qPrintable(QString::number(i)));
    }
    // a new series of the study
    QJsonObject attributes;
    QVERIFY(received.readAttributes(attributes));
    QVERIFY(received.seriesInstanceUID() != reference.seriesInstanceUID());
    QVERIFY(server.receivedSeries().first().startsWith(directory.filePath(Study) + "/"));
  }

  // a series that is aborted is not sent: no node connects
  {
    Writer writer(source, location, true);
    writer.start();
    QVERIFY(writer.wait(60000));
    QVERIFY2(writer.result, qPrintable(writer.error));
    QCOMPARE(writer.error, QString("writing the series was aborted"));
    QVERIFY(server.waitForAssociation(300) == false);
  }

  // a node that takes no PET images: nothing is sent, and the series is not written
  {
    CDicomServer other("STORE");
    other.setCallers(QStringList() << "SOMEONE-ELSE");
    QVERIFY(other.listen(0, "127.0.0.1"));
    Writer writer(source, QString("dicom://STORE@127.0.0.1:%1").arg(other.port()));
    writer.start();
    QVERIFY(other.waitForAssociation(60000));
    QVERIFY(other.serve() == false);
    QVERIFY(writer.wait(30000));
    QVERIFY(writer.result == false);
    QVERIFY2(writer.error.endsWith("the association was rejected permanently: calling AE title not recognized"), qPrintable(writer.error));
    QVERIFY(other.receivedFiles().isEmpty());
  }
#endif
}

void TestDicomLocation::writeFailures()
{
#ifndef MEDIO_HAVE_NETWORK
  QSKIP("built without network support");
#else
  // a node that is not there: the series is written, and finish() tells that it is not sent
  quint16 port = 0;
  {
    QTcpServer free;
    QVERIFY(free.listen(QHostAddress::LocalHost, 0));
    port = free.serverPort();
  }
  Writer writer(dataFile("series/intercepts"), QString("dicom://PACS@127.0.0.1:%1").arg(port));
  writer.start();
  QVERIFY(writer.wait(60000));
  QVERIFY(writer.result == false);
  QVERIFY2(writer.error.startsWith(QString("PACS@127.0.0.1:%1: cannot connect: ").arg(port)), qPrintable(writer.error));

  // a series without its frames is not sent
  CDicomServer server("STORE");
  QVERIFY(server.listen(0, "127.0.0.1"));
  {
    CDicomFile file(QString("dicom://STORE@127.0.0.1:%1").arg(server.port()));
    QVERIFY2(file.open(QIODevice::WriteOnly), qPrintable(file.openError()));
    QVERIFY(file.isOpen());
    QVERIFY(file.finish() == false);
    QVERIFY(file.openError().isEmpty() == false);
  }
  QVERIFY(server.waitForAssociation(300) == false);
#endif
}

QTEST_GUILESS_MAIN(TestDicomLocation)
#include "testDicomLocation.moc"
