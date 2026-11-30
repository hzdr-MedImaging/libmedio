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
\name{medioResample}
\alias{medioResample}
\title{
  Resample Images with Oblique Voxel Axes
}
\description{
  Resamples an image whose voxel axes are oblique (an affine with a
  rotation or shear, e.g. of a NIfTI file) onto voxel axes parallel to the
  patient axes, e.g. for software that cannot work with oblique planes.
  \code{\link{writeMedio}} does the same by itself for ECAT7, Philips
  and Interfile files, which cannot store a rotation, and
  \code{\link{readMedio}} with \code{oblique = "always"} when a file is
  read.
}
\usage{
medioResample(image, interpolation = c("linear", "nearest"))
}
\arguments{
  \item{image}{
    a \code{"medioImage"} or a numeric 3D array (x, y, z) or 4D array
    (x, y, z, frame).
  }
  \item{interpolation}{
    \code{"linear"}: linear interpolation of the 8 surrounding voxels,
    which smoothes the image; \code{"nearest"}: the value of the closest
    voxel.
  }
}
\details{
  Unlike the \code{orientation} of \code{\link{readMedio}}, which only
  reorders the voxels, resampling changes the image: the values are
  interpolated at the positions of a new grid. Its voxel axes are the
  closest patient axes of the old ones, with the same voxel sizes; it is
  centered on the old grid and encloses the centers of all its voxels, so
  the dimensions usually grow. In the outer half of the outer voxels their
  values are continued; new voxels whose center lies in none of the old
  voxels are 0. All frames are resampled onto the same grid.

  An image without oblique voxel axes is returned unchanged.
}
\value{
  A \code{"medioImage"} with the resampled \code{data} (double) and the
  new \code{affine}; the frame timing and the attributes are those of
  \code{image}.
}
\author{
  Jens Maus
}
\seealso{
  \code{\link{readMedio}}, \code{\link{writeMedio}},
  \code{\link{medioImage}}
}
\examples{
# 5 x 4 x 3 voxels of 2 mm, rotated by 30 degrees about z
phi <- pi / 6
affine <- cbind(2 * rbind(c(cos(phi), -sin(phi), 0), c(sin(phi), cos(phi), 0), c(0, 0, 1)), 0)
image <- medioImage(array(runif(60), dim = c(5, 4, 3)), affine)

resampled <- medioResample(image)
dim(resampled$data)
resampled$affine

out <- tempfile(fileext = ".v")
writeMedio(image, out)       # resamples the image as well
dim(readMedio(out)$data)
unlink(out)
}
\keyword{manip}
