# Converting between all formats: medioConvert
The command line tool `medioConvert` converts a complete image file of any
format libmedio reads (ECAT7, NIfTI, Philips, Interfile, microPET, HDF5, DICOM
series) into any format it writes (ECAT7, NIfTI, Philips, Interfile, HDF5, DICOM
series of PET, CT and MR images):
```bash
medioConvert [-f|--format ecat|nifti|philips|interfile|hdf5|dicom] [--layout medio|itk|minc] [--compress]
             [--resample[=linear|nearest] | --no-resample] [--oblique-tolerance=<voxels>]
             [-2] [--float] [--sidecar] [--no-extension] <input> <output>
```
The format of the output is the one of its file name (`.v`, `.nii`,
`.nii.gz`, `.hdr`, `.img`, `.syn`, `.hv`, `.h5`, `.hdf5`, `.hdf`, `.mnc`) unless
`--format` gives it. HDF5 files need a libmedio built with HDF5 support
(`medioConvert --help` says whether it has it); `--layout itk` writes them as
images of ITK instead of the layout of libmedio, see [HDF5](hdf5.md#images-of-itk)
(also `ecat2hdf5 --layout itk pet.v`). `--layout minc` or an output file
named `.mnc` writes a MINC 2 file, see [HDF5](hdf5.md#writing-minc-2-files)
(`medioConvert pet.v pet.mnc`, `ecat2hdf5 --layout minc pet.v`). `-2`, `--float`, `--sidecar`
and `--no-extension` are the options for ECAT7 and Philips files converted into
NIfTI, see [NIfTI](nifti.md); other conversions refuse them.

A DICOM series is given as its directory or as one of its files, see
[DICOM](dicom.md): `medioConvert study/pet/ pet.nii.gz`.

A DICOM series is written with `--format dicom` (or by `<source>2dicom`) into
the directory given as output, as the name of a directory tells no format:
`medioConvert --format dicom pet.v study/pet-new/`. Written are PET images
(modality PT), one file per slice (`IM000001.dcm`, ...); a CT or MR series is
written as CT or MR images, a source of another modality (NM, RT Dose, ...) is
refused, see [Writing series](dicom.md#writing-series). The directory gets its name when
the series is complete. An existing directory is replaced if it is empty or
holds nothing but the images of one DICOM series; a series is not written into
a directory with other files, and not into the directory of its input.

An output with the extension `.dcm` is one file with all slices and frames
instead, a DICOM multi-frame image (`medioConvert pet.v pet.dcm`, `ecat2dicom
pet.v pet.dcm`; the extension tells the format), see
[One file: a multi-frame image](dicom.md#one-file-a-multi-frame-image).

`--compress` (or `--compress=rle`) writes the pixel data of the images of a
series or of the frames of a multi-frame image with the lossless compression
RLE Lossless: `ecat2dicom --compress pet.v study/pet-new/`, `medioConvert
--compress pet.v pet.dcm`. The values stay the same and the files usually get
smaller (the pixel data of the PET images of the test data to 21 % to 62 % of
its size), and a multi-frame image can hold more than the 4 GiB of pixel data
a file has room for without compression; see
[Compression](dicom.md#compression). The option is one of DICOM files: the
conversions into other formats refuse it.

The input can also be a series at a DICOM node of the network, e.g. a PACS,
given as `dicom://<AE title>@<host>[:<port>]/<study UID>/<series UID>`: it is
retrieved from the node and converted. An output `dicom://<AE
title>@<host>[:<port>]` is a node the new DICOM series is sent to when it is
complete (no `--format` is needed, and a node takes DICOM only):

```bash
medioConvert dicom://PACS@pacs.example.org:104/1.2.3/1.2.3.4 pet.nii.gz
MEDIO_DICOM_AETITLE=WORKSTATION medioConvert result.nii.gz dicom://PACS@pacs.example.org:104
```

`dicoms://` is a node with TLS. The AE title of the program and the other
settings of the transfer come from environment variables (`MEDIO_DICOM_...`),
and what a node has stored stays there even if the transfer fails later, see
[Series of nodes in place of files](dicom-network.md#series-of-nodes-in-place-of-files).
`medioDicom find` tells which series a node has. This needs a libmedio built
with network support (`medioConvert --help` says whether it has it).

## One program per conversion
The same program is installed under a name per conversion,
`<source>2<target>`, as symbolic link to `medioConvert` (as copy on Windows):
```bash
ecat2nifti --float pet.v pet.nii.gz
ecat2hdf5 pet.v                # writes pet.h5
hdf52nifti pet.h5 pet.nii.gz
interfile2ecat pet.hv out.v
dicom2nifti study/pet/         # writes study/pet.nii
ecat2dicom pet.v               # writes the series into the directory pet.dicom
nifti2dicom pet.nii.gz study/pet-new/
```
- Called as `<source>2<target>` the program takes `<input> [output]` (and the
  options for images with oblique voxel axes, see below; `<source>2hdf5` also
  `--layout`, `<source>2dicom` also `--compress`). The
  input has to be a file of the source format, and the output is written in
  the target format whatever its name is; it defaults to the name of the input
  with the extension of the target (`.v`, `.nii`, `.img`, `.hv`, `.h5`; the
  directory of a DICOM series gets the suffix `.dicom`).
- Sources are `ecat`, `nifti`, `philips`, `interfile`, `micropet`, `dicom` and
  `hdf5`, targets `ecat`, `nifti`, `philips`, `interfile`, `hdf5` and `dicom`
  (there is no `dicom2dicom`: `medioConvert --format dicom` writes a PET series
  as a new one). The names
  with `hdf5` are only installed if libmedio has HDF5 support.
- The default output of a DICOM series given as directory is named after the
  directory (`study/pet/` gives `study/pet.nii`), the one of a file of the
  series after that file.
- `ecat2nifti`, `nifti2ecat`, `philips2nifti` and `nifti2philips` were
  programs of their own before. They keep their arguments, their default
  output names and the files they write, see [NIfTI](nifti.md).
- Like the other tools, all names are also installed with the version of
  libmedio as suffix (e.g. `ecat2hdf5-<version>`).

## What is converted
ECAT7 and Philips files are converted into NIfTI and back by
`CNIFTIConverter` with all metadata, as described in [NIfTI](nifti.md);
`medioConvert pet.v pet.nii` writes the same file as `ecat2nifti pet.v pet.nii`.

For all other conversions the frames are read and written as volumes
(`CMedIOData::readVolume()` and `writeVolume()`, see
[Format independent access](format-independent-access.md)), and the main header
is converted into the one of the target format:
- the physical values, the position of every voxel, the start and duration
  of every frame and the header attributes the target format stores are kept;
- the values are stored as the target writes volumes (e.g. float32 in HDF5
  files and in NIfTI files of several frames; 16 bit integers with a scale
  factor per slice in DICOM series, which rounds other values to 1.5e-5 of the
  largest value of their slice);
- the attributes of the frames are kept as far as the target has a place
  for them (`DecayFactor`: ECAT7, NIfTI, HDF5, DICOM series of decay corrected
  images; `DeadTimeFactor`: Philips, NIfTI, HDF5, DICOM), and Philips files
  store no unit;
- values that are decay corrected to a reference time of their own (some
  Siemens Interfile images) are written into a DICOM series corrected to the
  start of the series, which is the factor 2<sup>-t/T</sup> of all values for
  the time t between the two and the half life T: DICOM can only say that
  values are corrected to the start of the series or of the administration
  (see [DICOM](dicom.md#the-images)). The tool logs a warning with the
  factor; the other formats keep the values as they are.
- of files with several gates or bed positions, the frames of the first gate
  and bed are converted.
- an image with oblique voxel axes (e.g. an HDF5 or NIfTI file with a rotated
  affine) keeps its affine in NIfTI and HDF5 files and in DICOM series, and is
  resampled for the formats without rotation, see below.

## Images with oblique voxel axes
ECAT7, Philips and Interfile files cannot store a rotation. An image with
oblique voxel axes that is converted into one of them is therefore resampled
onto axes parallel to the patient axes, and the program says so:
```bash
$ medioConvert pet.nii.gz pet.hv
Note: 'pet.nii.gz' has oblique voxel axes: the image is resampled onto the patient axes (linear interpolation)
pet.nii.gz -> pet.hv
```
- The values of every frame are interpolated linearly onto a new grid with
  the same voxel sizes that encloses the image (its dimensions usually grow;
  voxels outside the image are 0), which smoothes the image. They are stored
  as float32; `nifti2ecat` and `nifti2philips` (and `medioConvert` for these
  conversions, i.e. `CNIFTIConverter`) store 16 bit integers with a scale
  factor per frame as for other images. The main header describes the new
  geometry. See [Format independent access](format-independent-access.md#images-with-oblique-voxel-axes).
- `--oblique-tolerance=<voxels>` (default 0.1): axes that are off the
  patient axes by at most this distance at the corners of the image are
  taken as the patient axes without resampling. The values are kept, and the
  voxels move by at most the tolerance. `--oblique-tolerance=0` resamples
  every image with oblique axes.
- `--resample[=linear|nearest]` resamples such images for every output format,
  also NIfTI and HDF5 (which keep the affine otherwise), with linear
  interpolation or the value of the closest voxel.
- `--no-resample` never resamples: the conversion of such an image (beyond the
  tolerance) into a format without rotation fails with a message and leaves
  no output file.
- Images without oblique axes are converted exactly as before, whatever
  options are given.

An existing output file is replaced. The output must not be one of the files
of the input (e.g. the data file `.v` of an Interfile header `.hv`). If the
conversion fails, the program prints a message, returns the exit status 1 and
leaves no output file behind, also no HDF5 or MINC file with a part of the
frames. An existing DICOM series, multi-frame image, HDF5 or MINC file of the
output name stays as it is then, as these are written under another name until
they are complete. The files of the other formats are written under their own
name, so that an existing one can be gone (an ECAT7 or Philips file that is
converted into NIfTI is read completely first: its NIfTI file is not touched
if reading fails).
