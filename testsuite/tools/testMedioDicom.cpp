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


//! @file testMedioDicom.cpp
//! @brief tests of the command line tool medioDicom: its arguments, and the
//!        verification of a node and the sending of files over the loopback interface,
//!        where a thread of the test plays the node with the PDUs of the conversations
//!        of pynetdicom (testsuite/dicom/network, see testDicomNetwork.cpp)

#include <QtTest>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QTemporaryDir>

#include "CDicomClient.h"
#include "CDicomNode.h"
#include "CDicomPdu.h"

#include "DicomPeer.h"

namespace {

struct Result
{
  int exitCode;
  QString out;
  QString err;
};

// The output of a program without the lines of the trace of the library (librtdebug:
// "[hh:mm:ss.uuuuuu] ...", coloured), which Debug builds write.
QString withoutTrace(const QString& output)
{
  QString text = output;
  text.remove(QRegularExpression("\\x1b\\[[0-9;]*m"));
  QStringList kept;
  foreach(const QString& line, text.split('\n')) {
    if(QRegularExpression("^\\[\\d\\d:\\d\\d:\\d\\d\\.\\d+\\] ").match(line).hasMatch() == false)
      kept.append(line);
  }
  return kept.join("\n");
}

Result run(const QStringList& arguments)
{
  Result result;
  result.exitCode = -1;
  QProcess process;
  process.start(QString(MEDIO_TOOL_DIR) + "/medioDicom-" MEDIO_TOOL_VERSION MEDIO_TOOL_SUFFIX, arguments);
  if(process.waitForFinished(120000) && process.exitStatus() == QProcess::NormalExit)
    result.exitCode = process.exitCode();
  result.out = QString::fromLocal8Bit(process.readAllStandardOutput()).replace("\r\n", "\n");
  result.err = withoutTrace(QString::fromLocal8Bit(process.readAllStandardError()).replace("\r\n", "\n"));
  return result;
}

} // namespace

class TestMedioDicom : public QObject
{
  Q_OBJECT

  private slots:
    void initTestCase();
    void usage();
    void arguments();
    void echo();
    void send();
    void timeout();
    void receive();
    void receiveWithTls();
    void find();
    void get();
    void withoutSupport();

  private:
    QByteArray pdu(const QString& name, int index) const;
    static QString dataFile(const QString& name);
#ifdef MEDIO_HAVE_NETWORK
    // the script of a conversation: the PDUs of its requestor are expected, those of
    // its acceptor are the answers
    void script(Peer& peer, const QString& name) const;
#endif

    QJsonObject m_conversations;
    QJsonObject m_storedFiles;
};

void TestMedioDicom::initTestCase()
{
  QFile file(QString(MEDIO_DICOM_NETWORK_DIR) + "/conversations.json");
  QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.fileName()));
  const QJsonObject all = QJsonDocument::fromJson(file.readAll()).object();
  m_conversations = all.value("conversations").toObject();
  m_storedFiles = all.value("stored_files").toObject();
  QVERIFY(m_conversations.isEmpty() == false && m_storedFiles.isEmpty() == false);
}

QByteArray TestMedioDicom::pdu(const QString& name, int index) const
{
  return QByteArray::fromHex(m_conversations.value(name).toArray().at(index).toObject().value("hex").toString().toLatin1());
}

QString TestMedioDicom::dataFile(const QString& name)
{
  return QString(MEDIO_DICOM_FIXTURE_DIR) + "/" + name;
}

#ifdef MEDIO_HAVE_NETWORK
void TestMedioDicom::script(Peer& peer, const QString& name) const
{
  const QJsonArray pdus = m_conversations.value(name).toArray();
  for(int i=0; i < pdus.size(); i++) {
    const QByteArray bytes = pdu(name, i);
    if(pdus.at(i).toObject().value("from").toString() == "requestor")
      peer.expect(static_cast<DicomPdu::Type>(bytes[0]));
    else
      peer.answer(bytes);
  }
}
#endif

void TestMedioDicom::usage()
{
  Result result = run(QStringList() << "--help");
  QCOMPARE(result.exitCode, 0);
  QVERIFY2(result.out.contains("echo [options] <node>") && result.out.contains("send [options] <node> <path>...") &&
           result.out.contains("receive [options] <directory>") && result.out.contains("find [options] <node> [<key>[=<value>]...]") &&
           result.out.contains("get [options] <node> <study UID> [<series UID> [<instance UID>]] <directory>"),
           qPrintable(result.out));
  QVERIFY(result.out.contains("--aetitle") && result.out.contains("--timeout"));
  QVERIFY(result.out.contains("--tls") && result.out.contains("--cert") && result.out.contains("--key") &&
          result.out.contains("--ca") && result.out.contains("--insecure") && result.out.contains("--verify-callers"));
  QVERIFY(result.out.contains(CDicomClient::hasSupport() == false ? "(this one was not)."
                              : CDicomTls::hasSupport() ? "(this one was, with TLS)." : "(this one was, TLS is not available)."));
  QVERIFY(result.err.isEmpty());
  QCOMPARE(run(QStringList() << "-h").out, result.out);
  QCOMPARE(run(QStringList() << "echo" << "PACS@127.0.0.1" << "--help").exitCode, 0);

  // without arguments: the usage, as an error
  result = run(QStringList());
  QCOMPARE(result.exitCode, 1);
  QVERIFY(result.out.contains("Usage:"));
}

