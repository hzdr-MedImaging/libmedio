#
# libmedio - C++ I/O Library for loading/saving medical data formats
#            https://github.com/hzdr-MedImaging/libmedio
#
# Copyright (C) 2004-2026 hzdr.de and contributors
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#   http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
#
# Tests of the DICOM network: medioNetwork(), medioDicomClient(), medioDicomEcho(),
# medioDicomSend(), medioDicomFind(), medioDicomRetrieve(), medioDicomReceive() and the
# locations "dicom://..." in readMedio() and writeMedio().
#
# Everything stays on the loopback interface (127.0.0.1). The receiver of the package runs
# in a second R process and gets what this one sends: a verification, the files of a
# series, and an image that is written to it as a new series; what it stored is read
# again and has to be the images that were sent. Queries and retrievals need an archive,
# which is one of pynetdicom (dicom-archive.py) if Python has it: its answers are the
# series pydicom finds in the bundled files. Without pynetdicom that part is skipped.
#

library(Rmedio)

extdata <- function(name) system.file("extdata", name, package = "Rmedio", mustWork = TRUE)

# the error message of an expression that has to fail
fails <- function(expr, pattern)
{
  message <- tryCatch({ expr; NULL }, error = function(e) conditionMessage(e))
  if (is.null(message))
    stop("no error, expected: ", pattern)
  if (!grepl(pattern, message))
    stop("error '", message, "' does not match '", pattern, "'")
  invisible(message)
}

# the tests do not depend on the environment of the machine
Sys.unsetenv(c("MEDIO_DICOM_AETITLE", "MEDIO_DICOM_TIMEOUT", "MEDIO_DICOM_RETRIEVE", "MEDIO_DICOM_MOVE_PORT",
               "MEDIO_DICOM_TLS_CERT", "MEDIO_DICOM_TLS_KEY", "MEDIO_DICOM_TLS_CA", "MEDIO_DICOM_TLS_VERIFY"))

#-----------------------------------------------------------------------------------------------
# what the package was built with, and the arguments

support <- medioNetwork()
stopifnot(is.logical(support), identical(names(support), c("network", "tls")), !anyNA(support),
          support[["network"]] || !support[["tls"]])

client <- medioDicomClient(aetitle = "RMEDIO", timeout = 20, retrieve = "get", move_port = 11113, verify = "none")
stopifnot(inherits(client, "medioDicomClient"), identical(client$aetitle, "RMEDIO"), identical(client$timeout, 20),
          identical(client$retrieve, "get"), identical(client$move_port, 11113L), identical(client$verify, "none"),
          length(unclass(medioDicomClient())) == 0L)
stopifnot(any(grepl("aetitle: RMEDIO", capture.output(print(client)))),
          any(grepl("the settings of the environment", capture.output(print(medioDicomClient())))))
fails(medioDicomClient(aetitle = c("A", "B")), "'aetitle' has to be an AE title")
fails(medioDicomClient(timeout = 0), "'timeout' has to be a number of seconds")
fails(medioDicomClient(retrieve = "copy"), "'retrieve' has to be")
fails(medioDicomClient(move_port = 70000), "'move_port' has to be a port")
fails(medioDicomClient(verify = "sometimes"), "'verify' has to be")
fails(medioDicomClient(certificate = "me.crt"), "'certificate' and 'key' are given together")
fails(medioDicomEcho(104), "'node' has to be a node")
fails(medioDicomEcho("PACS@127.0.0.1:1", client = list(aetitle = "ME")), "made with medioDicomClient")
fails(medioDicomSend("PACS@127.0.0.1:1", character(0)), "'path' has to be")
fails(medioDicomFind("PACS@127.0.0.1:1", "patient"), "should be one of")
fails(medioDicomFind("PACS@127.0.0.1:1", keys = list("12345")), "'keys' has to be a named list")
fails(medioDicomFind("PACS@127.0.0.1:1", keys = list(PatientID = list(1))), "the key 'PatientID' has to be")
fails(medioDicomFind("PACS@127.0.0.1:1", limit = -1), "'limit' has to be")
fails(medioDicomRetrieve("PACS@127.0.0.1:1", character(0), tempdir()), "'what' has to give the UID of a study")
fails(medioDicomRetrieve("PACS@127.0.0.1:1", list(SeriesInstanceUID = "1.2.3"), tempdir()), "'what' has to give the UID of a study")
fails(medioDicomRetrieve("PACS@127.0.0.1:1", "1.2.3", 5), "'directory' has to be")
fails(medioDicomReceive(tempdir(), port = -1), "'port' has to be a port")
fails(medioDicomReceive(tempdir(), associations = 0), "'associations' has to be")
fails(medioDicomReceive(tempdir(), wait = "long"), "'wait' has to be")
fails(medioDicomReceive(tempdir(), tls = TRUE), "needs 'certificate' and 'key'")
fails(medioDicomReceive(tempdir(), callers = 5), "'callers' has to give AE titles")

