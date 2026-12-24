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


// medioDicom - the DICOM network support of libmedio on the command line: as a client
// (CDicomClient) it verifies the communication with a node (C-ECHO), sends DICOM files
// to it (C-STORE), queries it for studies, series and images (C-FIND) and retrieves
// them (C-GET, C-MOVE); as a server (CDicomServer) it receives the files nodes send
// and stores them in a directory. See docs/dicom-network.md.

#include <CDicomClient.h>
#include <CDicomNode.h>
#include <CDicomServer.h>

#include <QCoreApplication>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <csignal>
#include <iostream>

using namespace std;

namespace {

// set when the program is asked to end (SIGINT, SIGTERM): the server ends when the
// association it serves has ended
volatile sig_atomic_t stopRequested = 0;

extern "C" void requestStop(int)
{
  stopRequested = 1;
}

QByteArray local(const QString& text)
{
  return text.toLocal8Bit();
}

void usage(const char* name)
{
  cout << "Usage: " << name << " echo [options] <node>" << endl
       << "       " << name << " send [options] <node> <path>..." << endl
       << "       " << name << " receive [options] <directory>" << endl
       << "       " << name << " find [options] <node> [<key>[=<value>]...]" << endl
       << "       " << name << " get [options] <node> <study UID> [<series UID> [<instance UID>]] <directory>" << endl
       << endl
       << "Talks to a DICOM node of the network, e.g. a PACS. The node is given as" << endl
       << "<AE title>@<host>[:<port>], e.g. PACS@pacs.example.org:104; the port is 104 unless" << endl
       << "given, and an IPv6 address with a port stands in brackets. A node that secures its" << endl
       << "connections with TLS is given with --tls, or as dicoms://<AE title>@<host>[:<port>]" << endl
       << "(the port is 2762 then unless given)." << endl
       << endl
       << "Commands:" << endl
       << "  echo   verify the communication with the node (C-ECHO): the node is reachable," << endl
       << "         talks DICOM and accepts this program under its AE title" << endl
       << "  send   send DICOM files to the node (C-STORE). A path is a DICOM file, or a" << endl
       << "         directory, e.g. the one of a series: its DICOM files are sent in the" << endl
       << "         order of their names (not those of its sub directories, and no DICOMDIR)." << endl
       << "         The files named one after the other are sent over one association, a" << endl
       << "         directory over one of its own. Nothing of an association is sent if" << endl
       << "         the node does not accept the kind of one of its files; sending stops at" << endl
       << "         the first file the node does not store. What the node has stored stays" << endl
       << "         there." << endl
       << "  receive  listen at a port and store the DICOM files nodes send (C-STORE) in the" << endl
       << "         directory, as <Study Instance UID>/<Series Instance UID>/<SOP Instance" << endl
       << "         UID>.dcm: the directory of a series can be read as such, e.g. by" << endl
       << "         medioConvert. Nodes can also verify the communication (C-ECHO). The" << endl
       << "         associations are served one after the other, until the program is ended" << endl
       << "         (Ctrl-C), which it does when the association it serves has ended." << endl
       << "  find   query the node, e.g. an archive, for its studies, the series of a study or" << endl
       << "         the images of a series (C-FIND). A key is the keyword of a DICOM element:" << endl
       << "         <key>=<value> has to match, with the wildcards and ranges of DICOM" << endl
       << "         (PatientName='DOE*', StudyDate=20261201-), <key> alone is printed for" << endl
       << "         every match. The series of a study are queried with its StudyInstanceUID," << endl
       << "         the images of a series with that and its SeriesInstanceUID. Printed are" << endl
       << "         the keys that are given and the usual ones of the level, a match per line." << endl
       << "  get    retrieve a study, a series or an image from the node into the directory" << endl
       << "         (C-GET, or C-MOVE where the node does not offer C-GET), stored like the" << endl
       << "         files of receive. For C-MOVE the node sends to the AE title of this" << endl
       << "         program, which has to be entered there with the address of this host and" << endl
       << "         the port of --move-port." << endl
       << endl
       << "Options:" << endl
       << "  -a, --aetitle <title>    the AE title of this program, which the node may have to" << endl
       << "                           know (default: LIBMEDIO)" << endl
       << "  -t, --timeout <seconds>  how long to wait for the connection and for every answer" << endl
       << "                           of the node (default: 30)" << endl
       << "  -v, --verbose            name every file that was stored" << endl
       << "  -q, --quiet              print errors only" << endl
       << "  -h, --help               show this help" << endl
       << endl
       << "Options for TLS:" << endl
       << "      --tls                the node secures its connections with TLS; receive:" << endl
       << "                           accept only connections with TLS (needs --cert, --key)" << endl
       << "      --cert <file>        the certificate of this program (PEM), for nodes that ask" << endl
       << "                           for one, for C-MOVE from a node with TLS, and for receive" << endl
       << "      --key <file>         the private key of the certificate (PEM, not encrypted)" << endl
       << "      --ca <file>          the certificates that are trusted (PEM): of authorities," << endl
       << "                           or the one of the node itself (default: those of the system)" << endl
       << "      --insecure           do not verify the certificate of the node: the connection" << endl
       << "                           is encrypted, but the node can be anyone" << endl
       << "      --verify-callers     receive: accept only nodes with a certificate that is" << endl
       << "                           trusted" << endl
       << endl
       << "Options of receive:" << endl
       << "  -p, --port <port>        the port to listen at (default: 11112; 0: a free port)." << endl
       << "                           The port 104 of DICOM needs privileges." << endl
       << "      --address <address>  the address of this host to listen at, e.g. 127.0.0.1" << endl
       << "                           for nodes of this host only (default: all addresses)" << endl
       << "      --from <title>       accept only the node with this AE title; may be given" << endl
       << "                           several times (default: every node)" << endl
       << "      --called             accept only nodes that call the AE title of this program" << endl
       << "      --once               end after the first association" << endl
       << endl
       << "Options of find:" << endl
       << "  -l, --level <level>      study (default), series or image" << endl
       << "  -n, --limit <number>     take at most this many matches" << endl
       << "      --json               print the matches as JSON" << endl
       << endl
       << "Options of get:" << endl
       << "  -m, --method <method>    auto (default: C-GET if the node offers it, otherwise" << endl
       << "                           C-MOVE), get or move" << endl
       << "      --move-port <port>   the port to listen at during C-MOVE (default: 11112)" << endl
       << endl
       << "Without TLS the connections are not encrypted, and AE titles are no protection:" << endl
       << "every node that reaches the port can send files. The exit code is 0 if the node" << endl
       << "answered the verification, or stored every file; receive: if it ended as asked and," << endl
       << "with --once, the node released its association; find: if the node answered the" << endl
       << "query, also without a match; get: if everything was retrieved; otherwise 1." << endl
       << endl
       << "The network needs libmedio built with network support"
       << (CDicomClient::hasSupport() ? " (this one was" : " (this one was not")
       << (CDicomClient::hasSupport() ? (CDicomTls::hasSupport() ? ", with TLS)." : ", TLS is not available).") : ").") << endl;
}

// prints what the client stored in its last send()
void report(const CDicomClient& client, bool verbose)
{
  if(verbose) {
    foreach(const QString& fileName, client.sentFiles())
      cout << "stored: " << local(fileName).constData() << endl;
  }
  foreach(const QString& warning, client.warnings())
    cerr << "Warning: " << local(warning).constData() << endl;
}

} // namespace

