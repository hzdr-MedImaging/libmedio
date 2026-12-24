# DICOM

libmedio reads and writes the images of a DICOM series like the image files of
the other formats: as frames with their voxels, scaling, positions, frame times
and header attributes (`CDicomFile`, `CMedIOData::DICOM`). No DICOM toolkit is
needed: the data dictionary and the reader and writer of DICOM files (PS3.10)
are part of the library.

Series of any modality are read. Written are series of PET, CT and MR images
(modality `PT`, `CT`, `MR`), see [Writing series](#writing-series): as one
file per slice in a directory, or as one file with all slices and frames, a
multi-frame image (see
[One file: a multi-frame image](#one-file-a-multi-frame-image)), without
compression or with the lossless compression RLE Lossless (see
[Compression](#compression)).

## Series and files

DICOM stores an image as a series of files, one per slice and, for a dynamic
study, per frame, which are usually held in one directory; a multi-frame image
holds many or all slices of a series in one file (see
[Multi-frame images](#multi-frame-images)). The file name of a
`CDicomFile` (and of `CMedIODataFactory::create()`, `pmedio.open()`,
`readMedio()`, `medioConvert`) is

- the directory of the series,
- any file of the series, or
- the `DICOMDIR` of a medium or its directory, see [Media](#media).

The images of the series are the files of that directory with the same Series
Instance UID (0020,000E). Sub directories are not searched, the names of the
files do not matter, and files that are no DICOM images (a `DICOMDIR`, reports,
other files) are left out. A directory that holds several series cannot be
opened as such: give a file of the series, or choose it with
`CDicomFile::setSeriesInstanceUID()`; `CDicomFile::seriesOf()` lists the series
of a directory with their modality, description, number and number of images
(the frames of a multi-frame image are images).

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

### Media

A medium (a CD, an export of a PACS) holds its files in directories of its own,
with a `DICOMDIR` that lists them (PS3.10, PS3.3 annex F). It is opened with

- the `DICOMDIR`, or
- the directory that holds the `DICOMDIR`, if that directory has no images
  itself (a directory with images is the directory of their series, as above).

The images are then those of the files the records of the `DICOMDIR` refer to
with their Referenced File ID (0004,1500), whatever the directories of the
medium hold besides. Records that are not in use any more (Record In-use Flag
(0004,1410) 0) are left out. The names of the records are upper case, which a
copy of a medium does not always keep: files are also found if the case of
their names differs. A medium usually holds several series:
`CDicomFile::seriesOf()` lists them, `setSeriesInstanceUID()` chooses one, and
a file or the directory of a series opens it as before, without the
`DICOMDIR`.

```cpp
foreach(const CDicomFile::Series& series, CDicomFile::seriesOf("/media/cdrom/DICOMDIR")) {
  CDicomFile file("/media/cdrom/DICOMDIR");
  file.setSeriesInstanceUID(series.instanceUID);
  if(file.open(QIODevice::ReadOnly))
    ...
}
```

The series of the files are told by the files themselves (their Series
Instance UID), not by the records of the series, so that all files of a
`DICOMDIR` are looked at to list or open its series. A series is only opened if
all files the `DICOMDIR` refers to exist, as a missing one can be an image of
it (`openError()`: "... refers to 2 files that do not exist"); the name of a
file must not lead out of the directory of the medium. A `DICOMDIR` is not
written.

## What is read

- Grey scale images (one sample per pixel) with 8, 16 or 32 bit integers,
  signed or unsigned, and floating point values (Float Pixel Data, Double Float
  Pixel Data), of any modality, with Image Position (Patient), Image Orientation
  (Patient) and Pixel Spacing.
- The transfer syntaxes without compression: implicit VR little endian,
  explicit VR little endian, explicit VR big endian and deflated explicit VR
  little endian.
- Compressed pixel data of the transfer syntaxes RLE Lossless and JPEG
  Lossless (Process 14), see [Compressed pixel data](#compressed-pixel-data).
- Bits Stored and High Bit: values that do not fill their Bits Allocated are
  taken from their bits, with their sign.
- Multi-frame images whose frames are slices: images with functional groups
  (Enhanced PET, MR and CT, the legacy converted images), reconstructed
  tomographic NM images and RT Dose, see
  [Multi-frame images](#multi-frame-images).

Not read yet: pixel data compressed with other methods (the other JPEG
processes, JPEG-LS, JPEG 2000, ...), colour images, and multi-frame images
whose frames have no positions (planar NM images, ultrasound, secondary
captures). `openError()` says why a series cannot be read. See
[Limits and open points](#limits-and-open-points) for what is planned.

### Multi-frame images

Every frame of a multi-frame image is an image of the series, as if it was a
file of its own: its frames are sorted into the volumes like the images of a
series of single images, in whichever order the file stores them. A series can
consist of one multi-frame image, of several ones (e.g. one per volume or per
part of a volume), and `CDicomFile::seriesFileNames()` gives each of their
files once. Only the frames that are needed are read from a file.

- **Images with functional groups** (Enhanced PET, Enhanced MR, Enhanced CT,
  Legacy Converted Enhanced PET/MR/CT and other objects with a Shared and a
  Per-Frame Functional Groups Sequence): the elements of a frame are the
  elements of the image without its functional groups, then the functional
  groups all frames share, then those of the frame. The functional groups that
  hold what libmedio reads of an image are taken apart into the elements of
  their item, as an image of a series of single images has them: Pixel Measures
  (Pixel Spacing, Slice Thickness), Plane Position and Plane Orientation (Image
  Position and Orientation (Patient)), Pixel Value Transformation (Rescale Slope
  and Intercept), Frame VOI LUT (Window Center and Width), Frame Content (the
  times and indices of the frame), PET Frame
  Correction Factors (Decay Factor, Dead Time Factor, ...) and the unassigned
  converted attributes of legacy converted images, which hold the elements of
  the images they were made of (Frame Reference Time, Actual Frame Duration,
  Image Index, Units, ...). All other functional groups stay the sequences they
  are (`MREchoSequence`, `PETFrameTypeSequence`, ...).
  - Without a Pixel Value Transformation the values are scaled with the slope
    and intercept of the first Real World Value Mapping of the frame, if it has
    one.
  - The duration of a frame is its Actual Frame Duration or, without one, its
    Frame Acquisition Duration; the acquisition time of a frame is its Frame
    Acquisition DateTime (or Frame Reference DateTime).
  - Frames at the same position are put in order like images (see
    [Volumes](#volumes)), with the Temporal Position Index in place of the
    Temporal Position Identifier, and last by their Dimension Index Values
    without the index of the position in the stack (In-Stack Position Number
    or Image Position (Patient)), e.g. the echoes of an MR image.
  - The attribute `Units` of an image without Units is the unit of its first
    Real World Value Mapping, if that is a UCUM code of the PET units
    (`Bq/ml` is `BQML`, `{counts}` is `CNTS`, `g/ml` is `GML`, ...), and
    `AcquisitionDateTime` of an image without one is the Frame Acquisition
    DateTime of its first frame.
  - The corrections of an Enhanced PET image, which tells each of them with an
    element of its own (PS3.3 C.8.22.3), are the attributes a PET image of a
    series of single images has, if the image does not have their elements:
    - `CorrectedImage` has the term of every correction the image says to be
      made (`YES`), in this order: `DECY` (Decay Corrected), `ATTN` (Attenuation
      Corrected), `SCAT` (Scatter Corrected), `DTIM` (Dead Time Corrected),
      `MOTN` (Gantry Motion Corrected), `PMOT` (Patient Motion Corrected), `CLN`
      (Count Loss Normalization Corrected), `RAN` (Randoms Corrected), `RADL`
      (Non-uniform Radial Sampling Corrected), `DCAL` (Sensitivity Calibrated),
      `NORM` (Detector Normalization Correction).
    - `DecayCorrection` is `NONE` if Decay Corrected is `NO`. If it is `YES`, it
      tells the time of Decay Correction DateTime (the attribute
      `DecayCorrectionDateTime`): `START` if that is the start of the
      acquisition (Acquisition DateTime) or the date and time of the series,
      `ADMIN` if it is the start of the administration (Radiopharmaceutical
      Start DateTime), each within a second. The times are compared with their
      time zones (their own one or Timezone Offset From UTC); a time with a
      zone is not compared with one without. DICOM has no term for another
      time: then there is no `DecayCorrection`, `CorrectedImage` has `DECY`
      and `DecayCorrectionDateTime` tells the time.
    So a series of single images written of an Enhanced PET image has its
    corrections.
  - The other elements of the Enhanced objects are given as they are, in the
    section `DICOM`, also those of the corrections; they are not translated
    into the elements and attributes of the single images (e.g. the
    Reconstruction Algorithm of the PET Reconstruction Sequence is not the
    attribute `ReconstructionMethod`). A series of single CT or MR images that
    is written of an Enhanced CT or MR image gets the elements of single images
    then, see [Images of Enhanced MR and CT images](#images-of-enhanced-mr-and-ct-images).
- **NM images**: reconstructed tomographic images (Image Type `RECON TOMO` and
  `RECON GATED TOMO`). The first slice has the Image Position and Orientation
  (Patient) of the Detector Information Sequence, the slice of every frame is
  the one of the Slice Vector, at the Spacing Between Slices (or Slice
  Thickness) along the normal of the first slice, against the normal if the
  spacing is negative. Frames of the same slice (time slots, R-R intervals,
  energy windows, ...) are separate volumes in the order of the frames, which
  is the one of the vectors of the Frame Increment Pointer. Planar images
  (`STATIC`, `DYNAMIC`, `WHOLE BODY`, `GATED`) and projections (`TOMO`,
  `GATED TOMO`) are no volumes and are not read.
- **RT Dose**: the planes at the offsets of the Grid Frame Offset Vector from
  the Image Position (Patient), along the normal of the planes if the first
  offset is 0, otherwise as the z coordinates of axial planes. The values are
  scaled with Dose Grid Scaling.

### Compressed pixel data

Compressed pixel data is stored in fragments (encapsulated pixel data, PS3.5
A.4). libmedio decodes the frames of these transfer syntaxes itself, without
further libraries:

| Transfer syntax | UID | |
| --- | --- | --- |
| RLE Lossless | `1.2.840.10008.1.2.5` | values of 8, 16 or 32 bits |
| JPEG Lossless, Non-Hierarchical (Process 14) | `1.2.840.10008.1.2.4.57` | samples of 2 to 16 bits, all predictors (Selection Values 1 to 7), point transforms, restart intervals of whole lines |
| JPEG Lossless, Non-Hierarchical, First-Order Prediction (Process 14, Selection Value 1) | `1.2.840.10008.1.2.4.70` | the same with the predictor 1 |

Both methods are lossless: the values read are those of the images before
they were compressed, and they are given like the values of images without
compression (data type, Bits Stored and High Bit, scaling). A frame is decoded
when its volume is read; a frame that cannot be decoded (a damaged file) makes
reading the volume fail.

The fragments of the frames of a multi-frame image are found with the Basic
Offset Table of the pixel data or with the Extended Offset Table (7FE0,0001).
Without these tables every frame has one fragment, as RLE Lossless requires
it; the frames of JPEG images may have several fragments, and a frame ends
with the fragment that ends its JPEG image (the marker EOI).

Series of the other transfer syntaxes with compressed pixel data are not
opened, and `openError()` names the transfer syntax: JPEG Baseline and
Extended (lossy), JPEG-LS, JPEG 2000, High-Throughput JPEG 2000, JPEG XL, the
video formats and Encapsulated Uncompressed Explicit VR Little Endian. They
need codecs libmedio does not have; such series can be decompressed with other
tools before they are read (e.g. `gdcmconv --raw` of GDCM, `dcmdjpeg` or
`dcmdjpls` of DCMTK). Reading them is an open point, see
[Limits and open points](#limits-and-open-points).

Series are [written](#writing-series) without compression, also those that
were read from compressed images, unless a compression is asked for: RLE
Lossless is the one libmedio writes, see [Compression](#compression).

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
  Acquisition Number, Instance Number (and for the frames of multi-frame
  images their Dimension Index Values or, for NM images, their order).
- A series is only read if its images are the slices of volumes: every
  position has the same number of images, and the slices are equidistant
  (within 5 % of their distance). A series with a missing slice is not read.
  A damaged DICOM file in the directory fails the series as well, as it can be
  one of its images.

Gated series are read as volumes as well, in the order of the values above:
the time slots of a gated PET series (Series Type `GATED`) by their Image
Index, the phases of an MR series by their Trigger Time. The volumes of the
time slots are the frames `1..n` like the frames of a dynamic series; what
tells them apart is in the attributes: the Series Type of the main attributes,
and Trigger Time (0018,1060) in the section `DICOM` of every frame (Frame
Time, the numbers of time slots and R-R intervals and the other elements of
the gating are the same in all images and in the section of the main
attributes). The time slots of a gated PET series were acquired during the
same time: their frames have the same start and duration.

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

#### Counts of Philips PET images

PET images of Philips can have their values in counts (Units `CNTS`), with the
factors to other units in private elements of the creator `Philips PET Private
Group` (group 7053). Such a series is read in the unit of its factor, so that
its values are those of the other formats:

| Private element | | Read as |
| --- | --- | --- |
| (7053,xx09) | Activity Concentration Scale Factor | Bq/ml: `Units` is `BQML` |
| (7053,xx00) | SUV Scale Factor | the SUV of the body weight (g/ml): `Units` is `GML`; used if the image has no factor to Bq/ml (none, or 0) |

The scale factors of the slices and the intercept of the volume are the Rescale
Slope and Rescale Intercept times the factor; the stored values are those of
the images. The attribute `Units` tells the unit the values have, the private
elements stay in the section `DICOM`. Images in counts without these elements,
and images in other units, are read as they are. A series is not read if only
some of its images have the factor. The images of other manufacturers (e.g.
GE) give their values in the unit of Units; their private elements, which some
programs use for the times of the SUV, are in the section `DICOM` like all
other elements.

### Frame times

The duration of a frame is the Actual Frame Duration of its images. Its start
comes from the Frame Reference Time, which is the time the activity of the
frame equals its mean, or, as many scanners give it, the middle of the frame:
libmedio takes the one with which the first frame starts with the series and
the frames follow each other. Series without these values get the start of
their volumes from their acquisition times, if these differ.

A volume whose slices were acquired at times of their own (the bed positions of
a whole body scan, a scan with continuous bed motion) lasts from the first
start to the last end of its slices. If the slices have different Acquisition
Times, these are their starts, and their Actual Frame Durations tell their
ends (the Frame Reference Time of a slice need not be the middle of its
acquisition, e.g. if it is weighted with the decay); otherwise the Frame
Reference Time of a slice is taken as the middle of its acquisition. The
duration is the one the slices give, which can differ from the nominal
duration of the scan. The values of the slices are kept, see
[The values of the slices](#the-values-of-the-slices).

## Header attributes

The [format independent header attributes](header-attributes.md) of a series
are the DICOM elements of the first slice of its first volume; the frame
attributes (`FrameReferenceTime`, `DecayFactor`, `DeadTimeFactor`,
`ScatterFractionFactor`) are those of the first slice of every volume, if all
slices of the volume have the same value (see
[The values of the slices](#the-values-of-the-slices) for those that differ),
and `ActualFrameDuration` is the duration of the volume. Two attributes
are made of other elements if the series does not have them:

- `AcquisitionDateTime` of Acquisition Date and Acquisition Time (of the slice
  of the first volume that was acquired first, if its slices have acquisition
  times of their own),
- `RadiopharmaceuticalStartDateTime` of Radiopharmaceutical Start Time, on the
  day of the series or, if that time is later than the time of the series, on
  the day before.

Both get the time zone of Timezone Offset From UTC if the series has it; without
it they have none, as DICOM times are the local time of the scanner: they are
given as the series has them (`2026-11-13T16:50:04.958`) and are not converted.
The offset itself is the attribute `TimezoneOffsetFromUTC` (`+0100`). The
images of other formats can have their times in UTC (Siemens Interfile:
`2026-11-13T15:50:04Z`); see [Writing series](#writing-series) for the zone a
series is written in.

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
  series (a series with one volume has no sections of its frames). Elements
  that differ between the slices of a volume are given with the slices, see
  [The values of the slices](#the-values-of-the-slices).
- Left out are the elements the attributes give (`PatientWeight`, ...; an
  element whose value is no value of its attribute, e.g. an empty one, is
  kept, and so is a code sequence with more than the code of its attribute),
  and the elements that describe what the volumes give: the matrix and the
  stored values (Rows, Columns, Bits Allocated, Samples per Pixel, ...), their
  scaling (Rescale Slope and Intercept, Smallest and Largest Image Pixel
  Value), the position and the order of the images (Image Position and
  Orientation (Patient), Pixel Spacing, Slice Location, Spacing Between Slices,
  Instance Number, Image Index, Number of Slices, Number of Time Slices, Number
  of Temporal Positions), SOP Instance UID and Specific Character Set. Of a
  multi-frame image also what describes its frames: Number of Frames, the
  Shared and Per-Frame Functional Groups Sequences (their elements are those
  of the frames, see [Multi-frame images](#multi-frame-images)), the
  dimensions and stacks (Dimension Organization and Dimension Index Sequence,
  Dimension Index Values, Stack ID, In-Stack Position Number), the vectors of
  an NM image (Slice Vector, Time Slot Vector, ...), and the Grid Frame Offset
  Vector and Dose Grid Scaling of RT Dose. Group lengths, overlays and curves
  are left out as well, and values of more than 1 MiB (in the section of a
  frame: of more than 4096 bytes).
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

### The values of the slices

The images of a volume usually differ only in what describes their pixels and
their position. In some series they differ in more: every slice of a whole
body scan with continuous bed motion was in the field of view at another time,
so that its images have their own Acquisition Time, Actual Frame Duration,
Frame Reference Time and Decay Factor, and the images of a part of the scan
their Scatter Fraction Factor. A frame has one value of each attribute, which
can only be the value of all of its slices. Therefore

- the attributes of a frame have none of the frame attributes its slices
  differ in (`ActualFrameDuration` is the duration of the whole volume, see
  [Frame times](#frame-times)), and
- they have `Slices`: an array with an object per slice, in the order of the
  planes of the volume. The object of a slice holds the frame attributes and,
  as section `DICOM`, the other elements the slice has and not all slices of
  the volume with the same value (values of more than 256 bytes are left out),
  and `ImagePositionPatient`, the position of the slice:

```json
{
  "ActualFrameDuration": 435000,
  "Slices": [
    {"ImagePositionPatient": [-362.142, -541.255, -1026.0], "ActualFrameDuration": 59085,
     "FrameReferenceTime": 405442.2, "DecayFactor": 1.04359, "ScatterFractionFactor": 24.9,
     "DICOM": {"AcquisitionTime": "165620.873"}},
    ...
  ]
}
```

The values are given as the images have them. The DICOM series the Siemens
software (IF2Dicom) makes of scans with continuous bed motion in the scan
direction "out" have the times and factors of the slices in the reverse order
of the slices (the slice at the head with those of the slice at the feet, see
[Interfile](interfile.md#images-of-siemens-reconstructions)): libmedio reads
them as they are, and does not correct them.

A frame whose slices differ in nothing but their pixels and positions has no
`Slices`, which is the case for most series. `Slices` is kept like the section
`DICOM` (by the header objects, the conversions, NIfTI and HDF5 files), and a
DICOM series written from such a frame has the values of every slice again,
see [Writing series](#writing-series).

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

### PET, CT and MR images

The images are written as PET images (Positron Emission Tomography Image
Storage, modality `PT`), which is what the other formats of libmedio hold,
unless the image says it is a CT or MR image (`Modality` `CT` or `MR` in the
section `DICOM` of its attributes, as a CT or MR series that was read has it,
or `CDicomMainHeader::setModality()`): then they are CT images (CT Image
Storage) or MR images (MR Image Storage), see
[CT and MR images](#ct-and-mr-images). An image of another modality (NM, RT
Dose, `OT`, ...) is refused with the reason in `openError()`, and nothing is
written: its images would need the modules of their own information object.
A PET series that was read from a multi-frame image
(Enhanced PET, a legacy converted image) is written as a series of single PET
images, one file per frame of the source: with the elements of its frames, but
without its functional groups and dimensions, and with the times of its frames
as Acquisition Date and Time, Frame Reference Time and Actual Frame Duration
of the images; or as a multi-frame image again, see below.

### One file: a multi-frame image

A series of single images has a file per slice, and per slice of every frame:
hundreds or thousands of small files that repeat what the series says in each
of them. DICOM also has images that hold all slices and frames of a series in
one file, with what all of them share given once and what they differ in given
per frame (the Enhanced multi-frame images with their functional groups, see
[Multi-frame images](#multi-frame-images)). libmedio writes such an image if
the name of the new file has the extension `.dcm` instead of naming a
directory:

```cpp
CMedIOData* image = CMedIODataFactory::createForWriting("study/pet.dcm");   // the format of the name
```

`ecat2dicom image.v pet.dcm`, `medioConvert image.nii pet.dcm`,
`pmedio.save("pet.dcm", image)` and `writeMedio(image, "pet.dcm")` do the
same; the extension tells the format, so that it need not be given. Everything
said about the series of single images holds for the multi-frame image as well
(values, geometry, identifiers, times, attributes, the values of the slices):
its frames are the images such a series has.

- **The object** is a Legacy Converted Enhanced PET Image (SOP Class
  `1.2.840.10008.5.1.4.1.1.128.1`, PS3.3 A.72), the multi-frame image DICOM
  defines for images that are converted: it needs no more than a PET image
  has. A CT or MR series is written as Legacy Converted Enhanced CT Image
  (`1.2.840.10008.5.1.4.1.1.2.2`, A.70) or Legacy Converted Enhanced MR Image
  (`1.2.840.10008.5.1.4.1.1.4.4`, A.71), see
  [CT and MR images](#ct-and-mr-images) for what differs. The Enhanced PET Image (`1.2.840.10008.5.1.4.1.1.130`) is the object
  of scanners: it requires some 30 more elements the images of other formats
  cannot give (the anatomic region as a code, the codes of the
  radiopharmaceutical and of its administration, the serial number of the
  scanner, the table motion, the source of the attenuation correction, ...),
  and is not written.
- **What all frames share** is an element of the image (patient, study, series,
  equipment) or of the functional groups all frames share: Pixel Measures
  (Pixel Spacing, Slice Thickness, Spacing Between Slices), Plane Orientation,
  PET Frame Type, and as Unassigned Shared Converted Attributes all other
  elements of the PET images that are the same in all of them (Units, Series
  Type, Decay Correction, the radiopharmaceutical, private elements, ...).
- **Every frame** has its Plane Position, its Pixel Value Transformation (the
  Rescale Slope of its slice), its Frame Content (the start of its acquisition
  as Frame Acquisition DateTime, Frame Reference DateTime, Frame Acquisition
  Duration, and its place in the dimensions) and as Unassigned Per-Frame
  Converted Attributes the elements of its PET image that are not the same in
  all images (Image Index, Frame Reference Time, Actual Frame Duration, Decay
  Factor, the values of its slice, ...). This is how DICOM converts series of
  single images into such images (PS3.4), and how they are converted back:
  libmedio reads the image as the series of these PET images.
- **Dimensions**: the frames are in the order of the images of a series, frame
  1 with its slices first, and tell their volume (Temporal Position Index) and
  their slice (In-Stack Position Number) as Dimension Index Values, so that
  other programs put them into volumes.
- **Window**: the frames have the Window Center and Width of the images of the
  source, if it has them; otherwise one window for all frames that shows all
  of their values.
- **The file** gets its name when the image is complete, like the directory of
  a series; nothing is left behind otherwise. An existing file is replaced if
  it is a multi-frame image itself; other files are not (an image of a series
  of single images, files that are no DICOM files), and a directory with the
  extension `.dcm` is the directory of a series. A new file has the access
  rights the umask of the process gives (`0666 & ~umask`), one that replaces a
  file the rights of that file, whether it was writable or not (the rights of
  its directory decide whether a file can be replaced).

Limits:

- The pixels of a file without compression can have 4 GiB: an image with more
  (e.g. 100 frames of 600 slices of 220 x 220 pixels) is refused and has to be
  written with [compression](#compression), which has no such limit, or as a
  series of single images.
- The image has no Conversion Source Attributes, which refer to the single
  images a legacy converted image was made of: the images libmedio makes it of
  are no stored instances.
- All frames of an image have one Pixel Representation: the volumes of a CT or
  MR series with signed and with unsigned values are not written into one
  image (the volume that differs is refused, and nothing is written). A series
  that was read has one data type, so that this only concerns volumes made
  otherwise; a series of single images has them.
- Checked with `dciodvfy` (no errors for the images written of the test data),
  pydicom and highdicom, which read the images; `dcm2niix` reads their volumes
  and frames.

### Compression

The pixel data of the images is written without compression (explicit VR
little endian) unless a compression is asked for. libmedio writes one, RLE
Lossless (transfer syntax `1.2.840.10008.1.2.5`, PS3.5 annex G), which changes
no value and needs no further library:

```cpp
CDicomFile* series = static_cast<CDicomFile*>(CMedIODataFactory::createForWriting(name, CMedIOData::DICOM));
series->setCompression(CDicomFile::RLELossless);     // before the volumes are written
```

`medioConvert --compress` (`ecat2dicom --compress image.v series/`, also
`--compress=rle`), `pmedio.save(path, image, compression="rle")` and
`pmedio.create(..., compression="rle")`, `writeMedio(image, path, compression
= "rle")` do the same. It holds for the images of a series and for the frames
of a multi-frame image, of PET, CT and MR images alike; files of the other
formats have no such compression, and asking for it is an error there.

- **What is compressed** are the stored 16 bit values of every image or frame,
  nothing else: the data set of a compressed image has the elements of the
  image without compression, and the values, scale factors, positions, times
  and attributes that are read from it are the same.
- **RLE Lossless** stores the two bytes of the values of a frame as two
  segments, the more significant bytes first, and every row of a segment as
  runs: a byte to repeat up to 128 times, or up to 128 bytes that are taken as
  they are. Equal values next to each other in a row become short (the
  background of an image, the more significant bytes of small values); the
  other bytes of an image stay as long as they are, plus a byte for every run.
  The pixel data of the PET images of the test data gets as small as 21 % to
  62 % of its size, the smaller the fewer of its voxels are in the body. An
  image without such a background does not get smaller: one whose values fill
  their 16 bits everywhere can grow by 1 % (a byte per 128), a small one with
  rows of some 30 voxels by 4 %. The lossless JPEG methods compress images
  better but need their codecs; libmedio reads JPEG Lossless and writes none
  of them.
- **The file** holds the pixel data in fragments (encapsulated pixel data,
  PS3.5 A.4): one fragment per frame behind the Basic Offset Table with the
  offset of every fragment, so that a frame of a multi-frame image is found
  without reading the frames before it. The table is left empty if the
  fragments have more than 4 GiB and an offset does not fit its 32 bits; the
  frames are told apart by their fragments then, as RLE Lossless has one per
  frame. There is no limit of 4 GiB for the pixels of a compressed image: the
  frames are compressed one by one when the image is finished, into a file
  next to the new one that is removed again.
- **Other programs** have to know the transfer syntax: pydicom, DCMTK
  (`dcmdrle` writes the images without compression), GDCM and the viewers
  based on them read RLE Lossless; some programs read no compressed images at
  all, which is why it is no default. Checked with pydicom and DCMTK, which
  decode the pixels of the images written without compression, and with
  `dciodvfy`.

### The directory

- The images are the files `IM000001.dcm`, `IM000002.dcm`, ... of the
  directory: frame 1 with its slices, then frame 2 and so on (the number is the
  Image Index and the Instance Number).
- They are written into a temporary directory next to the one of the series,
  which gets its name when the series is closed (`finish()`, `close()`) and
  its main header and all frames of the main header were written without an
  error. Until then, and if writing fails or frames are missing, there is no
  new directory. A series that is aborted (`CDicomFile::abort()`, an exception
  in a `with` block of `pmedio.create()`) is not completed either, also if all
  of its frames were written: nothing of it is left, and an existing series
  stays as it is.
- An existing directory is replaced if it is empty or holds nothing but the
  images of one DICOM series, and only when the new series is complete. A
  series is not written into a directory with other files or sub directories,
  not over a file or a link (also not a link to the directory of a series,
  whose images would be removed), and not into a directory whose parent does
  not exist.
- **Access rights** (Unix): the directory and its files are created like every
  new directory and file, with the rights the umask of the process gives
  (`0777 & ~umask` and `0666 & ~umask`: `drwxrwx---` and `-rw-rw----` with the
  umask 007 of a directory a group shares), not for the user alone as a
  temporary directory usually is. A directory that replaces an existing one
  takes its access rights, with its set-group-ID and sticky bits, as a file
  that replaces one does; the files in it are new files with the rights of the
  umask. Its owner and group are those of a new directory.

  As for a file, the rights of the parent directory decide whether a directory
  can be replaced, not its own: also one that is not writable (e.g. `0550`,
  `0500`) is replaced, and the new directory has its rights. The directory that
  is replaced is removed with all of its images; nothing of it is left, also not
  under another name. Its images need no rights for that, and a directory of
  the process that is not writable gets the rights of its owner before it is
  removed (it has been replaced already). Whether this can be done is checked
  before anything is written, when the series is opened and again before it
  gets its directory: a directory whose images the process cannot remove (one
  of another user that is not writable for the process, or one with the
  sticky bit whose images belong to others) is not replaced, and the series
  is refused with the reason (`cannot replace the directory …: its images
  cannot be removed`; in Python an `OSError`), as is one that cannot be read,
  whose images cannot be checked (`the directory … cannot be read: it is not
  replaced`). The existing directory stays as it is then, and nothing is
  written (all or nothing). Should the directory be changed after the last
  check so that it cannot be removed, the new series stays and a warning
  names the directory that is left.

### The images

Every image is a DICOM file (PS3.10) in explicit VR little endian with one
slice (with [compression](#compression): its pixel data as RLE Lossless):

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
  All frames have the same matrix size. NIfTI and ECAT7 files store the sizes
  and positions of their voxels as 32 bit floating point values: an image read
  from one of them (its attributes have the section `NIfTI` or `ECAT7`) is
  written with the seven significant digits such values have, so that a series
  that went through a NIfTI file has its decimal values again (Pixel Spacing
  `3.3` and the position `-362.142`, not `3.30000019073486` and
  `-362.14202880859`, the digits of the 64 bit values they are read into). The
  positions of the slices have the decimals of the largest one. A pixel is
  then at the position the file gives within 5e-7 of the sizes and positions
  (some nanometres). The values of other images (DICOM, Interfile, images made
  in a program) are written as they are.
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
  otherwise the reference plus the start of the frame; Content Date and
  Content Time of an image are those of the sections, otherwise its
  Acquisition Date and Time. Study Date and Study Time are those of the
  section `DICOM` (`"DICOM": {"StudyDate": "20261113", "StudyTime":
  "164648.898"}`, e.g. the start of the study of the CT of a PET/CT), otherwise
  those of the series.
- **Time zone**: the times of the day of DICOM have no time zone of their own;
  the series tells it with Timezone Offset From UTC. With the attribute
  `TimezoneOffsetFromUTC` (`+0100`) all times of the series are written in that
  zone, with that offset: an `AcquisitionDateTime` of `2026-11-13T15:50:04Z`
  becomes the Series Time `165004`, the start of the administration and the
  dates with times (Radiopharmaceutical Start DateTime, Decay Correction
  DateTime) likewise, so that the series has the times of the clock of the
  scanner, as the series of the scanners have them. Without the attribute the
  times are in the zone of `AcquisitionDateTime` (UTC for images of Siemens
  Interfile headers: `+0000`). Times of the attributes without a zone are
  written as they are. Actual Frame Duration is
  the duration of the frame. Frame Reference Time is the one of the attributes
  if it is the time the activity has its mean of the frame at or the middle of
  the frame, otherwise the time of the mean (the middle, if no half life is
  known), so that the frame is read with its start again.
- **Attributes**: the header attributes are written as their elements, and the
  section `DICOM` of the main attributes and of the frames with all of its
  elements, also the private ones, without those that describe the layout of
  an image (see above), which are made anew. Text is written in UTF-8
  (Specific Character Set `ISO_IR 192`, if it has characters beyond ASCII).
- **The values of the slices**: if the attributes of a frame have `Slices`
  (see [The values of the slices](#the-values-of-the-slices)), every image
  gets the frame attributes and the elements of the slice at its position, in
  place of those of the frame, so that a series with times and factors of its
  slices (continuous bed motion) keeps them when it is read and written again,
  also through a NIfTI file. The slices are told by their positions, not by
  their order. A slice that has a Frame Reference Time and a duration of its
  own, but no Acquisition Time (the slices of a Siemens Interfile image with
  continuous bed motion), gets the Acquisition Date and Time its Frame
  Reference Time gives as the middle of its acquisition. If the slices of the volume are not at these positions any more
  (a volume that was resampled, turned or cut), the values of the slices are
  not written (a warning is logged), and the images get those of the frame:
  its start and duration, the Frame Reference Time and, for a decay correction
  to the start of the series, the Decay Factor that follow from them.
- **Gated series**: a series whose attributes say Series Type `GATED` stays a
  gated series: its frames are written as the time slots of its R-R intervals
  (Number of Time Slots and Number of R-R Intervals of the source if their
  product is the number of frames, otherwise all frames as the time slots of
  one R-R interval), with the Image Index of DICOM for them. Trigger Time and
  Frame Time, which the images of a gated series have to have, are those of
  the section `DICOM` of the frames and of the main attributes, as a gated
  series read from DICOM has them; frames without them are written without
  (a warning is logged). A gated series read and written again has its time
  slots with their times.
- **What a PET image has to have**: elements the attributes do not give get a
  default (Series Type `DYNAMIC\IMAGE` with several frames, if the series is
  not gated, and `STATIC\IMAGE` with one, Units `NONE`, Counts Source
  `EMISSION`, Decay
  Correction `NONE` if Corrected Image has no `DECY`, otherwise `START`, or
  `ADMIN` if `DecayCorrectionDateTime` is the start of the administration, Image
  Type `DERIVED\PRIMARY`, Collimator Type `NONE`, Slice Thickness the distance
  of the slices) or are written without a value where DICOM allows
  that (patient, study, the radiopharmaceutical). The section `DICOM` of the
  attributes gives the elements that have no attribute of their own, also these:
  `"DICOM": {"ImageType": ["ORIGINAL", "PRIMARY"], "SliceThickness": 2,
  "CollimatorType": "RING", "AcquisitionNumber": 101001}` for a series made by a
  reconstruction with a filter of 2 mm, of a scanner with septa. Number of Time
  Slices is an element of dynamic series only.
- **The radionuclide**: a radionuclide the attributes give by its name only
  (the code meaning `^18^Fluorine` made of the isotope of an ECAT7 or Interfile
  file) is written with its code of the PET radionuclides of DICOM (PS3.16
  CID 4020: `77004003`, `SCT` for F-18; C-11, N-13, O-15, Cu-61, Cu-64, Ga-68,
  Rb-82, Zr-89, I-124 and the other ones of that context group). A code the
  attributes give, e.g. the one of a series that was read, is written as it
  is. Decay Factor is written for
  decay corrected images: the one of the attributes, or the factor of the half
  life for a correction to the start of the series.
- **Values decay corrected to another time**: DICOM has a term for values that
  are decay corrected to the start of the series (`START`: Series Date and
  Time, the reference of all times of a PET series) and to the start of the
  administration (`ADMIN`) only. If the attributes give no `DecayCorrection`
  and the values are corrected to another time (`DecayCorrectionDateTime`,
  e.g. of a Siemens Interfile image reconstructed with a reference time of its
  own), they are written **corrected to the start of the series**, so that
  `START` says what they are and every program that reads the series takes
  them for what they are:
  - the values are multiplied by 2<sup>-t/T</sup> for the time t from the time
    they are corrected to until the start of the series and the half life T (a
    series that starts 10 minutes after that time, F-18: 0.9388; a program
    reading `START` would take the values as they were for 6.5 % more);
  - the factor is one of the Rescale Slope of every image, which is written
    with the digits a decimal string has (at least 11): the stored values stay
    as they are. It is also the factor of a Decay Factor of the source, of the
    windows of its images and of their real world value mappings;
  - Decay Correction DateTime (0018,9701) is the start of the series, and a
    warning says that and by which factor the values were converted.

  This holds for values of an activity or of counts (Units `BQML`, `CNTS`,
  `CPS`, `PROPCNTS`, `PROPCPS`) of a radionuclide with a half life. Values of
  other units, e.g. standardized uptake values, are the same at every time,
  and without a half life there is no factor: they are written as they are,
  with `START`, the time they are corrected to as Decay Correction DateTime,
  and a warning. A `DecayCorrection` of the attributes is taken as it is:
  set `START` to write the values of such an image as they are. The other
  formats keep the values and their time.

Limits of what is written, known from checking the series with `dciodvfy`
(dicom3tools 1.00.snapshot.20240118; other versions may report more or less):

- A radionuclide that is no PET radionuclide of DICOM (PS3.16 CID 4020 has no
  code for it, e.g. La-133) and is given by its name only is written as a code
  item without code value, as codes are not made up.
- Number of Time Slices is not written for series that are not dynamic: PS3.3
  requires it for dynamic series, and `dciodvfy` reports it as an error in
  others (the series of some scanners have it with the value 1). In the same
  way Number of R-R Intervals and Number of Time Slots are only written for
  gated series, also if the source has them. Acquisition
  Number is an element of the source, it is not made up.
- Patient Position of the attributes is written next to the Patient
  Orientation Code Sequence, which a PET series always has (without items if
  the attributes do not give it), as scanners do it. PS3.3 C.7.3.1 only
  allows it without that sequence, and `dciodvfy` reports it as an error
  ("Shall not be present when PatientOrientationCodeSequence is present"). It
  is kept nevertheless, as programs read the position of the patient from it.
- Laterality is an element of the source, it is not made up. It is required if
  the examined body part is a paired one, which is not known of an image
  without Body Part Examined: `dciodvfy` reports it as missing in images that
  have neither.
- Images of ECAT7 files have no `DecayCorrection` attribute: they are written
  with Decay Correction `NONE` and without Decay Factor unless the attributes
  are set.
- Values that are decay corrected to another time than the start of the
  series or of the administration are converted to the start of the series
  only if they are an activity or counts and the half life is known (see
  above); otherwise `START` is written with the values and the Decay Factor of
  the source, and a warning is logged.

### CT and MR images

A series whose attributes say `Modality` `CT` or `MR` is written as a series of
CT or MR images, one file per slice like a PET series, with the elements of its
source (section `DICOM`). This is made for series that were read from DICOM and
are written again, e.g. after their values were changed; the other formats of
libmedio hold PET images and have no modality.

- **Stored values**: the images have the stored values of the volume if these
  are 16 bit integers, signed or unsigned (Pixel Representation), with the
  scale factor of every slice as Rescale Slope and the intercept of the volume
  as Rescale Intercept, so that a CT series with unsigned values and the
  intercept -1024 is written as it was read. Unsigned values have the number of
  bits they need, at least 12 (Bits Stored; the reader gives the values, not
  the number of their bits), signed ones 16. Other values (floating point
  numbers, values of images with different intercepts, which are read as
  float32) are rounded to signed 16 bit integers with a Rescale Slope of every
  image and the intercept 0, like the values of PET images.
- **Scaling of MR images**: an MR image has no elements for a scaling in its
  definition. It is written with Rescale Slope and Intercept, as many scanners
  do it, only if its values have a scaling (a scale factor other than 1, an
  intercept, or rounded values); otherwise without them and without a Rescale
  Type.
- **Elements an image needs**: those of the patient, study, series and frame of
  reference as for PET images, Patient Position, and with or without a value
  KVP and Acquisition Number (CT), Scan Options, MR Acquisition Type,
  Repetition Time, Echo Time and Echo Train Length (MR). Three elements need a
  value that only the source can give; an image without them gets the value
  that says the least, and a warning is logged once: Image Type gets three
  values (`DERIVED\SECONDARY`, and `AXIAL` for CT or `OTHER` for MR as third
  value), an MR image Scanning Sequence `RM` and Sequence Variant `NONE`.
- **No elements of PET images**: no Image Index, Number of Slices, Series Type,
  Units, Frame Reference Time, Actual Frame Duration, decay correction or
  radiopharmaceutical.
- **Dates and times** are those of the source: no Series Date and Time and no
  acquisition time is made up (a PET image needs them). The images keep the
  Acquisition DateTime of the attributes unless they have an Acquisition Date
  or Time of their own.
- **Several volumes** (the temporal positions, phases or echoes of an MR
  series) are told apart by the elements of their source, which are written
  with their images (Temporal Position Identifier, Trigger Time, Echo Time,
  acquisition times), and by their Instance Numbers, which follow the frames:
  the series is read with its volumes in the order they were written in. Start
  and duration of a frame have no elements of their own in CT and MR images.
- **Slices**: see [The slices of a volume](#the-slices-of-a-volume) below: a
  coronal or sagittal series keeps its slices.

Limits:

- **As multi-frame image** (`.dcm`) a CT or MR series is the legacy converted
  image of its modality, built like the one of a PET series:
  - the kind of the frames is the CT Image Frame Type or MR Image Frame Type
    group in place of the PET Frame Type;
  - the stored values, their sign and their bits are those of the series of
    single images (Bits Stored is the largest one of the volumes);
  - the scaling is the Pixel Value Transformation of the frames: of a CT image
    always, with the Rescale Type `HU` (Hounsfield units) if the images say
    nothing else; of an MR image only if its values have a scaling, with the
    type of the images or `US` (unspecified);
  - the elements of the CT or MR images (KVP, Scanning Sequence, Echo Time,
    ...) are the unassigned converted attributes of the frames;
  - Content Date and Time, which a multi-frame image needs, are those of the
    images, or the time the image is written at if the images have no time.
  The Real World Value Mapping of the frames of a source that is a multi-frame
  image itself is written as that functional group in PET and MR images (the
  CT object has none: there it is an unassigned converted attribute).
- Checked with `dciodvfy` (the written images of the test series have none of
  the errors of missing elements their sources have; it reports the missing
  Laterality of the series, as for PET images, and elements of the source that
  are no part of the objects) and `dcm2niix`, which reads the written series
  with the values and, for the same order of the Instance Numbers, the affine
  of their sources.

#### Images of Enhanced MR and CT images

An Enhanced MR or Enhanced CT image tells the acquisition of its frames with
functional groups (MR Echo, CT Exposure, ...) and with elements of its own,
where single images have elements of the image. A series that was read from
such an image is written with the elements single images have (PS3.3 C.8.3.1
and C.8.2.1), so that programs that read single images find the echo time or
the tube voltage where they look for them:

- **The functional groups of the acquisition are taken apart** into the
  elements of their item, many of which single images have as well (Repetition
  Time, Flip Angle, Echo Train Length, Number of Averages, Pixel Bandwidth, the
  names of the coils; KVP, Convolution Kernel, Gantry/Detector Tilt, Table
  Height, Reconstruction Diameter, Spiral Pitch Factor, ...). Of MR images: MR
  Timing and Related Parameters, MR FOV/Geometry, MR Echo, MR Modifier, MR
  Imaging Modifier, MR Receive Coil, MR Transmit Coil, MR Diffusion (with the
  orientation of its gradient), MR Averages and MR Image Frame Type; of CT
  images: CT Acquisition Type, CT Acquisition Details, CT Table Dynamics, CT
  Position, CT Geometry, CT Reconstruction, CT Exposure, CT X-Ray Details and
  CT Image Frame Type; of both: Cardiac Synchronization. The elements that only
  the Enhanced objects have stay elements of the image (RF Echo Train Length,
  Reconstruction Algorithm, CTDIvol, ...): nothing the source says is lost.
- **Elements with another tag** get the one of single images, if the image has
  no value of that element yet:

  | Enhanced image | Single image |
  | --- | --- |
  | Frame Type (0008,9007) | Image Type (0008,0008) |
  | Effective Echo Time (0018,9082) | Echo Time (0018,0081) |
  | Inversion Times (0018,9079), one value | Inversion Time (0018,0082) |
  | Transmitter Frequency (0018,9098), one value | Imaging Frequency (0018,0084) |
  | Resonant Nucleus (0018,9100), one value | Imaged Nucleus (0018,0085) |
  | Pulse Sequence Name (0018,9005) | Sequence Name (0018,0024) |
  | MR Acquisition Phase Encoding Steps in-plane (0018,9231) | Number of Phase Encoding Steps (0018,0089) |
  | Nominal Cardiac Trigger Delay Time (0020,9153) | Trigger Time (0018,1060) |
  | Distance Source to Data Collection Center (0018,9335) | Distance Source to Patient (0018,1111) |

  In-plane Phase Encoding Direction has the term `COL` for `COLUMN`; `OTHER`,
  which single images have no term for, is left out.
- **Values that are rounded or chosen** are written beside the elements they
  are made of, which stay: the whole numbers of Exposure Time in ms, X-Ray Tube
  Current in mA and Exposure in mAs as Exposure Time, X-Ray Tube Current and
  Exposure (and Exposure in µAs), of R-R Interval Time Nominal as Nominal
  Interval; the whole body value of the Specific Absorption Rate Sequence as
  SAR, a Gradient Output in T/s as dB/dt.
- **Scanning Sequence, Sequence Variant and Scan Options** of MR images are the
  terms for what the MR Pulse Sequence Module and the functional groups of the
  Enhanced image say, if the image has no value of them:

  | Element | Term | of the Enhanced image |
  | --- | --- | --- |
  | Scanning Sequence | `SE`, `GR` | Echo Pulse Sequence `SPIN`, `GRADIENT` (none for `BOTH`: the two terms are no valid combination) |
  | | `IR` | Inversion Recovery `YES` |
  | | `EP` | Echo Planar Pulse Sequence `YES` |
  | Sequence Variant | `SK` | Segmented k-Space Traversal `PARTIAL` |
  | | `MTC` | Magnetization Transfer other than `NONE` |
  | | `SS`, `TRSS` | Steady State Pulse Sequence other than `NONE`; `TIME_REVERSED` |
  | | `SP` | Spoiling other than `NONE` |
  | | `OSP` | Oversampling Phase other than `NONE` |
  | | `NONE` | the image has one of these elements, and none of the terms applies |
  | Scan Options | `PER` | Rectilinear Phase Encode Reordering other than `LINEAR` |
  | | `RG` | Respiratory Motion Compensation Technique `GATING` or `RETROSPECTIVE` |
  | | `CG`, `PPG` | Cardiac Synchronization Technique `PROSPECTIVE`, `RETROSPECTIVE` or `PACED`; with the Cardiac Signal Source `PP` |
  | | `FC` | Flow Compensation other than `NONE` |
  | | `PFF`, `PFP` | Partial Fourier `YES` in the direction `FREQUENCY`, `PHASE` |
  | | `SP` | Spatial Pre-saturation `SLAB` |
  | | `FS` | Spectrally Selected Suppression `FAT` or `FAT_AND_WATER` |

  An image that says nothing of its echoes gets Scanning Sequence `RM`, one
  that says nothing of a variant Sequence Variant `NONE`, as images of other
  sources do (see above).
- The frames of a **multi-frame image** (`.dcm`) written of such a series have
  these elements as their unassigned converted attributes, as the legacy
  converted images hold the elements of single images.

Not made of an Enhanced image:

- the Acquisition Matrix (the standard does not say which of its four values
  the steps of a phase encoding direction are) and the term `MP` of Sequence
  Variant;
- the elements of the other functional groups, which stay the sequences they
  are: Frame Anatomy, Contrast/Bolus Usage, Respiratory Synchronization, MR
  Spatial Saturation, MR Metabolite Map, MR Velocity Encoding, MR Arterial
  Spin Labeling and the groups of multi-energy CT images;
- a group with several items (the coils of an MR image, the sources and paths
  of a multi-energy CT image), which has no elements of one image, and the
  private elements of a group, which stay in their item with their private
  creator.

Only what is written changes: a series is read with the elements of the
Enhanced image, as before (section `DICOM` of the attributes).

### The slices of a volume

The images of a series are the slices of the volume that is written, for all
modalities:

- Transversal slices are written from head to feet, with their rows to the left
  of the patient and their columns to the back (the voxel order `LPI` of ECAT7
  frames, see `CMedIOVolume::reorient()`), whatever the voxel order of the
  volume is.
- Coronal slices are written as coronal images, with their rows to the left and
  their columns to the feet, sagittal slices as sagittal images, with their
  rows to the back and their columns to the feet, in the order of the slices of
  the volume. So a coronal or sagittal series, e.g. of an MR scanner, keeps its
  slices with their thickness and their stored values, instead of being
  written as transversal images cut through them.
- Oblique slices count as those of the patient axis they are closest to.

## Limits and open points

What the DICOM support of libmedio does not do, and what is planned for it.
The sections above describe the details.

**Open points** (to do when they are needed):

- **Further codecs for reading.** Compressed pixel data is read if it is RLE
  Lossless or JPEG Lossless (Process 14); series of the other transfer syntaxes
  are not opened (see [Compressed pixel data](#compressed-pixel-data)). The
  images of PET scanners and of their reconstruction tools are not compressed,
  so this concerns series that come from an archive (PACS) or a medium that
  compresses what it stores. Of the codecs that are missing:
  - *JPEG 2000 lossless* (`1.2.840.10008.1.2.4.90`) is the one worth adding
    first, as some archives store everything with it. It needs a library
    (OpenJPEG), which would be an optional dependency like HDF5, for the
    build, the R package and the conda packages: to be added when such series
    have to be read regularly.
  - *JPEG-LS* is rare; it could be decoded without a library, like JPEG
    Lossless.
  - *JPEG Baseline and Extended* (lossy) hold 8 or 12 bits, not the 16 bits of
    PET images, and lossy JPEG 2000 changes the values: of no use for
    quantitative images.
  - *High-Throughput JPEG 2000* and *JPEG XL* are new and hardly found.

  Until then such series are decompressed with other tools before they are
  read (`gdcmconv --raw` of GDCM, which also decodes JPEG 2000; `dcmdjpeg` and
  `dcmdjpls` of DCMTK); `openError()` names the transfer syntax of a series
  that is not opened.
- **Enhanced PET images are not written.** A multi-frame image is the Legacy
  Converted Enhanced PET, CT or MR Image, also of a source that is an Enhanced
  image itself (see [One file: a multi-frame image](#one-file-a-multi-frame-image)).

- **Network.** Series are read from and written to directories and files.
  The files of a series can be sent to a node of the network
  (`CDicomClient::send()`, `medioDicom send`) and received from nodes into
  the directories of their series (`CDicomServer`, `medioDicom receive`), and
  an archive can be queried and its series retrieved into such directories
  (`CDicomClient::find()` and `retrieve()`, `medioDicom find` and `get`), see
  [dicom-network.md](dicom-network.md). A series at a node can also stand in
  place of a file, as `dicom://<AE title>@<host>[:<port>]/<study UID>/<series
  UID>`: `CMedIODataFactory` and `medioConvert` retrieve it when it is opened,
  and send a new series to a node given as their target.

**Limits** (not planned):

- Read are images whose frames are the slices of volumes: no colour images, no
  planar NM images, projections, ultrasound or secondary captures (see
  [What is read](#what-is-read)).
- Written are PET, CT and MR images; other modalities are refused (see
  [PET, CT and MR images](#pet-ct-and-mr-images)). RLE Lossless is the only
  compression that is written (see [Compression](#compression)).
- The elements of Enhanced images are attributes of libmedio only where the
  sections above say so; of Enhanced MR and CT images the Acquisition Matrix
  and some functional groups are not made elements of single images (see
  [Images of Enhanced MR and CT images](#images-of-enhanced-mr-and-ct-images)).
- Values that are decay corrected to a time DICOM has no term for are
  converted to the start of the series only if they are an activity or counts
  with a known half life (see [The images](#the-images)).

## Classes

| Class | |
| --- | --- |
| `CDicomFile` | a series: `seriesOf()`, `setSeriesInstanceUID()`, `openError()`, `numFrames()`, `seriesFileNames()`, `readMainHeader()`, `readSubHeader()`, `readMatrix()`; a new series (a directory, or a file `.dcm` for a multi-frame image): `writeMainHeader()`, `writeMatrix()`, `finish()`, with `setCompression()` its pixel data compressed |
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
slices and volumes. The series with compressed pixel data are compared with
the values pydicom decodes from them: RLE Lossless with its own decoder, the
JPEG Lossless images (which the script encodes, as pydicom has no encoder for
them) with the decoder of pylibjpeg-libjpeg. Frames made by hand and a JPEG
image encoded with DCMTK cover the decoders themselves
(`testsuite/dicom/testDicomDataSet.cpp`). The section `DICOM` of the attributes is compared with the
elements as `testsuite/dicom/data/dicom_section.py` makes them with pydicom,
for the synthetic series and for those of the test data.

A PET series in counts with the private factors of Philips, a gated PET
series, the phases of an MR series and a medium, the file set pydicom writes
with its `DICOMDIR`, are synthetic series as well, compared with the volumes
numpy makes of the files pydicom reads. So is a whole body PET series with
continuous bed motion (`pet-bed-motion`), whose slices have times and factors
of their own; the values of the slices are compared with the elements pydicom
reads from the images (`dicom_section.py`).

CT and MR series written by libmedio are compared with the volumes pydicom and
numpy give of the CT and MR series of the fixtures (`series.json`): every image
with its position, stored values, sign and scaling, also the coronal and
sagittal series and those read from Enhanced MR images
(`python/tests/test_dicom_write.py`), and they are read image by image in
`testDicomWriter.cpp` (`ctAndMrSeries`, `ctAndMrImages`, `slices`). The same
holds for their multi-frame images, frame by frame (`ctAndMrMultiFrameImage`,
`multiFrameImageOfSeries`); and Legacy Converted Enhanced CT and MR images
that highdicom makes of a CT and an MR series are read as the series are.

The elements of single images that are written for those of Enhanced MR and CT
images are tested with elements written by hand after the modules and macros
of PS3.3 (`testDicomDataSet.cpp`: `classicElements`), and with two synthetic
series that have the functional groups of these objects (`enhanced-mr-cine`,
`enhanced-ct`): the images written of them have the values pydicom reads from
the functional groups of their frames (`python/tests/test_dicom_write.py`) and
the elements expected by hand (`testDicomWriter.cpp`: `enhancedCtAndMrImages`).
`dcm2niix` reads the same acquisition parameters from the written images as
from the Enhanced images.

Multi-frame images written by libmedio are read element by element
(`testDicomWriter.cpp`: the functional groups, the dimensions, the pixels of
every frame) and with pydicom, which gives every pixel of every frame at its
position, and are compared with the series of single images of the same
source; a Legacy Converted Enhanced PET Image highdicom makes of the test
series is read as the series is (`python/tests/test_dicom_write.py`).

The Enhanced PET image of the fixtures tells its corrections with the elements
of that object; the attributes expected of it are those of
`generate_fixtures.py`, and copies of the image changed with pydicom have
other corrections, times of the decay correction and time zones
(`python/tests/test_dicom.py`).

Written series are compared with what was written by reading their files
element by element (`testsuite/dicom/testDicomWriter.cpp`), and with pydicom
in the tests of the Python bindings (`python/tests/test_dicom_write.py`): the
value of every pixel at its position in the patient coordinate system, the
times and the elements of the images, also for the images of the test data
against the values nibabel and pydicom read from their sources.