series_dir <- extdata("dicom/pet-oblique")
reference <- readMedio(series_dir)
stopifnot(identical(dim(reference$data), c(6L, 5L, 4L, 2L)))

if (!support[["network"]]) {
  # without network support the functions say so, and nothing else is tested
  none <- "this build of libmedio has no network support"
  fails(medioDicomEcho("PACS@127.0.0.1:1"), none)
  fails(medioDicomSend("PACS@127.0.0.1:1", series_dir), none)
  fails(medioDicomFind("PACS@127.0.0.1:1", keys = list(PatientID = "1")), none)
  fails(medioDicomRetrieve("PACS@127.0.0.1:1", "1.2.3", file.path(tempdir(), "none")), none)
  fails(medioDicomReceive(tempdir(), port = 0, wait = 0), none)
  fails(readMedio("dicom://PACS@127.0.0.1:1/1.2.3/1.2.3.4"), none)
  fails(writeMedio(reference, "dicom://PACS@127.0.0.1:1"), none)
  cat("built without network support: the network is not tested\n")
  quit(save = "no", status = 0)
}

#-----------------------------------------------------------------------------------------------
# what is said without a connection, and of a node that is not there

# a port of the loopback interface that nothing listens at
free_port <- function()
{
  for (port in sample(20000:40000, 200)) {
    socket <- tryCatch(serverSocket(port), error = function(e) NULL)
    if (!is.null(socket)) {
      close(socket)
      return(port)
    }
  }
  stop("no free port found")
}

port <- free_port()
nowhere <- paste0("PACS@127.0.0.1:", port)
fails(medioDicomEcho("nothing"), "'nothing' is no node")
fails(medioDicomEcho(nowhere), "cannot connect")
fails(medioDicomSend(nowhere, series_dir), "cannot connect")
fails(medioDicomSend(nowhere, file.path(tempdir(), "no-such-file")), "there is no such file or directory")
fails(medioDicomFind(nowhere, keys = list(PatientID = "1")), "cannot connect")
fails(medioDicomFind(nowhere, keys = list(NoSuchKeyword = "1")), "NoSuchKeyword cannot be a key of a query")
target <- file.path(tempdir(), "retrieved-nothing")
fails(medioDicomRetrieve(nowhere, c("1.2.3", "1.2.3.4"), target), "cannot connect")
stopifnot(!file.exists(target))
fails(medioDicomRetrieve(nowhere, "study", target), "needs the Study Instance UID")
fails(medioDicomEcho(nowhere, medioDicomClient(aetitle = "AN AE TITLE THAT IS TOO LONG")), "cannot be an AE title")

# locations
fails(readMedio(paste0("dicom://", nowhere, "/1.2.3/1.2.3.4")), "unable to retrieve 'dicom://PACS@127.0.0.1:.*cannot connect")
fails(readMedio(paste0("dicom://", nowhere)), "the location names the node only")
fails(readMedio("dicom://nowhere/1.2.3"), "is no location of a DICOM node")
fails(writeMedio(reference, paste0("dicom://", nowhere)), "unable to send the series to 'dicom://PACS@127.0.0.1:.*cannot connect")
fails(writeMedio(reference, paste0("dicom://", nowhere), format = "nifti"), "is a DICOM node, which takes DICOM series only")
fails(writeMedio(reference, paste0("dicom://", nowhere, "/1.2.3")), "give the location of the node, without UIDs")
Sys.setenv(MEDIO_DICOM_MOVE_PORT = "none")
fails(readMedio(paste0("dicom://", nowhere, "/1.2.3/1.2.3.4")), "MEDIO_DICOM_MOVE_PORT")
fails(medioDicomEcho(nowhere), "MEDIO_DICOM_MOVE_PORT")
Sys.unsetenv("MEDIO_DICOM_MOVE_PORT")

# a receiver no node connects to returns after the time it waits
stopifnot(identical(medioDicomReceive(file.path(tempdir(), "nobody"), port = 0, address = "127.0.0.1", wait = 0.3), list()))
fails(medioDicomReceive(tempdir(), port = 0, address = "not an address", wait = 0), "is no address to listen at")

#-----------------------------------------------------------------------------------------------
# the receiver, in a second R process: a verification, a series, and an image written to it

rscript <- file.path(R.home("bin"), "Rscript")
received_dir <- file.path(tempdir(), "received")
result_file <- file.path(tempdir(), "received.rds")
port <- free_port()
code <- sprintf(paste0(".libPaths(%s); library(Rmedio); ",
                       "saveRDS(medioDicomReceive(%s, port = %d, aetitle = 'STORE', associations = 3, wait = 60, ",
                       "address = '127.0.0.1', called_required = TRUE), %s)"),
                paste(deparse(.libPaths()), collapse = ""), deparse(received_dir), port, deparse(result_file))
