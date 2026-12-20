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
# Tests of readMedio(), writeMedio() and medioImage(): images of all formats.
#
# The bundled test files are compared with the expected values in <file>.json,
# which were generated with nibabel or documented manually (independent of
# libmedio, see testsuite/data/README.md of the libmedio repository).
# Synthetic images are their own expected values.
#

library(Rmedio)

if (!requireNamespace("jsonlite", quietly = TRUE))
  stop("the tests need the 'jsonlite' package")

extdata <- function(name) system.file("extdata", name, package = "Rmedio", mustWork = TRUE)
expected <- function(name) jsonlite::fromJSON(paste0(extdata(name), ".json"), simplifyVector = FALSE)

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

near <- function(a, b, tolerance = 1e-6) isTRUE(all.equal(a, b, tolerance = tolerance, check.attributes = FALSE))

# 'name' is an absolute path of the file 'path'. The file names libmedio returns are
# absolute but keep symbolic links, while normalizePath() resolves them (e.g. the
# temporary directory /var/folders/... of macOS is /private/var/folders/...)
same_file <- function(name, path)
  is.character(name) && length(name) == 1L && grepl("^(/|[A-Za-z]:[/\\\\])", name) &&
    identical(normalizePath(name), normalizePath(path))

#-----------------------------------------------------------------------------------------------
# reading: the test files against their expected values

ecat <- expected("pet-dynamic.v")
calibration <- ecat$main_header$calibration_factor
ecat_scales <- vapply(ecat$matrices, function(m) m$scale_factor * calibration, 0)
ecat_start <- vapply(ecat$matrices, function(m) m$frame_start_time_ms / 1000, 0)
ecat_duration <- vapply(ecat$matrices, function(m) m$frame_duration_ms / 1000, 0)

check_read <- function(name, format, dims, raw_sums, scales, start = NULL, duration = NULL)
{
  image <- readMedio(extdata(name))
  stopifnot(inherits(image, "medioImage"),
            identical(image$format, format),
            same_file(image$filename, extdata(name)),
            identical(dim(image$data), as.integer(c(dims, length(raw_sums)))),
            is.double(image$data),
            identical(dim(image$affine), c(3L, 4L)),
            is.list(image$attributes))
  # physical values: stored values x scale factor
  for (k in seq_along(raw_sums))
    stopifnot(near(sum(image$data[, , , k]), raw_sums[k] * scales[k], 1e-6))
  if (!is.null(start))
    stopifnot(near(image$frame_start, start, 1e-9), near(image$frame_duration, duration, 1e-9))
  invisible(image)
}

raw_sums <- function(e, key) vapply(e[[key]], function(v) v$raw_sum, 0)

dynamic <- check_read("pet-dynamic.v", "ecat", unlist(ecat$matrices[[1]]$dims), raw_sums(ecat, "matrices"),
                      ecat_scales, ecat_start, ecat_duration)
static <- expected("pet-static.v")
check_read("pet-static.v", "ecat", unlist(static$matrices[[1]]$dims), raw_sums(static, "matrices"),
           static$matrices[[1]]$scale_factor * static$main_header$calibration_factor,
           static$matrices[[1]]$frame_start_time_ms / 1000, static$matrices[[1]]$frame_duration_ms / 1000)
nifti <- expected("pet-dynamic.nii.gz")
check_read("pet-dynamic.nii.gz", "nifti", unlist(nifti$header$dim)[2:4], raw_sums(nifti, "volumes"),
           rep(nifti$header$scl_slope, 3))
philips <- expected("pet-dynamic.img")
check_read("pet-dynamic.img", "philips", unlist(philips$dims), raw_sums(philips, "volumes"),
           ecat_scales, ecat_start, ecat_duration)

# Interfile: PMOD converted the ECAT7 file into Interfile 3.3 with the planes from inferior
# to superior and the values in kBq/cc (the ECAT7 file gives Bq/cc)
interfile <- readMedio(extdata("pet-dynamic.hdr"), orientation = "LPI")
stopifnot(identical(interfile$format, "interfile"),
          identical(dim(interfile$data), dim(dynamic$data)),
          near(interfile$data * 1000, dynamic$data, 1e-6),
          near(interfile$frame_start, dynamic$frame_start, 1e-9),
          near(interfile$frame_duration, dynamic$frame_duration, 1e-9),
          identical(interfile$attributes$PatientName, dynamic$attributes$PatientName),
          identical(interfile$attributes$Units, "KBQCC"),
          is.list(interfile$attributes$Interfile))
# written as Interfile (as STIR writes images) and read again
hv <- file.path(tempdir(), "interfile.hv")
writeMedio(interfile, hv, overwrite = TRUE)
stopifnot(file.exists(file.path(tempdir(), "interfile.v")))
again <- readMedio(hv, orientation = "LPI")
stopifnot(identical(again$format, "interfile"),
          near(again$data, interfile$data, 1e-6),
          near(again$affine, interfile$affine, 1e-6),
          near(again$frame_start, interfile$frame_start, 1e-9),
          identical(again$attributes$PatientName, interfile$attributes$PatientName))

# DICOM series: the directory of a series or one of its files. The expected values are
# those pydicom reads from the synthetic series (series.json): the slices in the order of
# their positions, with the scale factor of every slice
dicom <- jsonlite::fromJSON(extdata("dicom/series.json"), simplifyVector = FALSE)$directories
oblique <- dicom[["pet-oblique"]][[1]]
dicom_values <- function(series)
  vapply(series$volumes, function(v) unlist(v$values), numeric(series$columns * series$rows * series$slices))
