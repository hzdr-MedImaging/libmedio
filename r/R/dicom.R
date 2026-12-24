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
# The DICOM network: verifying a node, sending files to it, querying it, retrieving
# images from it and receiving what nodes send (see docs/dicom-network.md of libmedio).
# A series at a node is also read and written by readMedio() and writeMedio(), as
# "dicom://<AE title>@<host>[:<port>]/<study UID>/<series UID>".

# what the libmedio of the package was built with
medioNetwork <- function()
{
  .Call(C_medioNetwork)
}

oneString <- function(value, what)
{
  if (!is.character(value) || length(value) != 1L || is.na(value))
    stop(what)
  value
}

dicomNode <- function(node)
{
  oneString(node, "'node' has to be a node: \"<AE title>@<host>[:<port>]\", e.g. \"PACS@pacs.example.org:104\"")
}

# the settings of TLS of an application entity, as far as given
dicomTls <- function(certificate, key, authorities, verify)
{
  settings <- list()
  if (is.null(certificate) != is.null(key))
    stop("'certificate' and 'key' are given together")
  if (!is.null(certificate)) {
    settings$certificate <- path.expand(oneString(certificate, "'certificate' has to be the name of a PEM file"))
    settings$key <- path.expand(oneString(key, "'key' has to be the name of a PEM file"))
  }
  if (!is.null(authorities))
    settings$authorities <- path.expand(oneString(authorities, "'authorities' has to be the name of a PEM file"))
  if (!is.null(verify)) {
    oneString(verify, "'verify' has to be \"auto\", \"peer\" or \"none\"")
    if (!verify %in% c("auto", "peer", "none"))
      stop("'verify' has to be \"auto\", \"peer\" or \"none\"")
    settings$verify <- verify
  }
  settings
}

dicomTimeout <- function(timeout)
{
  if (!is.numeric(timeout) || length(timeout) != 1L || !is.finite(timeout) || timeout <= 0 || timeout > 86400)
    stop("'timeout' has to be a number of seconds (more than 0, at most 86400)")
  as.double(timeout)
}

dicomPort <- function(port, what, zero = FALSE)
{
  if (!is.numeric(port) || length(port) != 1L || is.na(port) || port != round(port) || port < (if (zero) 0 else 1) || port > 65535)
    stop("'", what, "' has to be a port (", if (zero) 0 else 1, " to 65535)")
  as.integer(port)
}

# the settings of the client of the functions below; what is NULL is taken from the
# environment (MEDIO_DICOM_AETITLE, ...) or is the default
medioDicomClient <- function(aetitle = NULL, timeout = NULL, retrieve = NULL, move_port = NULL,
                             certificate = NULL, key = NULL, authorities = NULL, verify = NULL)
{
  settings <- dicomTls(certificate, key, authorities, verify)
  if (!is.null(aetitle))
    settings$aetitle <- oneString(aetitle, "'aetitle' has to be an AE title")
  if (!is.null(timeout))
    settings$timeout <- dicomTimeout(timeout)
  if (!is.null(retrieve)) {
    oneString(retrieve, "'retrieve' has to be \"auto\", \"get\" or \"move\"")
    if (!retrieve %in% c("auto", "get", "move"))
      stop("'retrieve' has to be \"auto\", \"get\" or \"move\"")
    settings$retrieve <- retrieve
  }
  if (!is.null(move_port))
    settings$move_port <- dicomPort(move_port, "move_port")
  structure(settings, class = "medioDicomClient")
}

dicomClient <- function(client)
{
  if (is.null(client))
    return(NULL)
  if (!inherits(client, "medioDicomClient"))
    stop("'client' has to be made with medioDicomClient()")
  unclass(client)
}

print.medioDicomClient <- function(x, ...)
{
  cat("medioDicomClient")
  settings <- unclass(x)
  if (length(settings) == 0L)
    cat(" (the settings of the environment)")
  cat("\n")
  for (name in names(settings))
    cat("  ", name, ": ", format(settings[[name]]), "\n", sep = "")
  invisible(x)
}

medioDicomEcho <- function(node, client = NULL)
{
  .Call(C_medioDicomEcho, dicomNode(node), dicomClient(client))
  invisible(TRUE)
}

medioDicomSend <- function(node, path, client = NULL)
{
  if (!is.character(path) || length(path) < 1L || anyNA(path))
    stop("'path' has to be the name of a DICOM file or of a directory, or the names of DICOM files")
  stored <- .Call(C_medioDicomSend, dicomNode(node), path.expand(path), dicomClient(client))
  for (warning in attr(stored, "warnings"))
    warning(warning, call. = FALSE)
  invisible(stored)
}

# the value of a key of a match as an element of a column of a data frame
dicomValue <- function(value)
{
  value <- unlist(value)
  if (length(value) == 0L)
    NA
  else if (length(value) == 1L)
    value
  else
    paste(value, collapse = "\\")
}