system2(rscript, c("--vanilla", "-e", shQuote(code)), wait = FALSE, stdout = FALSE, stderr = FALSE)

store <- paste0("STORE@127.0.0.1:", port)
sender <- medioDicomClient(aetitle = "RMEDIO", timeout = 30)
# (until the receiver listens, nothing answers at the port)
answered <- FALSE
for (attempt in 1:300) {
  answered <- tryCatch(medioDicomEcho(store, sender), error = function(e) FALSE)
  if (answered)
    break
  Sys.sleep(0.2)
}
stopifnot(answered)

stored <- medioDicomSend(store, series_dir, sender)
stopifnot(identical(basename(stored), sort(list.files(series_dir))), length(stored) == 8L)

# an image as a new series of the node; the AE title of the environment
Sys.setenv(MEDIO_DICOM_AETITLE = "FROM-ENV")
written <- writeMedio(reference, paste0("dicom://", store), like = series_dir)
Sys.unsetenv("MEDIO_DICOM_AETITLE")
stopifnot(identical(written, paste0("dicom://", store)))

for (attempt in 1:300) {
  if (file.exists(result_file))
    break
  Sys.sleep(0.2)
}
stopifnot(file.exists(result_file))
Sys.sleep(0.2)
received <- readRDS(result_file)
stopifnot(length(received) == 3L,
          identical(vapply(received, function(a) a$aetitle, ""), c("RMEDIO", "RMEDIO", "FROM-ENV")),
          all(vapply(received, function(a) is.na(a$error), TRUE)),
          identical(vapply(received, function(a) length(a$files), 0L), c(0L, 8L, 8L)),
          identical(vapply(received, function(a) length(a$series), 0L), c(0L, 1L, 1L)))
# the series that was sent as files is the series of the files, stored in the directory of
# its Series Instance UID (the one pydicom reads, see series.json) ...
sent <- readMedio(received[[2]]$series)
stopifnot(identical(sent$data, reference$data), identical(sent$affine, reference$affine),
          identical(sent$frame_start, reference$frame_start), identical(sent$attributes, reference$attributes),
          all(grepl("^[0-9.]+\\.dcm$", basename(received[[2]]$files))),
          identical(sort(received[[2]]$files), sort(list.files(received[[2]]$series, full.names = TRUE))))
if (requireNamespace("jsonlite", quietly = TRUE)) {
  uid <- jsonlite::fromJSON(extdata("dicom/series.json"), simplifyVector = FALSE)$directories[["pet-oblique"]][[1]]$series_instance_uid
  stopifnot(identical(basename(received[[2]]$series), uid))
}
# ... and the image that was written to the node is a new series of the same study with its values
new <- readMedio(received[[3]]$series)
stopifnot(identical(dim(new$data), dim(reference$data)),
          isTRUE(all.equal(new$data, reference$data, tolerance = 1e-4)),
          isTRUE(all.equal(new$affine, reference$affine, tolerance = 1e-6)),
          identical(new$frame_start, reference$frame_start),
          !identical(received[[3]]$series, received[[2]]$series),
          identical(dirname(received[[3]]$series), dirname(received[[2]]$series)))
# the receiver has ended: nothing listens at its port any more
fails(medioDicomEcho(store, sender), "cannot connect")

#-----------------------------------------------------------------------------------------------
# queries and retrievals, with an archive of pynetdicom where Python has it

# (RMEDIO_TEST_PYTHON names the interpreter, otherwise the first one of the search path)
python <- Sys.getenv("RMEDIO_TEST_PYTHON", unset = NA)
if (is.na(python) || !nzchar(python)) {
  python <- Sys.which(c("python3", "python"))
  python <- python[nzchar(python)][1]
}
archive_script <- "dicom-archive.py"
reason <- if (is.na(python)) {
  "no Python was found"
} else if (!file.exists(archive_script)) {
  paste(archive_script, "is not in", getwd())
} else {
  imported <- tryCatch(suppressWarnings(system2(python, c("-c", shQuote("import pynetdicom, pydicom")), stdout = TRUE, stderr = TRUE)),
                       error = function(e) structure(conditionMessage(e), status = 127L))
  status <- attr(imported, "status")
  if (is.null(status) || status == 0) NULL else paste0(python, ": ", paste(utils::tail(imported, 3), collapse = " | "))
}
if (!is.null(reason)) {
  cat("no Python with pynetdicom: queries and retrievals are not tested\n")
  cat("  (", reason, ")\n", sep = "")
  quit(save = "no", status = 0)
}

