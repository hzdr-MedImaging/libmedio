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
  \code{\link{medioHDF5}}) HDF5 image file, or as a DICOM series of PET
  images into a directory.
}
\usage{
writeMedio(image, fname, like = NULL, format = NULL, overwrite = FALSE,
           layout = NULL, oblique = c("resample", "always", "closest", "error"),
           interpolation = c("linear", "nearest"), tolerance = 0.1,
           compression = NULL)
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
    \code{.mnc} HDF5 as MINC 2 file. A DICOM series is written into the
    directory of this name if \code{format = "dicom"} is given: the name
    of a directory tells no format. A file with the extension \code{.dcm}
    is a DICOM multi-frame image, one file with all slices and frames.
    The location of a DICOM node of the network,
    \code{"dicom://<AE title>@<host>[:<port>]"}, is a new DICOM series that
    is sent to the node when it is complete, see \code{\link{medioDicom}};
    what the node has stored stays there.
  }
  \item{like}{
    path of a source file of any format whose main header is converted
    into the new file, e.g. to keep its patient and acquisition data. A
    NIfTI file made from a source file needs all of its frames.
    \code{NULL}: the main header is made from the image.
  }
  \item{format}{
    \code{"ecat"}, \code{"nifti"}, \code{"philips"}, \code{"interfile"}, \code{"hdf5"} or \code{"dicom"} to give the format
    independent of the file name; the letter case does not matter and the
    names can be abbreviated (e.g. \code{"NIfTI"}, \code{"e"}), like in the
    Python bindings.
  }
  \item{overwrite}{
    if \code{TRUE}, an existing file is replaced, otherwise it is an error.
    The directory of a DICOM series is replaced only if it is empty or
    holds nothing but the images of one DICOM series.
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
  \item{compression}{
    compression of the pixel data of a DICOM series or multi-frame image:
    \code{"rle"} for RLE Lossless, which changes no value, or \code{"none"}
    (the default, also for \code{NULL}). The files are smaller then, and a
    multi-frame image can hold more than the 4 GiB of pixel data a file has
    room for without compression. An error for files of other formats.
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

  A DICOM series is written as PET images (PET Image Storage, modality
  PT), one file \code{IM000001.dcm}, ... per slice, into a directory that
  gets its name when the series is written completely. An image whose
  attributes give another modality (\code{DICOM$Modality}, e.g. of a CT or
  MR series read with \code{\link{readMedio}}) is refused: these
  modalities are not written yet. The images hold 16 bit integers with a
  scale factor per slice: whole numbers that fit into 16 bits are stored
  as they are, other values are rounded to 1/32767 of the largest value of
  their slice. The series and its images always get new UIDs; the study
  and the frame of reference keep those of the attributes
  (\code{StudyInstanceUID}, \code{FrameOfReferenceUID}).

  An image with oblique voxel axes (an affine with a rotation) keeps its
  affine in NIfTI and HDF5 files and in DICOM series. ECAT7, Philips and Interfile files cannot
  store a rotation: by default the image is resampled onto axes parallel
  to the patient axes when it is written into them (as by
  \code{\link{medioResample}}), which changes its values and usually its
  dimensions; see \code{oblique}, \code{interpolation} and
  \code{tolerance}.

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
  \code{\link{readMedio}}, \code{\link{medioImage}},
  \code{\link{medioResample}}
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