// arguments that are refused: nothing is connected for them
void TestMedioDicom::arguments()
{
  struct Case { QStringList arguments; QString error; };
  QList<Case> cases;
  Case c;
  c.arguments = QStringList() << "print" << "PACS@127.0.0.1";
  c.error = "Error: unknown command 'print' (echo, send, receive, find, get)\n";
  cases.append(c);
  c.arguments = QStringList() << "find";
  c.error = "Error: find needs a node (<AE title>@<host>[:<port>])\n";
  cases.append(c);
  // the settings of TLS
  const QString tls = QString(MEDIO_DICOM_NETWORK_DIR) + "/tls/";
  foreach(const QString& option, QStringList() << "--cert" << "--key" << "--ca") {
    c.arguments = QStringList() << "echo" << "PACS@127.0.0.1" << option;
    c.error = QString("Error: %1 needs a file\n").arg(option);
    cases.append(c);
  }
  c.arguments = QStringList() << "echo" << "--tls" << "--cert" << tls + "client.crt" << "PACS@127.0.0.1:1";
  c.error = QString("Error: the certificate %1 needs its private key\n").arg(tls + "client.crt");
  cases.append(c);
  c.arguments = QStringList() << "echo" << "--tls" << "--key" << tls + "client.key" << "PACS@127.0.0.1:1";
  c.error = QString("Error: the private key %1 needs its certificate\n").arg(tls + "client.key");
  cases.append(c);
  c.arguments = QStringList() << "echo" << "--tls" << "--ca" << tls + "nobody.crt" << "PACS@127.0.0.1:1";
  c.error = QString("Error: the file %1 cannot be read\n").arg(tls + "nobody.crt");
  cases.append(c);
  c.arguments = QStringList() << "echo" << "--verify-callers" << "PACS@127.0.0.1:1";
  c.error = "Error: --verify-callers is for receive with --tls\n";
  cases.append(c);
  c.arguments = QStringList() << "receive" << "--verify-callers" << "directory";
  c.error = "Error: --verify-callers is for receive with --tls\n";
  cases.append(c);
  c.arguments = QStringList() << "echo" << "https://PACS@127.0.0.1";
  c.error = "Error: 'https://PACS@127.0.0.1' is no node: give it as <AE title>@<host>[:<port>], e.g. PACS@pacs.example.org:104, "
            "with an AE title of 1 to 16 characters and a port from 1 to 65535\n";
  cases.append(c);
  foreach(const QString& level, QStringList() << "patient" << "STUDY" << "") {
    c.arguments = QStringList() << "find" << "--level" << level << "PACS@127.0.0.1";
    c.error = "Error: --level needs a level: study, series or image\n";
    cases.append(c);
  }
  foreach(const QString& limit, QStringList() << "0" << "-3" << "many") {
    c.arguments = QStringList() << "find" << "-n" << limit << "PACS@127.0.0.1";
    c.error = "Error: -n needs a number of matches (1 to 1000000)\n";
    cases.append(c);
  }
  c.arguments = QStringList() << "find" << "PACS@127.0.0.1" << "=12345";
  c.error = "Error: '=12345' is no key: give <key> or <key>=<value>\n";
  cases.append(c);
  c.arguments = QStringList() << "find" << "PACS@127.0.0.1:1" << "NoSuchKeyword=1";
  c.error = "Error: NoSuchKeyword cannot be a key of a query\n";
  cases.append(c);
  c.arguments = QStringList() << "get" << "PACS@127.0.0.1";
  c.error = "Error: get needs the UID of the study, optionally those of the series and of the image, and the directory\n";
  cases.append(c);
  c.arguments = QStringList() << "get" << "PACS@127.0.0.1" << "1.2.3";
  c.error = "Error: get needs the UID of the study, optionally those of the series and of the image, and the directory\n";
  cases.append(c);
  c.arguments = QStringList() << "get" << "PACS@127.0.0.1" << "1" << "2" << "3" << "4" << "directory";
  c.error = "Error: get needs the UID of the study, optionally those of the series and of the image, and the directory\n";
  cases.append(c);
  c.arguments = QStringList() << "get" << "--method" << "copy" << "PACS@127.0.0.1" << "1.2.3" << "directory";
  c.error = "Error: --method needs a method: auto, get or move\n";
  cases.append(c);
  foreach(const QString& port, QStringList() << "0" << "65536" << "dicom") {
    c.arguments = QStringList() << "get" << "--move-port" << port << "PACS@127.0.0.1" << "1.2.3" << "directory";
    c.error = "Error: --move-port needs a port from 1 to 65535\n";
    cases.append(c);
  }
  c.arguments = QStringList() << "get" << "PACS@127.0.0.1:1" << "not-a-uid" << "directory";
  c.error = "Error: what is retrieved needs the Study Instance UID of its study\n";
  cases.append(c);
  c.arguments = QStringList() << "echo";
  c.error = "Error: echo needs a node (<AE title>@<host>[:<port>])\n";
  cases.append(c);
  c.arguments = QStringList() << "send";
  c.error = "Error: send needs a node (<AE title>@<host>[:<port>])\n";
  cases.append(c);
  c.arguments = QStringList() << "send" << "PACS@127.0.0.1";
  c.error = "Error: send needs the files or directories to send\n";
  cases.append(c);
  c.arguments = QStringList() << "echo" << "PACS@127.0.0.1" << "more";
  c.error = "Error: echo takes a node only\n";
  cases.append(c);
  c.arguments = QStringList() << "echo" << "--fast" << "PACS@127.0.0.1";
  c.error = "Error: unknown option --fast\n";
  cases.append(c);
  c.arguments = QStringList() << "echo" << "PACS@127.0.0.1" << "-a";
  c.error = "Error: -a needs an AE title\n";
  cases.append(c);
  c.arguments = QStringList() << "echo" << "-a" << "SEVENTEEN-LETTERS" << "PACS@127.0.0.1";
  c.error = "Error: 'SEVENTEEN-LETTERS' cannot be an AE title: it has 17 characters, at most 16 are possible\n";
  cases.append(c);
  foreach(const QString& timeout, QStringList() << "0" << "-1" << "soon" << "100000") {
    c.arguments = QStringList() << "echo" << "--timeout" << timeout << "PACS@127.0.0.1";
    c.error = "Error: --timeout needs a number of seconds (more than 0, at most 86400)\n";
    cases.append(c);
  }
  c.arguments = QStringList() << "receive";
  c.error = "Error: receive needs the directory to store the files in\n";
  cases.append(c);
  c.arguments = QStringList() << "receive" << "a" << "b";
  c.error = "Error: receive needs the directory to store the files in\n";
  cases.append(c);
  foreach(const QString& port, QStringList() << "65536" << "-1" << "dicom") {
    c.arguments = QStringList() << "receive" << "--port" << port << "directory";
    c.error = "Error: --port needs a port from 0 to 65535\n";
    cases.append(c);
  }
  c.arguments = QStringList() << "receive" << "directory" << "-p";
  c.error = "Error: -p needs a port from 0 to 65535\n";
  cases.append(c);
  c.arguments = QStringList() << "receive" << "directory" << "--from";
  c.error = "Error: --from needs an AE title\n";
  cases.append(c);
  c.arguments = QStringList() << "receive" << "directory" << "--address";
  c.error = "Error: --address needs an address\n";
  cases.append(c);
  c.arguments = QStringList() << "receive" << "-a" << "A\\B" << "directory";
  c.error = "Error: 'A\\B' cannot be an AE title: it has a character that is not allowed (position 2)\n";
  cases.append(c);
  c.arguments = QStringList() << "echo" << "PACS@127.0.0.1" << "-t";
  c.error = "Error: -t needs a number of seconds (more than 0, at most 86400)\n";
  cases.append(c);
  foreach(const QString& node, QStringList() << "PACS" << "@127.0.0.1" << "PACS@" << "PACS@127.0.0.1:0" << "PACS@127.0.0.1:70000"
                                             << "PACS@127.0.0.1:dicom" << "SEVENTEEN-LETTERS@127.0.0.1" << "PACS@[::1" << "PACS@[::1]104") {
    c.arguments = QStringList() << "echo" << node;
    c.error = QString("Error: '%1' is no node: give it as <AE title>@<host>[:<port>], e.g. PACS@pacs.example.org:104, with an AE "
                      "title of 1 to 16 characters and a port from 1 to 65535\n").arg(node);
    cases.append(c);
  }

  foreach(const Case& one, cases) {
    const Result result = run(one.arguments);
    QVERIFY2(result.exitCode == 1, qPrintable(one.arguments.join(" ")));
    QCOMPARE(result.err, one.error);
    QVERIFY(result.out.isEmpty());
  }

  // paths that cannot be sent
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  Result result = run(QStringList() << "send" << "PACS@127.0.0.1:1" << directory.filePath("nothing.dcm"));
  QCOMPARE(result.exitCode, 1);
  // (followed by what the system says of a file that is not there)
  QVERIFY2(result.err.startsWith(QString("Error: %1: the file cannot be opened: ").arg(directory.filePath("nothing.dcm"))),
           qPrintable(result.err));
  result = run(QStringList() << "send" << "PACS@127.0.0.1:1" << directory.path());
  QCOMPARE(result.exitCode, 1);
  QCOMPARE(result.err, QString("Error: %1: the directory has no DICOM files to send\n").arg(directory.path()));
  result = run(QStringList() << "send" << "PACS@127.0.0.1:1" << dataFile("explicit-le.dcm") << dataFile("not-dicom.bin"));
  QCOMPARE(result.exitCode, 1);
  QCOMPARE(result.err, QString("Error: %1: the file is no DICOM file\n").arg(dataFile("not-dicom.bin")));
}