int main(int argc, char* argv[])
{
  // (Qt resolves the names of hosts with the application object)
  QCoreApplication application(argc, argv);

  QString command;
  QString aeTitle("LIBMEDIO");
  double timeout = 30.0;
  bool verbose = false;
  bool quiet = false;
  uint port = CDicomServer::DefaultPort;
  QString address;
  QStringList callers;
  bool called = false;
  bool once = false;
  QString level("study");
  uint limit = 0;
  bool json = false;
  QString method("auto");
  uint movePort = CDicomClient::DefaultMovePort;
  bool useTls = false;
  QString certificateFile;
  QString keyFile;
  QString authoritiesFile;
  bool insecure = false;
  bool verifyCallers = false;
  QStringList arguments;

  for(int i=1; i < argc; i++) {
    const QString arg = QString::fromLocal8Bit(argv[i]);
    if(arg == "-h" || arg == "--help") {
      usage(argv[0]);
      return 0;
    } else if(arg == "-a" || arg == "--aetitle") {
      if(i + 1 >= argc) {
        cerr << "Error: " << argv[i] << " needs an AE title" << endl;
        return 1;
      }
      aeTitle = QString::fromLocal8Bit(argv[++i]);
    } else if(arg == "-t" || arg == "--timeout") {
      bool ok = false;
      if(i + 1 < argc)
        timeout = QString::fromLocal8Bit(argv[++i]).toDouble(&ok);
      if(ok == false || !(timeout > 0.0) || timeout > 86400.0) {
        cerr << "Error: " << local(arg).constData() << " needs a number of seconds (more than 0, at most 86400)" << endl;
        return 1;
      }
    } else if(arg == "-p" || arg == "--port") {
      bool ok = false;
      if(i + 1 < argc)
        port = QString::fromLocal8Bit(argv[++i]).toUInt(&ok);
      if(ok == false || port > 65535) {
        cerr << "Error: " << local(arg).constData() << " needs a port from 0 to 65535" << endl;
        return 1;
      }
    } else if(arg == "--address") {
      if(i + 1 >= argc) {
        cerr << "Error: --address needs an address" << endl;
        return 1;
      }
      address = QString::fromLocal8Bit(argv[++i]);
    } else if(arg == "--from") {
      if(i + 1 >= argc) {
        cerr << "Error: --from needs an AE title" << endl;
        return 1;
      }
      callers.append(QString::fromLocal8Bit(argv[++i]));
    } else if(arg == "-l" || arg == "--level") {
      if(i + 1 < argc)
        level = QString::fromLocal8Bit(argv[++i]);
      if(level != "study" && level != "series" && level != "image") {
        cerr << "Error: " << local(arg).constData() << " needs a level: study, series or image" << endl;
        return 1;
      }
    } else if(arg == "-n" || arg == "--limit") {
      bool ok = false;
      if(i + 1 < argc)
        limit = QString::fromLocal8Bit(argv[++i]).toUInt(&ok);
      if(ok == false || limit == 0 || limit > 1000000) {
        cerr << "Error: " << local(arg).constData() << " needs a number of matches (1 to 1000000)" << endl;
        return 1;
      }
    } else if(arg == "--json") {
      json = true;
    } else if(arg == "-m" || arg == "--method") {
      if(i + 1 < argc)
        method = QString::fromLocal8Bit(argv[++i]);
      if(method != "auto" && method != "get" && method != "move") {
        cerr << "Error: " << local(arg).constData() << " needs a method: auto, get or move" << endl;
        return 1;
      }
    } else if(arg == "--move-port") {
      bool ok = false;
      if(i + 1 < argc)
        movePort = QString::fromLocal8Bit(argv[++i]).toUInt(&ok);
      if(ok == false || movePort == 0 || movePort > 65535) {
        cerr << "Error: --move-port needs a port from 1 to 65535" << endl;
        return 1;
      }
    } else if(arg == "--tls") {
      useTls = true;
    } else if(arg == "--cert" || arg == "--key" || arg == "--ca") {
      if(i + 1 >= argc) {
        cerr << "Error: " << argv[i] << " needs a file" << endl;
        return 1;
      }
      (arg == "--cert" ? certificateFile : arg == "--key" ? keyFile : authoritiesFile) = QString::fromLocal8Bit(argv[++i]);
    } else if(arg == "--insecure") {
      insecure = true;
    } else if(arg == "--verify-callers") {
      verifyCallers = true;
    } else if(arg == "--called") {
      called = true;
    } else if(arg == "--once") {
      once = true;
    } else if(arg == "-v" || arg == "--verbose") {
      verbose = true;
    } else if(arg == "-q" || arg == "--quiet") {
      quiet = true;
    } else if(arg.startsWith("-") && arg.size() > 1) {
      cerr << "Error: unknown option " << argv[i] << endl;
      return 1;
    } else if(command.isEmpty()) {
      command = arg;
    } else {
      arguments.append(arg);
    }
  }

  if(command.isEmpty()) {
    usage(argv[0]);
    return 1;
  }
  if(command != "echo" && command != "send" && command != "receive" && command != "find" && command != "get") {
    cerr << "Error: unknown command '" << local(command).constData() << "' (echo, send, receive, find, get)" << endl;
    return 1;
  }

  QString problem;
  if(CDicomNode::isValidAETitle(aeTitle, &problem) == false) {
    cerr << "Error: '" << local(aeTitle).constData() << "' cannot be an AE title: " << local(problem).constData() << endl;
    return 1;
  }

  // the settings of TLS: checked here, so that a file that is missing is told at once
  CDicomTls tls;
  tls.setCertificate(certificateFile, keyFile);
  tls.setAuthoritiesFile(authoritiesFile);
  if(insecure)
    tls.setPeerVerification(CDicomTls::VerifyNone);
  else if(verifyCallers)
    tls.setPeerVerification(CDicomTls::VerifyPeer);
  if(tls.isValid(&problem) == false) {
    cerr << "Error: " << local(problem).constData() << endl;
    return 1;
  }
  if(verifyCallers && (command != "receive" || useTls == false)) {
    cerr << "Error: --verify-callers is for receive with --tls" << endl;
    return 1;
  }

  if(command == "receive") {
    if(arguments.size() != 1) {
      cerr << "Error: receive needs the directory to store the files in" << endl;
      return 1;
    }
    CDicomServer server(aeTitle);
    server.setEncrypted(useTls);
    server.setTls(tls);
    server.setDirectory(arguments.first());
    server.setTimeout(static_cast<int>(timeout * 1000.0 + 0.5));
    server.setCallers(callers);
    server.setCalledAETitleRequired(called);
    if(server.listen(static_cast<quint16>(port), address) == false) {
      cerr << "Error: " << local(server.error()).constData() << endl;
      return 1;
    }
    signal(SIGINT, requestStop);
    signal(SIGTERM, requestStop);
    // (also for programs that start this one and need the port)
    if(quiet == false)
      cout << local(aeTitle).constData() << " listens at the port " << server.port() << (useTls ? " with TLS" : "") << endl;

    bool failed = false;
    while(stopRequested == 0) {
      if(server.waitForAssociation(250) == false)
        continue;
      const bool served = server.serve();
      const int files = server.receivedFiles().size();
      const QString node = server.callingAETitle().isEmpty() ? QString("a node") : server.callingAETitle();
      if(verbose && quiet == false) {
        foreach(const QString& fileName, server.receivedFiles())
          cout << "stored: " << local(fileName).constData() << endl;
      }
      if(served == false)
        cerr << "Error: " << local(server.error()).constData() << endl;
      if(quiet == false && (served || files > 0))
        cout << local(node).constData() << " has sent " << files << (files == 1 ? " file" : " files") << endl;
      if(once) {
        failed = (served == false);
        break;
      }
    }
    return failed ? 1 : 0;
  }

  if(arguments.isEmpty()) {
    cerr << "Error: " << local(command).constData() << " needs a node (<AE title>@<host>[:<port>])" << endl;
    return 1;
  }

  bool ok = false;
  const QString nodeText = arguments.takeFirst();
  CDicomNode node = CDicomNode::fromString(nodeText, &ok);
  if(ok == false) {
    cerr << "Error: '" << local(nodeText).constData() << "' is no node: give it as <AE title>@<host>[:<port>], e.g. "
         << "PACS@pacs.example.org:104, with an AE title of 1 to 16 characters and a port from 1 to 65535" << endl;
    return 1;
  }
  if(useTls)
    node.setTls(true);
  CDicomClient client(aeTitle);
  client.setTls(tls);
  client.setTimeout(static_cast<int>(timeout * 1000.0 + 0.5));

  if(command == "echo") {
    if(arguments.isEmpty() == false) {
      cerr << "Error: echo takes a node only" << endl;
      return 1;
    }
    if(client.echo(node) == false) {
      cerr << "Error: " << local(client.error()).constData() << endl;
      return 1;
    }
    if(quiet == false)
      cout << local(node.toString()).constData() << " answered" << endl;
    return 0;
  }

  if(command == "find") {
    // the keys: those that are given, and the usual ones of the level to print
    const CDicomClient::Level queryLevel = (level == "series") ? CDicomClient::Series
                                         : (level == "image") ? CDicomClient::Image : CDicomClient::Study;
    QStringList columns;
    QJsonObject keys;
    foreach(const QString& argument, arguments) {
      const int equals = argument.indexOf('=');
      const QString key = (equals < 0) ? argument : argument.left(equals);
      if(key.isEmpty()) {
        cerr << "Error: '" << local(argument).constData() << "' is no key: give <key> or <key>=<value>" << endl;
        return 1;
      }
      keys[key] = (equals < 0) ? QJsonValue() : QJsonValue(argument.mid(equals + 1));
      if(columns.contains(key) == false)
        columns.append(key);
    }
    QStringList usual;
    if(queryLevel == CDicomClient::Study)
      usual << "StudyInstanceUID" << "StudyDate" << "PatientID" << "PatientName" << "StudyDescription";
    else if(queryLevel == CDicomClient::Series)
      usual << "SeriesInstanceUID" << "Modality" << "SeriesNumber" << "SeriesDescription";
    else
      usual << "SOPInstanceUID" << "InstanceNumber";
    foreach(const QString& key, usual) {
      if(keys.contains(key) == false)
        keys[key] = QJsonValue();
      if(columns.contains(key) == false)
        columns.append(key);
    }

    QList<QJsonObject> matches;
    if(client.find(node, queryLevel, keys, matches, static_cast<int>(limit)) == false) {
      cerr << "Error: " << local(client.error()).constData() << endl;
      return 1;
    }
    if(json) {
      QJsonArray array;
      foreach(const QJsonObject& match, matches)
        array.append(match);
      cout << QJsonDocument(array).toJson(QJsonDocument::Indented).constData();
    } else {
      // a line per match with the values of the keys, behind a line with the keys
      if(quiet == false)
        cout << local(columns.join("\t")).constData() << endl;
      foreach(const QJsonObject& match, matches) {
        QStringList values;
        foreach(const QString& key, columns) {
          const QJsonValue value = match.value(key);
          QStringList parts;
          foreach(const QJsonValue& part, value.isArray() ? value.toArray() : (QJsonArray() << value))
            parts.append(part.isString() ? part.toString() : part.isDouble() ? QString::number(part.toDouble(), 'g', 15) : QString());
          values.append(parts.join("\\").replace('\t', ' ').replace('\n', ' ').replace('\r', ' '));
        }
        cout << local(values.join("\t")).constData() << endl;
      }
    }
    return 0;
  }

  if(command == "get") {
    // <study UID> [<series UID> [<instance UID>]] <directory>
    if(arguments.size() < 2 || arguments.size() > 4) {
      cerr << "Error: get needs the UID of the study, optionally those of the series and of the image, and the directory" << endl;
      return 1;
    }
    const QString directory = arguments.takeLast();
    QJsonObject match;
    match["StudyInstanceUID"] = arguments[0];
    if(arguments.size() > 1)
      match["SeriesInstanceUID"] = arguments[1];
    if(arguments.size() > 2)
      match["SOPInstanceUID"] = arguments[2];
    client.setRetrieveMethod(method == "get" ? CDicomClient::Get : method == "move" ? CDicomClient::Move : CDicomClient::Automatic);
    client.setMovePort(static_cast<quint16>(movePort));

    const bool retrieved = client.retrieve(node, match, directory);
    const int files = client.retrievedFiles().size();
    if(verbose && quiet == false) {
      foreach(const QString& fileName, client.retrievedFiles())
        cout << "stored: " << local(fileName).constData() << endl;
    }
    if(retrieved == false)
      cerr << "Error: " << local(client.error()).constData() << endl;
    if(quiet == false && files > 0) {
      foreach(const QString& series, client.retrievedSeries())
        cout << "series: " << local(series).constData() << endl;
      cout << local(node.toString()).constData() << " has sent " << files << (files == 1 ? " file" : " files") << endl;
    }
    return retrieved ? 0 : 1;
  }

  // send: the files named one after the other over one association, a directory over
  // one of its own
  if(arguments.isEmpty()) {
    cerr << "Error: send needs the files or directories to send" << endl;
    return 1;
  }
  int stored = 0;
  int pos = 0;
  while(pos < arguments.size()) {
    bool sent = false;
    if(QFileInfo(arguments[pos]).isDir()) {
      sent = client.send(node, arguments[pos]);
      pos++;
    } else {
      QStringList files;
      while(pos < arguments.size() && QFileInfo(arguments[pos]).isDir() == false)
        files.append(arguments[pos++]);
      sent = client.send(node, files);
    }
    report(client, verbose && quiet == false);
    stored += client.sentFiles().size();
    if(sent == false) {
      cerr << "Error: " << local(client.error()).constData() << endl;
      if(stored > 0)
        cerr << local(node.toString()).constData() << " has stored " << stored << (stored == 1 ? " file" : " files") << endl;
      return 1;
    }
  }
  if(quiet == false)
    cout << local(node.toString()).constData() << " has stored " << stored << (stored == 1 ? " file" : " files") << endl;
  return 0;
}
