# DICOM

libmedio reads and writes the images of a DICOM series like the image files of
the other formats: as frames with their voxels, scaling, positions, frame times
and header attributes (`CDicomFile`, `CMedIOData::DICOM`). No DICOM toolkit is
needed: the data dictionary and the reader and writer of DICOM files (PS3.10)
are part of the library.

Series of any modality are read. Written are series of PET images (modality
`PT`) so far, see [Writing series](#writing-series); MR and CT series are to
follow.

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

### The other elements: the section `DICOM`

A series has many more elements than the attributes libmedio knows: details of
the scanner and the reconstruction, dates and times, private elements of the
manufacturer. They are given in the section `DICOM` of the attributes, like the
native fields of the other formats in the section of their format, so that
nothing a series tells about itself is lost when it is read or converted:

```json
{
  "PatientWeight": 8.63,
  "Units": "BQML",
  "DICOM": {
    "Modality": "PT",
    "SOPClassUID": "1.2.840.10008.5.1.4.1.1.128",
    "ImageType": ["ORIGINAL", "PRIMARY"],
    "SeriesDate": "20260603",
    "SeriesTime": "190456.837",
    "SliceThickness": 2,
    "ReferringPhysicianName": null,
    "RadiopharmaceuticalInformationSequence": [{"RadiopharmaceuticalStartTime": "174000.000000"}],
    "(0009,0010)": {"vr": "LO", "Value": "GEMS_PETD_01"},
    "(0009,1002)": {"vr": "OB", "InlineBinary": "AAECAwQF"}
  },
  "Frames": [{"ActualFrameDuration": 30000, "DICOM": {"AcquisitionNumber": 1, "DoseCalibrationFactor": 31923500}}]
}
```

- The section of the main attributes has the elements that are the same in all
  images of the series. The section of the attributes of a frame has the
  elements that are the same in all images of its volume, but not in the whole
  series. Elements that differ between the slices of a volume are not given
  (and a series with one volume has no sections of its frames).
- Left out are the elements the attributes give (`PatientWeight`, ...; an
  element whose value is no value of its attribute, e.g. an empty one, is
  kept, and so is a code sequence with more than the code of its attribute),
  and the elements that describe what the volumes give: the matrix and the
  stored values (Rows, Columns, Bits Allocated, Samples per Pixel, ...), their
  scaling (Rescale Slope and Intercept, Smallest and Largest Image Pixel
  Value), the position and the order of the images (Image Position and
  Orientation (Patient), Pixel Spacing, Slice Location, Spacing Between Slices,
  Instance Number, Image Index, Number of Slices, Number of Time Slices, Number
  of Temporal Positions), SOP Instance UID and Specific Character Set. Group
  lengths, overlays and curves are left out as well, and values of more than
  1 MiB (in the section of a frame: of more than 4096 bytes).
- The key of an element is its keyword (`SliceThickness`), or its tag
  `(gggg,eeee)` if it has none: private elements, elements that are not in the
  data dictionary and those of repeating groups. Private creators are elements
  like the others, so that the private elements can be told apart.
- An element with a keyword whose value representation is the one of the data
  dictionary is given by its value alone:
  - text is a string in Unicode, whatever the character set of the series, as
    DICOM stores it: dates and times are `"20260603"` and `"190456.837"`, names
    `"Family^Given"`,
  - numbers (DS, IS, US, SS, UL, SL, UV, SV, FL, FD) are numbers; a DS or IS
    that is no number is a string,
  - a tag (AT) is the string `"(gggg,eeee)"`,
  - several values are an array, and so is the single value of an element that
    can have several (`ImageType`),
  - a sequence is an array with an object per item,
  - an element without value is `null`.
- All other elements, e.g. the private ones, are objects with their value
  representation: `{"vr": "LO", "Value": ...}` with a value as above, or
  `{"vr": "OB", "InlineBinary": "..."}` with the bytes of the value in Base64
  (little endian) for OB, OD, OF, OL, OV, OW and UN and for values JSON has no
  number for (not finite, integers beyond 2^53). Private elements of a series
  in implicit VR have no value representation and are UN.

The section is kept by the header objects and the conversions between the
formats, and stored by the formats that store any attributes: NIfTI files in
their JSON header extension, HDF5 files in their attributes
(`dicom2nifti series/ image.nii`). The other formats have no place for it.

## Writing series

A new series is written like a file of the other formats, with the directory
of the series as file name. The name of a directory tells no format, so the
format has to be given: `CMedIODataFactory::createForWriting(name,
CMedIOData::DICOM)`, `medioConvert --format dicom` or the programs
`<source>2dicom` (`ecat2dicom image.v series/`), `pmedio.save(path, image,
format=pmedio.Format.DICOM)` and `pmedio.create(...)`, `writeMedio(image, path,
format = "dicom")`.

```cpp
CMedIOData* series = CMedIODataFactory::createForWriting("study/new-series", CMedIOData::DICOM);
if(series->open(QIODevice::WriteOnly) &&
   series->writeMainHeader(*mainHeader) &&            // of any format, e.g. the one of the source file
   series->writeVolume(volume, 1)) {                  // all frames of the main header
  if(static_cast<CDicomFile*>(series)->finish() == false)
    qWarning() << static_cast<CDicomFile*>(series)->openError();
}
```

### Only PET images so far

The images are written as PET images (Positron Emission Tomography Image
Storage, modality `PT`), which is what the other formats of libmedio hold. An
image that says it is of another modality (`Modality` in the section `DICOM`
of its attributes, e.g. a CT or MR series that was read or converted) is
refused with the reason in `openError()`, and nothing is written: its images
would need the modules of their own information object. Writing MR and CT
series is to follow; the Enhanced (multi-frame) objects are not written
either.

### The directory

- The images are the files `IM000001.dcm`, `IM000002.dcm`, ... of the
  directory: frame 1 with its slices, then frame 2 and so on (the number is the
  Image Index and the Instance Number).
- They are written into a temporary directory next to the one of the series,
  which gets its name when the series is closed (`finish()`, `close()`) and
  its main header and all frames of the main header were written without an
  error. Until then, and if writing fails or frames are missing, there is no
  new directory.
- An existing directory is replaced if it is empty or holds nothing but the
  images of one DICOM series, and only when the new series is complete. A
  series is not written into a directory with other files or sub directories,
  not over a file, and not into a directory whose parent does not exist.

### The images

Every image is a DICOM file (PS3.10) in explicit VR little endian with one
slice:

- **Values**: 16 bit integers (signed) with the Rescale Slope of the slice and
  Rescale Intercept 0, as PET images have them. 16 bit integers without
  intercept are written as they are, with the scale factors of their slices,
  so that a series that is read and written again and the images of ECAT7 and
  Interfile files keep their stored values. Whole numbers that fit into 16 bits
  are written as they are with slope 1 (counts, labels). All other values are
  rounded to 16 bits slice by slice: the largest absolute value of a slice is
  32767, so that the values of a slice are off by at most 1/65534 of it
  (1.5e-5). Values that are no numbers are written as 0, infinite ones as the
  largest and smallest integer.
- **Geometry**: Image Orientation (Patient), Pixel Spacing and the Image
  Position (Patient) and Slice Location of every slice from the affine of the
  volume, so that every voxel is at its position, also with oblique axes and
  with slices that are not stacked along their normal (a tilted gantry). Rows
  and columns of DICOM images are orthogonal: a volume with sheared rows and
  columns is resampled onto the patient axes like for the formats without
  rotation (or refused, see
  [Images with oblique voxel axes](format-independent-access.md#images-with-oblique-voxel-axes)).
  All frames have the same matrix size.
- **Identifiers**: the series and every image get new UIDs (Series Instance
  UID, SOP Instance UID: `2.25.` and the number of a UUID), as the new images
  are not those of another series; a `SeriesInstanceUID` of the attributes is
  not used. `StudyInstanceUID` and `FrameOfReferenceUID` of the attributes are
  kept, so that the new series stays in the study and in the coordinate system
  of its source; without them they are new as well.
- **Times**: Series Date and Series Time are the reference of the frame times.
  They are those of the section `DICOM`, otherwise the `AcquisitionDateTime` of
  the attributes (its time zone is written as Timezone Offset From UTC),
  otherwise the time the series is written at (UTC). Acquisition Date and
  Acquisition Time of the images of a frame are those of the sections,
  otherwise the reference plus the start of the frame. Actual Frame Duration is
  the duration of the frame. Frame Reference Time is the one of the attributes
  if it is the time the activity has its mean of the frame at or the middle of
  the frame, otherwise the time of the mean (the middle, if no half life is
  known), so that the frame is read with its start again.
- **Attributes**: the header attributes are written as their elements, and the
  section `DICOM` of the main attributes and of the frames with all of its
  elements, also the private ones, without those that describe the layout of
  an image (see above), which are made anew. Text is written in UTF-8
  (Specific Character Set `ISO_IR 192`, if it has characters beyond ASCII).
- **What a PET image has to have**: elements the attributes do not give get a
  default (Series Type `DYNAMIC\IMAGE` with several frames and
  `STATIC\IMAGE` with one, Units `NONE`, Counts Source `EMISSION`, Decay
  Correction `START` if Corrected Image has `DECY`, otherwise `NONE`, Image
  Type `DERIVED\PRIMARY`) or are written without a value where DICOM allows
  that (patient, study, the radiopharmaceutical). Decay Factor is written for
  decay corrected images: the one of the attributes, or the factor of the half
  life for a correction to the start of the series.

Limits of what is written, known from checking the series with `dciodvfy`
(dicom3tools):

- A radionuclide the attributes give by its name only is written as a code
  item without code value, as codes are not made up.
- Patient Position of the attributes is written next to the Patient
  Orientation Code Sequence, which a PET series always has (without items if
  the attributes do not give it), as scanners do it.
- Images of ECAT7 files have no `DecayCorrection` attribute: they are written
  with Decay Correction `NONE` and without Decay Factor unless the attributes
  are set.

## Classes

| Class | |
| --- | --- |
| `CDicomFile` | a series: `seriesOf()`, `setSeriesInstanceUID()`, `openError()`, `numFrames()`, `seriesFileNames()`, `readMainHeader()`, `readSubHeader()`, `readMatrix()`; a new series: `writeMainHeader()`, `writeMatrix()`, `finish()` |
| `CDicomMainHeader` | number of frames and slices, modality, SOP class and the attributes of the series |
| `CDicomFrameHeader` | a volume: dimensions, data type, scale factors, intercept, affine, frame times and its attributes |

`CDicomFile::readMatrix(data, frameHeader, frame)` gives the stored values of a
volume (columns × rows × slices, the columns running fastest) with its header.
The format independent methods of `CMedIOData` (`readVolume()`,
`readMatrix(data, header, format, frame)`, `readMainHeader(header, format)`,
`readAttributes()`) give the series in the representation of the other
formats, which is how `medioConvert` (`dicom2nifti`, `dicom2ecat`, ...)
converts them. `writeMainHeader(mainHeader)` and `writeMatrix(data,
frameHeader, frame)` write a new series from the native headers; the format
independent methods (`writeMainHeader(header)`, `writeVolume()`,
`writeMatrix(data, header, frame)`) take the headers and volumes of all
formats (`ecat2dicom`, `nifti2dicom`, ...).

## Test data

The series of `testsuite/data/dicom` are read and compared with the values
pydicom reads from them (`testsuite/data/tools/make_expected.py`); synthetic
series made with pydicom (`testsuite/dicom/data/generate_fixtures.py`) cover
oblique and sheared volumes, the transfer syntaxes, data types and the order of
slices and volumes. The section `DICOM` of the attributes is compared with the
elements as `testsuite/dicom/data/dicom_section.py` makes them with pydicom,
for the synthetic series and for those of the test data.

Written series are compared with what was written by reading their files
element by element (`testsuite/dicom/testDicomWriter.cpp`), and with pydicom
in the tests of the Python bindings (`python/tests/test_dicom_write.py`): the
value of every pixel at its position in the patient coordinate system, the
times and the elements of the images, also for the images of the test data
against the values nibabel and pydicom read from their sources.