check_series <- function(image, series)
{
  stopifnot(identical(image$format, "dicom"),
            identical(dim(image$data), as.integer(c(series$columns, series$rows, series$slices, length(series$volumes)))),
            near(as.vector(image$data), as.vector(dicom_values(series)), 1e-6),
            near(image$affine, t(vapply(series$volumes[[1]]$affine, unlist, numeric(4))), 1e-9),
            near(image$frame_start, unlist(series$frame_start_s), 1e-9),
            near(image$frame_duration, unlist(series$frame_duration_s), 1e-9),
            identical(image$attributes$SeriesInstanceUID, series$series_instance_uid))
  invisible(image)
}
series <- check_series(readMedio(extdata("dicom/pet-oblique")), oblique)
stopifnot(same_file(series$filename, extdata("dicom/pet-oblique")),
          identical(series$attributes$Radiopharmaceutical, "FDG"),
          identical(series$attributes$AcquisitionDateTime, oblique$attributes$AcquisitionDateTime),
          length(series$attributes$Frames) == 2L,
          near(series$attributes$Frames[[2]]$DecayFactor, oblique$frame_attributes[[2]]$DecayFactor))
# the other elements of the images are in the section "DICOM": those of all images of the
# series, and for every frame those of all its images
other <- series$attributes$DICOM
stopifnot(identical(sort(names(other)), sort(names(oblique$dicom_section))),
          identical(other$Modality, "PT"),
          near(other$SliceThickness, oblique$dicom_section$SliceThickness),
          identical(unlist(other$ImageType), unlist(oblique$dicom_section$ImageType)),
          identical(other[["(0009,1001)"]]$Value, "private text"),
          identical(other[["(0009,1003)"]]$InlineBinary, oblique$dicom_section[["(0009,1003)"]]$InlineBinary),
          near(other$RadiopharmaceuticalInformationSequence[[1]]$RadiopharmaceuticalVolume, 2.5),
          is.null(other$PatientName), is.null(other$Rows))
for (k in 1:2)
  stopifnot(identical(sort(names(series$attributes$Frames[[k]]$DICOM)), sort(names(oblique$frame_dicom_sections[[k]]))),
            near(series$attributes$Frames[[k]]$DICOM$AcquisitionNumber, k))
check_series(readMedio(file.path(extdata("dicom/pet-oblique"), oblique$volumes[[2]]$files[[1]])), oblique)
second <- readMedio(extdata("dicom/pet-oblique"), frames = 2)
stopifnot(identical(dim(second$data), c(6L, 5L, 4L, 1L)),
          near(as.vector(second$data), dicom_values(oblique)[, 2], 1e-6),
          near(second$frame_start, 10))
# a directory with two series is read with a file of the series wanted
fails(readMedio(extdata("dicom/two-series")), "is a DICOM series: .* holds 2 series")
for (s in dicom[["two-series"]])
  check_series(readMedio(file.path(extdata("dicom/two-series"), s$volumes[[1]]$files[[2]])), s)
# series with compressed pixel data: images in RLE Lossless, and multi-frame images in JPEG
# Lossless whose frames have several fragments
for (name in c("rle", "jpeg-lossless-frames"))
  check_series(readMedio(extdata(file.path("dicom", name))), dicom[[name]][[1]])
# counts of Philips PET images in Bq/ml, the time slots of a gated series
for (name in c("pet-philips", "pet-gated"))
  check_series(readMedio(extdata(file.path("dicom", name))), dicom[[name]][[1]])
# a medium: the series of the files its DICOMDIR refers to, read with a file of the series
# wanted if it holds several ones
fails(readMedio(extdata("dicom/media/DICOMDIR")), "holds 2 series")
fails(readMedio(extdata("dicom/media")), "holds 2 series")
for (s in dicom[["media"]])
  check_series(readMedio(file.path(extdata("dicom/media"), s$volumes[[1]]$files[[1]])), s)
# written into another format: a NIfTI file keeps the oblique axes. Its voxels can have
# another order, the largest value is at the same position of the patient.
nii <- file.path(tempdir(), "series.nii")
writeMedio(series, nii, overwrite = TRUE)
again <- readMedio(nii)
position_of_maximum <- function(image)
{
  voxel <- arrayInd(which.max(image$data[, , , 1]), dim(image$data)[1:3])
  as.vector(image$affine %*% c(voxel - 1, 1))
}
stopifnot(near(sort(again$data), sort(series$data), 1e-6),
          near(position_of_maximum(again), position_of_maximum(series), 1e-4),
          near(again$frame_start, series$frame_start, 1e-6),
          near(again$frame_duration, series$frame_duration, 1e-6),
          identical(again$attributes$Radiopharmaceutical, "FDG"))

# the header attributes (DICOM keywords, native fields in the section of the format)
stopifnot(identical(dynamic$attributes$PatientName, "Phantom_NEMA_Cu61_kontrast8"),
          near(dynamic$attributes$PatientWeight, 8.63),
          is.list(dynamic$attributes$ECAT7),
          identical(dynamic$attributes$OperatorsName, list("0.000000;;0")),
          length(dynamic$attributes$Frames) == 3L,
          is.null(dynamic$attributes$NIfTI))

