# DICOM network

libmedio talks the network protocol of DICOM itself: the DICOM Upper Layer
protocol for TCP/IP (PS3.8) and the DICOM message service (DIMSE, PS3.7), on
the sockets of Qt and without a further library. This document describes what
this version does, what it sends and what it understands. The files of DICOM
are described in [dicom.md](dicom.md).

This version has the protocol itself and these services: the verification of
the communication with a node (C-ECHO), sending DICOM files to a node and
receiving the files nodes send (C-STORE), querying a node, e.g. an archive,
for its studies, series and images (C-FIND) and retrieving them from it
(C-GET, C-MOVE), with connections secured with TLS where the nodes have it.
A series at a node can stand in place of a file, so that the conversions and
everything else that opens files work with an archive as with a directory.
All of this is there in C++, on the command line (`medioDicom`,
`medioConvert`) and in the Python and R packages. What is not there is listed
in [Limits](#limits).

## Verifying a node

A *node* is a DICOM application entity of the network, e.g. a PACS or a
workstation: it has an application entity title (AE title), a host and a port.
`CDicomClient` is the application entity of the program that uses libmedio:

```cpp
#include <CDicomClient>

CDicomNode pacs("PACS", "pacs.example.org", 104);   // AE title, host, port
CDicomClient client("LIBMEDIO");                    // the AE title of the client

if(client.echo(pacs) == false)
  qWarning() << client.error();
```

`echo()` connects to the node, requests an association for the Verification
SOP class, sends a C-ECHO request, awaits the response and releases the
association. It returns `true` if the node answered with the status success:
the node is reachable, talks DICOM and accepts the client under its AE title.
Otherwise `error()` says, with the node, what happened:

| What happened | `error()`, e.g. |
| --- | --- |
| nothing listens at the port, the host is not known | `PACS@pacs.example.org:104: cannot connect: Connection refused` |
| no connection in time | `...: no connection within 30 s` |
| the node does not know the AE title it was called with, or the one of the client | `...: the association was rejected permanently: called AE title not recognized` |
| the node does not offer the Verification service | `...: the node does not accept the Verification SOP class (abstract syntax not supported)` |
| the node answers with another status | `...: the node answered the C-ECHO request with the status refused: SOP class not supported (0x0122)` |
| the node ends the association | `...: the association was aborted by the service user` |
| no answer in time | `...: the peer did not answer within 30 s` |
| the connection breaks | `...: the connection to the peer was lost (...)` |
| what the node sends is not what the protocol allows | e.g. `...: the peer sent an unexpected A-RELEASE-RP` |

The methods return when the operation is done or has failed. They need no
event loop and no threads; `setTimeout()` sets how long the client waits for
the connection and for every answer (30 s unless set).

## Sending files

`send()` sends DICOM files to a node with the Storage service (C-STORE): a
file, the DICOM files of a directory, or a list of files.

```cpp
CDicomNode pacs("PACS", "pacs.example.org", 104);
CDicomClient client("LIBMEDIO");

if(client.send(pacs, "/data/out/series") == false)     // the directory of a series
  qWarning() << client.error();
qDebug() << client.sentFiles().size() << "files stored";
```

A typical use is the series `CDicomFile` has written (see
[dicom.md](dicom.md#writing-series)): its directory is sent as it is.

- **A directory** stands for its DICOM files in the order of their names. Its
  sub directories are not searched, and a `DICOMDIR` and files that are no
  DICOM files are left out; a DICOM file that cannot be read is an error, so
  that no image is missing at the node without a word. **Files that are
  named** have to be DICOM files.
- **All files are read first.** Nothing is connected if one of them cannot be
  sent. Then one association is requested, with presentation contexts for the
  SOP classes and transfer syntaxes of the files.
- **No file is sent if the node does not take one of them**: if it does not
  accept the SOP class of a file, or no transfer syntax the file can be sent
  in, the association is released and `error()` names the file.
- **The files are sent one after the other**, and the node confirms each.
  Sending stops at the first file the node does not store; `error()` gives its
  status, e.g. `refused: out of resources (0xa700)`.
- **What a node has stored stays there.** DICOM has no way to take an image
  back, so a failure can leave a part of the files at the node:
  `sentFiles()` gives the files the node confirmed, also after a failure, and
  `error()` says how many they are. Sending the same files again is harmless
  for a node that replaces or ignores an instance it already has.
- `warnings()` gives the files the node stored with a warning status, e.g.
  `warning: coercion of data elements (0xb000)`.

The instance that is sent is the data set of the file, without its file meta
information.

### Transfer syntaxes

A file is sent **as it is** wherever the node allows it: for the SOP class of
the file libmedio proposes the transfer syntax of the file, and the bytes of
its data set are sent unchanged. This also holds for pixel data of a
compression libmedio does not decode (e.g. JPEG 2000).

Where the node does not take the transfer syntax of the file, the data set is
converted:

| The file | is proposed as | and sent |
| --- | --- | --- |
| implicit VR little endian | implicit VR little endian | as it is (the default transfer syntax, which every node has to take) |
| explicit VR little endian | explicit, implicit VR little endian | as it is, or converted to implicit VR |
| explicit VR big endian, deflated explicit VR little endian | explicit, implicit VR little endian | converted: these two are not sent as such |
| RLE Lossless, JPEG Lossless (grey scale images libmedio decodes, see [dicom.md](dicom.md#compressed-pixel-data)) | its transfer syntax; explicit, implicit VR little endian | as it is, or with the frames decompressed |
| another compression | its transfer syntax | as it is; a node that does not take it gets no file |

- A data set that is converted is decoded and encoded again (sequences and
  items with their lengths), which needs it in the memory; a file that is
  sent as it is, or decompressed, is read piece by piece, whatever its size.
- In implicit VR the value representations of the elements are not sent: the
  node takes them from its data dictionary, and private elements become
  unknown (`UN`) there. That is the nature of that transfer syntax.
- Decompressed pixel data is `OW` for values of 16 bits and `OB` for bytes; the
  offset tables of the compressed frames are left out, as are elements behind
  the compressed pixel data.

## Receiving files

`CDicomServer` is the other side: an application entity that listens at a
port, accepts the associations nodes request and stores the images they send
(a provider of the Storage service, SCP). A scanner, a workstation or an
archive is configured to send to it, with its AE title, host and port.

```cpp
#include <CDicomServer>

CDicomServer server("LIBMEDIO");                    // the AE title of the server
server.setDirectory("/data/in");
if(server.listen(11112) == false)
  qFatal("%s", qPrintable(server.error()));

while(running) {
  if(server.waitForAssociation(500) && server.serve()) {      // one association, to its end
    foreach(const QString& directory, server.receivedSeries())
      process(directory);                           // e.g. CMedIODataFactory::create(directory)
  }
}
```

- **One association after the other.** `serve()` serves the association of
  the node that connected first and returns when it has ended: `true` if the
  node released it, `false` with `error()` if it was rejected, aborted or
  lost. Nodes that connect meanwhile wait. `waitForAssociation()` tells
  whether a node has connected, so that a program can do other things in
  between. No event loop and no threads are needed.
- **Where the files go:** `<directory>/<Study Instance UID>/<Series Instance
  UID>/<SOP Instance UID>.dcm`. The directory of a series is a series as
  `CDicomFile`, `medioConvert` and the Python and R packages read it.
  `receivedFiles()` gives the files of the last association and
  `receivedSeries()` the directories of their series.
- **Complete files only.** A data set is written as it arrives, under a
  temporary name in the directory, and the file gets its name when it is
  complete and was read as the instance the node announced. A transfer that
  breaks leaves nothing; only a program that is killed in the middle of a
  transfer can leave a file `receiving.*.tmp` in the directory. The size of
  what a node sends is not limited: the directory needs the space.
- **An instance that is sent again replaces its file.**
- **A series can come in pieces.** A node decides how it distributes the
  images of a series over associations: when an association has ended, the
  series it brought files of need not be complete. DICOM has no message that
  says so; a program that needs the whole series waits until nothing more
  comes, or knows the number of images.
- **What is accepted:** the storage SOP classes of the standard
  (`1.2.840.10008.5.1.4.1.1.*`), in the first transfer syntax a node proposes
  that libmedio reads: those without compression, RLE Lossless and JPEG
  Lossless. A node that proposes only another compression gets no context
  for it and has to decompress its images. Without a directory the server
  only answers verifications.
- **What a node is told** when an instance is not stored: `out of resources`
  if the file cannot be written, `cannot understand` if what arrived is no
  data set or lacks the Study or Series Instance UID, `data set does not
  match SOP class` if it is another instance or SOP class than announced.
  The association goes on.

### Who may send

Every node that reaches the port can send images. `setCallers()` restricts
the server to nodes with certain AE titles, and
`setCalledAETitleRequired(true)` to nodes that call the server by its own AE
title (other associations are rejected, as archives do it). AE titles keep
nodes apart; they are stated by the node itself and are no protection.
Without TLS the connections are not encrypted either. `listen(port,
"127.0.0.1")` accepts nodes of the same host only. Run a server without TLS
only in networks where DICOM is exchanged that way, and restrict the port with
the firewall of the host. With TLS a server can be restricted to callers with
a certificate it trusts, see [Secured connections](#secured-connections-tls).

The port registered for DICOM, 104, is below 1024 and needs privileges on
most systems; `CDicomServer` listens at 11112 unless told otherwise.

## Querying a node

`find()` asks a node what it has (C-FIND, with the Study Root Query/Retrieve
Information Model): its studies, the series of a study, or the images of a
series.

```cpp
QJsonObject keys;
keys["PatientID"] = "12345";                 // has to match
keys["StudyDate"] = "20261201-";             // from that day on
keys["ModalitiesInStudy"] = "PT";
keys["StudyInstanceUID"] = QJsonValue();     // returned with every match
keys["StudyDescription"] = QJsonValue();

QList<QJsonObject> studies;
if(client.find(pacs, CDicomClient::Study, keys, studies) == false)
  qWarning() << client.error();

// the series of the first study
QJsonObject seriesKeys;
seriesKeys["StudyInstanceUID"] = studies[0]["StudyInstanceUID"];
seriesKeys["SeriesInstanceUID"] = QJsonValue();
seriesKeys["Modality"] = QJsonValue();
seriesKeys["SeriesDescription"] = QJsonValue();
seriesKeys["NumberOfSeriesRelatedInstances"] = QJsonValue();
QList<QJsonObject> series;
client.find(pacs, CDicomClient::Series, seriesKeys, series);
```

- **Keys and matches are JSON objects** with the keywords of DICOM elements
  and values as DICOM has them, like the section `DICOM` of the header
  attributes ([dicom.md](dicom.md#the-other-elements-the-section-dicom)):
  text as strings (dates `"20261201"`, times `"143000"`, names
  `"DOE^JOHN"`), numbers as numbers, several values as an array.
- **A key with a value has to match**, with what DICOM allows for the element:
  the wildcards `*` and `?` (`"DOE*"`), ranges of dates and times
  (`"20261201-"`, `"-20261231"`, `"20261201-20261231"`), a list of UIDs. **A
  key without value** (`null` or `""`) is returned with every match. Which
  keys a node matches and returns is its matter: it leaves out, or returns
  empty, what it does not support. A match also has its level
  (`QueryRetrieveLevel`).
- **The levels:** studies (with the attributes of their patient: the model has
  no level of patients); the series of a study, queried with its
  `StudyInstanceUID`; the images of a series, queried with that and its
  `SeriesInstanceUID`.
- **A query without match is a success** with an empty list. `limit` takes
  the first matches only: the query is cancelled (C-CANCEL) when it is
  reached, as an archive can have thousands.
- Text of the keys beyond ASCII is sent in Latin-1 (`ISO_IR 100`), or in UTF-8
  (`ISO_IR 192`) if it has characters Latin-1 lacks; matches are decoded with
  the character set they name.

## Retrieving images

`retrieve()` gets a study, a series or one image from a node into a
directory, where the files are stored as a server stores them (see
[Receiving files](#receiving-files)): the directory of a series is a series
as `CDicomFile`, `medioConvert` and the Python and R packages read it.

```cpp
// a match of find() with the UIDs, or the UIDs alone
if(client.retrieve(pacs, series[0], "/data/in") == false)
  qWarning() << client.error();
foreach(const QString& directory, client.retrievedSeries())
  process(directory);                         // e.g. CMedIODataFactory::create(directory)
```

What is retrieved is named by its UIDs: `StudyInstanceUID` alone is a study,
with `SeriesInstanceUID` a series, with also `SOPInstanceUID` an image; the
other keys of a match are not used. `retrieve()` returns `true` if the node
sent at least one instance, reported no failure, and all of them were stored;
`retrievedFiles()` and `retrievedSeries()` tell what is there, also after a
failure.

DICOM has two ways to retrieve, and nodes offer one or both:

| | C-GET | C-MOVE |
| --- | --- | --- |
| The images come | over the association the client requested | over an association the node requests to the destination, here the client itself |
| The node needs to know | nothing more | the AE title of the client with the address of its host and the port it listens at |
| The client | proposes the storage SOP classes with itself as their provider | listens at `movePort()` (11112 unless set) during the retrieval |
| Works through firewalls and address translation | yes: one connection, from the client | only if the node reaches the host of the client at that port |

`setRetrieveMethod()` chooses: `Automatic` (the default) takes C-GET if the
node offers it and C-MOVE otherwise, `Get` and `Move` take one of them.

- **C-MOVE needs the client entered at the node**: its AE title, the address
  of its host and the port of `setMovePort()`. This is done at the node, not
  with libmedio. A node that does not know the AE title answers `refused: move
  destination unknown`. A node that has another address for it sends the
  images elsewhere and reports success: `retrieve()` notices that fewer images
  arrived than the node says it sent, and says so.
- **With C-GET the node can only send what was proposed**: the images of the
  modalities and the other objects of studies with PET, CT and MR (40 storage
  SOP classes, see the table below), in explicit or implicit VR little endian
  or with the compressions libmedio reads. Instances of other SOP classes are
  reported by the node as failed.
- **A retrieval that brings nothing is a failure** (`the node sent no
  instance`), as is one of which the node could not send everything; what
  came is stored.

## Series of nodes in place of files

A series at a node can stand where libmedio takes the name of a file. Its
location is

```text
dicom://<AE title>@<host>[:<port>]/<Study Instance UID>/<Series Instance UID>
```

and `dicoms://` for a node with TLS (`CDicomLocation`). Everything that opens
files with `CMedIODataFactory` takes it: the series is retrieved from the node
when it is opened, and read like the series of a directory.

```cpp
QScopedPointer<CMedIOData> in(CMedIODataFactory::create(
    "dicom://PACS@pacs.example.org:104/1.2.3/1.2.3.4"));
if(in->open(QIODevice::ReadOnly) == false)                    // retrieves the series
  qWarning() << static_cast<CDicomFile*>(in.data())->openError();
// readMainHeader(), readVolume(), readAttributes() as with any file

// a new series for the node: sent when it is complete
QScopedPointer<CMedIOData> out(CMedIODataFactory::createForWriting(
    "dicom://PACS@pacs.example.org:104"));
out->open(QIODevice::WriteOnly);
// writeMainHeader(), writeVolume() ...
if(static_cast<CDicomFile*>(out.data())->finish() == false)   // sends the series
  qWarning() << static_cast<CDicomFile*>(out.data())->openError();
```

```bash
medioConvert dicom://PACS@pacs.example.org:104/1.2.3/1.2.3.4 pet.nii.gz
medioConvert result.nii.gz dicom://PACS@pacs.example.org:104
```

- **Reading:** `open()` retrieves the series into a temporary directory (of
  `QDir::tempPath()`, i.e. `TMPDIR`), which is removed when the series is
  closed; `CDicomFile::localDirectory()` names it while it is open. A
  location with a study only is its series if the study has one, or the one
  chosen with `setSeriesInstanceUID()`; otherwise the error names the series
  of the study, which `CDicomFile::seriesOf()` lists as well (both ask the
  node with C-FIND). A location with also a SOP Instance UID is that image
  alone. `CMedIODataFactory::identify()` and `create()` do not connect.
- **Writing:** the location of the node, without UIDs, is the target of a new
  DICOM series (a node takes no other format). The series is written into a
  temporary directory as into any other and sent when it is complete, by
  `finish()` or `close()`; `finish()` tells whether the node has stored all of
  its images. A series that is aborted (`abort()`), or not completed, is not
  sent. **What a node has stored cannot be taken back:** if sending fails in
  the middle, a part of the images is at the node, and the error says how
  many.
- **The settings** of these transfers come from the environment, as a program
  that is given a location has no options for them
  (`CDicomClient::setFromEnvironment()`):

  | Environment variable | |
  | --- | --- |
  | `MEDIO_DICOM_AETITLE` | the AE title of the program (default `LIBMEDIO`) |
  | `MEDIO_DICOM_TIMEOUT` | the timeout in seconds (default 30) |
  | `MEDIO_DICOM_RETRIEVE` | `auto` (default), `get` or `move`, see [Retrieving images](#retrieving-images) |
  | `MEDIO_DICOM_MOVE_PORT` | the port to listen at during C-MOVE (default 11112) |
  | `MEDIO_DICOM_TLS_CERT`, `MEDIO_DICOM_TLS_KEY` | the certificate of the program and its private key (PEM files) |
  | `MEDIO_DICOM_TLS_CA` | the certificates that are trusted (a PEM file) |
  | `MEDIO_DICOM_TLS_VERIFY` | `auto` (default), `peer` or `none`, see [Secured connections](#secured-connections-tls) |

  A value that is not valid is an error when the series is opened. A program
  can set the client itself instead: `CDicomFile::client()` is the client of
  the series, to be changed before `open()`.
- A location is no file: `CMedIOData::fileNames()` is empty for a new series
  of a node, and `QFileInfo` knows nothing of it. Queries (which series does
  the archive have?) are the matter of `CDicomClient::find()` and `medioDicom
  find`.

## Secured connections (TLS)

DICOM is exchanged without encryption unless the nodes are set up for TLS
(PS3.15 annex B). libmedio speaks TLS 1.2 or later with the TLS of Qt, in both
roles:

```cpp
CDicomTls tls;
tls.setAuthoritiesFile("hospital-ca.pem");        // who is trusted
tls.setCertificate("me.crt", "me.key");           // who this application entity is
client.setTls(tls);

CDicomNode pacs = CDicomNode::fromString("dicoms://PACS@pacs.example.org:2762");
client.echo(pacs);                                // as before, over TLS

CDicomServer server("LIBMEDIO");
server.setTls(tls);
server.setEncrypted(true);                        // only nodes that speak TLS can connect
server.listen(2762);
```

- **A node with TLS** is one with `CDicomNode::setTls(true)`, or one given as
  `dicoms://<AE title>@<host>[:<port>]` (the port is 2762 then unless given,
  the port registered for DICOM over TLS). All services of the client work
  with such a node as with any other.
- **The authorities** (`setAuthoritiesFile()`) are the certificates that are
  trusted, in a PEM file: those of certificate authorities, or the
  certificate of the peer itself if it has signed it itself. Without, the
  certificates the system trusts are used, which rarely know the authority of
  a hospital.
- **The certificate and its key** (`setCertificate()`, PEM files; an
  encrypted key with its passphrase) identify the application entity. A
  server needs them. A client needs them for nodes that ask their callers for
  a certificate, as many DICOM nodes do, and for retrievals with C-MOVE from a
  node with TLS: there the node connects to the client, which then is the
  server of that connection and listens with TLS.
- **Who is verified** (`setPeerVerification()`): a client verifies the
  certificate of the node and that it is one for the host it connected to;
  a node that fails is not talked to (`the certificate of the node is not
  accepted: ...`). A server does not ask its callers for a certificate unless
  it is told to with `CDicomTls::VerifyPeer`: then a caller without a
  certificate that is trusted gets no association. `VerifyNone` verifies
  nothing: the connection is encrypted, but the peer can be anyone. It is
  meant for tests.
- `CDicomTls::isValid()` tells whether the files can be read as what they have
  to be; the operations fail with the same error otherwise.

On macOS, Qt can be built with the TLS of the system (Secure Transport)
instead of OpenSSL. It then keeps the private key of an application entity in
a keychain: libmedio lets it use a temporary one of the program
(`QT_SSL_USE_TEMPORARY_KEYCHAIN`), so that the key is not put into the login
keychain of the user; a program that has set that variable itself keeps its
choice. Secure Transport also accepts a certificate of a server that was
issued after June 2019 only if it is valid for at most 825 days.

TLS is part of the network support where Qt has it and finds its TLS library
when the program runs (OpenSSL for the usual builds of Qt):
`CDicomTls::hasSupport()` tells. Without, the connections to nodes with TLS
and `listen()` of a server with TLS fail with an error that says so; nodes
without TLS work as before.

## On the command line

`medioDicom` is the client and the server as a program:

```bash
medioDicom echo PACS@pacs.example.org:104
medioDicom send PACS@pacs.example.org:104 /data/out/series
medioDicom send --aetitle WORKSTATION -v PACS@pacs.example.org image1.dcm image2.dcm
medioDicom receive --port 11112 /data/in
medioDicom find PACS@pacs.example.org:104 PatientID=12345 StudyDate=20261201-
medioDicom find --level series PACS@pacs.example.org:104 StudyInstanceUID=1.2.3 Modality=PT
medioDicom get PACS@pacs.example.org:104 1.2.3 1.2.3.4 /data/in
medioDicom echo --ca hospital-ca.pem dicoms://PACS@pacs.example.org:2762
```

A node is given as `<AE title>@<host>[:<port>]` (port 104 unless given; an
IPv6 address with a port stands in brackets, `PACS@[2001:db8::1]:104`).

| Option | |
| --- | --- |
| `-a`, `--aetitle <title>` | the AE title of the program (default `LIBMEDIO`) |
| `-t`, `--timeout <seconds>` | how long to wait for the connection and for every answer (default 30) |
| `-v`, `--verbose` | name every file the node has stored |
| `-q`, `--quiet` | print errors only |
| `-h`, `--help` | the help |

`echo` prints `PACS@pacs.example.org:104 answered`. `send` takes files and
directories: the files named one after the other are sent over one
association, a directory over one of its own, with the rules above. It prints
how many files the node has stored, warnings and errors on the standard error
output. The exit code is 0 if the node answered, or stored every file, and 1
otherwise.

`receive` stores what nodes send in a directory, as described above, until it
is ended (Ctrl-C; it ends when the association it serves has ended):

| Option of `receive` | |
| --- | --- |
| `-p`, `--port <port>` | the port to listen at (default 11112; 0: a free port) |
| `--address <address>` | the address of this host to listen at, e.g. `127.0.0.1` (default: all) |
| `--from <title>` | accept only the node with this AE title; may be given several times |
| `--called` | accept only nodes that call the AE title of the program (`--aetitle`) |
| `--once` | end after the first association; the exit code tells whether the node released it |

It prints `LIBMEDIO listens at the port 11112` first, then for every
association `<AE title> has sent <n> files` (with `-v` also the files), and
errors on the standard error output. A received series is converted like any
other: `medioConvert /data/in/<study>/<series> pet.nii.gz`.

`find` queries a node. A key is the keyword of a DICOM element:
`<key>=<value>` has to match, `<key>` alone is returned. The matches are
printed one per line, with the values of the keys that were given and of the
usual ones of the level, separated by tabs, behind a line with the keys:

```text
$ medioDicom find --level series PACS@pacs.example.org:104 StudyInstanceUID=1.2.3
StudyInstanceUID	SeriesInstanceUID	Modality	SeriesNumber	SeriesDescription
1.2.3	1.2.3.4	PT	1	WB FDG
1.2.3	1.2.3.5	CT	2	AC CT
```

| Option of `find` | |
| --- | --- |
| `-l`, `--level <level>` | `study` (default), `series` or `image` |
| `-n`, `--limit <number>` | take at most this many matches |
| `--json` | print the matches as a JSON array, as `CDicomClient::find()` gives them |

The usual keys are `StudyInstanceUID`, `StudyDate`, `PatientID`, `PatientName`
and `StudyDescription` for studies, `SeriesInstanceUID`, `Modality`,
`SeriesNumber` and `SeriesDescription` for series, `SOPInstanceUID` and
`InstanceNumber` for images. Several values of a key are joined with `\`.
A query without match prints the line with the keys only and is no failure.

`get` retrieves into a directory: `get <node> <study UID> <directory>` a
study, with `<series UID>` behind the study a series, with also `<instance
UID>` an image. It prints the directories of the series (`series: ...`) and
how many files the node has sent; the exit code is 0 if everything was
retrieved.

| Option of `get` | |
| --- | --- |
| `-m`, `--method <method>` | `auto` (default: C-GET if the node offers it, otherwise C-MOVE), `get` or `move` |
| `--move-port <port>` | the port to listen at during C-MOVE (default 11112) |

The options for TLS, see [Secured connections](#secured-connections-tls):

| Option | |
| --- | --- |
| `--tls` | the node secures its connections with TLS (as a node given with `dicoms://`); `receive`: accept only connections with TLS, which needs `--cert` and `--key` |
| `--cert <file>`, `--key <file>` | the certificate of the program and its private key (PEM, the key not encrypted) |
| `--ca <file>` | the certificates that are trusted (PEM; default: those of the system) |
| `--insecure` | do not verify the certificate of the node |
| `--verify-callers` | `receive`: accept only nodes with a certificate that is trusted |

### AE titles, hosts and ports

- An AE title has 1 to 16 characters without backslash and control characters
  (`CDicomNode::isValidAETitle()`). Spaces at its ends do not count, upper and
  lower case do. Many nodes only accept clients whose AE title (and often
  whose address) was entered in their configuration: this is done at the node,
  not with libmedio.
- The host is a name or an IPv4 or IPv6 address.
- The port registered for DICOM is 104, the default of `CDicomNode`; 11112 is
  the registered alternative, and 2762 the port registered for DICOM over
  TLS. Which one a node uses is part of its configuration.

The network needs no `QCoreApplication` and no event loop: a program without
them, like the interpreters of Python and R, can use it as it is.

### Network support of the build

The sockets are those of the module Qt5Network, which makes network support an
optional feature of the build, like HDF5 support:

| `-DMEDIO_WITH_NETWORK=` | |
| --- | --- |
| `AUTO` (default) | with network support if Qt5Network is found (not when cross-compiling) |
| `ON` | with network support; the configuration fails without Qt5Network |
| `OFF` | without |

The classes exist in every build. `CDicomClient::hasSupport()` and
`libmedio_HAS_NETWORK` of the CMake package tell whether a build has network
support; without, the operations fail with the error `this build of libmedio
has no network support`. An application that links the static library of a
build with network support also links Qt5Network (the CMake target
`libmedio::medio-static` brings it, `Requires.private` of `medio.pc` names it).
`CDicomServer::hasSupport()` tells the same, and `listen()` fails without.

The Python package `pmedio` has the network as `pmedio.DicomNode`,
`pmedio.DicomClient` and `pmedio.DicomServer`, and takes locations in
`pmedio.load()`, `open()`, `save()` and `create()`, see
[python.md](python.md#dicom-network); `pmedio.has_network()` and
`pmedio.has_tls()` tell what its libmedio was built with.

The R package `Rmedio` has it as `medioDicomEcho()`, `medioDicomSend()`,
`medioDicomFind()`, `medioDicomRetrieve()` and `medioDicomReceive()`, with
the settings of `medioDicomClient()`, and takes locations in `readMedio()`
and `writeMedio()` (`?medioDicom`, [r/README.md](../r/README.md)). It
compiles libmedio itself: it has network support if the module Qt5Network is
found when it is installed (`RMEDIO_NETWORK=auto|yes|no`), which
`medioNetwork()` tells.

## What is sent and what is understood

The statements a DICOM conformance statement (PS3.2) makes about an
implementation, for this version of libmedio.

| | |
| --- | --- |
| Roles | service class user (SCU) of Verification, Storage and Query/Retrieve: `CDicomClient` requests associations; service class provider (SCP) of Verification and Storage: `CDicomServer` accepts them, and the client during a retrieval |
| SOP classes | Verification (`1.2.840.10008.1.1`); Storage as SCU: the SOP class of every file that is sent, whatever it is; Storage as SCP: the storage SOP classes of the standard, `1.2.840.10008.5.1.4.1.1.*` (libmedio has no list of them) |
| Query/Retrieve | Study Root Query/Retrieve Information Model: FIND (`1.2.840.10008.5.1.4.1.2.2.1`), MOVE (`...2.2.2`), GET (`...2.2.3`), as SCU; levels STUDY, SERIES and IMAGE; hierarchical queries, no extended negotiation (no relational queries); C-CANCEL for queries with a limit; C-MOVE with the AE title of the client as destination |
| Storage SOP classes proposed for C-GET | with the client as SCP (SCP/SCU role selection): Computed Radiography, Digital X-Ray (for presentation), CT, Enhanced CT, Legacy Converted Enhanced CT, MR, Enhanced MR, MR Spectroscopy, Legacy Converted Enhanced MR, Ultrasound, Ultrasound Multi-frame, Secondary Capture and its three multi-frame classes, X-Ray Angiographic, X-Ray Radiofluoroscopic, Nuclear Medicine, Parametric Map, Raw Data, Spatial Registration, Deformable Spatial Registration, Segmentation, Real World Value Mapping, Grayscale Softcopy Presentation State, PET, Enhanced PET, Legacy Converted Enhanced PET, Basic Text SR, Enhanced SR, Comprehensive SR, X-Ray Radiation Dose SR, Radiopharmaceutical Radiation Dose SR, Key Object Selection Document, Encapsulated PDF, RT Image, RT Dose, RT Structure Set, RT Plan, RT Ion Plan; each with Explicit and Implicit VR Little Endian, JPEG Lossless (both) and RLE Lossless |
| Transfer syntaxes proposed | Verification: Implicit VR Little Endian (`1.2.840.10008.1.2`); Query/Retrieve: Explicit and Implicit VR Little Endian; Storage: see [Transfer syntaxes](#transfer-syntaxes) |
| Transfer syntaxes accepted | the first one proposed of: Implicit VR Little Endian, Explicit VR Little Endian, Explicit VR Big Endian, Deflated Explicit VR Little Endian, RLE Lossless, JPEG Lossless (Process 14, with and without Selection Value 1); Verification: without compression |
| Associations accepted | one at a time; rejected: a called AE title other than the one of the server (if required: permanent, called AE title not recognized), a calling AE title that is not allowed (permanent, calling AE title not recognized), a directory that cannot be created (transient), another protocol version or application context |
| Received instances | stored as DICOM files (PS3.10) in the transfer syntax they came in, with the Source Application Entity Title (0002,0016) of the node; nothing of them is changed |
| Application context | DICOM application context name (`1.2.840.10008.3.1.1.1`) |
| Associations | one per operation (a verification, the files of a `send()`); requested, used and released one after the other |
| Presentation contexts | Verification: one; Storage: one for every combination of SOP class and proposed transfer syntaxes of the files, at most 128; a query: one; a retrieval: one for C-GET and one for C-MOVE as far as the method allows them, and for C-GET the 40 of the storage SOP classes |
| C-STORE as SCU | priority medium; message IDs from 1 in every association; statuses: success, the warnings `B000`, `B006`, `B007` (the instance is stored), everything else is a failure |
| C-STORE as SCP | statuses: success; `A700` (the file cannot be written), `A900` (the data set is another instance or SOP class than the request says), `C000` (no data set, or no Study or Series Instance UID), `0122` (not the SOP class of the presentation context); other requests: `0211` |
| Largest PDU received | 16384 bytes are announced (maximum length sub-item) |
| Largest PDU sent | the maximum length the node announces, at most 131072 bytes; fragments have an even number of bytes |
| Implementation class UID | `2.25.92037326356538344172636027520177309733` |
| Implementation version name | `LIBMEDIO_<version>`, as in the files libmedio writes |
| Negotiation | SCP/SCU role selection for the storage SOP classes of C-GET; no extended negotiation, no asynchronous operations window, no user identity |
| Security | TLS 1.2 or later where the node has it (the cipher suites are those of the TLS library; certificates of the node, and of the client where the node asks for one, see [Secured connections](#secured-connections-tls)); without TLS the connections are not encrypted and the node is not authenticated. No user identity negotiation |
| Timeout | 30 s (`setTimeout()`) for the connection and for every answer of the node |

The protocol, as far as a requestor of associations needs it:

- **PDUs** (PS3.8 9.3). All seven are sent and understood: A-ASSOCIATE-RQ, -AC
  and -RJ, P-DATA-TF, A-RELEASE-RQ and -RP, A-ABORT. Of an A-ASSOCIATE-RQ or
  -AC the presentation contexts, the maximum length and the implementation of
  the node are read; the SCP/SCU role selections are decoded, other sub-items
  of the user information and items that are not known are ignored. The
  A-ASSOCIATE-AC of a server has the presentation contexts in the order of
  the request, and no role selections.
- **States** (PS3.8 9.2). An association is idle, awaits the answer to its
  request, is established, awaits the confirmation of its release, or is
  closed. A node that releases the association itself gets the confirmation;
  if both release at the same time, libmedio confirms first and awaits the
  confirmation of the node, as the requestor of an association has to. An
  acceptor reads the request (a connection that brings none in time is
  closed, something else is aborted), answers it and leaves the release to
  the requestor. The connection is closed when the association was released,
  rejected or aborted.
- **Messages** (PS3.7). The command set is encoded in implicit VR little
  endian with its group length, and sent as fragments that fit the maximum
  length of the node, like a data set that follows it; the data set of a file
  is sent as it is read, without holding it in the memory. Messages received
  are put together from their fragments, however the node distributes them
  over its PDUs.
- **Aborting.** Whatever the protocol does not allow aborts the association
  with an A-ABORT of the service provider and its reason (unexpected or
  unrecognized PDU, invalid PDU parameter value): a PDU that is not allowed
  in the state of the association, an A-ASSOCIATE-AC that answers a
  presentation context or accepts a transfer syntax that was not proposed,
  data in a presentation context that is not accepted, a message whose
  fragments change the presentation context, a command set that cannot be
  decoded. A node that does not answer in time is sent an A-ABORT of the
  service user.

What a node sends is not trusted: every length is checked against the bytes
that are there, and

- a PDU of more than 1 MiB is not read (a P-DATA-TF PDU may be as long as the
  maximum length announced, if that is more);
- a node that sends P-DATA-TF PDUs longer than the maximum length announced
  is tolerated up to that limit, with a warning;
- a node that announces a maximum length below 64 bytes is refused;
- a command set has at most 1 MiB, and has to have the length its Command
  Group Length gives.

## Classes

| Class | |
| --- | --- |
| `CDicomNode` | public: AE title, host and port of an application entity, and whether it speaks TLS; `isValid()`, `isValidAETitle()`, `usesTls()`, `toString()`, `fromString()` |
| `CDicomLocation` | public: the location of a node, or of a study, series or image at it, as text (`dicom://...`): `isLocation()`, `isValid()`, `node()`, the UIDs, `match()` |
| `CDicomTls` | public: the settings of TLS of a client or server: `setCertificate()`, `setAuthoritiesFile()`, `setPeerVerification()`, `isValid()`, `hasSupport()` |
| `CDicomSocket.h` | private: the connections: sockets that speak TLS where Qt has it, connecting to a node, the listening side (`DicomSocket::Server`) |
| `CDicomClient` | public: the application entity of the program that uses services; `echo()`, `send()`, `sentFiles()`, `warnings()`, `find()`, `retrieve()`, `setRetrieveMethod()`, `setMovePort()`, `retrievedFiles()`, `retrievedSeries()`, `setTls()`, `setFromEnvironment()`, `error()`, `setTimeout()`, `hasSupport()` |
| `CDicomServer` | public: the application entity of the program that offers services; `setDirectory()`, `setCallers()`, `setCalledAETitleRequired()`, `listen()`, `port()`, `waitForAssociation()`, `serve()`, `receivedFiles()`, `receivedSeries()`, `callingAETitle()`, `error()`, `close()` |
| `CDicomAssociation` | private: an association on a connection that is made (any `QIODevice`); the requestor: `request()`; the acceptor: `indicate()`, `acceptContext()`, `rejectContext()`, `acknowledge()`, `reject()`; both: `send()`, `sendCommand()`, `sendData()`, `endData()`, `receive()`, `receiveCommand()`, `receiveDataSet()`, `release()`, `abort()` |
| `CDicomStorageProvider` | private: accepts an association and answers its C-ECHO and C-STORE requests; the files of the instances |
| `CDicomQueryUser` | private: queries and retrievals over an association (C-FIND, C-GET, C-MOVE): the identifiers of the keys, the matches, the instances and responses of a retrieval |
| `CDicomMessage` | private: a message, its command set and its data set |
| `CDicomStorageUser` | private: sends files over an association (C-STORE): the presentation contexts they need, the requests and the responses |
| `CDicomStorageFile` | private: a file as an instance to send: its SOP class, the transfer syntaxes to propose, and its data set as it is, converted or decompressed |
| `DicomPdu` (`CDicomPdu.h`) | private: encoding and decoding of the PDUs |

## Test data

`testsuite/dicom/network/conversations.json` holds the PDUs of conversations
of two application entities of [pynetdicom](https://github.com/pydicom/pynetdicom),
as its requestor sent and received them, with what pynetdicom reads from
them: C-ECHO with the statuses success and refused, an association the
acceptor aborts, associations rejected for their AE titles, a presentation
context that is rejected, a negotiation with several presentation contexts,
role selection and other sub-items, and a C-FIND with PDUs of 64 bytes, whose
messages come in several fragments. For C-STORE it has files of
`testsuite/dicom/data` as pynetdicom sent them: as they are, converted to
implicit VR, decompressed by pydicom (RLE Lossless, JPEG Lossless with 16 and
8 bits and with several frames), and several files of two SOP classes over
one association, of which the acceptor stores some with a warning and refuses
one. `generate_fixtures.py` of that directory makes the file; it runs both
application entities on the loopback interface, so nothing leaves the machine.

The tests (`testsuite/dicom/testDicomNetwork.cpp`) decode every PDU and
compare it with what pynetdicom read, and encode it again to the same bytes.
An association of libmedio then plays the requestor of the conversations
without a network: it has to send the bytes pynetdicom sent and to understand
those it received, also when they arrive byte by byte. The client is tested
over the loopback interface (127.0.0.1, a free port) against a thread of the
test that answers with the PDUs of the conversations. The tests for what the
protocol does not allow, for nodes that do not answer and for connections that
break use the same means.

Files are sent in the same way: libmedio has to propose the presentation
contexts and to send the command sets and data sets pynetdicom sent, in the
same fragments. The files in explicit VR big endian and with a deflated data
set hold the data set of the file in explicit VR little endian, so they have to
be sent as that file is. `testsuite/tools/testMedioDicom.cpp` tests the
program `medioDicom` against the same acceptor.

The acceptor is tested with the same conversations from the other side
(`testsuite/dicom/testDicomServer.cpp`): libmedio gets the PDUs of the
requestor of pynetdicom and has to answer with the PDUs its acceptor sent,
where it decides as that acceptor did, and to store what was sent. The files
have to hold the data sets that were sent, and to be where the UIDs say that
pydicom reads from the files the requestor sent. Requests that are not stored,
transfers that break and nodes that are not accepted are tested with the same
means, the server over the loopback interface with the client of libmedio.

Queries and retrievals are tested with conversations of the same kind
(`testsuite/dicom/testDicomQuery.cpp`): C-FIND in explicit and implicit VR,
with text beyond ASCII, without match, cancelled after the first match and
answered with a failure; C-GET of a series, where the acceptor of pynetdicom
sends the images over the association; C-MOVE to a destination it knows and
to one it does not. libmedio has to send the identifiers and messages
pynetdicom sent, to give the matches as pydicom reads them and to store the
images where the UIDs say that pydicom reads from the files of the archive.
The C-MOVE of the client is tested over the loopback interface with a second
client of libmedio as the node that delivers the images.

The Python package is tested with application entities of pynetdicom in
threads of the test (`python/tests/test_dicom_network.py`): what `pmedio`
sends, retrieves, loads from a location and receives as a server, also with
C-MOVE and TLS. The R package is tested with its own receiver in a second R
process and, where Python has pynetdicom, with an archive of it
(`r/tests/test-dicom-network.R`).

TLS is tested with the certificates of `testsuite/dicom/network/tls`
(`generate_certificates.py` there makes them from the keys of that directory,
which are test data and no secrets): an authority, a node and a client it has
signed, a certificate of the node for another host, and one nobody has
signed. `testsuite/dicom/testDicomTls.cpp` lets a client and a server of
libmedio talk over the loopback interface: who accepts whom with which
settings, and that a series arrives as it was sent.

Series of nodes in place of files are tested in
`testsuite/dicom/testDicomLocation.cpp`: the locations and the settings of
the environment, a series that is read from the acceptor of the conversation
`get` (it has to be the series of the files that acceptor sent), and a new
series that is written to a server of libmedio, which has to receive the
series that was written; `testsuite/tools/testMedioConvert.cpp` does the same
with `medioConvert`.

`testsuite/tools/medioDicomInterop.py` is the test with real nodes: it starts
nodes of pynetdicom on the loopback interface, lets `medioDicom` verify them
and send them the files of `testsuite/dicom/data` (every transfer syntax and
compression of the fixtures, single and multi-frame images), to nodes that
take the transfer syntax of the file, explicit VR only and implicit VR only,
and compares what the nodes stored with what pydicom reads from the files:
every element and the values of the pixels. In the other direction
`medioDicom receive` gets every file from pynetdicom, and files from the
programs `echoscu` and `storescu` of DCMTK where they are installed; what
libmedio stored is read with pydicom and compared in the same way. An
archive of pynetdicom with series of the fixtures answers `medioDicom find`
at the three levels and sends series, an image and the study to `medioDicom
get`, with C-GET and with C-MOVE, also as an archive that offers C-MOVE only;
what was retrieved is compared with the files of the series. The same is
done with TLS, where nodes of pynetdicom secure their connections with the
TLS of Python: nodes the program accepts and nodes it does not, a node that
asks for a certificate, sending, queries, C-GET and C-MOVE, and `medioDicom
receive --tls` with a client of pynetdicom. `medioConvert`, where it is next
to `medioDicom`, converts series of the archive given as locations (with
C-GET, C-MOVE and TLS), which have to become the files it makes of the
directories of the series, and sends new series to a node, which has to
receive the images it writes into a directory. The CI runs it with the
installed programs.

## Limits

What is not planned:

- libmedio does not answer queries of other nodes (the role of an archive),
  and has no worklist, storage commitment, print or other services.
- Queries and retrievals use the Study Root information model: no Patient
  Root model, no level of patients, no relational queries. A retrieval
  brings the images to the client itself; a C-MOVE to a third node is not
  offered. With C-GET only the 40 storage SOP classes of the table above
  can come.
- A server serves one association at a time, and takes the storage SOP
  classes of the standard only (no private ones) in the transfer syntaxes
  libmedio reads. It keeps no list of what it has received beyond the last
  association: the directory is the record.
- Images are not de-identified when they are sent: what leaves the program is
  the responsibility of the application.
- A file in implicit VR little endian is not converted to explicit VR for a
  node that does not take the default transfer syntax, and no storage
  commitment is requested for the files that were sent.
- DICOMweb (PS3.18), the transfer of DICOM over HTTP, is another protocol and
  not a part of this.
