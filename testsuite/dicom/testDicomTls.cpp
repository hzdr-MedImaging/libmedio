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


//! @file testDicomTls.cpp
//! @brief tests of DICOM over TLS: the settings (CDicomTls), nodes with TLS, and a
//!        client and a server of libmedio that talk with TLS over the loopback interface
//!
//! TLS itself is the matter of Qt and its TLS library; tested is what libmedio makes of
//! it: who is trusted with which settings, and that the services work over a secured
//! connection as they do without. The certificates are those of network/tls (see
//! generate_certificates.py there): an authority, a node and a client it has signed, a
//! certificate of the node for another host, and one nobody trusts. With nodes of
//! another implementation TLS is tested by testsuite/tools/medioDicomInterop.py.
//! Nothing leaves the machine.

#include <QtTest>

#include <QTemporaryDir>
#include <QtEndian>

#ifdef MEDIO_HAVE_NETWORK
#include <QTcpServer>
#include <QThread>
#endif

#include "CDicomClient.h"
#include "CDicomNode.h"
#include "CDicomServer.h"
#include "CDicomTls.h"

namespace {

QString tlsFile(const QString& name)
{
  return QString(MEDIO_DICOM_NETWORK_DIR) + "/tls/" + name;
}

#ifdef MEDIO_HAVE_NETWORK
QString dataFile(const QString& name)
{
  return QString(MEDIO_DICOM_FIXTURE_DIR) + "/" + name;
}

QByteArray fileContent(const QString& fileName)
{
  QFile file(fileName);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// the data set of a DICOM file: what is behind its file meta information
QByteArray dataSetOf(const QString& fileName)
{
  const QByteArray bytes = fileContent(fileName);
  if(bytes.mid(128, 4) != "DICM")
    return QByteArray();
  const quint32 metaLength = qFromLittleEndian<quint32>(reinterpret_cast<const uchar*>(bytes.constData() + 140));
  return bytes.mid(144 + static_cast<int>(metaLength));
}
#endif

// the settings of an application entity of the tests
CDicomTls settings(const QString& certificate, const QString& key, const QString& authorities,
                   CDicomTls::PeerVerification verification = CDicomTls::AutoVerifyPeer)
{
  CDicomTls tls;
  if(certificate.isEmpty() == false)
    tls.setCertificate(tlsFile(certificate), tlsFile(key));
  if(authorities.isEmpty() == false)
    tls.setAuthoritiesFile(tlsFile(authorities));
  tls.setPeerVerification(verification);
  return tls;
}

#ifdef MEDIO_HAVE_NETWORK
// a client of libmedio in a thread, which verifies a node or sends files to it
class Sender : public QThread
{
  public:
    Sender(const CDicomNode& node, const CDicomTls& tls, const QString& path = QString())
      : result(false), m_node(node), m_tls(tls), m_path(path) { }
    ~Sender() { wait(); }

    bool result;
    QString error;
    QStringList sent;

  protected:
    void run()
    {
      CDicomClient client("WORKSTATION");
      client.setTimeout(20000);
      client.setTls(m_tls);
      result = m_path.isEmpty() ? client.echo(m_node) : client.send(m_node, m_path);
      error = client.error();
      sent = client.sentFiles();
    }

  private:
    CDicomNode m_node;
    CDicomTls m_tls;
    QString m_path;
};
#endif

} // namespace

class TestDicomTls : public QObject
{
  Q_OBJECT

  private slots:
    void settingsOfTls();
    void invalidSettings();
    void nodes();