void TestMedioDicom::echo()
{
#ifndef MEDIO_HAVE_NETWORK
  QSKIP("built without network support");
#else
  // the node answers; the AE titles are those of the arguments
  {
    Peer peer;
    script(peer, "echo");
    const quint16 port = peer.listen();
    QVERIFY(port != 0);
    const QString node = QString("ACCEPTOR@127.0.0.1:%1").arg(port);
    const Result result = run(QStringList() << "echo" << "--aetitle" << "WORKSTATION" << node);
    QCOMPARE(result.err, QString());
    QCOMPARE(result.exitCode, 0);
    QCOMPARE(result.out, node + " answered\n");
    QVERIFY(peer.wait(30000));
    QVERIFY2(peer.problems().isEmpty(), qPrintable(peer.problems().join("\n")));

    QString error;
    DicomPdu::Associate rq;
    QVERIFY(DicomPdu::decodeAssociate(peer.received().first(), rq, error));
    QCOMPARE(rq.callingAETitle, QByteArray("WORKSTATION"));
    QCOMPARE(rq.calledAETitle, QByteArray("ACCEPTOR"));
  }
  // by name, without output; the default AE title
  {
    Peer peer;
    script(peer, "echo");
    const quint16 port = peer.listen();
    QVERIFY(port != 0);
    const Result result = run(QStringList() << "-q" << "echo" << QString("ACCEPTOR@localhost:%1").arg(port));
    QCOMPARE(result.err, QString());
    QCOMPARE(result.exitCode, 0);
    QCOMPARE(result.out, QString());
    QVERIFY(peer.wait(30000));
    QString error;
    DicomPdu::Associate rq;
    QVERIFY(DicomPdu::decodeAssociate(peer.received().first(), rq, error));
    QCOMPARE(rq.callingAETitle, QByteArray("LIBMEDIO"));
  }
  // the node rejects the association
  {
    Peer peer;
    script(peer, "rejected-called");
    const quint16 port = peer.listen();
    QVERIFY(port != 0);
    const QString node = QString("UNKNOWN@127.0.0.1:%1").arg(port);
    const Result result = run(QStringList() << "echo" << node);
    QCOMPARE(result.exitCode, 1);
    QCOMPARE(result.err, QString("Error: %1: the association was rejected permanently: called AE title not recognized\n").arg(node));
    QCOMPARE(result.out, QString());
    QVERIFY(peer.wait(30000));
  }
#endif
}

