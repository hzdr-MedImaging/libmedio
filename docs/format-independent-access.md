# Format independent access to the image data
Applications do not need to know the format of a file to work with its
image data in the representation they are used to. `readMatrix()` of every
file class (`CECATFile`, `CNIFTIFile`, `CPhilipsFile`, `CInterfileFile`, `CConcordeFile`)
returns a frame in the representation of the requested format:
```cpp
// any supported image file, e.g. NIfTI, Philips, Interfile or microPET
CMedIOData* file = CMedIODataFactory::create(fileName);
file->open(QIODevice::ReadOnly);

CMedIOHeader* mainHeader = NULL;                   // here: CECAT7MainHeader
file->readMainHeader(mainHeader, CMedIOData::ECAT);

foreach(short frame, file->frameNumbers()) {       // frame numbers of the file
  QByteArray* data = NULL;
  CMedIOHeader* subHeader = NULL;                  // here: CECAT7SubHeaderImage
  if(file->readMatrix(data, subHeader, CMedIOData::ECAT, frame)) {
    // ... ECAT7 voxel order, data type and scale factor ...
    delete data;
    delete subHeader;
  }
}
```
and `writeMatrix()` writes a frame given in the representation of any
format, e.g. ECAT7 data into a NIfTI file:
```cpp
CECATMainHeader* ecatMainHeader = NULL;            // bed position, calibration factor
ecatFile.readMainHeader(ecatMainHeader);
CMedIOHeader* niftiHeader = NULL;                  // NIfTI main header of the ECAT7 file
ecatFile.readMainHeader(niftiHeader, CMedIOData::NIFTI);

CNIFTIFile nifti("image.nii.gz", CNIFTIMainHeader::NIFTI1);
nifti.open(QIODevice::WriteOnly);
niftiHeader->setMedIOData(&nifti);                 // returned headers are not linked to a file
nifti.writeMainHeader(*static_cast<CNIFTIMainHeader*>(niftiHeader));

const QList<short> frames = ecatFile.frameNumbers();
for(int k=0; k < frames.size(); k++) {
  QByteArray* data = NULL;
  CECATSubHeader* subHeader = NULL;
  ecatFile.readMatrix(data, subHeader, frames[k]); // ECAT7 matrix
  nifti.writeMatrix(*data, *subHeader, k + 1, ecatMainHeader); // NIfTI volume k+1
  delete data;
  delete subHeader;
}
```
- `frameNumbers()` returns the numbers of the frames of a file. ECAT7 and
  Philips files address their frames by the frame numbers stored in the
  file, which do not have to start with 1 and can have gaps (`numFrames()`
  of `CECATFile`/`CPhilipsFile` is the highest frame number); NIfTI volumes,
  microPET and Interfile frames are numbered 1..n. The main headers returned for
  another format (and the main headers written by libmedio) give the number
  of frames.
- Every frame is converted via its ECAT7 representation, using the existing
  header conversions (`convertFrom()`); the position of every voxel is kept,
  as far as the target can store it (Philips files store no position within
  the planes; for images with oblique voxel axes see below).
