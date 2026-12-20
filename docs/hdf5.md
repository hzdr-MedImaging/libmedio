# HDF5 support

**Status: version 1.0 of the layout. libmedio reads and writes it if it is built
with the HDF5 library (`CHDF5File`, see [Reading and writing](#reading-and-writing)).
Files of version 1.0 stay readable: later versions follow the rules of
[Versions](#versions).**

This document specifies how libmedio stores PET images in HDF5 files (the
layout `MEDIO-IMAGE`), why it defines a layout of its own for that, and how
the layout was implemented and checked (see [Phases](#phases) and
[Verification](#verification)).

## Why a layout of its own

HDF5 is a container: groups, n-dimensional datasets and attributes, without
any meaning attached to them. A reader can only interpret a file if both sides
agree on a layout and on the names and units of the metadata. A survey of the
existing uses of HDF5 found no published or de-facto standard for reconstructed
PET images:

| Format | Content | Why it is not the basis |
| --- | --- | --- |
| PETSIRD (ETSI) | list mode data, scanner and exam description; HDF5 is one of the serialisations generated from its yardl model | raw data only, no image type; draft without a stable version |
| GE RDF9 | list mode, sinograms, normalisation of GE scanners | raw data only, no public specification |
| MINC 2 | images of any modality with named axes (`xspace`, `yspace`, `zspace`, `time`), `acquisition` attributes for radionuclide, tracer and dose | irregular frames, but no gates and bed positions; integer voxels scaled per slice; in practice defined by the behaviour of libminc |
| ITK (`/ITKImage`) | n-dimensional image with origin, spacing and directions | geometry only: no frame timing, units or PET metadata |
| ISMRMRD | MR raw data and images | image header specific to MR |
| NeXus, netCDF/CF, SNIRF, NWB | other communities | not for PET, but good examples of how to specify a layout: name and version of the convention in the file, required and optional fields, units on every quantity |

The image side of PET uses DICOM, NIfTI with BIDS sidecars, Interfile and
ECAT. libmedio therefore defines a small, versioned layout and borrows the
names and units of the metadata from DICOM and BIDS instead of inventing
them. For the exchange with other tools libmedio also reads the HDF5 files of
ITK and MINC 2 files and writes them on request (see
[Images of ITK](#images-of-itk) and [MINC 2 files](#minc-2-files)).

## Design principles

- **One file, one image**: a single 4D dataset with all volumes (frames,
  gates, bed positions) of an image, and tables with one row per volume.
- **Physical values**: the voxels are stored as float32 in the unit given
  with the dataset. There are no scale factors a reader could forget.
- **Borrowed vocabulary**: the metadata keys are the DICOM keywords libmedio
  already uses for its [format independent header attributes](header-attributes.md),
  with the meaning and unit of the DICOM attribute. BIDS PET names are used
  where DICOM has no fitting attribute (`FrameTimesStart`, `FrameDuration`).
- **Readable without libmedio**: every value a reader needs is a typed
  dataset or attribute, so that `h5py`, MATLAB, R or `h5dump` show it
  directly. Only conservative HDF5 features are used.
- **Lossless round trip**: the complete attributes of libmedio, including the
  native fields of the source format, are stored once more as JSON.
- **Self-describing**: the file names the layout and its version.

## Layout

Example of a dynamic study with three frames (`h5py` notation; `@` marks an
attribute):

```text
/                                    @Format = "MEDIO-IMAGE", @FormatVersion = "1.0", @Creator
/image/data                          float32 [3][47][128][128], chunked, shuffle + deflate
                                     @Units = "BQML", @units = "Bq/mL"
/image/affine                        float64 [3][4], @units = "mm"
/image/volumes/Frame                 int32   [3]
/image/volumes/FrameTimesStart       float64 [3], @units = "s"
/image/volumes/FrameDuration         float64 [3], @units = "s"
/image/volumes/FrameReferenceTime    float64 [3], @units = "ms"
/image/volumes/DecayFactor           float64 [3], @units = "1"
/header                            @PatientWeight, @RadionuclideTotalDose, @AcquisitionDateTime, ...
/header/RadionuclideCodeSequence   @CodeValue, @CodingSchemeDesignator, @CodeMeaning
/header/json                       string (JSON object)
```

"Required" in the tables below means that a file without the object is not a
valid file of this layout; "recommended" objects are written whenever the
source provides the value.

### Root group

| Attribute | Type | Level | Content |
| --- | --- | --- | --- |
| `Format` | string | required | `MEDIO-IMAGE`, identifies the layout |
| `FormatVersion` | string | required | `<major>.<minor>` of this specification, `1.0` for this document; see [Versions](#versions) |
| `Creator` | string | recommended | program and version that wrote the file |

Objects that are not described here may be present; readers ignore them.

### Versions

- The **minor** version is increased when optional objects are added (e.g. a
  further dataset of `/image/volumes`). A reader of version 1.0 reads every
  file of version 1.x and ignores what it does not know; a writer never
  changes the meaning, type or unit of an existing object within a major
  version.
- The **major** version is increased when a file could be misread by an older
  reader (an object is removed, or its meaning, type, unit or dimensions
  change). Readers refuse files with another major version.
- Files with the version `0.1` were written by development versions of
  libmedio before the layout was fixed. They are not files of this layout and
  are refused; convert them with the version of libmedio that wrote them.

### `/image/data`: the voxels

- One dataset with the dimensions `[volume][z][y][x]` in the order of the
  HDF5 C API, i.e. x runs fastest. Volume `v` is the hyperslab `data[v]`,
  which is exactly the voxel buffer of a `CMedIOVolume`. Programs that count
  dimensions the Fortran way (MATLAB, R) see `(x, y, z, volume)`.
- Static images have one volume: the first dimension is always present.
- Data type: IEEE float32, little-endian (`H5T_IEEE_F32LE`); float64
  (`H5T_IEEE_F64LE`) if the source holds float64 values. The stored value is
  the physical value. Integer data with scale factors is converted when it is
  written.
- All volumes have the same dimensions. An image whose volumes differ in
  size cannot be written into one file. The first dimension may be extendable
  (libmedio writes a dataset that grows by the volumes written).
- Storage: chunked, with the filters shuffle and deflate. A chunk holds whole
  planes of one volume and never spans volumes; the number of planes per
  chunk is chosen so that a chunk has at most 1 MiB of raw data. A plane of
  more than 1 MiB (more than 512 × 512 float32 voxels) is one chunk: planes
  are never split. A reader with the default chunk cache of the HDF5 library can then
  read plane by plane and volume by volume without decompressing more than it
  needs.

| Attribute | Type | Level | Content |
| --- | --- | --- | --- |
| `Units` | string | recommended | a term of the table below: a defined term of DICOM Units (0054,1001), e.g. `BQML`, `CNTS`, `GML`; the same value as the attribute `Units` of `/header` |
| `units` | string | recommended | the same unit in UCUM notation, e.g. `Bq/mL`, for tools that do not know the DICOM terms |

Both attributes are present or both are absent. Without them the unit of the
values is unknown, as in files of formats or programs that do not store it
(e.g. NIfTI files of other tools); a reader must not assume one. If both are
present, `Units` is the valid one.

The terms of `Units` and their `units`:

| `Units` | `units` (UCUM) | Meaning |
| --- | --- | --- |
| `CNTS` | `{counts}` | counts |
| `NONE` | `1` | unitless |
| `CM2` | `cm2` | centimeter² |
| `CM2ML` | `cm2/mL` | centimeter²/milliliter |
| `PCNT` | `%` | percent |
| `CPS` | `{counts}/s` | counts/second |
| `BQML` | `Bq/mL` | Becquerels/milliliter |
| `MGMINML` | `mg/min/mL` | milligram/minute/milliliter |
| `UMOLMINML` | `umol/min/mL` | micromole/minute/milliliter |
| `MLMING` | `mL/min/g` | milliliter/minute/gram |
| `MLG` | `mL/g` | milliliter/gram |
| `1CM` | `/cm` | 1/centimeter |
| `UMOLML` | `umol/mL` | micromole/milliliter |
| `PROPCNTS` | `{propcounts}` | proportional to counts |
| `PROPCPS` | `{propcounts}/s` | proportional to counts/second |
| `MLMINML` | `mL/min/mL` | milliliter/minute/milliliter |
| `MLML` | `mL/mL` | milliliter/milliliter |
| `GML` | `g/mL` | grams/milliliter (standardised uptake values) |
| `STDDEV` | `{stddev}` | standard deviations |
| `KBQCC` | `kBq/mL` | kilobecquerels/milliliter; no term of DICOM, written by libmedio for files that store this unit (ECAT7) |

- The terms, their meanings and their UCUM codes are those of DICOM PS3.3,
  section C.8.9.1.1.3 (the terms of CID 84 "PET Unit"), with two differences:
  the litre is written `L` (`Bq/mL`), as BIDS and the other formats of libmedio
  write it, where DICOM writes `l` (`Bq/ml`); UCUM defines both symbols, and a
  reader that compares the strings has to accept both. For `STDDEV` DICOM
  gives no UCUM code; `{stddev}` is an annotation of this layout.
- As in DICOM, `GML` does not say which kind of standardised uptake value the
  values are (body weight, lean body mass, body surface area, ...): DICOM
  stores that as SUV Type (0054,1006) and assumes body weight if it is absent.
  Version 1.0 of the layout has no typed attribute for it.
- A writer that has a unit which is none of these terms writes neither `Units`
  nor `units` with the data; libmedio keeps such a term in `/header` only.

### `/image/affine`: the geometry

- float64 `[3][4]`: the affine transformation of the voxel index (i, j, k),
  0-based, into DICOM patient coordinates (LPS, mm): x towards the patient's
  left, y towards posterior, z towards superior. i is the index of the last
  dimension of `data` (x), k that of the plane. The position is that of the
  centre of the voxel. This is the affine of `CMedIOVolume`.
- The voxel order is not prescribed: the affine describes any orientation.
  libmedio writes the order of its own formats (x towards left, y towards
  posterior, planes from superior to inferior).
- If the volumes do not have the same position (bed positions stored as
  separate volumes), `/image/volumes/affine`, float64 `[volume][3][4]`, gives
  the affine of every volume and `/image/affine` that of the first one.

### `/image/volumes`: one row per volume

Datasets with one dimension and one value per volume, in the order of the
first dimension of `data`. Quantities carry the attribute `units` (UCUM).

| Dataset | Type | Unit | Level | Content |
| --- | --- | --- | --- | --- |
| `Frame` | int32 | | required | frame number, starting with 1; the numbers of ECAT7 and Philips files are kept, incl. gaps |
| `Gate` | int32 | | optional | gate number, starting with 1; absent: one gate |
| `Bed` | int32 | | optional | bed position, starting with 0; absent: one bed position |
| `FrameTimesStart` | float64 | s | required | start of the acquisition of the volume relative to `AcquisitionDateTime` (BIDS) |
| `FrameDuration` | float64 | s | required | duration of the acquisition of the volume (BIDS). The DICOM attribute `ActualFrameDuration` (ms) is this value × 1000 and not stored separately |
| `FrameReferenceTime` | float64 | ms | recommended | DICOM Frame Reference Time (0054,1300): the time the values of the volume occurred, as offset from the reference time of the series; see below |
| `DecayFactor` | float64 | 1 | recommended | DICOM Decay Factor (0054,1321): the decay factor that was used to scale the volume, i.e. the factor its values were multiplied with for the decay correction; 1 without decay correction |
| `DeadTimeFactor` | float64 | 1 | optional | DICOM Dead Time Factor (0054,1324): the average dead time correction factor that was applied to the volume; 1 without dead time correction |
| `TriggerTime` | float64 | ms | optional | DICOM Trigger Time (0018,1060): the time from the start of the trigger to the beginning of the data acquisition of the volume (gated studies) |
| `TablePosition` | float64 | mm | optional | longitudinal position of the patient table the scanner reported for the volume: the bed position of ECAT7 (main header, cm × 10), `start horizontal bed position (mm)` of Interfile; see below |
| `affine` | float64 `[volume][3][4]` | mm | optional | see above |

`FrameReferenceTime` has the meaning of the DICOM attribute: it depends on
the implementation that wrote it (the middle of the frame, the time of the
average activity of a decaying radionuclide, or an estimate from count
rates) and is not necessarily tied to a real-world event. DICOM counts it
from the reference time of the series (Series Date and Series Time); this
layout has one time origin, `AcquisitionDateTime`, so a writer that converts
DICOM data whose series time is not the start of the acquisition has to
shift the value accordingly. libmedio stores the value its source gives and
never derives it.

`TablePosition` is named after DICOM Table Position (0018,9327), which is
also a longitudinal position in mm relative to a reference point of the
implementation. DICOM additionally fixes the sign (positions are more
negative as the table moves into the gantry); the formats libmedio converts
do not, so **reference point and sign are those of the source** and may
differ from DICOM. It keeps the value of the scanner for display and for the
conversion back into the source format. **The position of the voxels is
given by the affine alone**; a reader must not add the table position to it.
libmedio derives the affine from the bed position when it reads a file (ECAT7:
z of the first plane = bed position + z offset of the frame), so the two
values agree in the files it writes.

Together `Frame`, `Gate` and `Bed` are the (frame, gate, bed) part of the
matrix index of libmedio; the plane is a dimension of the data.

### `/header`: attributes of the study

The attributes of the group `/header` are the keys of
`CMedIOHeaderDictionary`, written with a type that follows from the DICOM
value representation (VR):

| DICOM VR | HDF5 type | Examples |
| --- | --- | --- |
| DS, FD (decimal) | float64 | `PatientWeight` (kg), `PatientSize` (m), `RadionuclideTotalDose` (Bq), `RadionuclideHalfLife` (s), `RadionuclidePositronFraction`, `EnergyWindowLowerLimit`/`UpperLimit` (keV) |
| IS, US, UL (integer) | int32 | `SeriesNumber` |
| DT (date and time) | string, ISO 8601 with UTC offset | `AcquisitionDateTime`, `RadiopharmaceuticalStartDateTime`, `DecayCorrectionDateTime` |
| DA (date) | string `YYYY-MM-DD` | `PatientBirthDate` |
| PN, LO, SH, CS, UI, AS (text) | string | `PatientName` (`Doe^Jane`), `PatientID`, `PatientSex`, `PatientAge`, `PatientPosition`, the UIDs, `StudyDescription`, `Manufacturer`, `ManufacturerModelName`, `Radiopharmaceutical`, `Units`, `DecayCorrection`, `ReconstructionMethod`, `AttenuationCorrectionMethod`, `ScatterCorrectionMethod` |
| several values (VM > 1) | 1D array of the type | `CorrectedImage`, `SoftwareVersions`, `OperatorsName` |
| SQ (code sequence) | sub group with the string attributes `CodeValue`, `CodingSchemeDesignator`, `CodingSchemeVersion`, `CodeMeaning` | `RadionuclideCodeSequence`, `RadiopharmaceuticalCodeSequence` |

- The units are those of DICOM and are not repeated in the file (HDF5
  attributes cannot have attributes); `CMedIOHeaderDictionary` lists them
  for every key. In particular, as in the PET modules of DICOM:
  `RadionuclideTotalDose` is the administered activity in Bq at the start of
  the administration, `RadionuclideHalfLife` the half life in s and
  `RadionuclidePositronFraction` the fraction of decays by positron emission
  that were used for the corrections of the image.
- `DecayCorrection` has the defined terms of DICOM (0054,1102): `NONE` (no
  decay correction), `START` (corrected to the start of the acquisition) and
  `ADMIN` (corrected to the administration of the radiopharmaceutical).
- `CorrectedImage` has the defined terms of DICOM (0028,0051), one value per
  correction applied: `DECY` (decay), `ATTN` (attenuation), `SCAT` (scatter),
  `DTIM` (dead time), `MOTN` (gantry motion), `PMOT` (patient motion), `CLN`
  (count loss normalization), `RAN` (randoms), `RADL` (non-uniform radial
  sampling), `DCAL` (sensitivity calibrated with a dose calibrator) and `NORM`
  (detector normalization).
- An attribute that is not known is absent. There are no placeholder values.
- The attributes of the single frames are not in `/header` but in the
  datasets of `/image/volumes`.
- All attributes are optional for a reader that only displays the image. For
  quantitative use the following are **recommended** and written by libmedio
  whenever the source has them: `AcquisitionDateTime`, `DecayCorrection`,
  `DecayCorrectionDateTime`, `CorrectedImage`, `RadionuclideCodeSequence`,
  `RadionuclideHalfLife`, `RadionuclideTotalDose`,
  `RadiopharmaceuticalStartDateTime` and `PatientWeight`. With `Units` and the
  frame timing these are the values a standardised uptake value (SUV) is
  computed from.

`/header/json` is a scalar string dataset with the complete attribute
object of libmedio as JSON, as returned by `CMedIOData::readAttributes()`:
the keys above, the frame attributes (`Frames`), the native fields of the
source format (`ECAT7`, `Philips`, `microPET`, `NIfTI`, ...) and keys libmedio
does not know. It makes the conversion into HDF5 and back lossless. **If a
typed attribute or dataset and the JSON disagree, the typed value is valid**,
as these are the values other tools show and change; keys that only exist in
the JSON are taken from there. The dataset is optional.

### Times

- Dates and times are absolute and carry their UTC offset
  (`2026-06-03T17:04:56+02:00`, or `Z`). A time without offset is only
  written if the source format has no time zone; it is then the local time
  of the scanner.
- `AcquisitionDateTime` is the start of the acquisition and the origin of
  `FrameTimesStart`.
- `RadiopharmaceuticalStartDateTime` is the start of the administration.
- `DecayCorrectionDateTime` is the date and time all volumes are decay
  corrected to (DICOM Decay Correction DateTime (0018,9701) of the Enhanced
  PET image), written explicitly even if it equals one of the other two (as
  `DecayCorrection` = `START` or `ADMIN` says). In classic DICOM PET images
  `START` refers to the Acquisition Time of the image, which may differ
  between the frames of a dynamic series although all of them are corrected to
  the same time; the explicit time removes that ambiguity. The time the decay correction
  refers to is the most common source of wrong SUVs when PET data is
  converted, so a reader must not have to guess it.
- Relative times of other vocabularies (`InjectionStart`, `ScanStart`,
  `TimeZero` of BIDS) are derived from these when exporting, not stored.

### Encoding rules

- Strings are variable-length UTF-8 strings (`H5T_VARIABLE`,
  `H5T_CSET_UTF8`). Readers also accept fixed-length and ASCII strings, as
  some tools write them.
- Scalars have a scalar dataspace (not an array with one element).
- Numbers are stored little-endian. Readers accept what the HDF5 library
  converts (other byte orders, integers for the numbers of `/image/volumes`).
- No compound types, references, external links, virtual datasets, user
  block, SWMR and no filters other than shuffle and deflate, so that every
  program built with any HDF5 library since 1.8 can read the files. For this
  libmedio sets the bounds of the file format version explicitly
  (`H5Pset_libver_bounds()`, lowest format).
- File name extensions: `.h5`, `.hdf5` and `.hdf`; libmedio writes the name it
  is given. Files are identified by their content, not by their name.
  Compressed files (`.h5.gz`) are not supported; the compression is part of
  the dataset.

### Reading a file without libmedio

```python
import json
import h5py

with h5py.File("image.h5", "r") as f:
    assert f.attrs["Format"] == "MEDIO-IMAGE"
    data = f["image/data"]                       # [volume][z][y][x], physical values
    frame2 = data[1]                             # numpy array (z, y, x) of the second volume
    unit = data.attrs["units"]                   # "Bq/mL"
    affine = f["image/affine"][:]                # voxel (i, j, k) -> LPS (mm)
    start = f["image/volumes/FrameTimesStart"][:]
    duration = f["image/volumes/FrameDuration"][:]
    weight = f["header"].attrs["PatientWeight"]
    everything = json.loads(f["header/json"][()])
```

## Reading and writing

libmedio reads the layout as follows (`CHDF5File`, `src/hdf5/`):

- A file is opened if its root attribute `Format` is `MEDIO-IMAGE` and the
  major version of `FormatVersion` is 1, or if it is an image of ITK (see
  [Images of ITK](#images-of-itk)) or a MINC 2 file (see
  [MINC 2 files](#minc-2-files)). A file that violates the layout is
  refused, with the reason in `CHDF5File::openError()`; objects that are not
  part of the layout are ignored.
- The format independent interface (`frameNumbers()`, `readVolume()`,
  `readMatrix()`, `readAttributes()`, in Python `pmedio.open()` and
  `pmedio.load()`) gives the frames of the first gate and bed position of the
  file. `CHDF5File::numVolumes()`, `readVolumeHeader()` and
  `readVolumeMatrix()` give every volume with its frame, gate and bed
  position (`CHDF5FrameHeader`).
- The voxels are returned in the order of the file as float32 or float64 with
  the affine of the volume; other formats get them reordered as usual.
- The attributes of the main header are the typed attributes of `/header` and
  the keys of `/header/json` without a typed attribute. The attributes of a
  volume are `ActualFrameDuration` (from `FrameDuration`), the values of the
  further datasets of `/image/volumes` and the keys of the entry of the
  volume in `Frames` of the JSON object without a dataset.
- All calls into the HDF5 library are serialised by one lock, and the error
  handler of the application is not changed.

and writes it like this:

- A new file is written like the files of the other formats: the main header
  with the attributes, then the volumes (`writeMainHeader()`, `writeVolume()`
  or `writeMatrix()`, in Python `pmedio.create()` and `pmedio.save()`). File
  names ending with `.h5`, `.hdf5` or `.hdf` are HDF5 files.
- The values are the physical values as float32 (float64 for float64 data);
  integers with scale factors are converted. The format independent
  interface writes the voxels in the order of ECAT7 (x towards left, y
  towards posterior, planes from superior to inferior).
- All volumes have the dimensions and data type of the first one. The file
  takes any number of volumes; `CHDF5File::writeMatrix()` also takes gates and
  bed positions. `Gate`, `Bed` and `/image/volumes/affine` are only written if
  the volumes differ in them.
- The attributes of the dictionary are typed attributes of `/header`, all
  attributes are in `/header/json`. A value every volume has (`DecayFactor`,
  `DeadTimeFactor`, `FrameReferenceTime`, `TriggerTime`, `TablePosition`) is a
  dataset of `/image/volumes`.
- `Units` and `units` are written for the terms of the table of
  [`/image/data`](#imagedata-the-voxels); other terms are only in `/header`.
- The file is written under a temporary name in its directory and gets its
  name when it is closed with its main header and at least one volume. Until
  then, and if writing fails or is aborted (`CHDF5File::abort()`, an exception
  in a `with` block of `pmedio.create()`, a conversion of `medioConvert` that
  fails), there is no file of that name, and an existing one is left as it is.
  A file that is closed is complete with the volumes that were written, as an
  HDF5 file takes any number of them. A new file has the access rights the umask of the
  process gives (`0666 & ~umask`, like the files of the other formats; the HDF5
  library creates it under the temporary name), a file that replaces one the
  rights of that file, whether it was writable or not (the rights of its
  directory decide whether a file can be replaced).
- The `QFile` of a file opened for writing is not opened (that would create or
  truncate the file of that name); only its open state is set.

## Images of ITK

ITK (`itk::HDF5ImageIO`, also SimpleITK and the programs built on them) stores
an image in the group `/ITKImage/0`. libmedio reads these files with the same
class and format (`CHDF5File`, `CMedIOData::HDF5`); `CHDF5File::layout()` tells
which layout an open file has. New files have the layout of libmedio unless the
layout of ITK is asked for, see [Writing images of ITK](#writing-images-of-itk).

```text
/ITKVersion, /HDFVersion             string [1]
/ITKImage/0/Dimension                uint64 [N]: size of the axes x, y, z[, t]
/ITKImage/0/Origin                   float64 [N]: position of voxel (0, 0, 0[, 0])
/ITKImage/0/Spacing                  float64 [N]: distance of the voxels along every axis
/ITKImage/0/Directions               float64 [N][N]: row a is the direction of axis a
/ITKImage/0/VoxelType                string [1], e.g. "FLOAT"
/ITKImage/0/VoxelData                [t][z][y][x], the dimensions in reversed order
/ITKImage/0/MetaData/<key>           one dataset per entry of the metadata of the image
```

- **Dimensions**: images with three dimensions are one volume, images with
  four dimensions the frames 1..n. Images with two dimensions and images with
  several components per voxel (`VoxelData` has one dimension more than the
  image) are refused.
- **Values**: ITK stores the values of the image as they are, in any integer
  or floating point type, without scale factors and without a unit. libmedio
  returns them as float32 (integers of up to 16 bits, float32) or as float64
  (wider integers, float64, which holds integers of 32 bits exactly).
- **Geometry**: voxel (i, j, k) is at `Origin + i × Spacing[0] × Directions[0]
  + j × Spacing[1] × Directions[1] + k × Spacing[2] × Directions[2]`. ITK uses
  LPS coordinates in mm like libmedio, so this is the affine of the volume as
  it is; oblique axes are kept. The fourth axis has to be independent of the
  axes in space.
- **Frame times**: ITK has none. The origin and the spacing of the fourth
  axis are taken as the start of the first frame and the duration of every
  frame in seconds, as `toffset` and `pixdim[4]` of a NIfTI file without a
  unit of time; without a positive step all times are 0.
- **Attributes**: every entry of `MetaData` is an attribute of the main
  header: strings, numbers and arrays of them. Many programs can only store
  text there, so a number of the attribute dictionary given as text is taken
  as number (`PatientWeight` = `"72.5"`); a value that does not fit its key is
  left out. `Units` gives the unit of the values if it is a term of the
  [unit table](#imagedata-the-voxels).
- **Attributes of libmedio**: the entry `MEDIO_JSON` is a JSON object with the
  complete attributes of libmedio as in `/header/json`, the frame attributes
  (`Frames`) and the frame times of all frames in seconds (`FrameTimesStart`,
  `FrameDuration`, as in the JSON metadata of NIfTI files), which replace the
  times of the fourth axis if they are given for every frame. Entries of
  their own are the valid ones if both give a value, as these are the values
  other programs show and change. Other programs ignore the entry.
- ITK declares its strings with the character set ASCII, whatever bytes they
  hold, and cannot read strings declared as UTF-8; libmedio reads both and
  takes the bytes as UTF-8.

### Writing images of ITK

The layout of a new HDF5 file is an option; the default is MEDIO-IMAGE (for
a file name that ends with `.mnc`: a [MINC 2 file](#writing-minc-2-files)). An
image of ITK is written with
`CHDF5File::setNewFileLayout(CHDF5File::ITKImage)` before the file is opened,
in Python with `pmedio.create(..., layout="itk")` and `save(..., layout="itk")`,
in R with `writeMedio(..., layout = "itk")`, and on the command line with
`medioConvert --layout itk` (also with the names `<source>2hdf5`).

- The image has the frames 1..n of one gate and bed position, written in
  this order: one frame is an image with three dimensions, several frames an
  image with four. All frames have the same position of the voxels. Volumes
  that do not fit (gates, bed positions, frames out of order or at another
  position) are refused, and no file is left behind.
- The values are the physical values as float32 or float64 (`VoxelType`
  `FLOAT` or `DOUBLE`), as in the layout of libmedio, with the same chunks and
  filters.
- `Origin`, `Spacing` and `Directions` are those of the affine of the volumes
  (LPS, mm). For the fourth axis, origin and spacing are the start of the
  first frame and the duration of the frames in seconds if all frames have
  the same duration and follow each other without a gap, otherwise 0 and 1.
- The attributes of the dictionary are entries of `MetaData`, each as one
  text: numbers as text (`PatientWeight` = `72.5`), several values of a key
  separated by a backslash as in DICOM (`CorrectedImage` = `DECY\ATTN`). ITK
  reads a file only if every entry is a dataset of one string or of numbers,
  and programs like SimpleITK show strings only. Code sequences, the native
  fields of the source format and other keys are in `MEDIO_JSON` only, with
  the frame attributes and the frame times of every frame.
- libmedio reads such a file with everything it wrote: values, positions,
  frame times and all attributes. Another program that reads and writes the
  image again keeps what it knows: the values and the geometry, usually the
  entries of the metadata, but not necessarily `MEDIO_JSON`.
- `ITKVersion` and `HDFVersion` are not written, as the file is not written
  by ITK; ITK does not need them.

## MINC 2 files

MINC 2 files (`.mnc`, written by the MINC tools, libminc and the programs built
on them) are HDF5 files with the group `/minc-2.0`. libmedio reads them with
the HDF5 library alone, without libminc, like the other HDF5 files:
`CHDF5File::layout()` is `MINC2Image`. It writes them on request, see
[Writing MINC 2 files](#writing-minc-2-files).

```text
/minc-2.0                            @minc_version, @ident, @history
/minc-2.0/image/0/image              the voxels, @dimorder = "time,zspace,yspace,xspace", @valid_range
/minc-2.0/image/0/image-min, -max    the real range of the image or of its first one or two dimensions
/minc-2.0/dimensions/xspace, ...     @step, @start, @direction_cosines, @length
/minc-2.0/dimensions/time            the start times of the frames
/minc-2.0/info/time-width            the durations of the frames
/minc-2.0/info/patient, study, ...   the attributes of the file
```

- **Dimensions**: `xspace`, `yspace` and `zspace` in any order, after `time`
  if the image has frames. The voxels are returned in the order of the file:
  the last dimension is the first voxel axis. Images with a vector dimension,
  with other dimensions, or with dimensions in space at other than regular
  steps are refused.
- **Values**: floating point values are the real values. Integers are scaled
  as MINC defines it: a stored value of the valid range (`valid_range`, by
  default the range of the data type) is mapped linearly onto the real range
  given by `image-min` and `image-max` for the part of the image it belongs to
  (the image, or every index of its first one or two dimensions, e.g. every
  plane of every frame); values outside of the valid range are taken as its
  limits. libmedio returns float32 (integers of up to 16 bits, float32) or
  float64. MINC has no unit of the values.
- **Geometry**: voxel index i of a dimension is at `start + i × step` along the
  direction cosines of the dimension (default: the axis of its name). The
  world coordinates of MINC have x towards the right, y towards anterior and z
  towards superior; libmedio uses LPS, so x and y are negated. Oblique axes
  are kept.
- **Frame times**: the values of the dimension `time` are the start times of
  the frames and those of `time-width` their durations (s); a dimension with
  a regular step gives start + k × step and the step as duration. Without
  them the times are 0.
- **Attributes**: the attributes of the variables of `/minc-2.0/info` are the
  native fields of the file, in the section `MINC` by variable (e.g.
  `MINC.patient.full_name`). Those with one meaning and unit are attributes of
  the dictionary: `patient:full_name` (`PatientName`), `identification`
  (`PatientID`), `birthdate` (`PatientBirthDate`), `sex` (`PatientSex`) and
  `weight` (`PatientWeight`, kg); `acquisition:tracer`
  (`Radiopharmaceutical`), `radionuclide_halflife` (`RadionuclideHalfLife`, s)
  and `injection_dose` (`RadionuclideTotalDose`, Bq) if `dose_units` is one of
  Bq, kBq, MBq, GBq, mCurie/mCi or uCurie/uCi. Dates and times of the study
  and of the injection are not converted, as their notation differs between
  the programs that write them; they are in the section `MINC`.
- **Attributes of libmedio**: the attribute `json` of the variable `medio` is
  a JSON object with the complete attributes of libmedio, as the entry
  `MEDIO_JSON` of an [image of ITK](#images-of-itk). The fields of the file
  are the valid ones if both give a value, as these are the values other
  programs show and change, and so are the frame times of the dimension
  `time`; the frame time of an image without that dimension is taken from the
  JSON object. `Units` gives the unit of the values if it is a term of the
  [unit table](#imagedata-the-voxels).

### Writing MINC 2 files

A MINC 2 file is written for a file name that ends with `.mnc` (any letter
case), or with the layout set: `CHDF5File::setNewFileLayout(CHDF5File::MINC2Image)`
before the file is opened, in Python `pmedio.create(..., layout="minc")` and
`save(..., layout="minc")`, in R `writeMedio(..., layout = "minc")`, and on the
command line `medioConvert --layout minc` (also with the names
`<source>2hdf5`, where the output then defaults to the extension `.mnc`). A
layout that is set is the one written, also for a file named `.mnc`. Like all
HDF5 files they are written with the HDF5 library alone.

```text
/minc-2.0                            @history = "libmedio <version>"
/minc-2.0/image/0/image              float32 or float64, [time,] three dimensions in space; @dimorder,
                                     @valid_range, @complete = "true_"
/minc-2.0/image/0/image-min, -max    float64, the range of the image or of every frame (@dimorder = "time")
/minc-2.0/dimensions/xspace, ...     @start, @step, @direction_cosines, @length, @spacing = "regular__",
                                     @alignment = "centre", @units = "mm"
/minc-2.0/dimensions/time            float64[frames], the start times (s); @spacing, @alignment = "start_"
/minc-2.0/info/time-width            float64[frames], the durations (s)
/minc-2.0/info/patient, acquisition  the attributes MINC has a field for
/minc-2.0/info/medio                 @json: all attributes of libmedio
```

- The file has the frames 1..n of one gate and bed position, written in this
  order: one frame is an image with three dimensions, several frames an image
  with the dimension `time` first. All frames have the same position of the
  voxels, and the three voxel axes have to be independent of each other.
  Volumes that do not fit are refused, and no file is left behind.
- The values are the physical values as float32 or float64, which MINC takes
  as the real values, with the same chunks and filters as in the layout of
  libmedio. `valid_range` is the range of the finite values of the image,
  `image-min` and `image-max` that of the image or of every frame.
- Every voxel axis is the dimension it mostly runs along (`xspace`, `yspace`
  or `zspace`), as the MINC tools expect it. Its direction cosines are the
  direction of the axis in the world coordinates of MINC, pointing towards
  the positive side of that dimension; `step` is the voxel size, negative if
  the voxels run the other way, and `start` the position of the first voxel
  along the direction cosines. Oblique axes are kept, also axes that are not
  at right angles.
- The dimension `time` has the start of every frame and `time-width` its
  duration in seconds. Frames of the same duration that follow each other
  without a gap are a regular dimension (`spacing` = `regular__` with `start`
  and `step`), which more programs read (nibabel refuses others); all other
  frames are an irregular one. The time of the frame of an image with three
  dimensions is in the JSON object only.
- The attributes of the dictionary MINC has a field for are written as these
  fields (see the list above; `patient:sex` as `male__`, `female` or `other_`,
  `patient:birthdate` as `YYYYMMDD`, `acquisition:injection_dose` in Bq with
  `dose_units` = `Bq`). The native fields of the section `MINC` are written as
  attributes of their variables: text, a number or several numbers; fields
  the attributes of the dictionary give get the value of the attribute. All
  texts have a fixed length, as the MINC library writes them, and hold UTF-8.
- All attributes of libmedio (without the section `MINC`), the frame
  attributes and the frame times are the JSON object of `medio:json`, which
  the MINC tools show and copy like any other attribute. A program that
  removes fields of the file, e.g. to make it anonymous, does not change this
  object: remove the variable `medio` as well, or the attributes with
  libmedio.
- libmedio reads such a file with everything it wrote: values, positions,
  frame times and all attributes.
- `ident` and `minc_version` are not written, as the file is not written by
  the MINC library; it does not need them.

## Identification

1. An HDF5 file starts with the signature `\x89HDF\r\n\x1a\n`, at offset 0 or,
   after a user block, at offset 512, 1024, 2048, ... This is checked without
   the HDF5 library, so that a build without HDF5 support can still report
   "HDF5 file, but this build has no HDF5 support".
2. The root attribute `Format` identifies the layout. A file without it that
   has the group `/ITKImage/0` is an image of ITK, one with the group
   `/minc-2.0` a MINC 2 file. Other HDF5 files are reported as HDF5 files of an
   unknown layout.

## Implementation

- HDF5 is an **optional** dependency: the CMake option `MEDIO_WITH_HDF5`
  (`AUTO`, `ON`, `OFF`) and the define `MEDIO_HAVE_HDF5`. The format, its name
  `hdf5` and the class `CHDF5File` exist in every build, so that the API does
  not depend on the option; without HDF5 its methods fail with an error
  status.
- The serial HDF5 library, version 1.10 or newer, with its C API, used only
  inside the implementation (`CHDF5FilePrivate`); no public header of libmedio
  includes an HDF5 header.
- The HDF5 library reads and writes the file itself, by its name. `CHDF5File`
  keeps the `QFile` of `CMedIOData` open for reading besides, so that the open
  state checked by the base classes stays correct without a change of the
  public API.
- Writing goes into a temporary file in the directory of the target, which is
  renamed after the file was closed successfully. A failed or interrupted
  write leaves no partial file, and so does one that is aborted
  (`CMedIOData::abort()`): the temporary file is removed without being
  completed.
- All calls into the HDF5 library are serialised by one mutex, and its error
  messages are passed to librtdebug.
- R package: the sources compile without HDF5 (R compiles all vendored
  sources). `Rmedio` has HDF5 support if its `configure` finds the serial
  HDF5 library with `pkg-config` when the package is installed
  (`RMEDIO_HDF5=auto|yes|no`, see [r/README.md](../r/README.md)); `medioHDF5()`
  tells whether it has. Windows builds have none by default.
- Tests: the expected values of HDF5 test files come from `h5py`
  (`make_expected.py`), and files written by libmedio are read back with
  `h5py`, as the other formats are checked with nibabel and numpy.

## Phases

| Phase | Content | Check |
| --- | --- | --- |
| 1 (done) | the draft of this specification; a prototype in Python (`testsuite/hdf5/tools/medio2hdf5.py`, `pmedio` + `h5py`) that writes the test datasets in this layout and a checker for it (`check_hdf5.py`, `h5py` only) | review of the example files, reading them with MATLAB/Octave and R |
| 2 (done) | attribute dictionary: `DecayCorrectionDateTime` and `FrameReferenceTime` for all formats | attribute tests, several time zones |
| 3 (done) | build option `MEDIO_WITH_HDF5`, format `CMedIOData::HDF5` and class `CHDF5File` as stub, identification by the signature | CI with and without HDF5, R package |
| 4 (done) | reading and writing (C++, Python and R) and the conversion from and into all writable formats, on the command line with [`medioConvert`](medioConvert.md) (`ecat2hdf5`, `hdf52nifti`, ...) | fixtures of `testsuite/hdf5/data` with the values `h5py` reads (`generate_fixtures.py`), files of the prototype compared with `h5py`; `testConversions` with HDF5 as target, files written by libmedio checked with `check_hdf5.py` and read with `h5py` |
| 4d (done) | version 1.0 of the layout: definitions compared with the DICOM standard and UCUM, unit table, open points decided | see [Verification](#verification) |
| 5a (done) | reading the images of ITK (`/ITKImage/0`) | fixtures written as ITK writes them, with the values and positions SimpleITK reads from them (`testsuite/hdf5/data/itk`); files written by SimpleITK read with pmedio |
| 5b (done) | writing the images of ITK on request (option `layout` of the library, pmedio, Rmedio and `medioConvert`) | every test dataset written as image of ITK and read with SimpleITK (values, positions, metadata) and with h5py (structure) |
| 5c (done) | reading MINC 2 files with the HDF5 library alone | files written by the MINC tools, with the real values the MINC library gives (mincextract) and the positions of mincinfo and nibabel (`testsuite/hdf5/data/minc`) |
| 5d (done) | writing MINC 2 files on request or for the extension `.mnc` | every test dataset and images at other positions (mirrored, oblique and sheared axes, regular and irregular frames) written as MINC 2 file and read with h5py (structure), nibabel and the MINC tools (mincextract, mincinfo: values and positions) |

## Decisions

| Question | Decision |
| --- | --- |
| Layout | own, versioned layout (this document) |
| Voxel values | physical values as float32, no scale factors |
| Metadata names | DICOM keywords; attributes of the Enhanced PET IOD only where the classic PET IOD has none (`DecayCorrectionDateTime`) |
| Compression | shuffle + deflate only |
| Oldest HDF5 library | 1.10 |
| R package | HDF5 optional, with the HDF5 library of the system |
| Open state | the `QFile` stays open besides the HDF5 handle, no API change |
| Group of the study attributes | `/header`, as the attributes are those of the main header of libmedio |
| File name extensions | `.h5`, `.hdf5`, `.hdf`; `.mnc` for MINC 2 files |
| Bed position | optional dataset `TablePosition` per volume; the affine alone defines the geometry |
| Matrix index | frame, gate and bed position; no column for the fifth part of the ECAT matrix index (data), which images do not use |
| Number of volumes | not fixed in advance: the dataset grows by the volumes written |
| Further layouts | ITK and MINC 2 in phase 5; written on request only (option `layout`, or the extension `.mnc`), the default stays MEDIO-IMAGE |
| MINC 2 | read and written with the HDF5 library alone, no libminc: MINC 2 works wherever HDF5 does |
| Values in MINC 2 files | float32 or float64 as real values, no scaled integers |
| Metadata in MINC 2 files | the fields MINC has for them, the native fields of the section `MINC`, and the complete attributes as JSON in `medio:json` |
| Metadata in ITK files | the attributes of the dictionary as entries of `MetaData`, and the complete attributes as JSON in the entry `MEDIO_JSON` |
| Dynamic images in ITK files | images with four dimensions |
| Unit notation | the UCUM codes of DICOM with the litre written `L` (`Bq/mL`), as in the other formats of libmedio |
| Version | 1.0; development files of version 0.1 are refused |

## Verification

Checked for version 1.0:

- **DICOM data dictionary**: all DICOM keywords named here exist in the DICOM
  data dictionary of pydicom with the tag and VR given (the source
  `generate_dictionary.py` uses for the attribute dictionary), among them
  `DecayCorrectionDateTime` (0018,9701, DT), `FrameReferenceTime` (0054,1300,
  DS) and `TriggerTime` (0018,1060, DS).
- **DICOM standard**: the definitions, units and defined terms were compared
  with the text of DICOM PS3.3 (edition 2026e): the PET Series module
  (C.8.9.1: `Units` with its terms and UCUM codes in C.8.9.1.1.3,
  `CorrectedImage`, `DecayCorrection` in C.8.9.1.1.5), the PET Isotope module
  (C.8.9.2: `RadionuclideTotalDose`, `RadionuclideHalfLife`,
  `RadionuclidePositronFraction`, `RadiopharmaceuticalStartDateTime`), the PET
  Image module (C.8.9.4: `FrameReferenceTime` in C.8.9.4.1.5,
  `ActualFrameDuration`, `TriggerTime`, `DecayFactor`, `DeadTimeFactor`), the
  Enhanced PET Image module (C.8.22.6: `DecayCorrectionDateTime`) and the
  table dynamics macros (C.8.15.3.5, C.8.22.5.4: Table Position). The
  comparison changed the draft in three places: `FrameReferenceTime` is
  described as DICOM defines it (not as the time of the average activity,
  which is only one of its implementations), `TablePosition` no longer claims
  the sign convention of DICOM, and the SUV kind is no longer part of the
  unit of `GML`.
- **UCUM**: the codes of the unit table are valid in the case sensitive
  variant of UCUM (ucum.org), which defines the litre as `l` and as `L`.
- **Other readers**: an example file of this layout written with `h5py` is
  read identically by `h5py` and by pyfive, a reader that does not use the
  HDF5 library. With the lowest format bound it has a version 0 superblock.
- **User block**: the user block sizes (powers of two from 512) are
  documented with `H5Pset_userblock()` in the HDF5 sources.
- **Test datasets**: the test datasets of all formats can be written in this
  layout and pass the checker (`testsuite/hdf5/tools/check_hdf5.py`). Several
  of them have no unit (Philips, NIfTI and STIR files), which is why the unit
  is not required. None of them provides `DecayCorrection`, `CorrectedImage`
  or the code of the radionuclide; `DecayCorrectionDateTime` is given by the
  Siemens Interfile datasets only, `FrameReferenceTime` by none of them
  (sidecars of dcm2niix have it).

- **Windows**: the CI builds libmedio with HDF5 support on Windows (MSYS2,
  MinGW-w64 GCC, see `.github/workflows/ci.yml`) and runs the whole test suite
  there. The tests of HDF5 files pass: reading and writing, the file kept
  open with `QFile` besides the HDF5 library, replacing an existing file by
  the completed temporary file, and a file name with characters outside of
  ASCII.

Decided for version 1.0:

- Planes larger than 1 MiB are one chunk each; planes are never split.
- The frame attributes are the datasets of `/image/volumes` listed above.
  Further values of single frames (e.g. the scatter fraction) stay in the
  JSON object; datasets for them can be added by a minor version.
- The SUV kind (DICOM SUV Type) has no typed attribute; it can be added by a
  minor version together with the key of the attribute dictionary.

Not verified (none of them changes the layout):

- Reading the variable-length UTF-8 string attributes with MATLAB, R
  (`rhdf5`, `hdf5r`) and Java; the files were read with `h5py`, pyfive and the
  HDF5 C library.
- Windows with HDF5 libraries other than the one of MSYS2 (see below), e.g.
  the builds cross-compiled with MXE: file names with characters outside of
  ASCII are known to need attention with HDF5 libraries older than 2.0.
