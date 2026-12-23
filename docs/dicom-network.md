# DICOM network

libmedio talks the network protocol of DICOM itself: the DICOM Upper Layer
protocol for TCP/IP (PS3.8) and the DICOM message service (DIMSE, PS3.7), on
the sockets of Qt and without a further library. This document describes what
this version does, what it sends and what it understands. The files of DICOM
are described in [dicom.md](dicom.md).

This version has the protocol itself and the first service, the verification
of the communication with a node (C-ECHO). Sending and receiving images and
querying an archive build on it and are not there yet, see
[Limits and open points](#limits-and-open-points).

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

### AE titles, hosts and ports

- An AE title has 1 to 16 characters without backslash and control characters
  (`CDicomNode::isValidAETitle()`). Spaces at its ends do not count, upper and
  lower case do. Many nodes only accept clients whose AE title (and often
  whose address) was entered in their configuration: this is done at the node,
  not with libmedio.
- The host is a name or an IPv4 or IPv6 address.
- The port registered for DICOM is 104, the default of `CDicomNode`; 11112 is
  the registered alternative. Which one a node uses is part of its
  configuration.

A host name is resolved by Qt, which expects that the program has a
`QCoreApplication` (or `QApplication`). Without one the name is resolved all
the same, but Qt prints a warning about it once; addresses need none.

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
The Python package `pmedio` and the R package `Rmedio` have no interface to
the network yet.

## What is sent and what is understood

The statements a DICOM conformance statement (PS3.2) makes about an
implementation, for this version of libmedio.

| | |
| --- | --- |
| Role | service class user (SCU): libmedio requests associations and accepts none |
| SOP class | Verification (`1.2.840.10008.1.1`) |
| Transfer syntax proposed | Implicit VR Little Endian (`1.2.840.10008.1.2`) |
| Application context | DICOM application context name (`1.2.840.10008.3.1.1.1`) |
| Associations | one per operation, with one presentation context; requested, used and released one after the other |
| Largest PDU received | 16384 bytes are announced (maximum length sub-item) |
| Largest PDU sent | the maximum length the node announces, at most 131072 bytes; fragments have an even number of bytes |
| Implementation class UID | `2.25.92037326356538344172636027520177309733` |
| Implementation version name | `LIBMEDIO_<version>`, as in the files libmedio writes |
| Negotiation | no SCP/SCU role selection, no extended negotiation, no asynchronous operations window, no user identity |
| Security | none: the connections are not encrypted (no TLS), the node is not authenticated |
| Timeout | 30 s (`setTimeout()`) for the connection and for every answer of the node |

The protocol, as far as a requestor of associations needs it:

- **PDUs** (PS3.8 9.3). A-ASSOCIATE-RQ, A-RELEASE-RQ, P-DATA-TF and A-ABORT are
  sent; A-ASSOCIATE-AC, A-ASSOCIATE-RJ, P-DATA-TF, A-RELEASE-RP, A-RELEASE-RQ
  and A-ABORT are understood. Of an A-ASSOCIATE-AC the presentation contexts,
  the maximum length and the implementation of the node are read; the SCP/SCU
  role selections are decoded, other sub-items of the user information and
  items that are not known are ignored.
- **States** (PS3.8 9.2). An association is idle, awaits the answer to its
  request, is established, awaits the confirmation of its release, or is
  closed. A node that releases the association itself gets the confirmation;
  if both release at the same time, libmedio confirms first and awaits the
  confirmation of the node, as the requestor of an association has to. The
  connection is closed when the association was released, rejected or
  aborted.
- **Messages** (PS3.7). The command set is encoded in implicit VR little
  endian with its group length, and sent as fragments that fit the maximum
  length of the node, like a data set that follows it. Messages received are
  put together from their fragments, however the node distributes them over
  its PDUs.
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
| `CDicomNode` | public: AE title, host and port of an application entity; `isValid()`, `isValidAETitle()`, `toString()` |
| `CDicomClient` | public: the application entity of the program; `echo()`, `error()`, `setTimeout()`, `hasSupport()` |
| `CDicomAssociation` | private: an association on a connection that is made (any `QIODevice`): `request()`, `send()`, `receive()`, `release()`, `abort()` |
| `CDicomMessage` | private: a message, its command set and its data set |
| `DicomPdu` (`CDicomPdu.h`) | private: encoding and decoding of the PDUs |

## Test data

`testsuite/dicom/network/conversations.json` holds the PDUs of conversations
of two application entities of [pynetdicom](https://github.com/pydicom/pynetdicom),
as its requestor sent and received them, with what pynetdicom reads from
them: C-ECHO with the statuses success and refused, an association the
acceptor aborts, associations rejected for their AE titles, a presentation
context that is rejected, a negotiation with several presentation contexts,
role selection and other sub-items, and a C-FIND with PDUs of 64 bytes, whose
messages come in several fragments. `generate_fixtures.py` of that directory
makes the file; it runs both application entities on the loopback interface,
so nothing leaves the machine.

The tests (`testsuite/dicom/testDicomNetwork.cpp`) decode every PDU and
compare it with what pynetdicom read, and encode it again to the same bytes.
An association of libmedio then plays the requestor of the conversations
without a network: it has to send the bytes pynetdicom sent and to understand
those it received, also when they arrive byte by byte. The client is tested
over the loopback interface (127.0.0.1, a free port) against a thread of the
test that answers with the PDUs of the conversations. The tests for what the
protocol does not allow, for nodes that do not answer and for connections that
break use the same means.

## Limits and open points

**Open points** (the services that build on this protocol):

- **Sending images** (Storage service, C-STORE): the files of a series, as
  libmedio writes them, to a node.
- **Receiving images** (Storage service as provider), which a retrieval with
  C-MOVE needs as well.
- **Querying and retrieving** (C-FIND, C-GET, C-MOVE).
- **The network in the format independent interface**: a node as the source
  or the target of `medioConvert` and of the Python and R packages.
- **Encrypted connections** (TLS, PS3.15 annex B).

**Limits** (not planned):

- libmedio does not answer queries of other nodes (the role of an archive),
  and has no worklist, storage commitment, print or other services.
- Images are not de-identified when they are sent: what leaves the program is
  the responsibility of the application.
- DICOMweb (PS3.18), the transfer of DICOM over HTTP, is another protocol and
  not a part of this.
