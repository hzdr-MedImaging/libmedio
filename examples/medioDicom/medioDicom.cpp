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
// (CDicomClient) it verifies the communication with a node (C-ECHO) and sends DICOM
// files to it (C-STORE), as a server (CDicomServer) it receives the files nodes send
// and stores them in a directory. See docs/dicom-network.md.

#include <CDicomClient.h>
#include <CDicomNode.h>
#include <CDicomServer.h>

#include <QCoreApplication>
#include <QFileInfo>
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
       << endl
       << "Talks to a DICOM node of the network, e.g. a PACS. The node is given as" << endl
       << "<AE title>@<host>[:<port>], e.g. PACS@pacs.example.org:104; the port is 104 unless" << endl
       << "given, and an IPv6 address with a port stands in brackets." << endl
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
       << "The connections are not encrypted, and AE titles are no protection: every node" << endl
       << "that reaches the port can send files. The exit code is 0 if the node answered the" << endl
       << "verification, or stored every file; receive: if it ended as asked and, with --once," << endl
       << "the node released its association; otherwise 1." << endl
       << endl
       << "The network needs libmedio built with network support"
       << (CDicomClient::hasSupport() ? " (this one was)." : " (this one was not).") << endl;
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
  if(command != "echo" && command != "send" && command != "receive") {
    cerr << "Error: unknown command '" << local(command).constData() << "' (echo, send, receive)" << endl;
    return 1;
  }

  QString problem;
  if(CDicomNode::isValidAETitle(aeTitle, &problem) == false) {
    cerr << "Error: '" << local(aeTitle).constData() << "' cannot be an AE title: " << local(problem).constData() << endl;
    return 1;
  }

  if(command == "receive") {
    if(arguments.size() != 1) {
      cerr << "Error: receive needs the directory to store the files in" << endl;
      return 1;
    }
    CDicomServer server(aeTitle);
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
      cout << local(aeTitle).constData() << " listens at the port " << server.port() << endl;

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
  const CDicomNode node = CDicomNode::fromString(nodeText, &ok);
  if(ok == false) {
    cerr << "Error: '" << local(nodeText).constData() << "' is no node: give it as <AE title>@<host>[:<port>], e.g. "
         << "PACS@pacs.example.org:104, with an AE title of 1 to 16 characters and a port from 1 to 65535" << endl;
    return 1;
  }
  CDicomClient client(aeTitle);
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
