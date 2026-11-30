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
\name{writeMedio}
\alias{writeMedio}
\title{
  Write Images of All Formats
}
\description{
  Writes an image (as returned by \code{\link{readMedio}} or made with
  \code{\link{medioImage}}) or a 3D/4D array into an ECAT7, NIfTI,
  Philips PET, Interfile or (with HDF5 support, see
  \code{\link{medioHDF5}}) HDF5 image file.
}
\usage{
writeMedio(image, fname, like = NULL, format = NULL, overwrite = FALSE,
           layout = NULL)
}
\arguments{
  \item{image}{
    a \code{"medioImage"} or a numeric 3D array (x, y, z) or 4D array
    (x, y, z, frame), which is written with an identity affine.
  }
  \item{fname}{
    path of the file to write. The format is taken from its extension:
    \code{.v} ECAT7, \code{.nii}, \code{.nii.gz} or \code{.hdr} NIfTI
    (\code{.hdr} with the image file \code{.img}), \code{.img} or
    \code{.syn} Philips, \code{.hv} Interfile (as written by STIR, with
    the data file \code{.v}), \code{.h5}, \code{.hdf5} or \code{.hdf} HDF5,
    \code{.mnc} HDF5 as MINC 2 file.
  }
  \item{like}{
    path of a source file of any format whose main header is converted
    into the new file, e.g. to keep its patient and acquisition data. A
    NIfTI file made from a source file needs all of its frames.
    \code{NULL}: the main header is made from the image.
  }
  \item{format}{
    \code{"ecat"}, \code{"nifti"}, \code{"philips"}, \code{"interfile"} or \code{"hdf5"} to give the format
    independent of the file name; the letter case does not matter and the
    names can be abbreviated (e.g. \code{"NIfTI"}, \code{"e"}), like in the
    Python bindings.
  }
  \item{overwrite}{
    if \code{TRUE}, an existing file is replaced, otherwise it is an error.
  }
  \item{layout}{
    layout of an HDF5 file: \code{"medio"} (the default, also for
    \code{NULL}: the layout of libmedio), \code{"itk"}, an image as ITK
    and SimpleITK read and write it, or \code{"minc"}, a MINC 2 file (the
    default for a file name that ends with \code{.mnc}). Images of ITK and
    MINC 2 files have one position of the voxels for all frames; the frame
    times and the attributes are stored as far as these files have a place
    for them, and once more as JSON object. An error for files of other
    formats.
  }
}
\details{
  The header attributes of the image (e.g. \code{PatientWeight}) are set
  in the main header; invalid values are an error. If the attributes have
  one entry per frame in \code{Frames}, as those of an image read with
  \code{\link{readMedio}}, the attributes of the frames (e.g.
  \code{DecayFactor}) are stored with the frames as far as the format has
  a place for them; the frame timing and the data are always those of the
  image. Double data is stored
  as 32 bit floating point values, integer data as 32 bit integers, every
  frame with scale factor 1 (Interfile: integers that fit into 16 bits as
  16 bit integers, otherwise 32 bit floating point values; HDF5: always
  32 bit floating point values). Philips files store no position within
  the planes: the planes are centered. An HDF5 file gets its name when it
  is written completely.

  All arguments are checked before the file is created, and the file is
  removed again if writing fails, so no partial file is left behind.
}
\value{
  The absolute path of the written file (invisibly).
}
\author{
  Jens Maus
}
\seealso{
  \code{\link{readMedio}}, \code{\link{medioImage}}
}
\examples{
image <- readMedio(system.file("extdata", "pet-dynamic.v", package = "Rmedio"))
out <- tempfile(fileext = ".nii.gz")
image$attributes <- list(PatientWeight = 75)
writeMedio(image, out, like = system.file("extdata", "pet-dynamic.v", package = "Rmedio"))
readMedio(out)$attributes$PatientWeight

# a plain array: identity affine (1 mm voxels), no timing
x <- array(runif(60), dim = c(5, 4, 3))
writeMedio(x, out, overwrite = TRUE)
unlink(out)
}
\keyword{IO}
\keyword{file}