port <- free_port()
move_port <- free_port()
ready <- file.path(tempdir(), "archive-ready")
system2(python, c(archive_script, port, move_port, shQuote(extdata("dicom/pet-oblique")), shQuote(extdata("dicom/rle")),
                  shQuote(ready)), wait = FALSE, stdout = FALSE, stderr = FALSE)
for (attempt in 1:300) {
  if (file.exists(ready))
    break
  Sys.sleep(0.2)
}
stopifnot(file.exists(ready))
# (what pydicom reads from the files of the archive: a line per series)
expected <- read.table(ready, header = TRUE, sep = "\t", colClasses = "character")
archive <- paste0("ARCHIVE@127.0.0.1:", port)
medioDicomEcho(archive)

studies <- medioDicomFind(archive, keys = c("PatientID", "StudyInstanceUID"))
stopifnot(is.data.frame(studies), nrow(studies) == length(unique(expected$StudyInstanceUID)),
          identical(names(studies)[1:2], c("PatientID", "StudyInstanceUID")),
          setequal(studies$StudyInstanceUID, expected$StudyInstanceUID))
study <- expected$StudyInstanceUID[1]
series <- medioDicomFind(archive, "series", keys = list(StudyInstanceUID = study, SeriesInstanceUID = NULL, Modality = NULL,
                                                        NumberOfSeriesRelatedInstances = NULL))
of_study <- expected[expected$StudyInstanceUID == study, ]
stopifnot(nrow(series) == nrow(of_study), setequal(series$SeriesInstanceUID, of_study$SeriesInstanceUID),
          is.numeric(series$NumberOfSeriesRelatedInstances))
for (i in seq_len(nrow(series))) {
  one <- of_study[of_study$SeriesInstanceUID == series$SeriesInstanceUID[i], ]
  stopifnot(identical(series$Modality[i], one$Modality), series$NumberOfSeriesRelatedInstances[i] == as.numeric(one$Images))
}
stopifnot(nrow(medioDicomFind(archive, "series", keys = list(StudyInstanceUID = study, SeriesInstanceUID = NULL), limit = 1)) == 1L,
          nrow(medioDicomFind(archive, keys = list(PatientID = "NOBODY"))) == 0L)
as_lists <- medioDicomFind(archive, "series", keys = list(StudyInstanceUID = study, SeriesInstanceUID = NULL), simplify = FALSE)
stopifnot(is.list(as_lists), length(as_lists) == nrow(series), identical(as_lists[[1]]$StudyInstanceUID, study))

# the series of the bundled directory "pet-oblique", with C-GET and with C-MOVE
pet <- expected[expected$Directory == "pet-oblique", ]
match <- series[series$SeriesInstanceUID == pet$SeriesInstanceUID, ]
for (method in c("get", "move")) {
  directory <- file.path(tempdir(), paste0("retrieved-", method))
  retrieved <- medioDicomRetrieve(archive, match, directory, medioDicomClient(retrieve = method, move_port = move_port))
  stopifnot(identical(retrieved[[1]], file.path(directory, pet$StudyInstanceUID, pet$SeriesInstanceUID)),
            length(attr(retrieved, "files")) == as.numeric(pet$Images),
            identical(sort(list.files(retrieved)), sort(basename(attr(retrieved, "files")))))
  image <- readMedio(retrieved)
  stopifnot(identical(image$data, reference$data), identical(image$affine, reference$affine))
}
# ... and as a location
location <- paste0("dicom://", archive, "/", pet$StudyInstanceUID, "/", pet$SeriesInstanceUID)
image <- readMedio(location)
stopifnot(identical(image$data, reference$data), identical(image$affine, reference$affine),
          identical(image$filename, location), identical(image$format, "dicom"),
          identical(image$attributes, reference$attributes))
# the series with compressed pixel data, which the archive sends without compression
rle <- expected[expected$Directory == "rle", ]
image <- readMedio(paste0("dicom://", archive, "/", rle$StudyInstanceUID, "/", rle$SeriesInstanceUID))
stopifnot(identical(image$data, readMedio(extdata("dicom/rle"))$data))

# what the archive does not have
nothing <- file.path(tempdir(), "retrieved-nothing")
fails(medioDicomRetrieve(archive, c(study, paste0(study, ".99")), nothing), "it has none with these UIDs")
stopifnot(!file.exists(nothing))
fails(readMedio(paste0("dicom://", archive, "/", study, "/", study, ".99")), "it has none with these UIDs")
fails(medioDicomRetrieve(archive, study, nothing, medioDicomClient(aetitle = "STRANGER", retrieve = "move", move_port = move_port)),
      "move destination unknown")

# the archive ends when it is told to
invisible(file.remove(ready))