void TestMedioDicom::send()
{
#ifndef MEDIO_HAVE_NETWORK
  QSKIP("built without network support");
#else
  // a file
  {
    Peer peer;
    script(peer, "store");
    const quint16 port = peer.listen();
    QVERIFY(port != 0);
    const QString node = QString("ACCEPTOR@127.0.0.1:%1").arg(port);
    const Result result = run(QStringList() << "send" << "-v" << node << dataFile("explicit-le.dcm"));
    QCOMPARE(result.err, QString());
    QCOMPARE(result.exitCode, 0);
    QCOMPARE(result.out, QString("stored: %1\n%2 has stored 1 file\n").arg(dataFile("explicit-le.dcm"), node));
    QVERIFY(peer.wait(30000));
    QVERIFY2(peer.problems().isEmpty(), qPrintable(peer.problems().join("\n")));
    // the command set and the data set of the conversation
    QCOMPARE(peer.received().size(), 4);
    QCOMPARE(peer.received()[1].toHex(), pdu("store", 2).toHex());
    QCOMPARE(peer.received()[2].toHex(), pdu("store", 3).toHex());
  }

  // Files of which the node stores three, two of them with a warning, and refuses the
  // fourth one: the fifth one is not sent.
  {
    QStringList files;
    foreach(const QJsonValue& value, m_storedFiles.value("store-series").toArray())
      files.append(dataFile(value.toString()));
    QCOMPARE(files.size(), 5);

    Peer peer;
    script(peer, "store-series");
    const quint16 port = peer.listen();
    QVERIFY(port != 0);
    const QString node = QString("ACCEPTOR@127.0.0.1:%1").arg(port);
    const Result result = run(QStringList() << "send" << node << files);
    QCOMPARE(result.exitCode, 1);
    QCOMPARE(result.out, QString());
    QCOMPARE(result.err, QString("Warning: %1: warning: coercion of data elements (0xb000)\n"
                                 "Warning: %2: warning: the data set does not match the SOP class (0xb007)\n"
                                 "Error: %3: the node did not store %4: refused: out of resources (0xa700); "
                                 "3 of 5 files were stored before\n"
                                 "%3 has stored 3 files\n").arg(files[1], files[2], node, files[3]));
    QVERIFY(peer.wait(30000));
    QVERIFY2(peer.problems().isEmpty(), qPrintable(peer.problems().join("\n")));
  }

  // a directory: its DICOM file, without the other file
  {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QVERIFY(QFile::copy(dataFile("explicit-le.dcm"), directory.filePath("image.dcm")));
    QVERIFY(QFile::copy(dataFile("not-dicom.bin"), directory.filePath("notes.txt")));

    Peer peer;
    script(peer, "store");
    const quint16 port = peer.listen();
    QVERIFY(port != 0);
    const QString node = QString("ACCEPTOR@127.0.0.1:%1").arg(port);
    const Result result = run(QStringList() << "send" << node << directory.path());
    QCOMPARE(result.err, QString());
    QCOMPARE(result.exitCode, 0);
    QCOMPARE(result.out, QString("%1 has stored 1 file\n").arg(node));
    QVERIFY(peer.wait(30000));
    QVERIFY2(peer.problems().isEmpty(), qPrintable(peer.problems().join("\n")));
    QCOMPARE(peer.received()[2].toHex(), pdu("store", 3).toHex());
  }
#endif
}

