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
\name{readMedio}
\alias{readMedio}
\title{
  Read Images of All Formats
}
\description{
  Reads all frames of an ECAT7, NIfTI (\code{.nii}, \code{.nii.gz},
  \code{.hdr}/\code{.img}), Philips PET (\code{.img}, \code{.syn}),
  Interfile (a header, a Siemens main header \code{.mhdr} or a data file),
  Siemens Concorde microPET or (with HDF5 support, see \code{\link{medioHDF5}})
  HDF5 image file or of a DICOM image series as one 4D array, together with
  the geometry, the frame timing and the header attributes.
}
\usage{
readMedio(fname, frames = NULL, orientation = NULL,
          oblique = c("resample", "always", "closest", "error"),
          interpolation = c("linear", "nearest"), tolerance = 0.1)
}
\arguments{
  \item{fname}{
    path to the image file. A DICOM series is given as its directory or as
    one of its files: its images are the files of the directory with the
    same Series Instance UID, its volumes (e.g. the frames of a dynamic
    study) are the frames of the image. A directory with several series is
    read with a file of the series wanted. A series at a DICOM node of the
    network is given as its location,
    \code{"dicom://<AE title>@<host>[:<port>]/<study UID>/<series UID>"}: it
    is retrieved from the node, see \code{\link{medioDicom}}.
  }
  \item{frames}{
    numbers of the frames to read, in the order given (numbered from 1 for
    most files). \code{NULL}: all frames.
  }
  \item{orientation}{
    orientation code to reorder the voxels, e.g. \code{"RAS"} (the
    convention of nibabel and many NIfTI tools: x towards the patient's
    right, y towards anterior, z towards superior) or \code{"LPI"}. Every
    voxel keeps its position, the affine is adjusted. \code{NULL}: the voxel
    order of the file (e.g. \code{"LPI"} for ECAT7, Philips, microPET and
    Siemens Interfile: x towards left, y towards posterior, planes from
    superior to inferior).
  }
  \item{oblique}{
    what is done with an image with oblique voxel axes (an affine with a
    rotation or shear, e.g. of a NIfTI file): \code{"resample"}: it is
    brought onto axes parallel to the patient axes where the format cannot
    store them (ECAT7, Philips, Interfile); \code{"always"}: whenever it is
    read or written; \code{"closest"}: never, such files get the closest
    patient axes, so that the voxels are stored at other positions;
    \code{"error"}: never, writing it into such a file is an error.
  }
  \item{interpolation}{
    interpolation of the resampling: \code{"linear"} or \code{"nearest"},
    see \code{\link{medioResample}}.
  }
  \item{tolerance}{
    largest deviation of oblique axes from the patient axes that is taken
    as no rotation, in voxels at the corners of the image: such an image
    gets the closest patient axes without interpolation, its voxels move by
    at most this distance. \code{0} resamples every image with oblique axes.
  }
}
\details{
  An image with oblique voxel axes is read as it is in the file, with its
  affine. With \code{oblique = "always"} it is brought onto axes parallel
  to the patient axes, e.g. for software that cannot work with oblique
  planes: resampled as by \code{\link{medioResample}}, which changes the
  values and usually the dimensions, or (within \code{tolerance}) given
  the closest patient axes. The other values of \code{oblique} do not
  change what is read.

  The values are the physical values (the stored values multiplied with
  the scale factors, e.g. the ECAT calibration factor) as doubles. All
  frames have to have the same dimensions and geometry; read the frames of
  other files one at a time with \code{frames}.

  The header attributes are the format independent attributes of
  'libmedio': DICOM keywords with the units of DICOM (e.g.
  \code{PatientWeight} in kg), the native fields of the format in a
  section named after it (e.g. \code{ECAT7}) and in \code{Frames} the
  attributes of every frame. JSON objects are named lists, arrays unnamed
  lists, so that \code{\link{writeMedio}} writes them back unchanged.

  \code{\link{readEcat}} reads the same values of an ECAT file as arrays of
  rows x columns x planes: \code{readEcat(f)[[k]]} corresponds to
  \code{aperm(readMedio(f)$data[, , , k], c(2, 1, 3))}.
}
\value{
  An object of class \code{"medioImage"} (see \code{\link{medioImage}}):
  a list with
  \item{data}{the physical values as 4D array (x, y, z, frame), x running
    fastest.}
  \item{affine}{3 x 4 matrix transforming the voxel indices (i, j, k),
    counted from 0 (\code{data[i + 1, j + 1, k + 1, ]}), into DICOM patient
    coordinates (LPS, mm: x towards the patient's left, y towards posterior,
    z towards superior).}
  \item{frame_start, frame_duration}{start and duration of every frame in
    seconds.}
  \item{attributes}{the header attributes as named list.}
  \item{format}{the format of the file: \code{"ecat"}, \code{"nifti"},
    \code{"philips"}, \code{"interfile"}, \code{"micropet"} or \code{"hdf5"}.}
  \item{filename}{the absolute path of the file.}
}
\author{
  Jens Maus
}
\seealso{
  \code{\link{writeMedio}}, \code{\link{medioImage}}
}
\examples{
image <- readMedio(system.file("extdata", "pet-dynamic.v", package = "Rmedio"))
image
dim(image$data)
image$frame_start
image$attributes$PatientWeight

# the second frame, voxels in the order of nibabel (RAS)
ras <- readMedio(system.file("extdata", "pet-dynamic.nii.gz", package = "Rmedio"),
                 frames = 2, orientation = "RAS")
ras$affine
}
\keyword{IO}
\keyword{file}
