# Format independent header attributes
Every header (`CMedIOHeader`) describes its attributes as JSON object, so that
applications can use the attributes of any format without the header classes
of the formats:
```json
{
  "PatientWeight": 8.63,
  "RadionuclideTotalDose": 60780000,
  "AcquisitionDateTime": "2026-06-03T17:04:56Z",
  "Units": "BQML",
  "ECAT7": { "Patient_Weight": 8.63, "Dosage": 60780000, "Data_Units": "Bq/cc" }
}
```
```cpp
CMedIOHeader* mainHeader = NULL;
file->readMainHeader(mainHeader);                     // any format
QJsonObject attributes = mainHeader->attributes();
double weight = mainHeader->attribute("PatientWeight").toDouble();   // keyword
QJsonValue dose = mainHeader->attribute("(0018,1074)");              // or DICOM tag
mainHeader->setAttribute("PatientName", QString("Doe^Jane"));
attributes["PatientWeight"] = 72.5;
mainHeader->updateAttributes(attributes);            // whole object or single keys
```
- The keys are DICOM keywords, e.g. `PatientWeight` for the DICOM attribute
  (0010,1030), with the meaning and unit of the DICOM attribute (kg, Bq, s,
  ms, ...) and a JSON value: numbers, ISO 8601 dates and times (`Z` for UTC,
  without time zone if the format has none; these are taken as local time of
  the machine, as DICOM times are the local time of the scanner, so set `TZ`
  when converting data of another time zone), arrays for multiple values,
  objects for code sequences. `CMedIOHeaderDictionary` lists the keys with their
  DICOM tag (as number and as string `"(0010,1030)"`), VR, unit and the
  sequence holding them.
- `updateAttributes()` changes the keys it is given and keeps the others. In
  the section of the native fields of the header's own format (e.g. `ECAT7` of
  an ECAT7 header) it also keeps the fields that are not given. Every other
  value is replaced as a whole: the sections of other formats, the section
  `DICOM` of any header (also of a DICOM one) and `Frames`.
  `{"DICOM": {"Modality": "CT"}}` removes all other elements of the section.
  To change one element, give the whole section back:

  ```cpp
  QJsonObject section = mainHeader->attribute("DICOM").toObject();
  section["Modality"] = "CT";                          // section.remove(...) removes one
  mainHeader->setAttribute("DICOM", section);
  ```
- The values are converted from and into the units of the formats (e.g.
  Philips weight in g, ECAT7 height in cm, microPET dose in mCi or MBq).
- The native fields of the format are in a section named after the format
  (`ECAT7`, `Philips`, `microPET`, `NIfTI`, `DICOM`), without the fields describing the
  size, data type, scaling, geometry or layout of the image data.