# readEcat() returns the same values in the voxel order of the file, as rows x columns
for (k in 1:3)
  stopifnot(near(aperm(dynamic$data[, , , k], c(2, 1, 3)), unclass(readEcat(extdata("pet-dynamic.v"))[[k]])))

# frames by their numbers, in the given order
selected <- readMedio(extdata("pet-dynamic.v"), frames = c(3, 1))
stopifnot(identical(dim(selected$data)[4], 2L),
          identical(selected$data[, , , 1], dynamic$data[, , , 3]),
          identical(selected$data[, , , 2], dynamic$data[, , , 1]),
          identical(selected$frame_start, dynamic$frame_start[c(3, 1)]))

# reoriented voxels: ECAT7 files are stored LPI, so RAS reverses all three axes
ras <- readMedio(extdata("pet-dynamic.v"), orientation = "RAS")
stopifnot(identical(ras$data, dynamic$data[31:1, 31:1, 39:1, , drop = FALSE]))
voxel <- function(affine, i) affine %*% c(i, 1)
stopifnot(near(voxel(ras$affine, c(30, 30, 38)), voxel(dynamic$affine, c(0, 0, 0))))

fails(readMedio(extdata("pet-dynamic.v"), frames = 4), "frame 4 does not exist")
fails(readMedio(extdata("pet-dynamic.v"), frames = 1.5), "frame numbers")
fails(readMedio(extdata("pet-dynamic.v"), orientation = "XYZ"), "invalid orientation")
fails(readMedio(file.path(tempdir(), "missing.v")), "does not exist")
fails(readMedio(extdata("pet-dynamic.v.json")), "not a supported image file")

# compressed data of another compressor version: identified as Interfile, not read
sinogram <- file.path(tempdir(), "sino-0.s.hdr")
writeBin(charToRaw(paste0("!INTERFILE:=\r\n%SMS-MI header name space:=sinogram subheader\r\n",
                          "!name of data file:=sino-0.s\r\n%compression:=on\r\n",
                          "%compressor version:=2.000000\r\ndata format:=sinogram\r\n",
                          "number format:=signed integer\r\n!number of bytes per pixel:=2\r\n",
                          "matrix size[1]:=4\r\nmatrix size[2]:=2\r\nmatrix size[3]:=5\r\n",
                          "matrix size[4]:=3\r\n")), sinogram)
writeBin(raw(100), file.path(tempdir(), "sino-0.s"))
fails(readMedio(sinogram), "is an Interfile file: .* are compressed")
fails(readMedio(file.path(tempdir(), "sino-0.s")), "are compressed")

#-----------------------------------------------------------------------------------------------
# writing: a synthetic image in every format

shape <- c(5L, 4L, 3L)
affine <- rbind(c(-2, 0, 0, 10), c(0, -2.5, 0, -20), c(0, 0, 3, -30))   # RAS voxel order
start <- c(0, 60, 120)
duration <- c(30, 31, 32.5)
attributes <- list(PatientName = "Test^Name", PatientID = "4711", PatientWeight = 72.5, Radiopharmaceutical = "FDG")
values <- array(seq_len(prod(shape) * 3) + 0.25, dim = c(shape, 3))   # distinct, exact as float32
image <- medioImage(values, affine, start, duration, attributes)

formats <- c(".v" = "ecat", ".nii" = "nifti", ".nii.gz" = "nifti", ".hdr" = "nifti", ".img" = "philips", ".syn" = "philips",
             ".hv" = "interfile")
for (suffix in names(formats))
{
  dir <- tempfile()
  dir.create(dir)
  out <- file.path(dir, paste0("image", suffix))
  stopifnot(same_file(writeMedio(image, out), out))
  back <- readMedio(out, orientation = "RAS")
  expected_affine <- affine
  if (formats[[suffix]] == "philips") {
    # Philips files store no position within the planes: they are centered
    expected_affine[1, 4] <- -(shape[1] - 1) / 2 * affine[1, 1]
    expected_affine[2, 4] <- -(shape[2] - 1) / 2 * affine[2, 2]
  }
  stopifnot(identical(back$format, formats[[suffix]]),
            identical(back$data, values),
            near(back$affine, expected_affine, 1e-5),
            near(back$frame_start, start), near(back$frame_duration, duration))
  for (key in names(attributes))
    stopifnot(identical(back$attributes[[key]], attributes[[key]]))

  # integer data is stored as integers
  integers <- array(seq_len(prod(shape)) - 7L, dim = shape)
  writeMedio(integers, out, overwrite = TRUE)
  stopifnot(identical(readMedio(out, orientation = "LPS")$data[, , , 1], array(as.double(integers), dim = shape)))

  # an existing file is replaced only with overwrite = TRUE
  fails(writeMedio(image, out), "exists already")
  unlink(dir, recursive = TRUE)
}

# DICOM series (PET images) are written into a directory, one file per slice with 16 bit
# integers and the scale factor of the slice: whole numbers are stored as they are, other
# values rounded to 16 bits. A series stores a rotation.
dir <- tempfile()
dir.create(dir)
out <- file.path(dir, "series")
stopifnot(same_file(writeMedio(image, out, format = "dicom"), out),
          identical(list.files(dir), "series"),
          identical(list.files(out), sprintf("IM%06d.dcm", seq_len(shape[3] * 3))))
back <- readMedio(out, orientation = "RAS")
stopifnot(identical(back$format, "dicom"),
          max(abs(back$data - values)) <= 0.5 / 32767 * max(values) * 1.001,
          near(back$affine, affine, 1e-9),
          near(back$frame_start, start), near(back$frame_duration, duration),
          identical(back$attributes$DICOM$Modality, "PT"))