// a node that does not answer, with a timeout of less than a second
void TestMedioDicom::timeout()
{
#ifndef MEDIO_HAVE_NETWORK
  QSKIP("built without network support");
#else
  Peer peer;
  peer.expect(DicomPdu::AssociateRQ);
  const quint16 port = peer.listen();
  QVERIFY(port != 0);
  const QString node = QString("ACCEPTOR@127.0.0.1:%1").arg(port);
  const Result result = run(QStringList() << "echo" << "-t" << "0.3" << node);
  QCOMPARE(result.exitCode, 1);
  QCOMPARE(result.err, QString("Error: %1: the peer did not answer within 0.3 s\n").arg(node));
  QVERIFY(peer.wait(30000));
#endif
}

// the program as a receiver: it stores what the client of libmedio sends
void TestMedioDicom::receive()
{
#ifndef MEDIO_HAVE_NETWORK
  QSKIP("built without network support");
#else
  const QString program = QString(MEDIO_TOOL_DIR) + "/medioDicom-" MEDIO_TOOL_VERSION MEDIO_TOOL_SUFFIX;
  const QString series = dataFile("series/pet-oblique");

  // 0: a series is received; 1: the node is not one of those that are accepted
  for(int c=0; c < 2; c++) {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QStringList arguments = QStringList() << "receive" << "--once" << "-v" << "--port" << "0" << "--address" << "127.0.0.1"
                                          << "--aetitle" << "STORE";
    if(c == 1)
      arguments << "--from" << "SOMEONE-ELSE" << "--from" << "ANOTHER";
    arguments << directory.filePath("in");

    QProcess process;
    process.start(program, arguments);
    QVERIFY(process.waitForStarted(30000));
    // the first line names the port
    QByteArray line;
    while(line.endsWith('\n') == false && process.waitForReadyRead(30000))
      line += process.readAllStandardOutput();
    const QString first = QString::fromLocal8Bit(line).section('\n', 0, 0).trimmed();
    QVERIFY2(first.startsWith("STORE listens at the port "), qPrintable(first));
    const quint16 port = static_cast<quint16>(first.section(' ', -1).toUInt());
    QVERIFY(port != 0);

    CDicomClient client("WORKSTATION");
    const bool sent = client.send(CDicomNode("STORE", "127.0.0.1", port), series);
    QVERIFY(process.waitForFinished(30000));
    const QString out = QString::fromLocal8Bit(line + process.readAllStandardOutput()).replace("\r\n", "\n");
    const QString err = withoutTrace(QString::fromLocal8Bit(process.readAllStandardError()).replace("\r\n", "\n"));

    QStringList stored;
    foreach(const QString& study, QDir(directory.filePath("in")).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
      foreach(const QString& seriesName, QDir(directory.filePath("in/" + study)).entryList(QDir::Dirs | QDir::NoDotAndDotDot))
        foreach(const QString& file, QDir(directory.filePath("in/" + study + "/" + seriesName)).entryList(QDir::Files))
          stored.append(directory.filePath("in/" + study + "/" + seriesName + "/" + file));
    }
    if(c == 0) {
      QVERIFY2(sent, qPrintable(client.error()));
      QCOMPARE(process.exitCode(), 0);
      QCOMPARE(err, QString());
      QCOMPARE(stored.size(), 8);
      QCOMPARE(out.count("stored: "), 8);
      foreach(const QString& file, stored)
        QVERIFY2(out.contains("stored: " + file + "\n"), qPrintable(file));
      QVERIFY2(out.endsWith("WORKSTATION has sent 8 files\n"), qPrintable(out));
    } else {
      QVERIFY(sent == false);
      QVERIFY2(client.error().endsWith("the association was rejected permanently: calling AE title not recognized"),
               qPrintable(client.error()));
      QCOMPARE(process.exitCode(), 1);
      QCOMPARE(err, QString("Error: the association of WORKSTATION was rejected: its AE title is none of those that are accepted\n"));
      QVERIFY(stored.isEmpty());
      QCOMPARE(out, first + "\n");
    }
  }

  // a port that is taken, and a directory that cannot be made
  QTcpServer taken;
  QVERIFY(taken.listen(QHostAddress::LocalHost, 0));
  QTemporaryDir directory;
  Result result = run(QStringList() << "receive" << "-p" << QString::number(taken.serverPort()) << "--address" << "127.0.0.1"
                                    << directory.path());
  QCOMPARE(result.exitCode, 1);
  QVERIFY2(result.err.startsWith(QString("Error: cannot listen at the port %1: ").arg(taken.serverPort())), qPrintable(result.err));
  QVERIFY(QFile::copy(dataFile("not-dicom.bin"), directory.filePath("file")));
  result = run(QStringList() << "receive" << "-p" << "0" << directory.filePath("file/below"));
  QCOMPARE(result.exitCode, 1);
  QCOMPARE(result.err, QString("Error: the directory %1 cannot be created\n").arg(directory.filePath("file/below")));
#endif
}

