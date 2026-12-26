# Rmedio — R interface to libmedio

`Rmedio` makes libmedio available in R. `readMedio()` and `writeMedio()`
read and write images of all formats of libmedio, like `pmedio.load()` and
`pmedio.save()` of the Python bindings:

```r
library(Rmedio)
image <- readMedio("image.v", orientation = "RAS")  # ECAT7, NIfTI, Philips, Interfile, microPET
series <- readMedio("dicom/series")                 # a DICOM series: its directory or one of its files
image$data                           # physical values, 4D array (x, y, z, frame)
image$affine                         # 3 x 4, voxel (i, j, k) counted from 0 -> LPS (mm)
image$frame_start                    # s, also frame_duration
image$attributes$PatientWeight       # header attributes (named list)
image$data <- image$data * 2
writeMedio(image, "image.nii.gz")    # format from the file name (.v, .nii, .nii.gz, .hdr, .img, .syn, .hv, .h5)
writeMedio(image, "image.v", like = "source.v", overwrite = TRUE)  # main header of a source file
writeMedio(image, "series", format = "dicom")  # a DICOM series of PET images, one file per slice in the directory
writeMedio(image, "image.dcm")                 # ... or all slices and frames in one file, a multi-frame image
writeMedio(image, "packed.dcm", compression = "rle")  # ... with pixel data compressed without loss (RLE Lossless)
```

- `readMedio(fname, frames = c(3, 1), orientation = ...)` selects frames by
  their numbers and reorders the voxels (default: the voxel order of the
  file). All frames need the same geometry.
- `writeMedio()` stores the attributes of the frames (`attributes$Frames`, one
  entry per frame, e.g. `DecayFactor`) with the frames as far as the format
  has a place for them.
- `medioImage(data, affine, frame_start, frame_duration, attributes)` makes
  an image from an array; `writeMedio()` also takes a plain 3D/4D array
  (identity affine). Double data is stored as float32, integer data as
  int32. Invalid images or attributes create no file, and no file is left
  behind if writing fails.
- An image with oblique voxel axes (an affine with a rotation) keeps its
  affine in NIfTI and HDF5 files. ECAT7, Philips and Interfile files cannot
  store a rotation: `writeMedio()` resamples the image onto axes parallel to
  the patient axes for them, which changes the values and usually the
  dimensions (`oblique = "resample"`, `"always"`, `"closest"` or `"error"`,
  `interpolation = "linear"` or `"nearest"`, and `tolerance`, the deviation
  in voxels up to which the closest axes are taken without interpolation).
  `readMedio(..., oblique = "always")` reads an image that way, and
  `medioResample(image)` resamples one in memory.

`readEcat()` and `writeEcat()` are the older interface for ECAT files only,
kept for existing scripts:

```r
ecat <- readEcat("image.v")          # list of 3D arrays (rows, cols, planes), class "Ecat"
names(ecat)                          # "f1", "f2", ... (frames), "g1", ... (gates), "b1", ... (beds)
attr(ecat, "mhead")                  # main header
attr(ecat[["f1"]], "shead")          # sub header of frame 1
writeEcat(ecat, fname = "copy.v")    # ECAT7 file
```

`readEcat(f)[[k]]` holds the same values as
`aperm(readMedio(f)$data[, , , k], c(2, 1, 3))`: the voxel order of the
file, as rows (y) x columns (x) x planes.

## How the package is built

The R package is self-contained: it does not link against an installed
libmedio but compiles the libmedio sources together with the R interface,
using the compiler and flags of R. This is what CRAN and other R
repositories require.

- `tools/vendor.sh` copies the libmedio sources of this repository
  (`../src`) into `src/libmedio/` and a few test datasets
  (`../testsuite/data`, ECAT7, NIfTI, Philips and Interfile; `../testsuite/dicom/data`, two small
  synthetic DICOM series) into `inst/extdata/`. These copies are not
  tracked in git (see `.gitignore`), they only end up in the source tarball.
- `configure` (`configure.ucrt` on Windows) runs `tools/vendor.sh` if the
  sources are not bundled yet, finds Qt5 (Core) and zlib with `pkg-config`
  and generates `src/Makevars` (`src/Makevars.ucrt`) from `src/Makevars.in`.
- librtdebug is not needed: `src/rtdebug/rtdebug.h` replaces its header
  with the no-op macros of a release build.

Requirements: R with the packages `Rcpp` (and `jsonlite` for the tests),
a C++ compiler, `pkg-config`, Qt5 (Core) and zlib, e.g. on Debian/Ubuntu

```bash
sudo apt-get install r-base-dev r-cran-rcpp r-cran-jsonlite qtbase5-dev zlib1g-dev pkg-config
```

On macOS with Homebrew (`brew install qt@5 pkg-config`), make Qt visible to
`pkg-config` first:

```bash
export PKG_CONFIG_PATH="$(brew --prefix qt@5)/lib/pkgconfig"
```

`QT_CFLAGS`/`QT_LIBS` and `ZLIB_CFLAGS`/`ZLIB_LIBS` override the detection.