for (key in names(attributes))
  stopifnot(identical(back$attributes[[key]], attributes[[key]]))
uid <- back$attributes$SeriesInstanceUID

# a file with the extension .dcm is a DICOM multi-frame image: all images of the series as
# the frames of one file, read as the series is
multi <- file.path(dir, "image.dcm")
stopifnot(same_file(writeMedio(image, multi), multi),
          file.exists(multi), !dir.exists(multi),
          identical(sort(list.files(dir)), c("image.dcm", "series")))
again <- readMedio(multi, orientation = "RAS")
stopifnot(identical(again$format, "dicom"),
          identical(dim(again$data), dim(back$data)),
          near(as.vector(again$data), as.vector(back$data), 1e-6),
          near(again$affine, back$affine, 1e-9),
          near(again$frame_start, start), near(again$frame_duration, duration),
          identical(again$attributes$DICOM$SOPClassUID, "1.2.840.10008.5.1.4.1.1.128.1"))
fails(writeMedio(image, multi), "exists already")
writeMedio(image, multi, overwrite = TRUE)
# compression = "rle" writes the pixel data of a series or of a multi-frame image with RLE
# Lossless (transfer syntax 1.2.840.10008.1.2.5 in the meta information of the files), which
# changes no value; files of other formats have no compression
transfer_syntax <- function(file)
{
  bytes <- readBin(file, "raw", 1024L)
  at <- which(vapply(seq_len(length(bytes) - 8L), function(i)
    identical(bytes[i:(i + 5L)], as.raw(c(0x02, 0x00, 0x10, 0x00, 0x55, 0x49))), logical(1)))
  stopifnot(length(at) == 1L, identical(rawToChar(bytes[129:132]), "DICM"))
  value <- bytes[at + 7L + seq_len(as.integer(bytes[at + 6L]) + 256L * as.integer(bytes[at + 7L]))]
  rawToChar(value[value != as.raw(0)])
}
packed <- file.path(dir, "packed")
stopifnot(same_file(writeMedio(image, packed, format = "dicom", compression = "rle"), packed),
          identical(list.files(packed), list.files(out)),
          identical(transfer_syntax(file.path(out, "IM000001.dcm")), "1.2.840.10008.1.2.1"),
          all(vapply(list.files(packed, full.names = TRUE), transfer_syntax, "") == "1.2.840.10008.1.2.5"),
          identical(readMedio(packed)$data, readMedio(out)$data),
          near(readMedio(packed)$affine, readMedio(out)$affine, 1e-12))
packed_image <- file.path(dir, "packed.dcm")
writeMedio(image, packed_image, compression = "RLE")
stopifnot(identical(transfer_syntax(multi), "1.2.840.10008.1.2.1"),
          identical(transfer_syntax(packed_image), "1.2.840.10008.1.2.5"),
          identical(readMedio(packed_image)$data, readMedio(multi)$data))
writeMedio(image, packed_image, compression = "none", overwrite = TRUE)
stopifnot(identical(transfer_syntax(packed_image), "1.2.840.10008.1.2.1"))
fails(writeMedio(image, packed_image, compression = "jpeg", overwrite = TRUE), "unknown compression 'jpeg'")
fails(writeMedio(image, packed_image, compression = 1, overwrite = TRUE), "'compression' has to be")
fails(writeMedio(image, file.path(dir, "image.nii"), compression = "rle"),
      "only DICOM series and multi-frame images are written with a compression")
stopifnot(identical(transfer_syntax(packed_image), "1.2.840.10008.1.2.1"),
          identical(sort(list.files(dir)), c("image.dcm", "packed", "packed.dcm", "series")))
unlink(c(packed, packed_image), recursive = TRUE)
unlink(multi)
integers <- array(seq_len(prod(shape)) - 7L, dim = shape)
fails(writeMedio(integers, out, format = "dicom"), "exists already")
stopifnot(identical(readMedio(out)$attributes$SeriesInstanceUID, uid))
writeMedio(integers, out, format = "DICOM", overwrite = TRUE)
back <- readMedio(out, orientation = "LPS")
stopifnot(identical(back$data[, , , 1], array(as.double(integers), dim = shape)),
          length(list.files(out)) == shape[3], !identical(back$attributes$SeriesInstanceUID, uid),
          identical(list.files(dir), "series"))
# the series read from the test data as a new series: the values pydicom reads (rounded
# to 16 bits again), with the rotation and the frame times of the series; the series and
# its images get new UIDs, the study keeps its own
source <- readMedio(extdata("dicom/pet-oblique"))
copy <- file.path(dir, "copy")
writeMedio(source, copy, like = extdata("dicom/pet-oblique"), format = "dicom", oblique = "error")
back <- readMedio(copy)
stopifnot(identical(back$format, "dicom"), identical(dim(back$data), dim(source$data)),
          max(abs(as.vector(back$data) - as.vector(dicom_values(oblique)))) <= 0.5 / 32767 * max(abs(dicom_values(oblique))) * 1.001,
          near(back$affine, t(vapply(oblique$volumes[[1]]$affine, unlist, numeric(4))), 1e-9),
          near(back$frame_start, unlist(oblique$frame_start_s), 1e-9),
          near(back$frame_duration, unlist(oblique$frame_duration_s), 1e-9),
          !identical(back$attributes$SeriesInstanceUID, source$attributes$SeriesInstanceUID),
          identical(back$attributes$StudyInstanceUID, source$attributes$StudyInstanceUID),
          identical(back$attributes$DICOM[["(0009,1003)"]]$InlineBinary, source$attributes$DICOM[["(0009,1003)"]]$InlineBinary))
