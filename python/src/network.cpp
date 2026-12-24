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

// Python interface to the DICOM network support of libmedio (CDicomNode, CDicomClient,
// CDicomServer, see docs/dicom-network.md):
//
//   pacs = pmedio.DicomNode("PACS@pacs.example.org:104")
//   client = pmedio.DicomClient("LIBMEDIO")
//   client.echo(pacs)
//   series = client.find(pacs, level="series", StudyInstanceUID="1.2.3")
//   directories = client.retrieve(pacs, series[0], "/data/in")
//   image = pmedio.load(directories[0])
//
// The operations block until they are done; the interpreter is free for other threads
// while they wait for the network.

#include "pmedio.h"

#include <CDicomClient>
#include <CDicomNode>
#include <CDicomServer>
#include <CDicomTls>

#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <stdexcept>
#include <string>
#include <vector>

namespace py = nanobind;

namespace {

// a network operation that failed: pmedio.DicomError, an OSError
class DicomFailure : public std::runtime_error
{
  public:
    explicit DicomFailure(const QString& message) : std::runtime_error(message.toUtf8().constData()) { }
};

[[noreturn]] void raise(PyObject* type, const QString& message)
{
  PyErr_SetString(type, message.toUtf8().constData());
  throw py::python_error();
}

QString pathOf(const py::handle& path)
{
  py::object fspath = py::module_::import_("os").attr("fspath")(path);
  if(py::isinstance<py::str>(fspath) == false)
    raise(PyExc_TypeError, "the file name has to be a str or an os.PathLike object of str");
  return py::cast<QString>(fspath);
}

py::list listOf(const QStringList& texts)
{
  py::list list;
  for(const QString& text : texts)
    list.append(py::cast(text));
  return list;
}

// a node: a pmedio.DicomNode, or its text ("PACS@host:104", "dicoms://PACS@host")
CDicomNode nodeOf(const py::handle& object)
{
  if(py::isinstance<CDicomNode>(object))
    return CDicomNode(*py::inst_ptr<CDicomNode>(object));
  if(py::isinstance<py::str>(object) == false)
    raise(PyExc_TypeError, "the node has to be a pmedio.DicomNode or a str (\"<AE title>@<host>[:<port>]\")");
  bool ok = false;
  const QString text = py::cast<QString>(object);
  const CDicomNode node = CDicomNode::fromString(text, &ok);
  if(ok == false)
    raise(PyExc_ValueError, "'" + text + "' is no node: give it as <AE title>@<host>[:<port>], e.g. PACS@pacs.example.org:104 "
                            "(dicoms://... for a node with TLS)");
  return node;
}

// seconds as the milliseconds of a timeout
int millisecondsOf(double seconds)
{
  if(!(seconds > 0.0) || seconds > 86400.0)
    raise(PyExc_ValueError, "the timeout is a number of seconds (more than 0, at most 86400)");
  return static_cast<int>(seconds * 1000.0 + 0.5);
}

quint16 portOf(long port, bool zero)
{
  if(port < (zero ? 0 : 1) || port > 65535)
    raise(PyExc_ValueError, zero ? "the port is a number from 0 to 65535" : "the port is a number from 1 to 65535");
  return static_cast<quint16>(port);
}

CDicomClient::RetrieveMethod methodOf(const QString& name)
{
  if(name == "auto")
    return CDicomClient::Automatic;
  if(name == "get")
    return CDicomClient::Get;
  if(name != "move")
    raise(PyExc_ValueError, "the retrieve method is \"auto\", \"get\" or \"move\"");
  return CDicomClient::Move;
}

const char* methodName(CDicomClient::RetrieveMethod method)
{
  return method == CDicomClient::Get ? "get" : method == CDicomClient::Move ? "move" : "auto";
}

// the settings of TLS of the keyword arguments of a client or server
CDicomTls tlsOf(const py::object& certificate, const py::object& key, const py::object& password, const py::object& authorities,
                const QString& verify)
{
  CDicomTls tls;
  if(certificate.is_none() != key.is_none())
    raise(PyExc_ValueError, "the certificate and its private key are given together");
  if(certificate.is_none() == false) {
    QByteArray passphrase;
    if(password.is_none() == false) {
      if(py::isinstance<py::str>(password) == false)
        raise(PyExc_TypeError, "the password of the key has to be a str");
      passphrase = py::cast<QString>(password).toUtf8();
    }
    tls.setCertificate(pathOf(certificate), pathOf(key), passphrase);
  }
  if(authorities.is_none() == false)
    tls.setAuthoritiesFile(pathOf(authorities));
  if(verify == "peer")
    tls.setPeerVerification(CDicomTls::VerifyPeer);
  else if(verify == "none")
    tls.setPeerVerification(CDicomTls::VerifyNone);
  else if(verify != "auto")
    raise(PyExc_ValueError, "verify is \"auto\", \"peer\" or \"none\"");
  QString problem;
  if(tls.isValid(&problem) == false)
    raise(PyExc_ValueError, problem);
  return tls;
}

// a dict of keywords and values as the JSON object libmedio takes; None is a key without value
QJsonObject jsonOf(const py::handle& dict)
{
  py::object item = py::cpp_function([](py::handle value) -> py::object {
    if(py::hasattr(value, "item"))
      return value.attr("item")();
    raise(PyExc_TypeError, QString("a value of the type %1 cannot be the value of a key")
                           .arg(py::cast<QString>(py::steal<py::object>(PyObject_Str(value.type().ptr())))));
  });
  const py::object text = py::module_::import_("json").attr("dumps")(dict, py::arg("default") = item);
  return QJsonDocument::fromJson(py::cast<QString>(text).toUtf8()).object();
}

py::object pythonOf(const QJsonObject& json)
{
  const QByteArray text = QJsonDocument(json).toJson(QJsonDocument::Compact);
  return py::module_::import_("json").attr("loads")(py::str(text.constData(), text.size()));
}

CDicomClient::Level levelOf(const QString& name)
{
  if(name == "study")
    return CDicomClient::Study;
  if(name == "series")
    return CDicomClient::Series;
  if(name != "image")
    raise(PyExc_ValueError, "the level of a query is \"study\", \"series\" or \"image\"");
  return CDicomClient::Image;
}

// what is retrieved: a match of find() (a dict with the UIDs), the UID of a study, or the
// UIDs of a study, a series and an image as a sequence
QJsonObject matchOf(const py::handle& what)
{
  static const char* const keywords[] = { "StudyInstanceUID", "SeriesInstanceUID", "SOPInstanceUID" };
  QJsonObject match;
  if(py::isinstance<py::dict>(what)) {
    for(int i=0; i < 3; i++) {
      const py::object value = py::borrow<py::dict>(what).attr("get")(keywords[i]);
      if(value.is_none())
        continue;
      if(py::isinstance<py::str>(value) == false)
        raise(PyExc_TypeError, QString("%1 has to be a str").arg(keywords[i]));
      match[keywords[i]] = py::cast<QString>(value);
    }
  } else if(py::isinstance<py::str>(what)) {
    match[keywords[0]] = py::cast<QString>(what);
  } else {
    int count = 0;
    for(const py::handle uid : py::iter(py::borrow<py::object>(what))) {
      if(count >= 3 || py::isinstance<py::str>(uid) == false)
        raise(PyExc_TypeError, "what is retrieved is a dict with the UIDs, the UID of a study, or the UIDs of a study, "
                               "a series and an image");
      match[keywords[count++]] = py::cast<QString>(uid);
    }
  }
  return match;
}

// what an association brought a server
struct Association
{
  QString aetitle;
  QStringList files;
  QStringList series;
  QString error;
};

// a server with the directory it was given
struct Server
{
  Server(const QString& aetitle) : server(aetitle) { }
  CDicomServer server;
};

// waits for a node and serves its association; false after the time without a node.
// The interpreter is free meanwhile, and Ctrl-C ends the wait.
bool serveNext(Server& self, double seconds, Association& association)
{
  if(self.server.isListening() == false)
    throw DicomFailure("the server does not listen: call listen() first");
  QElapsedTimer timer;
  timer.start();
  const qint64 limit = (seconds < 0.0) ? -1 : static_cast<qint64>(seconds * 1000.0 + 0.5);
  for(;;) {
    bool waiting = false;
    {
      py::gil_scoped_release release;
      waiting = self.server.waitForAssociation(limit < 0 ? 200 : static_cast<int>(qMax<qint64>(0, qMin<qint64>(200, limit - timer.elapsed()))));
    }
    if(waiting)
      break;
    if(PyErr_CheckSignals() != 0)
      throw py::python_error();
    if(limit >= 0 && timer.elapsed() >= limit)
      return false;
  }
  bool served = false;
  {
    py::gil_scoped_release release;
    served = self.server.serve();
  }
  association.aetitle = self.server.callingAETitle();
  association.files = self.server.receivedFiles();
  association.series = self.server.receivedSeries();
  association.error = served ? QString() : self.server.error();
  return true;
}

} // namespace