// receive with TLS: a client of libmedio that trusts the certificate of the program
// sends a series; one that does not, and one without TLS, send nothing
void TestMedioDicom::receiveWithTls()
{
#ifndef MEDIO_HAVE_NETWORK
  QSKIP("built without network support");
#else
  if(CDicomTls::hasSupport() == false)
    QSKIP("TLS is not available");
  const QString program = QString(MEDIO_TOOL_DIR) + "/medioDicom-" MEDIO_TOOL_VERSION MEDIO_TOOL_SUFFIX;
  const QString tls = QString(MEDIO_DICOM_NETWORK_DIR) + "/tls/";
  const QString series = dataFile("series/intercepts");

  // 0: the client trusts the authority; 1: it trusts another one; 2: it speaks no TLS;
  // 3: the program accepts callers with a certificate only, which the client has; 4: has not
  for(int c=0; c < 5; c++) {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QStringList arguments = QStringList() << "receive" << "--once" << "--port" << "0" << "--address" << "127.0.0.1" << "-a" << "STORE"
                                          << "--tls" << "--cert" << tls + "node.crt" << "--key" << tls + "node.key";
    if(c >= 3)
      arguments << "--verify-callers" << "--ca" << tls + "authority.crt";
    arguments << directory.path();

    QProcess process;
    process.start(program, arguments);
    QVERIFY(process.waitForStarted(30000));
    QByteArray line;
    while(line.endsWith('\n') == false && process.waitForReadyRead(30000))
      line += process.readAllStandardOutput();
    const QString first = QString::fromLocal8Bit(line).section('\n', 0, 0).trimmed();
    QVERIFY2(first.startsWith("STORE listens at the port ") && first.endsWith(" with TLS"), qPrintable(first));
    const quint16 port = static_cast<quint16>(first.section(' ', -3, -3).toUInt());
    QVERIFY(port != 0);

    CDicomNode node("STORE", "127.0.0.1", port);
    node.setTls(c != 2);
    CDicomTls settings;
    settings.setAuthoritiesFile(tls + (c == 1 ? "stranger.crt" : "authority.crt"));
    if(c == 3)
      settings.setCertificate(tls + "client.crt", tls + "client.key");
    CDicomClient client("WORKSTATION");
    client.setTimeout(20000);
    client.setTls(settings);
    const bool sent = client.send(node, series);
    if(process.waitForFinished(60000) == false) {
      // (the program still waits: what the client has to say about it)
      process.kill();
      process.waitForFinished(30000);
      QFAIL(qPrintable(QString("case %1: the program did not end; the client: %2").arg(c).arg(sent ? QString("sent") : client.error())));
    }
    const QString out = QString::fromLocal8Bit(line + process.readAllStandardOutput()).replace("\r\n", "\n");
    const QString err = withoutTrace(QString::fromLocal8Bit(process.readAllStandardError()).replace("\r\n", "\n"));

    if(c == 0 || c == 3) {
      QVERIFY2(sent, qPrintable(client.error()));
      QCOMPARE(process.exitCode(), 0);
      QCOMPARE(err, QString());
      QCOMPARE(out, first + "\nWORKSTATION has sent 3 files\n");
    } else {
      QVERIFY(sent == false);
      QVERIFY(client.sentFiles().isEmpty());
      QCOMPARE(process.exitCode(), 1);
      QVERIFY2(err.startsWith("Error: "), qPrintable(err));
      QCOMPARE(out, first + "\n");
      QCOMPARE(QDir(directory.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).size(), 0);
      if(c == 1)
        QVERIFY2(client.error().contains("the certificate of the node is not accepted"), qPrintable(client.error()));
      // (how the program words it depends on the TLS library)
      if(c == 4)
        QVERIFY2(err.contains("the certificate of the node is not accepted") || err.contains("the TLS handshake failed"), qPrintable(err));
    }
  }

  // TLS without what it needs
  QTemporaryDir directory;
  const Result result = run(QStringList() << "receive" << "--tls" << "-p" << "0" << directory.path());
  QCOMPARE(result.exitCode, 1);
  QCOMPARE(result.err, QString("Error: a server with TLS needs its certificate and the private key\n"));
#endif
}