# a directory with other files is not replaced, and nothing is left of a series that fails
other <- file.path(dir, "other")
dir.create(other)
writeLines("notes", file.path(other, "notes.txt"))
fails(writeMedio(image, other, format = "dicom", overwrite = TRUE), "unable to create .*holds other files")
fails(writeMedio(image, file.path(dir, "missing", "series"), format = "dicom"), "unable to create")
stopifnot(identical(list.files(other), "notes.txt"), identical(sort(list.files(dir)), c("copy", "other", "series")))
unlink(dir, recursive = TRUE)

# the image file of a NIfTI header/image pair is not replaced without overwrite = TRUE,
# e.g. a Philips file of the same name
dir <- tempfile()
dir.create(dir)
writeMedio(image, file.path(dir, "pair.img"))
fails(writeMedio(image, file.path(dir, "pair.hdr")), "pair.img', the image file of .*exists already")
stopifnot(!file.exists(file.path(dir, "pair.hdr")), identical(readMedio(file.path(dir, "pair.img"))$format, "philips"))
writeMedio(image, file.path(dir, "pair.hdr"), overwrite = TRUE)
stopifnot(identical(readMedio(file.path(dir, "pair.hdr"))$format, "nifti"))
# a .hdr file of another format has no image file
writeMedio(image, file.path(dir, "other.img"))
writeMedio(image, file.path(dir, "other.hdr"), format = "ecat")
stopifnot(identical(readMedio(file.path(dir, "other.img"))$format, "philips"),
          identical(readMedio(file.path(dir, "other.hdr"))$format, "ecat"))
# an existing image file in the other letter case is the image file of the pair (see CNIFTIFile);
# file systems that ignore the letter case (macOS) find it as mixed.img, the same file
writeLines("other data", file.path(dir, "mixed.IMG"))
fails(writeMedio(image, file.path(dir, "mixed.hdr")), "mixed\\.(IMG|img)', the image file of .*exists already")
stopifnot(identical(readLines(file.path(dir, "mixed.IMG")), "other data"))
unlink(dir, recursive = TRUE)

# every test file in every format: the same values, positions and timing
for (name in c("pet-dynamic.v", "pet-dynamic.nii.gz", "pet-dynamic.img"))
  for (suffix in names(formats))
  {
    source <- readMedio(extdata(name), orientation = "RAS")
    out <- tempfile(fileext = suffix)
    writeMedio(source, out)
    back <- readMedio(out, orientation = "RAS")
    unlink(c(out, sub("\\.hdr$", ".img", out)))
    columns <- if (formats[[suffix]] == "philips") 1:3 else 1:4
    stopifnot(near(back$data, source$data),
              near(back$affine[, columns], source$affine[, columns], 1e-5),
              identical(back$frame_start, source$frame_start),
              identical(back$attributes$PatientName, source$attributes$PatientName))
  }

# the attributes of a file written into another file keep their structure
out <- tempfile(fileext = ".nii")
writeMedio(dynamic, out)
written <- readMedio(out)$attributes
for (key in setdiff(names(dynamic$attributes), "NIfTI"))
  stopifnot(identical(written[[key]], dynamic$attributes[[key]]))
unlink(out)

# with the main header of a source file
out <- tempfile(fileext = ".nii")
changed <- dynamic
changed$attributes <- list(PatientWeight = 99)
writeMedio(changed, out, like = extdata("pet-dynamic.v"))
written <- readMedio(out)$attributes
stopifnot(identical(written$PatientWeight, 99), identical(written$PatientName, dynamic$attributes$PatientName))
unlink(out)
# a NIfTI file needs all frames of the source
fails(writeMedio(medioImage(dynamic$data[, , , 1]), out, like = extdata("pet-dynamic.v")), "needs 3")
stopifnot(!file.exists(out))

#-----------------------------------------------------------------------------------------------
# errors: nothing is written

dir <- tempfile()
dir.create(dir)
out <- file.path(dir, "image.v")
fails(writeMedio(medioImage(values, attributes = list(PatientWeight = "heavy")), out), "invalid header attributes")
fails(writeMedio(medioImage(values, attributes = list(PatientName = factor("x"))), out), "factor")
fails(writeMedio(medioImage(values, attributes = list(PatientWeight = Inf)), out), "infinite")
fails(writeMedio(medioImage(values, attributes = list(PatientWeight = sum)), out), "cannot be stored")
fails(writeMedio(medioImage(values, attributes = list(ECAT7 = list(1, 2))), out), "invalid header attributes")
fails(writeMedio(values, file.path(dir, "image.xyz")), "unknown file format")
fails(writeMedio(values, file.path(dir, "image.xyz"), format = "micropet"), "cannot be written")
# a DICOM series holds PET, CT or MR images: other modalities are refused
fails(writeMedio(medioImage(values, attributes = list(DICOM = list(Modality = "NM"))), file.path(dir, "series"),
                 format = "dicom"),
      "images of the modality NM cannot be written yet")
