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
\name{Rmedio-package}
\alias{Rmedio-package}
\alias{Rmedio}
\docType{package}
\title{
  R Interface to libmedio
}
\description{
  Reads and writes medical imaging data with the 'libmedio' C++ library
  (\url{https://github.com/hzdr-MedImaging/libmedio}): images of the
  formats used in nuclear medicine, ECAT7, NIfTI, Philips PET, Interfile,
  DICOM image series (written: PET, CT and MR images), Siemens Concorde microPET
  (read only) and, if the
  package was built with the HDF5 library (\code{\link{medioHDF5}}), HDF5.
}
\details{
  \code{\link{readMedio}} reads all frames of an image file of any format
  as one 4D array with its geometry, frame timing and header attributes
  (\code{\link{medioImage}}). \code{\link{writeMedio}} writes such an
  image, or a plain array, into an ECAT7, NIfTI, Philips, Interfile or
  HDF5 file or as a DICOM series of PET images. \code{\link{medioResample}} resamples an image with oblique
  voxel axes onto the patient axes, for the formats without rotation.

  If the package was built with network support
  (\code{\link{medioNetwork}}), it talks the network protocol of DICOM:
  \code{\link{medioDicomFind}} queries a node, e.g. a PACS,
  \code{\link{medioDicomRetrieve}} gets series from it,
  \code{\link{medioDicomSend}} sends DICOM files to it and
  \code{\link{medioDicomReceive}} receives what nodes send; a series at a
  node is also read and written with \code{\link{readMedio}} and
  \code{\link{writeMedio}}, see \code{\link{medioDicom}}.

  \code{\link{readEcat}} and \code{\link{writeEcat}} are the older
  interface for ECAT files only, kept for existing scripts: they read an
  ECAT file into a list of 3D arrays (rows x columns x planes) with the
  native ECAT headers attached as attributes and write such a structure
  as ECAT7 file.

  The 'libmedio' sources are bundled with the package and compiled during
  its installation, which requires Qt5 (Core module) and zlib.
}
\author{
  Jens Maus <mail@jens-maus.de>
}
\seealso{
  \code{\link{readMedio}}, \code{\link{writeMedio}},
  \code{\link{medioImage}}, \code{\link{medioResample}},
  \code{\link{medioDicom}}, \code{\link{readEcat}}, \code{\link{writeEcat}}
}
\keyword{package}
