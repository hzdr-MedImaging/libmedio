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

#ifndef MEDIO_NETWORK_H
#define MEDIO_NETWORK_H

#include <Rcpp.h>

// the DICOM network (see R/dicom.R); called from R using the .Call interface, which
// checks the arguments

// c(network = , tls = ): what the libmedio of the package was built with
RcppExport SEXP medioNetwork();

// settings: the list of medioDicomClient(), or NULL for those of the environment
RcppExport SEXP medioDicomEcho(SEXP node, SEXP settings);
RcppExport SEXP medioDicomSend(SEXP node, SEXP paths, SEXP settings);
RcppExport SEXP medioDicomFind(SEXP node, SEXP level, SEXP keys, SEXP limit, SEXP settings);
RcppExport SEXP medioDicomRetrieve(SEXP node, SEXP uids, SEXP directory, SEXP settings);

// listens at a port, serves associations and returns what they brought
RcppExport SEXP medioDicomReceive(SEXP directory, SEXP port, SEXP address, SEXP aetitle, SEXP associations, SEXP wait,
                                  SEXP settings);

#endif
