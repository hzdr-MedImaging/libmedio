# DICOM

libmedio reads the images of a DICOM series like the image files of the other
formats: as frames with their voxels, scaling, positions, frame times and
header attributes (`CDicomFile`, `CMedIOData::DICOM`). No DICOM toolkit is
needed: the data dictionary and the reader of DICOM files (PS3.10) are part of
the library.

DICOM series are only read so far. Writing them is planned, first of PET
series (modality `PT`), later also of MR and CT series.

## Series and files

DICOM stores an image as a series of files, one per slice and, for a dynamic
study, per frame, which are usually held in one directory. The file name of a
`CDicomFile` (and of `CMedIODataFactory::create()`, `pmedio.open()`,
`readMedio()`, `medioConvert`) is

- the directory of the series, or
- any file of the series.

The images of the series are the files of that directory with the same Series
Instance UID (0020,000E). Sub directories are not searched, the names of the
files do not matter, and files that are no DICOM images (a `DICOMDIR`, reports,
other files) are left out. A directory that holds several series cannot be
opened as such: give a file of the series, or choose it with
`CDicomFile::setSeriesInstanceUID()`; `CDicomFile::seriesOf()` lists the series
of a directory with their modality, description, number and number of images.

```cpp
QList<CDicomFile::Series> series = CDicomFile::seriesOf("study/");   // the series of a directory

CMedIOData* file = CMedIODataFactory::create("study/pet/");          // a directory with one series
if(file->open(QIODevice::ReadOnly) == false)
  qWarning() << static_cast<CDicomFile*>(file)->openError();         // why it cannot be read

foreach(short frame, file->frameNumbers()) {                         // the volumes of the series: 1..n
  CMedIOVolume volume;
  file->readVolume(volume, frame);
}
```

Files are identified as DICOM by the preamble and the prefix `DICM`; files
without them, which start with the data set, are identified after all other
formats. A directory is a DICOM series if it holds at least one DICOM file.

## What is read

- Grey scale images (one sample per pixel) with 8, 16 or 32 bit integers,
  signed or unsigned, and floating point values (Float Pixel Data, Double Float
  Pixel Data), of any modality, with Image Position (Patient), Image Orientation
  (Patient) and Pixel Spacing.
- The transfer syntaxes without compression: implicit VR little endian,
  explicit VR little endian, explicit VR big endian and deflated explicit VR
  little endian.
- Bits Stored and High Bit: values that do not fill their Bits Allocated are
  taken from their bits, with their sign.

Not read yet: compressed (encapsulated) pixel data, multi-frame images
(Enhanced PET/MR/CT, NM), colour images. `openError()` says why a series
cannot be read.

## Volumes

The images of a series are put into volumes, the frames `1..n` of the file:

- The slices of a volume are ordered by their position along the normal of the
  slices (the cross product of the row and column directions of Image
  Orientation (Patient)), not by their file names or instance numbers.
- A series with several images at every slice position has several volumes,
  e.g. the frames of a dynamic PET study. The images of a position are put in
  order by the first of these values that differs between all of them: the
  frame of Image Index and Number of Slices (PET), Frame Reference Time, the
  acquisition date and time, Temporal Position Identifier, Trigger Time,
  Acquisition Number, Instance Number.
- A series is only read if its images are the slices of volumes: every
  position has the same number of images, and the slices are equidistant
  (within 5 % of their distance). A series with a missing slice is not read.
  A damaged DICOM file in the directory fails the series as well, as it can be
  one of its images.

Gated series are read as volumes as well, in the order of the values above;
they are not told apart from frames yet.

### Geometry

The affine of a volume, which gives the position of every voxel in DICOM
patient coordinates (LPS, mm), is made of the images themselves:

- its first two columns are the row and column directions of Image Orientation
  (Patient) times the Pixel Spacing between the columns and between the rows,
- its third column is the step from slice to slice, taken from the positions of
  the first and the last slice (not from Slice Thickness or Spacing Between
  Slices, which only give the voxel size of a series with one image),
- its translation is the Image Position (Patient) of the first slice.

Series with oblique slices keep their axes (`CMedIOVolume::hasObliqueAxes()`),
and so do series of a tilted gantry, whose slices are not stacked along their
normal. Formats that cannot store such axes get the image resampled, see
[Images with oblique voxel axes](format-independent-access.md#images-with-oblique-voxel-axes).

### Values

A volume holds the stored values of the images in their data type, with the
Rescale Slope of every slice as scale factor of its plane and the Rescale
Intercept of the series as intercept (`CMedIOVolume::scaleFactor(plane)`,
`intercept()`), so that the stored values of PET series, which have a scale
factor per image, are kept. If the images of a volume have different
intercepts, it holds their physical values as float32 (float64 for 32 bit
integers).

### Frame times

The duration of a frame is the Actual Frame Duration of its images. Its start
comes from the Frame Reference Time, which is the time the activity of the
frame equals its mean, or, as many scanners give it, the middle of the frame:
libmedio takes the one with which the first frame starts with the series and
the frames follow each other. A volume whose images were acquired one after the
other (bed positions of a whole body scan) lasts from its first to its last
image. Series without these values get the start of their volumes from their
acquisition times, if these differ.

## Header attributes

The [format independent header attributes](header-attributes.md) of a series
are the DICOM elements of the first slice of its first volume; the frame
attributes (`ActualFrameDuration`, `FrameReferenceTime`, `DecayFactor`,
`DeadTimeFactor`) are those of the first slice of every volume. Two attributes
are made of other elements if the series does not have them:

- `AcquisitionDateTime` of Acquisition Date and Acquisition Time,
- `RadiopharmaceuticalStartDateTime` of Radiopharmaceutical Start Time, on the
  day of the series or, if that time is later than the time of the series, on
  the day before.

Both get the time zone of Timezone Offset From UTC if the series has it; without
it they have none, as DICOM times are the local time of the scanner.

## Classes

| Class | |
| --- | --- |
| `CDicomFile` | a series: `seriesOf()`, `setSeriesInstanceUID()`, `openError()`, `numFrames()`, `seriesFileNames()`, `readMainHeader()`, `readSubHeader()`, `readMatrix()` |
| `CDicomMainHeader` | number of frames and slices, modality, SOP class and the attributes of the series |
| `CDicomFrameHeader` | a volume: dimensions, data type, scale factors, intercept, affine, frame times and its attributes |

`CDicomFile::readMatrix(data, frameHeader, frame)` gives the stored values of a
volume (columns × rows × slices, the columns running fastest) with its header.
The format independent methods of `CMedIOData` (`readVolume()`,
`readMatrix(data, header, format, frame)`, `readMainHeader(header, format)`,
`readAttributes()`) give the series in the representation of the other
formats, which is how `medioConvert` (`dicom2nifti`, `dicom2ecat`, ...)
converts them.

## Test data

The series of `testsuite/data/dicom` are read and compared with the values
pydicom reads from them (`testsuite/data/tools/make_expected.py`); synthetic
series made with pydicom (`testsuite/dicom/data/generate_fixtures.py`) cover
oblique and sheared volumes, the transfer syntaxes, data types and the order of
slices and volumes.