medioDicomFind <- function(node, level = c("study", "series", "image"), keys = list(), limit = 0, simplify = TRUE,
                           client = NULL)
{
  level <- match.arg(level)
  if (is.character(keys) && is.null(names(keys)) && !anyNA(keys))
    keys <- stats::setNames(vector("list", length(keys)), keys)   # the keys to return
  keys <- as.list(keys)
  if (length(keys) > 0L && (is.null(names(keys)) || anyNA(names(keys)) || any(names(keys) == "")))
    stop("'keys' has to be a named list of DICOM keywords and values (NULL: a key that is returned)")
  for (name in names(keys)) {
    value <- keys[[name]]
    if (!is.null(value) && !(is.atomic(value) && (is.character(value) || is.numeric(value)) && !anyNA(value)))
      stop("the key '", name, "' has to be a character or numeric value, or NULL")
  }
  if (!is.numeric(limit) || length(limit) != 1L || is.na(limit) || limit != round(limit) || limit < 0 || limit > 1e6)
    stop("'limit' has to be a number of matches (0: all)")
  if (!is.logical(simplify) || length(simplify) != 1L || is.na(simplify))
    stop("'simplify' has to be TRUE or FALSE")

  matches <- .Call(C_medioDicomFind, dicomNode(node), level, keys, as.integer(limit), dicomClient(client))
  if (!simplify)
    return(matches)

  # a data frame with a row per match and a column per key, those asked for first
  columns <- unique(c(names(keys), unlist(lapply(matches, names))))
  frame <- lapply(columns, function(column) {
    values <- lapply(matches, function(match) dicomValue(match[[column]]))
    if (length(values) > 0L && all(vapply(values, function(v) is.numeric(v) || is.na(v), TRUE)) &&
        !all(vapply(values, is.na, TRUE)))
      as.numeric(unlist(values))
    else
      as.character(unlist(values))
  })
  names(frame) <- columns
  as.data.frame(frame, stringsAsFactors = FALSE, check.names = FALSE)
}

medioDicomRetrieve <- function(node, what, directory, client = NULL)
{
  # what: the UIDs of a study, a series and an image as far as given, or a match of a query
  keywords <- c("StudyInstanceUID", "SeriesInstanceUID", "SOPInstanceUID")
  if (is.data.frame(what)) {
    if (nrow(what) != 1L)
      stop("'what' has to be one match: a row of the data frame of medioDicomFind()")
    what <- as.list(what)
  }
  if (is.list(what) || (is.character(what) && !is.null(names(what)))) {
    uids <- character(0)
    for (keyword in keywords) {
      value <- what[[keyword]]
      if (is.null(value) || length(value) == 0L || is.na(value[[1L]]) || !nzchar(as.character(value[[1L]])))
        break
      uids <- c(uids, as.character(value[[1L]]))
    }
  } else {
    uids <- what
  }
  if (!is.character(uids) || length(uids) < 1L || length(uids) > 3L || anyNA(uids))
    stop("'what' has to give the UID of a study, optionally those of a series and of an image, or be a match of ",
         "medioDicomFind() with them")
  oneString(directory, "'directory' has to be the name of a directory")

  series <- .Call(C_medioDicomRetrieve, dicomNode(node), unname(uids), path.expand(directory), dicomClient(client))
  invisible(series)
}

medioDicomReceive <- function(directory, port = 11112, aetitle = "LIBMEDIO", associations = 1, wait = NULL,
                              address = NULL, timeout = 30, callers = NULL, called_required = FALSE, tls = FALSE,
                              certificate = NULL, key = NULL, authorities = NULL, verify = NULL)
{
  oneString(directory, "'directory' has to be the name of a directory")
  oneString(aetitle, "'aetitle' has to be an AE title")
  if (!is.numeric(associations) || length(associations) != 1L || is.na(associations) || associations < 1 ||
      associations != round(associations) || associations > .Machine$integer.max)
    stop("'associations' has to be the number of associations to serve (1 or more)")
  if (!is.null(wait) && (!is.numeric(wait) || length(wait) != 1L || !is.finite(wait) || wait < 0))
    stop("'wait' has to be a number of seconds, or NULL to wait until a node connects")
  if (!is.null(address))
    oneString(address, "'address' has to be an address of this host, e.g. \"127.0.0.1\"")
  if (!is.null(callers) && (!is.character(callers) || anyNA(callers)))
    stop("'callers' has to give AE titles")
  for (flag in c("called_required", "tls")) {
    value <- get(flag)
    if (!is.logical(value) || length(value) != 1L || is.na(value))
      stop("'", flag, "' has to be TRUE or FALSE")
  }
  settings <- dicomTls(certificate, key, authorities, verify)
  if (tls && is.null(settings$certificate))
    stop("a receiver with TLS needs 'certificate' and 'key'")
  settings$timeout <- dicomTimeout(timeout)
  settings$callers <- callers
  settings$called_required <- called_required
  settings$tls <- tls

  received <- .Call(C_medioDicomReceive, path.expand(directory), dicomPort(port, "port", zero = TRUE), address, aetitle,
                    as.integer(associations), if (is.null(wait)) NULL else as.double(wait), settings)
  received
}