# the name of a directory tells no format
fails(writeMedio(values, file.path(dir, "series")), "unknown file format")
fails(writeMedio(values, file.path(dir, "image.xyz"), format = "xyz"), "unknown format 'xyz'")
fails(writeMedio(array(c(1L, NA), dim = c(2, 1, 1)), out), "NA")
fails(writeMedio(values, out, like = file.path(dir, "missing.v")), "unable to open the source file")
stopifnot(length(list.files(dir)) == 0L)
# HDF5 files (here only the signature of the format) are identified; they cannot be read
# without HDF5 support, and this one is no image
hdf5 <- file.path(dir, "image.h5")
writeBin(as.raw(c(0x89, 0x48, 0x44, 0x46, 0x0d, 0x0a, 0x1a, 0x0a, rep(0, 504))), hdf5)
fails(readMedio(hdf5), "is an HDF5 file")
unlink(hdf5)

# HDF5 support is optional (medioHDF5()): with it, images are written and read like
# those of the other formats, without it both fail saying so
version <- medioHDF5()
stopifnot(is.character(version), length(version) == 1L)
if (is.na(version)) {
  fails(writeMedio(values, hdf5), "without HDF5 support")
  fails(writeMedio(values, file.path(dir, "image.dat"), format = "hdf5"), "without HDF5 support")
  stopifnot(length(list.files(dir)) == 0L)
} else {
  stopifnot(grepl("^[0-9]+\\.[0-9]+\\.[0-9]+$", version))
  for (name in c("image.h5", "image.hdf5", "image.hdf")) {
    path <- file.path(dir, name)
    image <- medioImage(array(as.double(1:120) / 8, dim = c(5, 4, 3, 2)),
                        affine = rbind(c(2, 0, 0, -4), c(0, 2.5, 0, -3), c(0, 0, -3, 10)),
                        frame_start = c(0, 60), frame_duration = c(60, 120),
                        attributes = list(PatientWeight = 72.5, Units = "BQML", SeriesNumber = 7))
    stopifnot(identical(writeMedio(image, path), normalizePath(path)))
    stopifnot(identical(list.files(dir), name))
    back <- readMedio(path)
    stopifnot(identical(back$format, "hdf5"),
              identical(dim(back$data), dim(image$data)),
              isTRUE(all.equal(back$data, image$data, tolerance = 1e-7, check.attributes = FALSE)),
              isTRUE(all.equal(back$affine, image$affine, check.attributes = FALSE)),
              identical(back$frame_start, c(0, 60)), identical(back$frame_duration, c(60, 120)),
              identical(back$attributes$PatientWeight, 72.5), identical(back$attributes$Units, "BQML"),
              isTRUE(all.equal(back$attributes$SeriesNumber, 7)))
    # an existing file is only replaced with overwrite = TRUE
    fails(writeMedio(image, path), "exists")
    stopifnot(isTRUE(all.equal(readMedio(path)$data, image$data, tolerance = 1e-7, check.attributes = FALSE)))
    doubled <- image
    doubled$data <- image$data * 2
    writeMedio(doubled, path, overwrite = TRUE)
    stopifnot(isTRUE(all.equal(readMedio(path)$data, doubled$data, tolerance = 1e-7, check.attributes = FALSE)))
    unlink(path)
  }
  # the format given explicitly
  writeMedio(values, file.path(dir, "image.dat"), format = "hdf5")
  stopifnot(identical(readMedio(file.path(dir, "image.dat"))$format, "hdf5"))
  unlink(file.path(dir, "image.dat"))

  # an image of ITK (layout = "itk") is read with the same values, positions, frame times
  # and attributes; other formats have no layout
  path <- file.path(dir, "itk.h5")
  image <- medioImage(array(as.double(1:120) / 8, dim = c(5, 4, 3, 2)),
                      affine = rbind(c(2, 0, 0, -4), c(0, 2.5, 0, -3), c(0, 0, -3, 10)),
                      frame_start = c(0, 60), frame_duration = c(60, 120),
                      attributes = list(PatientWeight = 72.5, Units = "BQML", PatientName = "Doe^Jane"))
  writeMedio(image, path, layout = "itk")
  back <- readMedio(path)
  stopifnot(identical(back$format, "hdf5"),
            isTRUE(all.equal(back$data, image$data, tolerance = 1e-7, check.attributes = FALSE)),
            isTRUE(all.equal(back$affine, image$affine, check.attributes = FALSE)),
            identical(back$frame_start, c(0, 60)), identical(back$frame_duration, c(60, 120)),
            identical(back$attributes$PatientWeight, 72.5), identical(back$attributes$Units, "BQML"),
            identical(back$attributes$PatientName, "Doe^Jane"))
  writeMedio(image, path, layout = "medio", overwrite = TRUE)
  stopifnot(isTRUE(all.equal(readMedio(path)$data, image$data, tolerance = 1e-7, check.attributes = FALSE)))
  unlink(path)
  # a MINC 2 file (layout = "minc", or a file name that ends with .mnc) likewise
  for (name in c("minc.h5", "image.mnc")) {
    path <- file.path(dir, name)
    if (name == "minc.h5") writeMedio(image, path, layout = "minc") else writeMedio(image, path)
    back <- readMedio(path)
    stopifnot(identical(back$format, "hdf5"),
              isTRUE(all.equal(back$data, image$data, tolerance = 1e-7, check.attributes = FALSE)),
              isTRUE(all.equal(back$affine, image$affine, check.attributes = FALSE)),
              identical(back$frame_start, c(0, 60)), identical(back$frame_duration, c(60, 120)),
              identical(back$attributes$PatientWeight, 72.5), identical(back$attributes$Units, "BQML"),
              identical(back$attributes$PatientName, "Doe^Jane"),
              identical(back$attributes$MINC$patient$full_name, "Doe^Jane"),
              identical(back$attributes$MINC$patient$weight, 72.5))
    unlink(path)
  }
  path <- file.path(dir, "itk.h5")
  fails(writeMedio(image, path, layout = "nexus"), "unknown layout")
  fails(writeMedio(image, path, layout = 1), "layout")
  fails(writeMedio(image, file.path(dir, "image.nii"), layout = "itk"), "only HDF5 files have a layout")
  stopifnot(length(list.files(dir)) == 0L)

  # the test files of the other formats converted into HDF5 and back: the same values,
  # positions, timing and attributes
  for (name in list.files(system.file("extdata", package = "Rmedio"), pattern = "\\.(v|gz|img|hdr)$", full.names = TRUE)) {
    source <- readMedio(name, orientation = "LPI")
    writeMedio(source, hdf5, like = name)
    back <- readMedio(hdf5)
    stopifnot(isTRUE(all.equal(back$data, source$data, tolerance = 1e-6, check.attributes = FALSE)),
              isTRUE(all.equal(back$affine, source$affine, tolerance = 1e-6, check.attributes = FALSE)),
              isTRUE(all.equal(back$frame_start, source$frame_start)),
              isTRUE(all.equal(back$frame_duration, source$frame_duration)))
    for (key in intersect(c("PatientName", "PatientWeight", "RadionuclideTotalDose", "Units"), names(source$attributes)))
      stopifnot(identical(back$attributes[[key]], source$attributes[[key]]))
    unlink(hdf5)
  }
  stopifnot(length(list.files(dir)) == 0L)
}
# the format given explicitly
writeMedio(values, file.path(dir, "image.data"), format = "nifti")
stopifnot(identical(readMedio(file.path(dir, "image.data"))$format, "nifti"))
# format names in any letter case and abbreviated, like the Python bindings
writeMedio(values, file.path(dir, "image2.data"), format = "NIfTI")
writeMedio(values, file.path(dir, "image3.data"), format = "e")
stopifnot(identical(readMedio(file.path(dir, "image2.data"))$format, "nifti"),
          identical(readMedio(file.path(dir, "image3.data"))$format, "ecat"))
