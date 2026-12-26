%
% libmedio - C++ I/O Library for loading/saving medical data formats
%            https://github.com/hzdr-MedImaging/libmedio
%
% Copyright (C) 2004-2026 hzdr.de and contributors
%
% Licensed under the Apache License, Version 2.0 (the "License");
% you may not use this file except in compliance with the License.
% You may obtain a copy of the License at
%
%   http://www.apache.org/licenses/LICENSE-2.0
%
% Unless required by applicable law or agreed to in writing, software
% distributed under the License is distributed on an "AS IS" BASIS,
% WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
% See the License for the specific language governing permissions and
% limitations under the License.
\name{medioDicom}
\alias{medioDicom}
\alias{medioNetwork}
\alias{medioDicomClient}
\alias{medioDicomEcho}
\alias{medioDicomSend}
\alias{medioDicomFind}
\alias{medioDicomRetrieve}
\alias{medioDicomReceive}
\alias{print.medioDicomClient}
\title{
  The DICOM Network
}
\description{
  Talk to the DICOM nodes of a network, e.g. a PACS: verify the
  communication with a node, send DICOM files to it, query it for its
  studies, series and images, retrieve them into a directory, and receive
  the images nodes send.
}
\usage{
medioNetwork()

medioDicomClient(aetitle = NULL, timeout = NULL, retrieve = NULL,
                 move_port = NULL, certificate = NULL, key = NULL,
                 authorities = NULL, verify = NULL)

medioDicomEcho(node, client = NULL)
medioDicomSend(node, path, client = NULL)
medioDicomFind(node, level = c("study", "series", "image"), keys = list(),
               limit = 0, simplify = TRUE, client = NULL)
medioDicomRetrieve(node, what, directory, client = NULL)

medioDicomReceive(directory, port = 11112, aetitle = "LIBMEDIO",
                  associations = 1, wait = NULL, address = NULL,
                  timeout = 30, callers = NULL, called_required = FALSE,
                  tls = FALSE, certificate = NULL, key = NULL,
                  authorities = NULL, verify = NULL)
}
\arguments{
  \item{node}{
    the node: \code{"<AE title>@<host>[:<port>]"}, e.g.
    \code{"PACS@pacs.example.org:104"} (the port is 104 unless given), or
    \code{"dicoms://<AE title>@<host>[:<port>]"} for a node that secures its
    connections with TLS (port 2762 unless given).
  }
  \item{client}{
    the settings of the client, made with \code{medioDicomClient}; \code{NULL}
    for those of the environment, see Details.
  }
  \item{aetitle}{
    the AE title of the client or of the receiver, which the nodes may have
    to know.
  }
  \item{timeout}{
    how long to wait for the connection and for every answer of a node, in
    seconds.
  }
  \item{retrieve}{
    how images are retrieved: \code{"auto"} (C-GET if the node offers it,
    otherwise C-MOVE), \code{"get"} or \code{"move"}.
  }
  \item{move_port}{
    the port to listen at while images are retrieved with C-MOVE: the node
    sends them to the AE title of the client, which has to be entered at
    the node with the address of this host and this port.
  }
  \item{certificate, key}{
    PEM files with the certificate of the client or receiver and its
    private key, for connections with TLS.
  }
  \item{authorities}{
    a PEM file with the certificates that are trusted; without, those of
    the system.
  }
  \item{verify}{
    \code{"auto"} (a client verifies the certificate of the node, a
    receiver does not ask its callers for one), \code{"peer"} (a receiver
    accepts only callers with a certificate that is trusted) or
    \code{"none"} (nothing is verified).
  }
  \item{path}{
    the name of a DICOM file or of a directory, e.g. the one of a series,
    whose DICOM files are sent in the order of their names, or the names
    of several DICOM files.
  }
  \item{level}{
    what is queried: the studies of the node, the series of a study or the
    images of a series.
  }
  \item{keys}{
    the keys of the query, a named list of DICOM keywords: a key with a
    value has to match, with the wildcards and ranges of DICOM (e.g.
    \code{PatientName = "DOE*"}, \code{StudyDate = "20261201-"}), a key that
    is \code{NULL} is returned with every match. A character vector without
    names gives keys to return. The series of a study are queried with its
    \code{StudyInstanceUID}, the images of a series with that and its
    \code{SeriesInstanceUID}.
  }
  \item{limit}{
    the most matches to take (0: all).
  }
  \item{simplify}{
    \code{TRUE} returns the matches as data frame, \code{FALSE} as a list
    of named lists with the values as the header attributes have them.
  }
  \item{what}{
    what is retrieved: the UID of a study, the UIDs of a study and a series,
    or those of a study, a series and an image, as character vector; or a
    match of \code{medioDicomFind} (a row of its data frame, or a list)
    with \code{StudyInstanceUID}, and \code{SeriesInstanceUID} and
    \code{SOPInstanceUID} as far as it has them.
  }
  \item{directory}{
    the directory the images are stored in, as
    \file{<Study Instance UID>/<Series Instance UID>/<SOP Instance UID>.dcm}.
  }
  \item{port}{
    the port the receiver listens at (0: a free port). The port 104 of
    DICOM needs privileges on most systems.
  }
  \item{associations}{
    the number of associations of nodes to serve before the function
    returns.
  }
  \item{wait}{
    how long to wait for a node, in seconds: the function returns when no
    node connects in that time. \code{NULL} waits until a node connects
    (an interrupt ends the wait).
  }
  \item{address}{
    the address of this host to listen at, e.g. \code{"127.0.0.1"} for
    nodes of this host only; \code{NULL} for all addresses.
  }
  \item{callers}{
    accept only the nodes with these AE titles; \code{NULL} for every node.
  }
  \item{called_required}{
    accept only nodes that call the AE title of the receiver.
  }
  \item{tls}{
    accept only connections secured with TLS, which needs
    \code{certificate} and \code{key}.
  }
}
\details{
  The functions talk the network protocol of DICOM with the library
  'libmedio', see the file \file{docs/dicom-network.md} of its sources for
  what is sent and what is understood. They block until they are done.
  Network support is optional, as it needs the module Qt5Network when the
  package is installed (see the file \file{README.md} of the package
  sources): \code{medioNetwork} tells whether the package has it. Without,
  the functions fail with an error saying so.

  \code{medioDicomEcho} verifies that a node is reachable, talks DICOM and
  accepts the client (C-ECHO). \code{medioDicomSend} sends DICOM files to a
  node (C-STORE); what the node has stored stays there, also if a later
  file fails. \code{medioDicomFind} queries a node (C-FIND), and
  \code{medioDicomRetrieve} gets a study, a series or an image from it
  (C-GET or C-MOVE). The directory of a retrieved series is read by
  \code{\link{readMedio}}.

  \code{medioDicomReceive} listens at a port, serves the associations of
  nodes one after the other and stores the images they send (C-STORE);
  nodes can also verify the communication.

  A series at a node can also be read and written like a file:
  \code{\link{readMedio}} takes the location
  \code{"dicom://<AE title>@<host>[:<port>]/<study UID>/<series UID>"} and
  retrieves the series, and \code{\link{writeMedio}} takes the location of a
  node, \code{"dicom://<AE title>@<host>[:<port>]"}, and sends the new DICOM
  series to it.

  The settings of a client that are not given, and those of the series of
  locations, are taken from the environment variables
  \env{MEDIO_DICOM_AETITLE} (default \code{LIBMEDIO}),
  \env{MEDIO_DICOM_TIMEOUT} (seconds, default 30),
  \env{MEDIO_DICOM_RETRIEVE}, \env{MEDIO_DICOM_MOVE_PORT} (default 11112),
  \env{MEDIO_DICOM_TLS_CERT}, \env{MEDIO_DICOM_TLS_KEY},
  \env{MEDIO_DICOM_TLS_CA} and \env{MEDIO_DICOM_TLS_VERIFY}.

  Without TLS the connections are not encrypted, and AE titles are no
  protection: use the functions only in networks where DICOM is exchanged
  that way.
}
\value{
  \code{medioNetwork} returns a logical vector with the elements
  \code{network} and \code{tls}: whether the package has network support,
  and whether that has TLS.

  \code{medioDicomClient} returns the settings as an object of class
  \code{"medioDicomClient"}.

  \code{medioDicomEcho} returns \code{TRUE}, invisibly; it fails with an
  error if the node does not answer.

  \code{medioDicomSend} returns the names of the files the node has
  stored, invisibly.

  \code{medioDicomFind} returns a data frame with a row per match and a
  column per key, those of \code{keys} first (several values of a key are
  joined with a backslash, as DICOM writes them); or, with
  \code{simplify = FALSE}, a list of named lists.

  \code{medioDicomRetrieve} returns the directories of the retrieved series,
  invisibly, with the names of the files as attribute \code{"files"}.

  \code{medioDicomReceive} returns a list with an element per association
  that was served: a list with the AE title of the node (\code{aetitle}),
  the files that were stored (\code{files}), the directories of their
  series (\code{series}) and \code{error}, which is \code{NA} if the
  association ended as it should and says what happened otherwise.
}
\seealso{
  \code{\link{readMedio}}, \code{\link{writeMedio}}
}
\examples{
medioNetwork()

\dontrun{
pacs <- "PACS@pacs.example.org:104"
client <- medioDicomClient(aetitle = "WORKSTATION")
medioDicomEcho(pacs, client)

# the PET series of a study, and the first of them as an image
series <- medioDicomFind(pacs, "series", client = client,
                         keys = list(StudyInstanceUID = "1.2.3", Modality = "PT",
                                     SeriesInstanceUID = NULL, SeriesDescription = NULL))
directory <- medioDicomRetrieve(pacs, series[1, ], tempdir(), client)
image <- readMedio(directory)

# the same in one step, with the settings of the environment
image <- readMedio(paste0("dicom://", pacs, "/1.2.3/", series$SeriesInstanceUID[1]))

# send a new series to the node
writeMedio(image, paste0("dicom://", pacs))

# receive what one node sends
received <- medioDicomReceive(tempdir(), port = 11112)
}
}
\keyword{IO}
\keyword{connection}