HDF5 support is optional: if the serial HDF5 library (C API, 1.10 or newer;
Debian/Ubuntu: `libhdf5-dev`, Homebrew: `hdf5`) is found with `pkg-config`
when the package is installed, images of the layout of
[docs/hdf5.md](../docs/hdf5.md) are read and written like the other formats
(also the images ITK and SimpleITK write, which `writeMedio(..., layout =
"itk")` writes, and MINC 2 files, written with `layout = "minc"` or a file
name that ends with `.mnc`), and `medioHDF5()` returns the version of the library; otherwise it returns
`NA`, and HDF5 files are refused with an error saying so. The environment
variable `RMEDIO_HDF5=yes` requires the library (the installation fails
without it), `RMEDIO_HDF5=no` builds without it, and `HDF5_CFLAGS`/`HDF5_LIBS`
override the detection. Windows builds have no HDF5 support unless
`RMEDIO_HDF5` asks for it, which is untested.

Network support is optional as well: if the module Qt5Network is found with
`pkg-config` when the package is installed (it is part of the Qt5 base
packages named above), the package talks the network protocol of DICOM, and
`medioNetwork()` tells so. `RMEDIO_NETWORK=yes` requires the module,
`RMEDIO_NETWORK=no` builds without it, and `QT_NETWORK_CFLAGS`/`QT_NETWORK_LIBS`
override the detection. Windows builds have no network support unless
`RMEDIO_NETWORK` asks for it, which is untested.

```r
pacs <- "PACS@pacs.example.org:104"
medioDicomEcho(pacs)                                   # the node answers
series <- medioDicomFind(pacs, "series", keys = list(StudyInstanceUID = "1.2.3",
                                                     Modality = "PT", SeriesInstanceUID = NULL))
directory <- medioDicomRetrieve(pacs, series[1, ], "in")
image <- readMedio(directory)

# a series of a node in place of a file, and a node as the target of a new series
image <- readMedio("dicom://PACS@pacs.example.org:104/1.2.3/1.2.3.4")
writeMedio(image, "dicom://PACS@pacs.example.org:104")

medioDicomSend(pacs, "out/series")                     # the files of a directory
received <- medioDicomReceive("in", port = 11112)      # what one node sends
```

`medioDicomClient()` sets the AE title of the program and the other settings
of the client; without, they are those of the environment variables
`MEDIO_DICOM_AETITLE`, `MEDIO_DICOM_TIMEOUT`, `MEDIO_DICOM_RETRIEVE`,
`MEDIO_DICOM_MOVE_PORT`, `MEDIO_DICOM_TLS_CERT`, `MEDIO_DICOM_TLS_KEY`,
`MEDIO_DICOM_TLS_CA` and `MEDIO_DICOM_TLS_VERIFY`, which also hold for the
series of locations. See `?medioDicom` and
[docs/dicom-network.md](../docs/dicom-network.md).

With `LIBMEDIO_PREFIX`, the package is compiled against an installed libmedio
(`<prefix>/include/medio`, `<prefix>/lib/libmedio`) instead of the bundled
sources, e.g. for the conda package `r-rmedio` (recipe in `conda.recipe/`,
see [conda.recipe](../conda.recipe/README.md)). Only the test data is bundled
then (`tools/vendor.sh --data`):

```bash
LIBMEDIO_PREFIX=/usr/local/petlib R CMD INSTALL r
```

The package has the version of libmedio.

### Install from a GitHub release

Every [GitHub release](https://github.com/hzdr-MedImaging/libmedio/releases)
has the source package `Rmedio_<version>.tar.gz` with the bundled libmedio
sources, built and checked (`R CMD check --as-cran`) by the workflow
`.github/workflows/r-package.yml`. It is installed without the repository; R
compiles it, so it needs the requirements above (a C++ compiler, Qt5 and zlib
with their headers):

```r
install.packages("https://github.com/hzdr-MedImaging/libmedio/releases/download/<version>/Rmedio_<version>.tar.gz",
                 repos = NULL, type = "source")
```

The same as one line in the shell (`<version>` is the tag of the release):

```bash
Rscript -e 'install.packages("https://github.com/hzdr-MedImaging/libmedio/releases/download/<version>/Rmedio_<version>.tar.gz", repos = NULL, type = "source")'
```

To install it for all users of a machine into a shared library (here
`/usr/local/lib/R/site-library`; it has to be in `.libPaths()` of the users),
give the library with `lib` and to R in `R_LIBS`, where R also finds `Rcpp`
while it compiles the package:

```bash
sudo env R_LIBS=/usr/local/lib/R/site-library Rscript -e 'install.packages("https://github.com/hzdr-MedImaging/libmedio/releases/download/<version>/Rmedio_<version>.tar.gz", lib = "/usr/local/lib/R/site-library", repos = NULL, type = "source")'
```

Check the installation with the test data of the package:

```bash
Rscript -e 'library(Rmedio); packageVersion("Rmedio"); dim(readMedio(system.file("extdata", "pet-dynamic.v", package = "Rmedio"))$data)'
```

The releases also have the compiled conda package `r-rmedio` for Linux and
macOS, which needs no compiler (see [conda.recipe](../conda.recipe/README.md)).

### Install from the git checkout

Run from the top directory of the libmedio repository:

```bash
R CMD INSTALL r
```

### Build and check the source tarball

```bash
r/tools/vendor.sh
R CMD build r
R CMD check --as-cran Rmedio_*.tar.gz
```

`R CMD build` packs the bundled sources into `Rmedio_<version>.tar.gz`, which
can be installed without the libmedio repository (`R CMD INSTALL
Rmedio_<version>.tar.gz`) and is what gets submitted to CRAN or other
repositories. Run `tools/vendor.sh` again whenever the libmedio sources
change; `tools/vendor.sh --clean` removes the bundled copies.

## License

Apache License 2.0, like libmedio (see `inst/COPYRIGHTS`). Binary packages
link Qt, see the notes on Qt licensing in the libmedio README.