unlink(dir, recursive = TRUE)

#-----------------------------------------------------------------------------------------------
# the attributes of the frames ("Frames") are stored with the frames written

framed <- dynamic
factors <- c(1.5, 2.5, 3.5)
for(k in seq_along(factors)) framed$attributes$Frames[[k]]$DecayFactor <- factors[k]
out <- tempfile(fileext = ".v")
writeMedio(framed, out)
written <- readMedio(out)
stopifnot(near(vapply(written$attributes$Frames, function(f) f$DecayFactor, 0), factors),
          near(written$data, dynamic$data), near(written$frame_duration, dynamic$frame_duration))
# the image wins over the attributes that describe it (the frame duration)
framed$frame_duration <- c(10, 20, 30)
writeMedio(framed, out, overwrite = TRUE)
stopifnot(near(readMedio(out)$frame_duration, c(10, 20, 30)))
unlink(out)

#-----------------------------------------------------------------------------------------------
# medioImage()

default <- medioImage(array(0, dim = shape))
stopifnot(identical(dim(default$data), c(shape, 1L)),
          identical(default$affine, cbind(diag(3), 0)),
          identical(default$frame_start, 0), identical(default$frame_duration, 0),
          identical(default$attributes, list()),
          is.null(default$format), is.null(default$filename),
          identical(medioImage(values, rbind(affine, c(0, 0, 0, 1)))$affine, affine))
printed <- capture.output(print(dynamic))
stopifnot(grepl("31 x 31 x 39 x 3", printed[1]), grepl("ecat file", printed[1]))

fails(medioImage(matrix(0, 2, 2)), "3D array")
fails(medioImage(array("a", dim = shape)), "numeric")
fails(medioImage(array(0, dim = c(2, 2, 0))), "at least one voxel")
fails(medioImage(values, affine = diag(3)), "3 x 4 or 4 x 4")
fails(medioImage(values, affine = rbind(affine, c(1, 0, 0, 1))), "last row")
fails(medioImage(values, frame_start = 1:2), "one value per frame")
fails(medioImage(values, attributes = list(1)), "named list")
fails(writeMedio(image, tempfile(fileext = ".v"), overwrite = NA), "TRUE or FALSE")

#-----------------------------------------------------------------------------------------------
# images with oblique voxel axes: kept by NIfTI, refused by the formats without rotation,
# resampled by medioResample()
#
# 4 x 3 x 2 voxels of 2 x 2.5 x 3 mm with the LPS positions
#   x = 1.6 i - 1.5 j - 3,  y = 1.2 i + 2 j - 2.5,  z = -3 k + 10
# Resampled by hand: the centers of the voxels lie in x = -6..1.8 (4 steps of 2 mm),
# y = -2.5..5.1 (4 steps of 2.5 mm) and z = 7..10, i.e. 5 x 5 x 2 voxels around the same
# center:  x = -6.1 + 2 a,  y = -3.7 + 2.5 b,  z = 10 - 3 c. The new voxel (a, b, c) lies
# at the old voxel  i = (1.6 (x + 3) + 1.2 (y + 2.5)) / 4,  j = (-1.5 (x + 3) + 2 (y + 2.5)) / 6.25:
#   (2, 2, c): x = -2.1, y = 1.3: i = 1.5, j = 1.0  ->  value between the voxels (1, 1), (2, 1)
#   (0, 0, c): x = -6.1, y = -3.7: i = -1.6  ->  outside, 0