- Oblique voxel axes (an affine with a rotation or shear, e.g. of a NIfTI
  file with a rotated sform): NIfTI files (sform, and the qform if the axes
  are orthogonal) and HDF5 files store the affine, so every voxel keeps its
  position. ECAT7 and Philips headers, and Interfile headers as STIR writes
  them, have voxel sizes and offsets but no rotation. For them libmedio
  brings the image onto voxel axes parallel to the patient axes, by default
  by resampling it, see [Images with oblique voxel axes](#images-with-oblique-voxel-axes).
- Voxel order: ECAT7, Philips and microPET: x towards patient left, y
  towards posterior, planes from superior to inferior; NIfTI: the same
  with reversed planes (as written by `CNIFTIConverter`), or the
  orientation of the NIfTI file written to, whatever orientation it has;
  Interfile: the order of the file (PMOD: planes from inferior to superior,
  Siemens reconstructions: from superior to inferior, see
  [interfile.md](interfile.md)).
- Data types: the stored values are kept if the target format can represent
  them exactly (integers are widened if needed), otherwise the physical
  values are stored as float32. Writing into a file with a given data type
  (NIfTI) converts the values into its data type and scaling and fails
  without writing if a value does not fit.
- Philips matrices hold all slices of a frame with one scale factor;
  Philips frames can be written in any order and overwritten with data of
  the same slices. The values of a CT (`scntyp` of the main header) are also
  rescaled with its `slope` and `intcpt` (a slope of 0 is one that is not set);
  written into a file with such a main header they are stored accordingly. The
  main header of a new file of a CT has slope 1 and intercept 0. The headers
  alone (`convertFrom()`) only give the scale factor of the slice. microPET
  files can only be read.
- HDF5 files (see [hdf5.md](hdf5.md), with HDF5 support only) hold the
  physical values as float32 or float64: integers do not stay integers.
  Reading gives the frames of the first gate and bed position. A new file
  gets its name when it is closed.
- DICOM series (see [dicom.md](dicom.md)) are given as their directory or one
  of their files. Their volumes are the frames 1..n, with
  the slices in the order of their positions, the scale factor of every slice
  and the affine of the series, which can have oblique axes like the one of a
  NIfTI file. New series are written as PET images (modality PT), or as CT or
  MR images if their attributes say so (images of other modalities are
  refused), into a new directory, which gets its
  name when the series is closed with all of its frames; the values are 16 bit
  integers with a scale factor per slice.
- Without a format, `readMainHeader(header)` and `readMatrix(data, header, frame)`
  return the main header and frames in the format of the file itself, e.g.
  for a file created by `CMedIODataFactory` whose format is not known.
- `writeMatrix()` takes the format of the matrix from the type of its sub
  header. Like `readMatrix()`, it can also be given explicitly:
  `writeMatrix(data, header, CMedIOData::ECAT, frame, mainHeader)` fails
  without writing if the sub header does not belong to that format. The main
  header passed with the matrix has to be a main header of the format of the
  matrix as well, otherwise nothing is written.
- `readVolume()`/`writeVolume()` exchange frames as `CMedIOVolume`: voxel
  data, scaling, the position of every voxel (DICOM patient coordinates)
  and the frame timing; `CMedIOVolume::reorient()` reorders the voxels.
  A volume with oblique axes written into a format without rotation is
  brought onto the patient axes (see below).
  A volume also carries the header attributes of its frame
  (`CMedIOVolume::attributes()`, e.g. `DecayFactor`, `DeadTimeFactor`):
  `readVolume()` sets them and `writeVolume()` stores those the format of the
  file has a place for (ECAT7: `DecayFactor`; Philips: `DeadTimeFactor`;
  HDF5: both and `FrameReferenceTime`; DICOM series: all of them and the
  section `DICOM` of the frame; Interfile: none; NIfTI: all of them, for
  frames without an entry in `Frames` of the main header, see below), so that frames keep them
  through a conversion. The volume itself wins: its frame duration and the
  native fields of the format written are not taken from the attributes.
- `CMedIOData::mainHeaderFromVolume(volume, format, numFrames, header)` makes
  the main header of a new ECAT7, NIfTI or Philips file from a volume, for
  writing volumes without a source file. The header has the geometry and
  number of frames, the defaults of the format otherwise (change them with
  `updateAttributes()`); a NIfTI file stores all frames with the data type
  and scaling of this volume, Philips planes are centered. For a volume with
  oblique axes the ECAT7, Philips and Interfile headers describe the volume
  on the patient axes, as `writeVolume()` stores it:
  ```cpp
  QScopedPointer<CMedIOData> out(CMedIODataFactory::createForWriting("new.nii"));
  CMedIOHeader* header = NULL;
  CMedIOData::mainHeaderFromVolume(volume, out->dataFormat(), 3, header);
  out->open(QIODevice::WriteOnly);
  out->writeMainHeader(*header);                     // any writable format
  out->writeVolume(volume, 1);                       // frames 1..3
  delete header;
  ```
- `CMedIOData::mainHeaderFromMatrix(data, subHeader, matrixMainHeader, format, numFrames, header)`
  makes the main header of a new file from a matrix and its headers, for a
  program that holds an image in memory as matrices (e.g. the ECAT7 main
  header, image sub headers and matrices of its frames) and has no source file
  whose `readMainHeader()` could give it. It takes what `writeMatrix()` takes
  and writes every writable format. The header has the geometry of the matrix,
  the number of frames and the attributes of the main header of the matrix,
  also those its header object only carries along (so an image read in the
  ECAT7 representation keeps attributes an ECAT7 file would lose). An ECAT7
  file gets the main header of ECAT7 matrices with its calibration factor, as
  they are written unchanged. A NIfTI file stores all frames with the data
  type and scaling of this matrix (pass float values if the frames differ)
  and the frame attributes in `Frames` of its main header: the header has those
  of this frame as first entry, `writeMatrix()` and `writeVolume()` add those
  of the other frames. An entry the header has is kept, so all of them can also
  be given with `updateAttributes()` before the header is written. The room
  for the entries of all frames is made when the first frame is written, like
  the attributes of this frame; attributes that do not fit into it (e.g. if the
  first frame has none) are not stored, with a warning.
  A matrix with oblique axes is handled as by `mainHeaderFromVolume()`:
  ```cpp
  // an image in memory: CECAT7MainHeader mainHeader, per frame a QByteArray and a CECAT7SubHeaderImage
  QScopedPointer<CMedIOData> out(CMedIODataFactory::createForWriting("new.hv"));
  CMedIOHeader* header = NULL;
  CMedIOData::mainHeaderFromMatrix(data[0], subHeaders[0], &mainHeader, out->dataFormat(), frames, header);
  out->open(QIODevice::WriteOnly);
  out->writeMainHeader(*header);
  for(int f=0; f < frames; f++)
    out->writeMatrix(data[f], subHeaders[f], f + 1, &mainHeader);
  delete header;
  ```
- New files of any writable format: `CMedIODataFactory::formatOfFileName()`
  gives the format of a file name (`.v`, `.nii`, `.nii.gz`, `.hdr`, `.img`,
  `.syn`, `.hv`, `.h5`, `.hdf5`, `.hdf`, `.mnc`; a DICOM series is a directory, whose format has to be given:
  `createForWriting(name, CMedIOData::DICOM)`), `CMedIODataFactory::createForWriting()` the file object,
  `CMedIOData::writeMainHeader(header)` writes a main header of any format
  with the class of the file, `fileNames()` lists all files a file consists
  of (both files of a NIfTI header/image pair, header and data file of
  Interfile) to check for existing files,
  and `removeFiles()` removes them if writing fails. On Unix, new files and
  directories have the access rights the umask of the process gives
  (`0666 & ~umask`, `0777 & ~umask`), and a file or directory that replaces an
  existing one takes its access rights in every format, whether a file (or the
  directory of a DICOM series, which is removed completely) was writable or not. ECAT7, Philips, NIfTI and Interfile files replace existing
  files when they are opened for writing (ECAT7, Philips and NIfTI files remove
  them and create new ones), so that these are gone if writing fails; the
  directory of a DICOM series, the file of a multi-frame DICOM image and HDF5
  files are written under a temporary name next to their target and keep an
  existing one until they are complete.
- `close()`, and the destructor of a file that is still open, complete a new
  file with what was written: an ECAT7, Philips or HDF5 file takes any number
  of frames, so that a file with a part of them is a complete file. A program
  that knows that the file is not what it was to become (reading its source
  failed, the user cancelled) calls **`abort()`** instead: the file is closed
  and nothing of the new file is left, whatever was written. An existing DICOM
  series or multi-frame image, HDF5 or MINC file of the name stays as it is
  then; of the formats that are written under their own name (ECAT7, Philips,
  NIfTI, Interfile) there is no file of the name. A file that was opened for
  reading, or an existing ECAT7, Philips or NIfTI file opened to be changed
  (`QIODevice::ReadWrite`), is closed by `abort()`. `requiredFrames()` gives
  the number of frames a NIfTI main header needs; `readAttributes()` returns
  the header attributes of a file incl. those of every frame (see
  [Format independent header attributes](header-attributes.md)).
- Files have to be opened first: on a file that is not open, the methods
  return false.
- Only image data is supported (no sinograms, normalizations, list mode).

## Images with oblique voxel axes
ECAT7, Philips and Interfile cannot describe voxel axes that are not
parallel to the patient axes, and not every application can work with
oblique planes. The format independent methods therefore bring such a frame
onto axes parallel to the patient axes where it is needed. Frames without
oblique axes are never changed, and are written byte by byte as before.

**When.** Every file object has a setting, `setObliqueHandling()`:

| `ObliqueHandling` | Frames with oblique axes are brought onto the patient axes |
| --- | --- |
| `ResampleIfNeeded` (default) | where the representation or the format written cannot store them: `readMatrix()`/`readMainHeader()` in the ECAT, Philips or Interfile representation, and `writeVolume()`/`writeMatrix()` (with a matrix of another format) into an ECAT7, Philips or Interfile file |
| `ResampleAlways` | whenever they are read or written: also `readVolume()`, the NIfTI and HDF5 representations and NIfTI and HDF5 files |
| `ClosestAxes` | never: such representations and files get the closest patient axes with a warning, so that the voxels are stored at other positions (the behaviour of earlier versions) |
| `FailOnOblique` | never: these calls fail with an error message instead, and nothing is written |

Reading uses the settings of the file read, writing those of the file
written. `wasResampled()` tells whether the last of these calls resampled the
frame, and a warning (`W()`) is given whenever one does.

**How.** `CMedIOVolume::obliqueDeviation()` says how far the axes are off the
patient axes: the largest distance, in voxels, between a voxel and its
position on a grid of the closest patient axes with the same voxel sizes and
the same center (reached at the corners of the volume).
- Up to the tolerance, `setObliqueTolerance(voxels)` (default 0.1 voxels;
  `obliqueTolerance()` returns it), the rotation is taken as none: the frame
  gets the closest patient axes around its center
  (`CMedIOVolume::alignToPatientAxes()`). No value is changed, and every
  voxel moves by at most the tolerance. Many NIfTI files are oblique by a
  fraction of a degree only and stay as they are this way. A tolerance of 0
  resamples every frame with oblique axes. The tolerance also holds for
  `FailOnOblique`.
- Beyond it the frame is resampled, `CMedIOVolume::resampleToPatientAxes()`:
  the physical values (float32, or float64 for float64 data) are interpolated
  at the positions of a new grid. Its axes are the closest patient axes of
  the old ones with the same voxel sizes; it is centered on the old grid and
  encloses the centers of all its voxels, so the dimensions usually grow.
  `setResampleInterpolation()` selects `CMedIOVolume::Trilinear` (default:
  linear interpolation of the 8 surrounding voxels, which smoothes the image
  and lowers its maxima) or `NearestNeighbor` (the value of the closest
  voxel, which keeps the values but repeats and drops voxels). In the outer
  half of the outer voxels their values are continued; new voxels whose
  center lies in none of the old voxels are 0. The frame timing and the
  attributes are kept.
- All frames of an image with the same geometry get the same grid, and the
  main headers returned or made describe it (`readMainHeader()` in another
  representation, `mainHeaderFromVolume()`).

**Defaults.** New file objects start with
`CMedIOData::defaultObliqueHandling()`, `defaultResampleInterpolation()` and
`defaultObliqueTolerance()`, which an application can set once at its start
(`setDefaultObliqueHandling()` etc.; they are not synchronized between
threads). `mainHeaderFromVolume()` and `mainHeaderFromMatrix()` use them
unless they are given the settings of the file the header is for, and so
does `CNIFTIConverter` for NIfTI files converted into ECAT7 and Philips
files.

```cpp
// an application that cannot work with oblique planes: every frame on the patient axes
QScopedPointer<CMedIOData> in(CMedIODataFactory::create(fileName));
in->setObliqueHandling(CMedIOData::ResampleAlways);
in->setResampleInterpolation(CMedIOVolume::NearestNeighbor);
in->setObliqueTolerance(0.05);                      // voxels; in->obliqueTolerance() reads it
in->open(QIODevice::ReadOnly);
CMedIOVolume volume;
in->readVolume(volume, 1);                          // in->wasResampled()

// an oblique NIfTI or HDF5 file in the ECAT7 representation: resampled by default
CMedIOHeader* subHeader = NULL;
QByteArray* data = NULL;
file->readMatrix(data, subHeader, CMedIOData::ECAT, 1);

// never change voxel values: fail instead
CMedIOData::setDefaultObliqueHandling(CMedIOData::FailOnOblique);
```

Not covered: the methods of the format classes (e.g.
`CNIFTIFile::readMatrix()`) always give the data of the file. A NIfTI file
takes a volume with oblique axes only if its main header has these axes (a
header made from the volume or converted from its source file), as the main
header gives the positions of all voxels of the file. A matrix that was read
in the ECAT7 or Philips representation with `ClosestAxes` has lost the
rotation wherever it is written.

The details are documented in `src/CMedIOData.h` and `src/CMedIOMatrix.h`.