    void services();
    void verification_data();
    void verification();
    void callers_data();
    void callers();
    void mixedPeers();
    void serverSettings();
    void withoutSupport();
};

void TestDicomTls::settingsOfTls()
{
  CDicomTls tls;
  QVERIFY(tls.certificateFile().isEmpty() && tls.keyFile().isEmpty() && tls.keyPassphrase().isEmpty());
  QVERIFY(tls.authoritiesFile().isEmpty());
  QVERIFY(tls.hasCertificate() == false);
  QCOMPARE(int(tls.peerVerification()), int(CDicomTls::AutoVerifyPeer));
  // nothing set is valid: the certificates of the system, no certificate of its own
  QVERIFY(tls.isValid());

  tls.setCertificate(tlsFile("node.crt"), tlsFile("node.key"), "secret");
  tls.setAuthoritiesFile(tlsFile("authority.crt"));
  tls.setPeerVerification(CDicomTls::VerifyPeer);
  QCOMPARE(tls.certificateFile(), tlsFile("node.crt"));
  QCOMPARE(tls.keyFile(), tlsFile("node.key"));
  QCOMPARE(tls.keyPassphrase(), QByteArray("secret"));
  QCOMPARE(tls.authoritiesFile(), tlsFile("authority.crt"));
  QVERIFY(tls.hasCertificate());
  QString error("unchanged");
  QVERIFY2(tls.isValid(&error), qPrintable(error));
  QCOMPARE(error, QString("unchanged"));

  // copies
  CDicomTls copy(tls);
  QCOMPARE(copy.certificateFile(), tls.certificateFile());
  QCOMPARE(int(copy.peerVerification()), int(CDicomTls::VerifyPeer));
  copy.setPeerVerification(CDicomTls::VerifyNone);
  copy.setAuthoritiesFile(QString());
  QCOMPARE(int(tls.peerVerification()), int(CDicomTls::VerifyPeer));
  QCOMPARE(tls.authoritiesFile(), tlsFile("authority.crt"));
  CDicomTls assigned;
  assigned = copy;
  QCOMPARE(int(assigned.peerVerification()), int(CDicomTls::VerifyNone));
  CDicomTls& same = assigned;
  assigned = same;
  QCOMPARE(assigned.keyFile(), tlsFile("node.key"));

  // the client and the server keep them
  CDicomClient client;
  QVERIFY(client.tls().hasCertificate() == false);
  client.setTls(tls);
  QCOMPARE(client.tls().certificateFile(), tlsFile("node.crt"));
  CDicomServer server;
  QVERIFY(server.isEncrypted() == false);
  server.setTls(tls);
  server.setEncrypted(true);
  QVERIFY(server.isEncrypted());
  QCOMPARE(server.tls().authoritiesFile(), tlsFile("authority.crt"));

  // TLS needs the network support
  if(CDicomClient::hasSupport() == false)
    QVERIFY(CDicomTls::hasSupport() == false);
}

void TestDicomTls::invalidSettings()
{
  QString error;
  CDicomTls tls;
  tls.setCertificate(tlsFile("node.crt"), QString());
  QVERIFY(tls.hasCertificate());
  QVERIFY(tls.isValid(&error) == false);
  QCOMPARE(error, QString("the certificate %1 needs its private key").arg(tlsFile("node.crt")));
  tls.setCertificate(QString(), tlsFile("node.key"));
  QVERIFY(tls.isValid(&error) == false);
  QCOMPARE(error, QString("the private key %1 needs its certificate").arg(tlsFile("node.key")));

  // files that are not there
  tls.setCertificate(tlsFile("nobody.crt"), tlsFile("node.key"));
  QVERIFY(tls.isValid(&error) == false);
  QCOMPARE(error, QString("the file %1 cannot be read").arg(tlsFile("nobody.crt")));
  tls.setCertificate(tlsFile("node.crt"), tlsFile("nobody.key"));
  QVERIFY(tls.isValid(&error) == false);
  QCOMPARE(error, QString("the file %1 cannot be read").arg(tlsFile("nobody.key")));
  tls = CDicomTls();
  tls.setAuthoritiesFile(tlsFile("nobody.crt"));
  QVERIFY(tls.isValid(&error) == false);
  QCOMPARE(error, QString("the file %1 cannot be read").arg(tlsFile("nobody.crt")));

  // files that are not what they have to be (told where TLS is)
  if(CDicomTls::hasSupport()) {
    tls = CDicomTls();
    tls.setAuthoritiesFile(tlsFile("node.key"));
    QVERIFY(tls.isValid(&error) == false);
    QCOMPARE(error, QString("the file %1 holds no certificate (PEM)").arg(tlsFile("node.key")));
    tls = CDicomTls();
    tls.setCertificate(tlsFile("node.key"), tlsFile("node.key"));
    QVERIFY(tls.isValid(&error) == false);
    QCOMPARE(error, QString("the file %1 holds no certificate (PEM)").arg(tlsFile("node.key")));
    tls.setCertificate(tlsFile("node.crt"), tlsFile("node.crt"));
    QVERIFY(tls.isValid(&error) == false);
    QCOMPARE(error, QString("the file %1 holds no private key that can be read (PEM, RSA or EC; an encrypted key needs its "
                            "passphrase)").arg(tlsFile("node.crt")));
  }
}

// nodes with TLS, and their text
void TestDicomTls::nodes()
{
  CDicomNode node("PACS", "pacs.example.org");
  QVERIFY(node.usesTls() == false);
  QCOMPARE(node.toString(), QString("PACS@pacs.example.org:104"));
  node.setTls(true);
  QVERIFY(node.usesTls());
  // (the port is the one of the node, whatever it speaks)
  QCOMPARE(int(node.port()), 104);
  QCOMPARE(node.toString(), QString("dicoms://PACS@pacs.example.org:104"));
  QCOMPARE(int(CDicomNode::DefaultTlsPort), 2762);

  const CDicomNode copy(node);
  QVERIFY(copy.usesTls());
  CDicomNode assigned;
  assigned = node;
  QVERIFY(assigned.usesTls());
  assigned.setTls(false);
  QVERIFY(node.usesTls());

  bool ok = false;
  CDicomNode parsed = CDicomNode::fromString("dicoms://PACS@pacs.example.org", &ok);
  QVERIFY(ok && parsed.usesTls());
  QCOMPARE(int(parsed.port()), 2762);
  QCOMPARE(parsed.aeTitle(), QString("PACS"));
  QCOMPARE(parsed.host(), QString("pacs.example.org"));
  parsed = CDicomNode::fromString("DICOMS://PACS@pacs.example.org:11113", &ok);
  QVERIFY(ok && parsed.usesTls());
  QCOMPARE(int(parsed.port()), 11113);
  parsed = CDicomNode::fromString("dicoms://PACS@[2001:db8::1]:2762", &ok);
  QVERIFY(ok && parsed.usesTls());
  QCOMPARE(parsed.host(), QString("2001:db8::1"));
  QCOMPARE(parsed.toString(), QString("dicoms://PACS@[2001:db8::1]:2762"));
  QVERIFY(CDicomNode::fromString(parsed.toString(), &ok).usesTls() && ok);

  parsed = CDicomNode::fromString("dicom://PACS@pacs.example.org", &ok);
  QVERIFY(ok && parsed.usesTls() == false);
  QCOMPARE(int(parsed.port()), 104);
  QCOMPARE(parsed.toString(), QString("PACS@pacs.example.org:104"));
  parsed = CDicomNode::fromString("dicom://PACS@pacs.example.org:11112", &ok);
  QVERIFY(ok && parsed.port() == 11112);

  // what is no node
  foreach(const QString& text, QStringList() << "dicoms://" << "dicoms://pacs.example.org" << "dicoms://PACS@" << "https://PACS@host"
                                             << "dicoms://PACS@host:0" << "dicoms://dicom://PACS@host") {
    parsed = CDicomNode::fromString(text, &ok);
    QVERIFY2(ok == false, qPrintable(text));
    QVERIFY(parsed.isValid() == false && parsed.usesTls() == false);
  }
}

// the services over TLS: a verification, and a series that arrives as it was sent
void TestDicomTls::services()
{
#ifndef MEDIO_HAVE_NETWORK
  QSKIP("built without network support");
#else
  if(CDicomTls::hasSupport() == false)
    QSKIP("TLS is not available");

  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  CDicomServer server("STORE");
  server.setDirectory(directory.path());
  server.setTls(settings("node.crt", "node.key", QString()));
  server.setEncrypted(true);
  QVERIFY2(server.listen(0, "127.0.0.1"), qPrintable(server.error()));
  CDicomNode node("STORE", "127.0.0.1", server.port());
  node.setTls(true);
  const CDicomTls client = settings(QString(), QString(), "authority.crt");

  {
    Sender sender(node, client);
    sender.start();
    QVERIFY(server.waitForAssociation(30000));
    QVERIFY2(server.serve(), qPrintable(server.error()));
    QVERIFY(sender.wait(30000));
    QVERIFY2(sender.result, qPrintable(sender.error));
    QCOMPARE(server.callingAETitle(), QString("WORKSTATION"));
  }

  const QString series = dataFile("series/pet-oblique");
  const QStringList names = QDir(series).entryList(QDir::Files, QDir::Name);
  QCOMPARE(names.size(), 8);
  {
    Sender sender(node, client, series);
    sender.start();
    QVERIFY2(server.serve(), qPrintable(server.error()));
    QVERIFY(sender.wait(30000));
    QVERIFY2(sender.result, qPrintable(sender.error));
    QCOMPARE(sender.sent.size(), 8);
    const QStringList files = server.receivedFiles();
    QCOMPARE(files.size(), 8);
    for(int i=0; i < 8; i++)
      QVERIFY2(dataSetOf(files[i]) == dataSetOf(series + "/" + names[i]), qPrintable(names[i]));
  }

  // the node by its name, which its certificate has as well; the name is that of this
  // host on every machine, the address it stands for is not: the server listens at all
  {
    CDicomServer byName("STORE");
    byName.setTls(settings("node.crt", "node.key", QString()));
    byName.setEncrypted(true);
    QVERIFY2(byName.listen(0), qPrintable(byName.error()));
    CDicomNode named("STORE", "localhost", byName.port());
    named.setTls(true);
    Sender sender(named, client);
    sender.start();
    QVERIFY(byName.waitForAssociation(30000));
    QVERIFY2(byName.serve(), qPrintable(byName.error()));
    QVERIFY(sender.wait(30000));
    QVERIFY2(sender.result, qPrintable(sender.error));
  }
#endif
}

void TestDicomTls::verification_data()
{
  QTest::addColumn<QString>("certificate");     // of the server
  QTest::addColumn<QString>("authorities");     // of the client
  QTest::addColumn<int>("mode");                // of the client
  QTest::addColumn<bool>("accepted");

  const int automatic = CDicomTls::AutoVerifyPeer;
  QTest::newRow("signed by the authority") << "node" << "authority.crt" << automatic << true;
  QTest::newRow("verified, as a client does anyway") << "node" << "authority.crt" << int(CDicomTls::VerifyPeer) << true;
  QTest::newRow("the certificate itself is trusted") << "stranger" << "stranger.crt" << automatic << true;
  QTest::newRow("the authorities of the system") << "node" << "" << automatic << false;
  QTest::newRow("another authority") << "node" << "stranger.crt" << automatic << false;
  QTest::newRow("signed by nobody") << "stranger" << "authority.crt" << automatic << false;
  QTest::newRow("a certificate for another host") << "misnamed" << "authority.crt" << automatic << false;
  QTest::newRow("another host, not verified") << "misnamed" << "authority.crt" << int(CDicomTls::VerifyNone) << true;
  QTest::newRow("signed by nobody, not verified") << "stranger" << "" << int(CDicomTls::VerifyNone) << true;
}

// which nodes a client accepts
void TestDicomTls::verification()
{
#ifndef MEDIO_HAVE_NETWORK
  QSKIP("built without network support");
#else
  if(CDicomTls::hasSupport() == false)
    QSKIP("TLS is not available");
  QFETCH(QString, certificate);
  QFETCH(QString, authorities);
  QFETCH(int, mode);
  QFETCH(bool, accepted);

  CDicomServer server("STORE");
  // (misnamed.crt is a certificate of the key of the node)
  server.setTls(settings(certificate + ".crt", certificate == "misnamed" ? QString("node.key") : certificate + ".key", QString()));
  server.setEncrypted(true);
  QVERIFY2(server.listen(0, "127.0.0.1"), qPrintable(server.error()));
  CDicomNode node("STORE", "127.0.0.1", server.port());
  node.setTls(true);

  Sender sender(node, settings(QString(), QString(), authorities, static_cast<CDicomTls::PeerVerification>(mode)));
  sender.start();
  QVERIFY(server.waitForAssociation(30000));
  const bool served = server.serve();
  QVERIFY(sender.wait(30000));
  if(accepted) {
    QVERIFY2(sender.result, qPrintable(sender.error));
    QVERIFY2(served, qPrintable(server.error()));
  } else {
    QVERIFY(sender.result == false);
    QVERIFY2(sender.error.startsWith(QString("dicoms://STORE@127.0.0.1:%1: the certificate of the node is not accepted: ").arg(server.port())),
             qPrintable(sender.error));
    // the server has no association
    QVERIFY(served == false);
    QVERIFY(server.error().isEmpty() == false);
    QVERIFY(server.callingAETitle().isEmpty());
  }
#endif
}

void TestDicomTls::callers_data()
{
  QTest::addColumn<QString>("certificate");     // of the client
  QTest::addColumn<int>("mode");                // of the server
  QTest::addColumn<bool>("accepted");

  QTest::newRow("no certificate, none asked for") << "" << int(CDicomTls::AutoVerifyPeer) << true;
  QTest::newRow("a certificate nobody asks for") << "stranger" << int(CDicomTls::AutoVerifyPeer) << true;
  QTest::newRow("signed by the authority") << "client" << int(CDicomTls::VerifyPeer) << true;
  QTest::newRow("no certificate") << "" << int(CDicomTls::VerifyPeer) << false;
  QTest::newRow("signed by nobody") << "stranger" << int(CDicomTls::VerifyPeer) << false;
  QTest::newRow("nothing verified") << "stranger" << int(CDicomTls::VerifyNone) << true;
}

// which callers a server accepts
void TestDicomTls::callers()
{
#ifndef MEDIO_HAVE_NETWORK
  QSKIP("built without network support");
#else
  if(CDicomTls::hasSupport() == false)
    QSKIP("TLS is not available");
  QFETCH(QString, certificate);
  QFETCH(int, mode);
  QFETCH(bool, accepted);

  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  CDicomServer server("STORE");
  server.setDirectory(directory.path());
  server.setTls(settings("node.crt", "node.key", "authority.crt", static_cast<CDicomTls::PeerVerification>(mode)));
  server.setEncrypted(true);
  QVERIFY2(server.listen(0, "127.0.0.1"), qPrintable(server.error()));
  CDicomNode node("STORE", "127.0.0.1", server.port());
  node.setTls(true);

  CDicomTls client = settings(QString(), QString(), "authority.crt");
  if(certificate.isEmpty() == false)
    client.setCertificate(tlsFile(certificate + ".crt"), tlsFile(certificate + ".key"));
  Sender sender(node, client, dataFile("series/intercepts"));
  sender.start();
  QVERIFY(server.waitForAssociation(30000));
  const bool served = server.serve();
  QVERIFY(sender.wait(30000));
  if(accepted) {
    QVERIFY2(sender.result, qPrintable(sender.error));
    QVERIFY2(served, qPrintable(server.error()));
    QCOMPARE(server.receivedFiles().size(), 3);
  } else {
    // nothing was received, and the client is told that it failed (how the server words
    // it depends on the TLS library: it does not accept the certificate, or the
    // handshake fails for the lack of one)
    QVERIFY(served == false);
    QVERIFY2(server.error().contains("the certificate of the node is not accepted") || server.error().contains("the TLS handshake failed"),
             qPrintable(server.error()));
    QVERIFY(server.receivedFiles().isEmpty());
    QVERIFY(sender.result == false);
    QVERIFY(sender.sent.isEmpty());
    QVERIFY(sender.error.isEmpty() == false);
    QCOMPARE(QDir(directory.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).size(), 0);
  }
#endif
}

// a peer with TLS and one without do not get an association
void TestDicomTls::mixedPeers()
{
#ifndef MEDIO_HAVE_NETWORK
  QSKIP("built without network support");
#else
  if(CDicomTls::hasSupport() == false)
    QSKIP("TLS is not available");

  // a client without TLS at a server with
  {
    CDicomServer server("STORE");
    server.setTls(settings("node.crt", "node.key", QString()));
    server.setEncrypted(true);
    QVERIFY2(server.listen(0, "127.0.0.1"), qPrintable(server.error()));
    Sender sender(CDicomNode("STORE", "127.0.0.1", server.port()), CDicomTls());
    sender.start();
    QVERIFY(server.waitForAssociation(30000));
    QVERIFY(server.serve() == false);
    QVERIFY2(server.error().contains("the TLS handshake failed"), qPrintable(server.error()));
    QVERIFY(sender.wait(30000));
    QVERIFY(sender.result == false);
    QVERIFY(sender.error.isEmpty() == false);
  }
  // a client with TLS at a server without
  {
    CDicomServer server("STORE");
    QVERIFY2(server.listen(0, "127.0.0.1"), qPrintable(server.error()));
    CDicomNode node("STORE", "127.0.0.1", server.port());
    node.setTls(true);
    Sender sender(node, settings(QString(), QString(), "authority.crt"));
    sender.start();
    QVERIFY(server.waitForAssociation(30000));
    QVERIFY(server.serve() == false);
    QVERIFY(sender.wait(30000));
    QVERIFY(sender.result == false);
    QVERIFY2(sender.error.startsWith(QString("dicoms://STORE@127.0.0.1:%1: the TLS handshake failed").arg(server.port())),
             qPrintable(sender.error));
  }
  // nothing listens: the same error as without TLS
  {
    quint16 port = 0;
    {
      QTcpServer free;
      QVERIFY(free.listen(QHostAddress::LocalHost, 0));
      port = free.serverPort();
    }
    CDicomNode node("STORE", "127.0.0.1", port);
    node.setTls(true);
    CDicomClient client("WORKSTATION");
    client.setTls(settings(QString(), QString(), "authority.crt"));
    QVERIFY(client.echo(node) == false);
    QVERIFY2(client.error().startsWith(QString("dicoms://STORE@127.0.0.1:%1: cannot connect: ").arg(port)), qPrintable(client.error()));
    // settings that are not valid: nothing is connected
    client.setTls(settings(QString(), QString(), "node.key"));
    QVERIFY(client.echo(node) == false);
    QCOMPARE(client.error(), QString("dicoms://STORE@127.0.0.1:%1: the file %2 holds no certificate (PEM)").arg(port).arg(tlsFile("node.key")));
  }
#endif
}

// what a server with TLS needs
void TestDicomTls::serverSettings()
{
#ifndef MEDIO_HAVE_NETWORK
  QSKIP("built without network support");
#else
  if(CDicomTls::hasSupport() == false)
    QSKIP("TLS is not available");

  CDicomServer server("STORE");
  server.setEncrypted(true);
  QVERIFY(server.listen(0, "127.0.0.1") == false);
  QCOMPARE(server.error(), QString("a server with TLS needs its certificate and the private key"));
  QVERIFY(server.isListening() == false);

  server.setTls(settings("node.crt", "stranger.key", QString()));
  // (a key of another certificate is found when a node connects, not before)
  server.setTls(settings("node.crt", "nobody.key", QString()));
  QVERIFY(server.listen(0, "127.0.0.1") == false);
  QCOMPARE(server.error(), QString("the file %1 cannot be read").arg(tlsFile("nobody.key")));

  // settings without the switch: a server without TLS
  server.setEncrypted(false);
  QVERIFY2(server.listen(0, "127.0.0.1"), qPrintable(server.error()));
  Sender sender(CDicomNode("STORE", "127.0.0.1", server.port()), CDicomTls());
  sender.start();
  QVERIFY(server.waitForAssociation(30000));
  QVERIFY2(server.serve(), qPrintable(server.error()));
  QVERIFY(sender.wait(30000));
  QVERIFY2(sender.result, qPrintable(sender.error));
#endif
}

void TestDicomTls::withoutSupport()
{
#ifdef MEDIO_HAVE_NETWORK
  if(CDicomTls::hasSupport())
    QSKIP("built with network support and TLS");
  // the network without TLS: a node with TLS is not connected to, a server does not listen
  CDicomNode node("STORE", "127.0.0.1", 1);
  node.setTls(true);
  CDicomClient client("WORKSTATION");
  QVERIFY(client.echo(node) == false);
  QVERIFY2(client.error().contains("TLS"), qPrintable(client.error()));
  CDicomServer server("STORE");
  server.setTls(settings("node.crt", "node.key", QString()));
  server.setEncrypted(true);
  QVERIFY(server.listen(0, "127.0.0.1") == false);
  QVERIFY2(server.error().contains("TLS"), qPrintable(server.error()));
#else
  QVERIFY(CDicomTls::hasSupport() == false);
  CDicomNode node("STORE", "127.0.0.1", 1);
  node.setTls(true);
  CDicomClient client("WORKSTATION");
  QVERIFY(client.echo(node) == false);
  QCOMPARE(client.error(), QString("this build of libmedio has no network support"));
  CDicomServer server("STORE");
  server.setTls(settings("node.crt", "node.key", QString()));
  server.setEncrypted(true);
  QVERIFY(server.listen(0, "127.0.0.1") == false);
  QCOMPARE(server.error(), QString("this build of libmedio has no network support"));
#endif
}

QTEST_GUILESS_MAIN(TestDicomTls)
#include "testDicomTls.moc"