void init_network(py::module_& m)
{
  py::exception<DicomFailure>(m, "DicomError", PyExc_OSError);

  m.def("has_network", []() { return CDicomClient::hasSupport(); },
        "True if libmedio was built with network support: without, the operations of the network raise DicomError");
  m.def("has_tls", []() { return CDicomTls::hasSupport(); },
        "True if the network support has TLS (Qt with TLS, and its TLS library was found)");

  //-------------------------------------------------------------------------------------------
  py::class_<CDicomNode>(m, "DicomNode", R"doc(
A DICOM application entity of the network, e.g. a PACS: its AE title, its host and its
port, and whether it secures its connections with TLS.

    DicomNode("PACS@pacs.example.org:104")
    DicomNode("dicoms://PACS@pacs.example.org")        # with TLS, port 2762
    DicomNode("PACS", "pacs.example.org", 104)

The functions that take a node also take its text.
)doc")
    .def("__init__", [](CDicomNode* self, const QString& aetitle, const py::object& host, const py::object& port, Flag tls) {
      CDicomNode node;
      if(host.is_none()) {
        // the text of a node
        if(port.is_none() == false)
          raise(PyExc_TypeError, "a node given as text has its port in the text");
        bool ok = false;
        node = CDicomNode::fromString(aetitle, &ok);
        if(ok == false)
          raise(PyExc_ValueError, "'" + aetitle + "' is no node: give it as <AE title>@<host>[:<port>], e.g. "
                                  "PACS@pacs.example.org:104 (dicoms://... for a node with TLS)");
        if(tls)
          node.setTls(true);
      } else {
        if(py::isinstance<py::str>(host) == false)
          raise(PyExc_TypeError, "the host has to be a str");
        long number = tls ? CDicomNode::DefaultTlsPort : CDicomNode::DefaultPort;
        if(port.is_none() == false) {
          if(PyLong_Check(port.ptr()) == false || PyBool_Check(port.ptr()))
            raise(PyExc_TypeError, "the port has to be an int");
          number = PyLong_AsLong(port.ptr());
          if(PyErr_Occurred()) {
            PyErr_Clear();
            number = -1;
          }
        }
        node = CDicomNode(aetitle, py::cast<QString>(host), portOf(number, false));
        node.setTls(tls);
        QString problem;
        if(node.isValid(&problem) == false)
          raise(PyExc_ValueError, problem);
      }
      new (self) CDicomNode(node);
    }, py::arg("aetitle"), py::arg("host").none() = py::none(), py::arg("port").none() = py::none(), py::arg("tls").none() = Flag{false},
       py::sig("def __init__(self, aetitle: str, host: str | None = None, port: int | None = None, tls: bool = False) -> None"),
       "the node of its text (aetitle alone), or of its AE title, host and port (104, or 2762 with TLS, unless given)")
    .def_prop_ro("aetitle", [](const CDicomNode& self) { return self.aeTitle(); }, "the AE title")
    .def_prop_ro("host", [](const CDicomNode& self) { return self.host(); }, "the name or address of the host")
    .def_prop_ro("port", [](const CDicomNode& self) { return static_cast<int>(self.port()); }, "the port")
    .def_prop_ro("tls", [](const CDicomNode& self) { return self.usesTls(); }, "True for a node with TLS")
    .def("__str__", [](const CDicomNode& self) { return self.toString(); })
    .def("__repr__", [](const CDicomNode& self) { return QString("pmedio.DicomNode('%1')").arg(self.toString()); })
    .def("__eq__", [](const CDicomNode& self, const py::object& other) {
      return py::isinstance<CDicomNode>(other) && py::inst_ptr<CDicomNode>(other)->toString() == self.toString();
    }, py::arg("other"), py::sig("def __eq__(self, other: object) -> bool"))
    .def("__hash__", [](const CDicomNode& self) { return static_cast<Py_hash_t>(qHash(self.toString()) & 0x7fffffffu); });

  //-------------------------------------------------------------------------------------------
  py::class_<CDicomClient>(m, "DicomClient", R"doc(
A DICOM application entity that uses the services of nodes of the network: it verifies
the communication with a node (echo), sends DICOM files to it (send), queries it for its
studies, series and images (find) and retrieves them into a directory (retrieve).

    client = pmedio.DicomClient("LIBMEDIO")
    client.echo("PACS@pacs.example.org:104")

Every operation connects to the node, does its work and ends the connection; it returns
when that is done and raises DicomError (an OSError) with the reason if it fails. See
docs/dicom-network.md.
)doc")
    .def("__init__", [](CDicomClient* self, const QString& aetitle, double timeout, const QString& retrieveMethod, long movePort,
                        const py::object& certificate, const py::object& key, const py::object& password,
                        const py::object& authorities, const QString& verify) {
      QString problem;
      if(CDicomNode::isValidAETitle(aetitle, &problem) == false)
        raise(PyExc_ValueError, QString("'%1' cannot be an AE title: %2").arg(aetitle, problem));
      const int msecs = millisecondsOf(timeout);
      const CDicomClient::RetrieveMethod method = methodOf(retrieveMethod);
      const quint16 port = portOf(movePort, false);
      const CDicomTls tls = tlsOf(certificate, key, password, authorities, verify);
      new (self) CDicomClient(aetitle);
      self->setTimeout(msecs);
      self->setRetrieveMethod(method);
      self->setMovePort(port);
      self->setTls(tls);
    }, py::arg("aetitle") = "LIBMEDIO", py::kw_only(), py::arg("timeout") = 30.0, py::arg("retrieve_method") = "auto",
       py::arg("move_port") = static_cast<long>(CDicomClient::DefaultMovePort), py::arg("certificate").none() = py::none(),
       py::arg("key").none() = py::none(), py::arg("key_password").none() = py::none(), py::arg("authorities").none() = py::none(),
       py::arg("verify") = "auto",
       py::sig("def __init__(self, aetitle: str = 'LIBMEDIO', *, timeout: float = 30.0, retrieve_method: str = 'auto', "
               "move_port: int = 11112, certificate: str | os.PathLike[str] | None = None, key: str | os.PathLike[str] | None = None, "
               "key_password: str | None = None, authorities: str | os.PathLike[str] | None = None, verify: str = 'auto') -> None"),
       R"doc(
aetitle: the AE title of the client, which the nodes may have to know. timeout: how long
to wait for the connection and for every answer, in seconds. retrieve_method: "auto"
(C-GET if the node offers it, otherwise C-MOVE), "get" or "move". move_port: the port to
listen at while images are retrieved with C-MOVE; the node has to know the client with it.
For nodes with TLS: certificate and key, the certificate of the client and its private
key (PEM files; key_password if the key is encrypted); authorities, a PEM file with the
certificates that are trusted (default: those of the system); verify: "auto" (the
certificate of the node is verified), "peer" or "none".
)doc")
    .def_static("from_environment", []() -> CDicomClient* {
      std::unique_ptr<CDicomClient> client(new CDicomClient());
      QString problem;
      if(client->setFromEnvironment(&problem) == false)
        raise(PyExc_ValueError, problem);
      return client.release();
    }, py::rv_policy::take_ownership, R"doc(
a client with the settings of the environment variables MEDIO_DICOM_AETITLE,
MEDIO_DICOM_TIMEOUT, MEDIO_DICOM_RETRIEVE, MEDIO_DICOM_MOVE_PORT, MEDIO_DICOM_TLS_CERT,
MEDIO_DICOM_TLS_KEY, MEDIO_DICOM_TLS_CA and MEDIO_DICOM_TLS_VERIFY, as the series of
locations ("dicom://...") are read and written with
)doc")
    .def_prop_rw("aetitle", [](const CDicomClient& self) { return self.aeTitle(); },
                 [](CDicomClient& self, const QString& aetitle) {
                   QString problem;
                   if(CDicomNode::isValidAETitle(aetitle, &problem) == false)
                     raise(PyExc_ValueError, QString("'%1' cannot be an AE title: %2").arg(aetitle, problem));
                   self.setAETitle(aetitle);
                 }, "the AE title of the client")
    .def_prop_rw("timeout", [](const CDicomClient& self) { return self.timeout() / 1000.0; },
                 [](CDicomClient& self, double seconds) { self.setTimeout(millisecondsOf(seconds)); },
                 "how long to wait for the connection and for every answer of a node, in seconds")
    .def_prop_rw("retrieve_method", [](const CDicomClient& self) { return std::string(methodName(self.retrieveMethod())); },
                 [](CDicomClient& self, const QString& name) { self.setRetrieveMethod(methodOf(name)); },
                 "how images are retrieved: \"auto\", \"get\" or \"move\"")
    .def_prop_rw("move_port", [](const CDicomClient& self) { return static_cast<int>(self.movePort()); },
                 [](CDicomClient& self, long port) { self.setMovePort(portOf(port, false)); },
                 "the port to listen at while images are retrieved with C-MOVE")
    .def("echo", [](CDicomClient& self, const py::object& nodeObject) {
      const CDicomNode node = nodeOf(nodeObject);
      bool result = false;
      {
        py::gil_scoped_release release;
        result = self.echo(node);
      }
      if(result == false)
        throw DicomFailure(self.error());
    }, py::arg("node"), py::sig("def echo(self, node: DicomNode | str) -> None"), R"doc(
verify the communication with a node (C-ECHO): it is reachable, talks DICOM and accepts
the client. Raises DicomError if not.
)doc")
    .def("send", [](CDicomClient& self, const py::object& nodeObject, const py::object& path) {
      const CDicomNode node = nodeOf(nodeObject);
      // a file or directory, or several files
      QStringList files;
      bool single = true;
      if(py::isinstance<py::str>(path) || py::hasattr(path, "__fspath__")) {
        files << pathOf(path);
      } else {
        single = false;
        for(const py::handle item : py::iter(path))
          files << pathOf(item);
      }
      bool result = false;
      {
        py::gil_scoped_release release;
        result = single ? self.send(node, files.first()) : self.send(node, files);
      }
      if(result == false) {
        const int stored = self.sentFiles().size();
        throw DicomFailure(self.error() + (stored > 0 ? QString(" (the node has stored %1 %2)").arg(stored).arg(stored == 1 ? "file" : "files")
                                                      : QString()));
      }
      return listOf(self.sentFiles());
    }, py::arg("node"), py::arg("path"),
       py::sig("def send(self, node: DicomNode | str, path: str | os.PathLike[str] | collections.abc.Iterable[str | os.PathLike[str]]) "
               "-> list[str]"), R"doc(
send DICOM files to a node (C-STORE): a file, the DICOM files of a directory (e.g. the
one of a series, in the order of their names), or the files of a sequence. Returns the
files the node has stored, which are all of them. Raises DicomError if a file cannot be
sent or the node does not store one; what the node has stored before stays there.
``warnings`` gives the files the node stored with a warning.
)doc")
    .def_prop_ro("warnings", [](const CDicomClient& self) { return listOf(self.warnings()); },
                 py::sig("def warnings(self) -> list[str]"),
                 "the files of the last send() the node stored with a warning, each as \"file name: what the node says\"")
    .def("find", [](CDicomClient& self, const py::object& nodeObject, const QString& level, const py::object& keys, long limit,
                    const py::kwargs& more) {
      const CDicomNode node = nodeOf(nodeObject);
      const CDicomClient::Level queryLevel = levelOf(level);
      if(limit < 0 || limit > 1000000)
        raise(PyExc_ValueError, "the limit is a number of matches (0: all)");
      py::dict all;
      if(keys.is_none() == false) {
        if(py::isinstance<py::dict>(keys) == false)
          raise(PyExc_TypeError, "the keys have to be a dict of DICOM keywords and values");
        all.attr("update")(keys);
      }
      all.attr("update")(more);
      const QJsonObject json = jsonOf(all);
      QList<QJsonObject> matches;
      bool result = false;
      {
        py::gil_scoped_release release;
        result = self.find(node, queryLevel, json, matches, static_cast<int>(limit));
      }
      if(result == false)
        throw DicomFailure(self.error());
      py::list list;
      for(const QJsonObject& match : matches)
        list.append(pythonOf(match));
      return list;
    }, py::arg("node"), py::arg("level") = "study", py::arg("keys").none() = py::none(), py::arg("limit") = 0L, py::arg("more"),
       py::sig("def find(self, node: DicomNode | str, level: str = 'study', keys: dict[str, typing.Any] | None = None, "
               "limit: int = 0, **more: typing.Any) -> list[dict[str, typing.Any]]"), R"doc(
query a node for its studies (level "study"), the series of a study ("series") or the
images of a series ("image") (C-FIND). The keys are DICOM keywords, as a dict or as
keyword arguments: a key with a value has to match, with the wildcards and ranges of
DICOM (PatientName="DOE*", StudyDate="20261201-"); a key with None is returned with
every match. The series of a study are queried with its StudyInstanceUID, the images of
a series with that and its SeriesInstanceUID.

    client.find(pacs, PatientID="12345", StudyInstanceUID=None, StudyDate=None)
    client.find(pacs, "series", StudyInstanceUID="1.2.3", SeriesInstanceUID=None, Modality=None)

Returns the matches as dicts, with values as the section "DICOM" of the attributes has
them; an empty list if nothing matches. limit takes the first matches only.
)doc")
    .def("retrieve", [](CDicomClient& self, const py::object& nodeObject, const py::object& what, const py::object& directory) {
      const CDicomNode node = nodeOf(nodeObject);
      const QJsonObject match = matchOf(what);
      const QString target = pathOf(directory);
      bool result = false;
      {
        py::gil_scoped_release release;
        result = self.retrieve(node, match, target);
      }
      if(result == false) {
        const int files = self.retrievedFiles().size();
        throw DicomFailure(self.error() + (files > 0 ? QString(" (%1 %2 retrieved)").arg(files).arg(files == 1 ? "file was" : "files were")
                                                     : QString()));
      }
      return listOf(self.retrievedSeries());
    }, py::arg("node"), py::arg("what"), py::arg("directory"),
       py::sig("def retrieve(self, node: DicomNode | str, what: dict[str, typing.Any] | str | collections.abc.Sequence[str], "
               "directory: str | os.PathLike[str]) -> list[str]"), R"doc(
retrieve a study, a series or an image from a node into a directory (C-GET or C-MOVE,
see retrieve_method). what: a match of find() or another dict with the StudyInstanceUID
(a study), also the SeriesInstanceUID (a series) and also the SOPInstanceUID (an image);
or the UID of a study; or these UIDs as a tuple. The images are stored as
<directory>/<Study Instance UID>/<Series Instance UID>/<SOP Instance UID>.dcm.

Returns the directories of the series, each of which pmedio.load() and pmedio.open()
read; ``retrieved_files`` gives the files. Raises DicomError if the node sends nothing
or not everything.
)doc")
    .def_prop_ro("retrieved_files", [](const CDicomClient& self) { return listOf(self.retrievedFiles()); },
                 py::sig("def retrieved_files(self) -> list[str]"), "the files the last retrieve() stored, also if it failed")
    .def("__repr__", [](const CDicomClient& self) { return QString("<pmedio.DicomClient '%1'>").arg(self.aeTitle()); });

  //-------------------------------------------------------------------------------------------
  py::class_<Association>(m, "DicomAssociation", "what a node did in an association a DicomServer served")
    .def_prop_ro("aetitle", [](const Association& self) { return self.aetitle; }, "the AE title of the node (\"\" if it did not get that far)")
    .def_prop_ro("files", [](const Association& self) { return listOf(self.files); }, py::sig("def files(self) -> list[str]"),
                 "the files that were received and stored")
    .def_prop_ro("series", [](const Association& self) { return listOf(self.series); }, py::sig("def series(self) -> list[str]"),
                 "the directories of the series of these files, which pmedio.load() and pmedio.open() read")
    .def_prop_ro("error", [](const Association& self) -> py::object {
      return self.error.isEmpty() ? py::object(py::none()) : py::object(py::cast(self.error));
    }, py::sig("def error(self) -> str | None"),
       "None if the node ended the association as it should; otherwise what happened (the files received before are kept)")
    .def("__repr__", [](const Association& self) {
      return QString("<pmedio.DicomAssociation of '%1': %2 %3>").arg(self.aetitle).arg(self.files.size())
             .arg(self.files.size() == 1 ? "file" : "files");
    });

  py::class_<Server>(m, "DicomServer", R"doc(
A DICOM application entity that receives the images nodes send to it (C-STORE) and stores
them as DICOM files: <directory>/<Study Instance UID>/<Series Instance UID>/<SOP Instance
UID>.dcm, so that the directory of a series is a series pmedio.load() reads. Nodes can
also verify the communication (C-ECHO).

    with pmedio.DicomServer("LIBMEDIO", "/data/in") as server:
        server.listen(11112)
        for association in server:              # one node after the other
            for directory in association.series:
                image = pmedio.load(directory)

The associations are served one after the other. See docs/dicom-network.md.
)doc")
    .def("__init__", [](Server* self, const QString& aetitle, const py::object& directory, double timeout, const py::object& callers,
                        Flag calledRequired, Flag tls, const py::object& certificate, const py::object& key,
                        const py::object& password, const py::object& authorities, const QString& verify) {
      QString problem;
      if(CDicomNode::isValidAETitle(aetitle, &problem) == false)
        raise(PyExc_ValueError, QString("'%1' cannot be an AE title: %2").arg(aetitle, problem));
      const int msecs = millisecondsOf(timeout);
      QStringList titles;
      if(callers.is_none() == false) {
        if(py::isinstance<py::str>(callers))
          raise(PyExc_TypeError, "the callers are a list of AE titles");
        for(const py::handle item : py::iter(callers)) {
          if(py::isinstance<py::str>(item) == false)
            raise(PyExc_TypeError, "the callers are a list of AE titles");
          titles << py::cast<QString>(item);
        }
      }
      const CDicomTls settings = tlsOf(certificate, key, password, authorities, verify);
      if(tls && settings.hasCertificate() == false)
        raise(PyExc_ValueError, "a server with TLS needs its certificate and the private key");
      new (self) Server(aetitle);
      if(directory.is_none() == false)
        self->server.setDirectory(pathOf(directory));
      self->server.setTimeout(msecs);
      self->server.setCallers(titles);
      self->server.setCalledAETitleRequired(calledRequired);
      self->server.setTls(settings);
      self->server.setEncrypted(tls);
    }, py::arg("aetitle") = "LIBMEDIO", py::arg("directory").none() = py::none(), py::kw_only(), py::arg("timeout") = 30.0,
       py::arg("callers").none() = py::none(), py::arg("called_required").none() = Flag{false}, py::arg("tls").none() = Flag{false},
       py::arg("certificate").none() = py::none(), py::arg("key").none() = py::none(), py::arg("key_password").none() = py::none(),
       py::arg("authorities").none() = py::none(), py::arg("verify") = "auto",
       py::sig("def __init__(self, aetitle: str = 'LIBMEDIO', directory: str | os.PathLike[str] | None = None, *, "
               "timeout: float = 30.0, callers: collections.abc.Iterable[str] | None = None, called_required: bool = False, "
               "tls: bool = False, certificate: str | os.PathLike[str] | None = None, key: str | os.PathLike[str] | None = None, "
               "key_password: str | None = None, authorities: str | os.PathLike[str] | None = None, verify: str = 'auto') -> None"),
       R"doc(
aetitle: the AE title of the server. directory: where the files are stored (without, a
server only answers verifications). timeout: how long to wait for a node within an
association, in seconds. callers: accept only the nodes with these AE titles.
called_required: accept only nodes that call the AE title of the server. tls: accept
only connections secured with TLS, which needs certificate and key (PEM files;
key_password if the key is encrypted); verify="peer" accepts only callers with a
certificate that authorities (a PEM file; default: the certificates of the system) knows.
)doc")
    .def("listen", [](Server& self, long port, const py::object& address) {
      const quint16 number = portOf(port, true);
      QString host;
      if(address.is_none() == false) {
        if(py::isinstance<py::str>(address) == false)
          raise(PyExc_TypeError, "the address has to be a str");
        host = py::cast<QString>(address);
      }
      if(self.server.listen(number, host) == false)
        throw DicomFailure(self.server.error());
      return static_cast<int>(self.server.port());
    }, py::arg("port") = static_cast<long>(CDicomServer::DefaultPort), py::arg("address").none() = py::none(),
       py::sig("def listen(self, port: int = 11112, address: str | None = None) -> int"), R"doc(
listen at a port for nodes (0: a free port), at all addresses of this host or at the one
given (e.g. "127.0.0.1" for nodes of this host only). Returns the port. Raises DicomError
if that is not possible.
)doc")
    .def_prop_ro("port", [](const Server& self) { return static_cast<int>(self.server.port()); }, "the port the server listens at, 0 if it does not")
    .def_prop_ro("aetitle", [](const Server& self) { return self.server.aeTitle(); }, "the AE title of the server")
    .def_prop_ro("directory", [](const Server& self) -> py::object {
      return self.server.directory().isEmpty() ? py::object(py::none()) : py::object(py::cast(self.server.directory()));
    }, py::sig("def directory(self) -> str | None"), "where the files are stored")
    .def("serve", [](Server& self, const py::object& timeout) -> py::object {
      double seconds = -1.0;
      if(timeout.is_none() == false) {
        seconds = py::cast<double>(timeout);
        if(!(seconds >= 0.0))
          raise(PyExc_ValueError, "the timeout is a number of seconds, or None to wait until a node connects");
      }
      Association association;
      if(serveNext(self, seconds, association) == false)
        return py::none();
      return py::cast(association);
    }, py::arg("timeout").none() = py::none(), py::sig("def serve(self, timeout: float | None = None) -> DicomAssociation | None"), R"doc(
wait for a node and serve its association until it ends: returns what it brought (its
``error`` tells if it did not end as it should), or None if no node connected within
timeout seconds (None: wait as long as it takes; Ctrl-C ends the wait).
)doc")
    .def("close", [](Server& self) { self.server.close(); }, "stop listening")
    .def("__enter__", [](py::object self) { return self; }, py::sig("def __enter__(self) -> DicomServer"))
    .def("__exit__", [](Server& self, const py::object&, const py::object&, const py::object&) { self.server.close(); },
         py::arg("type").none(), py::arg("value").none(), py::arg("traceback").none())
    .def("__iter__", [](py::object self) { return self; }, py::sig("def __iter__(self) -> DicomServer"))
    .def("__next__", [](Server& self) {
      if(self.server.isListening() == false)
        throw py::stop_iteration();
      Association association;
      serveNext(self, -1.0, association);
      return association;
    }, "the next association: waits for a node and serves it (ends when the server is closed)")
    .def("__repr__", [](const Server& self) {
      return self.server.isListening() ? QString("<pmedio.DicomServer '%1' at the port %2>").arg(self.server.aeTitle()).arg(self.server.port())
                                       : QString("<pmedio.DicomServer '%1'>").arg(self.server.aeTitle());
    });
}
