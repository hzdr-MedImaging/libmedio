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
  QVERIFY2(result.out.contains("echo [options] <node>") && result.out.contains("send [options] <node> <path>..."),
           qPrintable(result.out));
  QVERIFY(result.out.contains("--aetitle") && result.out.contains("--timeout"));
  QVERIFY(result.out.contains(CDicomClient::hasSupport() ? "(this one was)." : "(this one was not)."));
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
  c.arguments = QStringList() << "find" << "PACS@127.0.0.1";
  c.error = "Error: unknown command 'find' (echo, send)\n";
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
#endif
}

QTEST_GUILESS_MAIN(TestMedioDicom)
#include "testMedioDicom.moc"