obliqueAffine <- rbind(c(1.6, -1.5, 0, -3), c(1.2, 2, 0, -2.5), c(0, 0, -3, 10))
obliqueData <- array(as.double(seq_len(48)), dim = c(4, 3, 2, 2))
oblique <- medioImage(obliqueData, obliqueAffine, c(0, 20), c(20, 20), list(PatientWeight = 72.5))

out <- tempfile(fileext = ".nii")
writeMedio(oblique, out)
kept <- readMedio(out, orientation = "LPI")
stopifnot(near(kept$affine, obliqueAffine, 1e-5), near(kept$data, obliqueData))
unlink(out)

resampled <- medioResample(oblique)
resampledAffine <- rbind(c(2, 0, 0, -6.1), c(0, 2.5, 0, -3.7), c(0, 0, -3, 10))
stopifnot(inherits(resampled, "medioImage"),
          identical(dim(resampled$data), c(5L, 5L, 2L, 2L)),
          near(resampled$affine, resampledAffine),
          near(resampled$frame_start, c(0, 20)), near(resampled$frame_duration, c(20, 20)),
          identical(resampled$attributes, oblique$attributes),
          # voxel (2, 2, c) of frame f: the mean of the old voxels (1, 1, c) and (2, 1, c)
          near(resampled$data[3, 3, 1, 1], (obliqueData[2, 2, 1, 1] + obliqueData[3, 2, 1, 1]) / 2),
          near(resampled$data[3, 3, 2, 2], (obliqueData[2, 2, 2, 2] + obliqueData[3, 2, 2, 2]) / 2),
          resampled$data[1, 1, 1, 1] == 0)
nearest <- medioResample(oblique, "nearest")
stopifnot(all(nearest$data %in% c(0, obliqueData)), any(nearest$data > 0),
          identical(dim(nearest$data), c(5L, 5L, 2L, 2L)))

# The formats without rotation: writeMedio() resamples the image. Its axes are 1.05 voxels
# off the patient axes (the corner 1.5 and 1 voxels from the center is moved by
# 0.4 * 1.5 + 1.5 * 1 = 2.1 mm along x); within a tolerance above that it keeps its
# voxels and its center (x = -5.1 + 2 i, y = -1.2 + 2.5 j), and the closest axes keep
# the position of voxel (0, 0, 0).
centeredAffine <- rbind(c(2, 0, 0, -5.1), c(0, 2.5, 0, -1.2), c(0, 0, -3, 10))
closestAffine <- rbind(c(2, 0, 0, -3), c(0, 2.5, 0, -2.5), c(0, 0, -3, 10))
for(extension in c(".v", ".img", ".hv")) {
  out <- tempfile(fileext = extension)
  position <- extension != ".img"   # Philips files store no position within the planes
  sameAffine <- function(a, b) if (position) near(a, b, 1e-5) else near(a[, 1:3], b[, 1:3], 1e-5)

  writeMedio(oblique, out)
  back <- readMedio(out, orientation = "LPI")
  stopifnot(near(back$data, resampled$data, 1e-5), sameAffine(back$affine, resampledAffine),
            near(back$attributes$PatientWeight, 72.5))
  writeMedio(oblique, out, overwrite = TRUE, interpolation = "nearest")
  stopifnot(near(readMedio(out, orientation = "LPI")$data, nearest$data, 1e-5))
  writeMedio(oblique, out, overwrite = TRUE, tolerance = 1.1)
  back <- readMedio(out, orientation = "LPI")
  stopifnot(near(back$data, obliqueData), sameAffine(back$affine, centeredAffine))
  writeMedio(oblique, out, overwrite = TRUE, oblique = "closest")
  back <- readMedio(out, orientation = "LPI")
  stopifnot(near(back$data, obliqueData), sameAffine(back$affine, closestAffine))
  unlink(c(out, sub("\\.hv$", ".v", out)))

  fails(writeMedio(oblique, out, oblique = "error"), "oblique")
  stopifnot(!file.exists(out))
}

# read on the patient axes
out <- tempfile(fileext = ".nii")
writeMedio(oblique, out)
always <- readMedio(out, orientation = "LPI", oblique = "always")
stopifnot(near(always$data, resampled$data, 1e-5), near(always$affine, resampledAffine, 1e-5),
          near(readMedio(out, orientation = "LPI", oblique = "always", interpolation = "nearest")$data, nearest$data, 1e-5),
          near(readMedio(out, orientation = "LPI", oblique = "always", tolerance = 1.1)$affine, centeredAffine, 1e-5),
          near(readMedio(out, orientation = "LPI", oblique = "error")$affine, obliqueAffine, 1e-5))
fails(readMedio(out, oblique = "never"), "should be one of")
fails(readMedio(out, tolerance = -1), "number of voxels")
fails(writeMedio(oblique, out, overwrite = TRUE, tolerance = NA), "number of voxels")
unlink(out)

# an image without oblique axes is not changed, and arrays are taken as images
stopifnot(near(medioResample(image)$data, image$data), near(medioResample(image)$affine, image$affine),
          identical(dim(medioResample(array(1, dim = shape))$data), c(shape, 1L)))
fails(medioResample(oblique, "cubic"), "should be one of")