// queries: the matches of the conversations of pynetdicom, a line each
void TestMedioDicom::find()
{
#ifndef MEDIO_HAVE_NETWORK
  QSKIP("built without network support");
#else
  const QString study = "1.2.826.0.1.3680043.8.498.100";
  // the series of a study, with the keys of the level
  {
    Peer peer;
    script(peer, "find-series");
    const quint16 port = peer.listen();
    QVERIFY(port != 0);
    const Result result = run(QStringList() << "find" << "-a" << "REQUESTOR" << "--level" << "series"
                                            << QString("ACCEPTOR@127.0.0.1:%1").arg(port) << "StudyInstanceUID=" + study);
    QCOMPARE(result.err, QString());
    QCOMPARE(result.exitCode, 0);
    QCOMPARE(result.out, QString("StudyInstanceUID\tSeriesInstanceUID\tModality\tSeriesNumber\tSeriesDescription\n"
                                 "%1\t%1.5\tCT\t5\tDifferent intercepts\n"
                                 "%1\t%1.2\tCT\t2\tTilted CT\n"
                                 "%1\t%1.1\tPT\t1\tOblique PET\n").arg(study));
    QVERIFY(peer.wait(30000));
    QVERIFY2(peer.problems().isEmpty(), qPrintable(peer.problems().join("\n")));
    // the identifier of the conversation: the keys of the command line and of the level
    QCOMPARE(peer.received().size(), 4);
    QCOMPARE(peer.received()[2].toHex(), pdu("find-series", 3).toHex());
  }
  // as JSON, with a limit: the query is cancelled after the first match
  {
    Peer peer;
    script(peer, "find-cancelled");
    const quint16 port = peer.listen();
    const Result result = run(QStringList() << "find" << "-a" << "REQUESTOR" << "-l" << "series" << "--json" << "--limit" << "1"
                                            << QString("ACCEPTOR@127.0.0.1:%1").arg(port) << "StudyInstanceUID=" + study);
    QCOMPARE(result.err, QString());
    QCOMPARE(result.exitCode, 0);
    const QJsonArray matches = QJsonDocument::fromJson(result.out.toUtf8()).array();
    QCOMPARE(matches.size(), 1);
    QCOMPARE(matches.at(0).toObject().value("SeriesInstanceUID").toString(), study + ".5");
    QCOMPARE(matches.at(0).toObject().value("SeriesNumber").toInt(), 5);
    QCOMPARE(matches.at(0).toObject().value("Modality").toString(), QString("CT"));
    QVERIFY(peer.wait(30000));
    QVERIFY2(peer.problems().isEmpty(), qPrintable(peer.problems().join("\n")));
  }
  // no match: the line with the keys only (none with -q); a failure of the node
  {
    Peer peer;
    script(peer, "find-nothing");
    quint16 port = peer.listen();
    Result result = run(QStringList() << "find" << "-q" << "-l" << "series" << QString("ACCEPTOR@127.0.0.1:%1").arg(port)
                                      << "StudyInstanceUID=1.2.826.0.1.3680043.8.498.999");
    QCOMPARE(result.exitCode, 0);
    QCOMPARE(result.out, QString());
    QCOMPARE(result.err, QString());
    QVERIFY(peer.wait(30000));

    Peer failing;
    script(failing, "find-failed");
    port = failing.listen();
    result = run(QStringList() << "find" << "-l" << "series" << QString("ACCEPTOR@127.0.0.1:%1").arg(port) << "StudyInstanceUID=" + study);
    QCOMPARE(result.exitCode, 1);
    QCOMPARE(result.out, QString());
    QCOMPARE(result.err, QString("Error: ACCEPTOR@127.0.0.1:%1: the node did not answer the query: refused: out of resources (0xa700)\n").arg(port));
    QVERIFY(failing.wait(30000));
  }
#endif
}