- A DICOM series gives the attributes with the values of its elements, those
  of the first slice of the series and, for the frame attributes, of every
  volume, and its other elements (private elements, sequences, ...) in the
  section `DICOM`, see [DICOM](dicom.md#header-attributes). A frame whose
  slices differ in more than their pixels and positions (the times and factors
  of the slices of a scan with continuous bed motion) has the values of every
  slice in `Slices`, see [DICOM](dicom.md#the-values-of-the-slices).
- Values a format cannot store (keys of other formats, unknown keys, values
  it cannot represent) are kept in the header object and carried along by
  the conversions between the formats (`readMainHeader(header, format)`,
  `readMatrix(..., format)`, `writeMatrix()`, `CNIFTIConverter`). NIfTI files
  store all attributes in their JSON header extension, incl. the frame
  attributes of all frames (`Frames`) and BIDS keys for other tools, and the
  attributes of the dictionary in a DICOM header extension (see
  `src/nifti/CNIFTIExtensions.h`); this holds for every file written by
  libmedio, whether by the converters, `writeMainHeader()`/`writeVolume()`
  or `pmedio.create()`.
- `DecayCorrectionDateTime` is the time the values are decay corrected to. It
  is only given by formats that store it (the reference date and time of
  Siemens Interfile headers, `ImageDecayCorrectionTime` of BIDS sidecars) and
  never derived from other values.
- `CorrectedImage` and `DecayCorrection` say which corrections the values have,
  with the terms of DICOM (`NORM`, `DTIM`, `ATTN`, `SCAT`, `DECY`, `RAN`, ...;
  `NONE`, `START`, `ADMIN`). Siemens Interfile headers give them with their
  list of applied corrections and the reference time of the decay correction
  (see [Interfile](interfile.md)); a DICOM series is written with them, so that
  a program reading it knows that and to which time the values are decay
  corrected (see [DICOM](dicom.md#writing-series)). DICOM has no term for
  another time than these two: values of an activity that are corrected to
  one (`DecayCorrectionDateTime` without `DecayCorrection`) are written into a
  DICOM series corrected to the start of the series.
- `RandomsCorrectionMethod`, `ConvolutionKernel`, `AxialAcceptance` and, for
  every frame, `ScatterFractionFactor` describe the reconstruction as the DICOM
  series of Siemens reconstructions do (`DLYD`, `GAUSSIAN 2 2`, the largest
  ring difference, the scatter fraction in percent); Siemens Interfile headers
  give the same values.
- `RadionuclideCodeSequence`: ECAT7 and Interfile only have the name of the
  isotope (`Isotope_Name`, `isotope name`, e.g. `F-18`, `Tc-99m`, `La-133`).
  It is the code meaning of the attribute (`^18^Fluorine`, `^99m^Technetium`,
  `^133^Lanthanum`) and is set from it when a file is written; other parts of
  a code (code value, coding scheme) are kept in the header object only. A
  DICOM series is written with the code DICOM has for a PET radionuclide
  (`77004003`, `SCT` for `^18^Fluorine`), see [DICOM](dicom.md#writing-series).
- `TimezoneOffsetFromUTC` (`+0100`) is the time zone of the times of a DICOM
  series: a series that has it gives its times with this zone, and a series is
  written with its times in this zone (see [DICOM](dicom.md#writing-series)).
  The other formats store their times with a zone or in UTC and do not use
  it.
- ECAT7 fields set from the attributes and the image when a file is written,
  unless the native field of an ECAT7 source is given (section `ECAT7`):
  - `Calibration_Units` follows `Units`: 1 (calibrated) for an activity
    concentration (`BQML`, `Bq/ml`, `kBq/cc`, ...), 0 for counts, other units
    (e.g. `1CM`, the `1/cm` of an attenuation map, or `PROPCPS`, the values of
    an image without attenuation correction) or no units; 2 (processed) is
    kept.
  - `Recon_Type` of the image sub headers is the type `ReconstructionMethod`
    names with one of its parts (separated by `-`, `_`, `+`, `/`, `,` or
    space, whatever their case): `OSEM`, `MLEM`, `EM`, `ITERATIVE` are 7
    (as ROVER writes iterative reconstructions), `FORE` 6, `SSRB` 4, `MSRB` 5,
    `FAVOR` 3, `RAMP` 2, `FBP`, `FILTERED`, `BACKPROJECTION` 0; other methods
    do not change the type. Read from a file, the types 2 to 7 give
    `ReconstructionMethod` (`OSEM`, `FORE`, ...) as attribute of the frame. The
    type 0 gives none: it is also the value of files that do not give the
    type.
  - `Distance_Scanned` (cm) is the axial length of the image, the number of
    planes times their distance.
  - `Acquisition_Type` is the type `SeriesType` (DICOM (0054,1000), e.g.
    `["WHOLE BODY", "IMAGE"]`) gives with its first value: `STATIC` and
    `WHOLE BODY` are 3 (static emission), `DYNAMIC` 4, `GATED` 5. Without it
    the type follows the image: 2 (transmission) for linear attenuation
    coefficients (`Units` `1CM`, the `1/cm` of an attenuation map, also of
    those made from a CT), 5 for more than one gate, 3 for one frame, 4 for
    several frames. The main header is written before the frames, so the
    type of the file changes with the frames written into it. Read from a
    file, the types 3 to 5 of an image give `SeriesType` (`STATIC`,
    `DYNAMIC` or `GATED`, then `IMAGE`). `CECAT7MainHeader::hasAcquisition_Type()`
    says whether a header got a type or follows the image.
  - `Transaxial_FOV` (cm) is the field of view of the scanner, and
    `ReconstructionDiameter` (DICOM (0018,1100), mm; Siemens Interfile
    `%reconstruction diameter (mm)`) the part of it a reconstruction shows:
    the field of view divided by the zoom of the reconstruction, `Recon_Zoom`
    of the image sub headers (69.3 cm and the zoom 2 are 346.5 mm). Written,
    the field of view is the diameter times the zoom of the frames (1 for
    frames of other formats, which have no zoom; a diameter of 0 or less is
    none), without diameter the width of the image, the number of voxels in x
    times their size. Read from a file, the field of view and the zoom of its
    frames give `ReconstructionDiameter`. They give none if one of them is 0,
    if the frames have different zooms, if the header belongs to no file
    (the zoom is a field of the sub headers), and if the diameter would just
    be the width of the image, which is what is written for an image without
    diameter. A frame of an ECAT7 file keeps its `Recon_Zoom` when it is
    written into another ECAT7 file with `writeVolume()`, as its `Recon_Type`.
- What is not known is left empty or 0 in an ECAT7 file made from another
  format, as the fields are read as attributes of the image: no serial number
  (`DeviceSerialNumber`), study description, energy window (0 keV), scanner
  model (`System_Type` 0, `ManufacturerModelName`), radiopharmaceutical,
  isotope or positron fraction (`Branching_Fraction` 0). A new
  `CECAT7MainHeader` has no serial number, study description or energy
  window either; its other defaults are those of an ECAT EXACT HR+
  (`System_Type` 962, `Transaxial_FOV` 58.3 cm, `Branching_Fraction` 1), which
  the conversions replace. `Calibration_Factor` is 1: the values of the
  frames are scaled by their scale factors alone.
- The other formats store only their own fields. The physical values of
  Philips slices scaled to SUV depend on the dose, times, half life and
  weight of the main header: change them before the frames are written.

The details are documented in `src/CMedIOHeader.h`, `src/CMedIOHeaderDictionary.h`
and `src/CMedIOHeaderMapping.h`. In Python, `pmedio.open(path).attributes()` and `pmedio.load(path).attributes`
returns the attributes of a file as dict (incl. the frame attributes in
`Frames`), and `pmedio.dictionary_entry("(0010,1030)")` an entry of the
dictionary; files created with `pmedio.create(path, like=source)` get the
attributes of the source (see [Python](python.md)); in R, `readMedio(path)$attributes`
holds them as named list (see [r/README.md](../r/README.md)).