// a retrieval: the series of the conversation of pynetdicom, with C-GET
void TestMedioDicom::get()
{
#ifndef MEDIO_HAVE_NETWORK
  QSKIP("built without network support");
#else
  const QString study = "1.2.826.0.1.3680043.8.498.100";
  {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Peer peer;
    script(peer, "get");
    const quint16 port = peer.listen();
    QVERIFY(port != 0);
    const QString node = QString("ACCEPTOR@127.0.0.1:%1").arg(port);
    const Result result = run(QStringList() << "get" << "-a" << "REQUESTOR" << "--method" << "get" << node << study << study + ".5"
                                            << directory.filePath("in"));
    QCOMPARE(result.err, QString());
    QCOMPARE(result.exitCode, 0);
    const QString series = directory.filePath("in/" + study + "/" + study + ".5");
    QCOMPARE(result.out, QString("series: %1\n%2 has sent 3 files\n").arg(series, node));
    QCOMPARE(QDir(series).entryList(QDir::Files, QDir::Name),
             QStringList() << study + ".5.1.dcm" << study + ".5.2.dcm" << study + ".5.3.dcm");
    QVERIFY(peer.wait(30000));
    QVERIFY2(peer.problems().isEmpty(), qPrintable(peer.problems().join("\n")));
    // the request of the conversation
    QCOMPARE(peer.received()[1].toHex(), pdu("get", 2).toHex());
    QCOMPARE(peer.received()[2].toHex(), pdu("get", 3).toHex());
  }
  // a series the node does not have
  {
    QTemporaryDir directory;
    Peer peer;
    script(peer, "get-nothing");
    const quint16 port = peer.listen();
    const QString node = QString("ACCEPTOR@127.0.0.1:%1").arg(port);
    const Result result = run(QStringList() << "get" << "-m" << "get" << "-v" << node << study << "1.2.826.0.1.3680043.8.498.999"
                                            << directory.path());
    QCOMPARE(result.exitCode, 1);
    QCOMPARE(result.out, QString());
    QCOMPARE(result.err, QString("Error: %1: the node sent no instance: it has none with these UIDs\n").arg(node));
    QVERIFY(peer.wait(30000));
  }
#endif
}

void TestMedioDicom::withoutSupport()
{
#ifdef MEDIO_HAVE_NETWORK
  QVERIFY(CDicomClient::hasSupport());
#else
  Result result = run(QStringList() << "echo" << "PACS@127.0.0.1");
  QCOMPARE(result.exitCode, 1);
  QCOMPARE(result.err, QString("Error: this build of libmedio has no network support\n"));
  result = run(QStringList() << "send" << "PACS@127.0.0.1" << dataFile("explicit-le.dcm"));
  QCOMPARE(result.exitCode, 1);
  QCOMPARE(result.err, QString("Error: this build of libmedio has no network support\n"));
  QTemporaryDir directory;
  result = run(QStringList() << "receive" << directory.path());
  QCOMPARE(result.exitCode, 1);
  QCOMPARE(result.err, QString("Error: this build of libmedio has no network support\n"));
  result = run(QStringList() << "find" << "PACS@127.0.0.1" << "PatientID=1");
  QCOMPARE(result.exitCode, 1);
  QCOMPARE(result.err, QString("Error: this build of libmedio has no network support\n"));
  result = run(QStringList() << "get" << "PACS@127.0.0.1" << "1.2.3" << directory.path());
  QCOMPARE(result.exitCode, 1);
  QCOMPARE(result.err, QString("Error: this build of libmedio has no network support\n"));
#endif
}

QTEST_GUILESS_MAIN(TestMedioDicom)
#include "testMedioDicom.moc"
