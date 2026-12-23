# Conversion to and from NIfTI
The command line tools `ecat2nifti`/`nifti2ecat` (ECAT7) and
`philips2nifti`/`nifti2philips` (Philips image `.img` and Syntegra `.syn`
files) convert complete files:
```bash
ecat2nifti    [-2] [--float] [--sidecar] [--no-extension] input.v [output.nii[.gz]|output.hdr[.gz]]
philips2nifti [-2] [--float] [--sidecar] [--no-extension] input.img|input.syn [output.nii[.gz]|output.hdr[.gz]]
nifti2ecat    input.nii[.gz]|input.hdr[.gz]|input.img[.gz] [output.v]
nifti2philips input.nii[.gz]|input.hdr[.gz]|input.img[.gz] [output.img|output.syn]
```
- The four names are one program, [`medioConvert`](medioConvert.md), which
  selects the conversion by the name it is called with: they are installed as
  symbolic links to it (as copies on Windows). `medioConvert` itself takes
  the same options and writes the same files (`medioConvert --float input.v
  output.nii`). The installation also has the names with the version of
  libmedio, e.g. `ecat2nifti-<version>` and `nifti2ecat-<version>`.
- NIfTI files hold the physical values (stored value × scale factor ×
  calibration factor, e.g. Bq/ml); data with a scale factor per frame or
  (Philips) per slice, or with `--float`, is written as float32.
  The values of a Philips CT also have the slope and the intercept of its
  main header.
- `nifti2ecat` and `nifti2philips` write 16 bit integers with a scale
  factor per frame. A frame of only integer values that fit into 16 bit
  integers (e.g. a label image or CT values in HU, also stored as float)
  gets the scale factor 1, so its values stay exactly the same; other
  frames are scaled by their largest absolute value.
- ECAT7 voxel (i, j, k) is written as NIfTI voxel (i, j, nz-1-k) with qform
  and sform describing its position. NIfTI files of any orientation are
  reordered into the ECAT7 voxel order.
- A NIfTI file with oblique voxel axes (a rotated qform/sform), which ECAT7
  and Philips files cannot store, is resampled onto axes parallel to the
  patient axes when it is converted into them, which changes the voxel values
  and usually the dimensions; axes that are off the patient axes by at most
  0.1 voxels are taken as the patient axes without resampling. The options
  `--resample=nearest`, `--no-resample` and `--oblique-tolerance=<voxels>`
  and the defaults of `CMedIOData` (`setDefaultObliqueHandling()` etc.) for
  `CNIFTIConverter` change that, see
  [medioConvert](medioConvert.md#images-with-oblique-voxel-axes).
- The attributes of the source (see [Format independent header attributes](header-attributes.md),
  incl. patient data and all native header fields) and the frame timing are
  stored as JSON header extension with BIDS PET keys (`--sidecar`: also as
  `<output>.json`) and restored by `nifti2ecat`/`nifti2philips`. JSON written
  by earlier versions (ECAT7 fields at the top level) is still read.
- For other tools, a DICOM header extension holds the same attributes as
  DICOM data set and the frame timing in the private tags of PMOD, and
  `descrip` holds `<patient name> [<study type>] <study description>` like
  in the NIfTI files of PMOD. PMOD reads the units and the frame timing from
  them; in Python, nibabel returns the extensions of a file:
  ```python
  import json, nibabel as nib
  ext = {e.get_code(): e for e in nib.load("out.nii.gz").header.extensions}
  metadata = json.loads(ext[6].get_content())  # BIDS keys, e.g. metadata["FrameTimesStart"]
  ds = ext[2].get_content()                    # pydicom data set, e.g. ds.PatientWeight
  ```
- NIfTI files of other tools without this JSON metadata provide the values
  of their DICOM header extension (e.g. the units and frame timing of PMOD)
  and, for files of PMOD, the patient name, study type and description of
  `descrip`. `--no-extension` writes neither extension.
- A NIfTI file without header extensions and sidecar (written again by SPM,
  FSL or nibabel) only has the geometry and the data. An ECAT7 file made from
  it has no placeholders for what is not known (see
  [header-attributes.md](header-attributes.md)). The duration of the frames
  is `pixdim[4]` for 4D data, and for a 3D image if `xyzt_units` has a unit
  of time (libmedio writes the duration of the frame there); a tool that
  writes a unit of time and `pixdim[4]` 1 for every 3D image gives a frame
  of 1 s.
- JSON sidecars of other tools (BIDS PET, dcm2niix) are read as well:
  - without `FrameTimesStart` (dcm2niix before 2023), the frame start times
    are `FrameReferenceTime - FrameDuration / 2`, or follow each other;
  - the radionuclide comes from `TracerRadionuclide`, or from the half-life
    of a PET radionuclide (dcm2niix writes only `RadionuclideHalfLife`);
  - the injection time comes from `TimeZero` and `InjectionStart`;
  - the time the values are decay corrected to (`DecayCorrectionDateTime`)
    comes from `TimeZero` and `ImageDecayCorrectionTime`;
  - `FrameReferenceTime` (s, one value per frame, dcm2niix) is the frame
    attribute `FrameReferenceTime` (ms) of the frames in `Frames`.

  Dates and times without time zone (DICOM, dcm2niix, microPET) are taken as
  local time of the machine (`TZ`), BIDS `TimeZero` is written in local time.
- Philips files are converted via the ECAT7 representation of libmedio; the
  x/y image position of Philips slices is not used.

Applications get the same metadata when they write NIfTI files themselves:

- With the generic interface (`writeMainHeader()`/`writeVolume()` of
  `CMedIOData`), see [Format independent access to the image data](format-independent-access.md).
- With the NIfTI classes directly:
  - `CNIFTIFile::writeMainHeader()` and the `save()` of a NIfTI header store
    its attributes as JSON and DICOM extensions and set `descrip`.
  - `convertFrom()` of a NIfTI header takes over the attributes of the ECAT7,
    Philips or other NIfTI version headers. While the source main header
    belongs to an open file, this includes the timing of all frames.
  - `CNIFTIFile::writeMatrix(data, frame, start, duration)` stores the timing
    of a volume.
  - A header changed and saved again (e.g. anonymized) replaces the metadata
    extensions completely.
  - `convertFrom()` of the ECAT7 headers takes over the attributes and frame
    timing of a NIfTI header.

```cpp
CNIFTIFile nifti("out.nii.gz", CNIFTIMainHeader::NIFTI1);
nifti.open(QIODevice::WriteOnly);
QScopedPointer<CNIFTIMainHeader> header(nifti.createEmptyHeader());
header->convertFrom(ecatMainHeader, ecatSubHeader);   // geometry, attributes, timing
header->updateAttributes(QJsonObject{{"PatientWeight", 72.5}});
nifti.writeMainHeader(*header);                      // header + JSON/DICOM extensions
nifti.writeMatrix(volume, 1, 0.0, 30.0);             // volume 1, start 0 s, duration 30 s
```

**Access rights and existing files** (Unix): new files are created like
every new file, with the rights the umask of the process gives
(`0666 & ~umask`). A file that replaces an existing one takes its access
rights, whether that file was writable or not (the rights of its directory
decide whether a file can be replaced): the `.nii` file, both files of a
header/image pair, their compressed forms and the sidecar file `<output>.json`.
The existing files are replaced when the new file is opened for writing, not
when it is complete: if writing fails or is aborted (`CMedIOData::abort()`, an
exception in a `with` block of `pmedio.create()`) they are gone, as the new
files are removed then, both files of a header/image pair. (The directory of a
DICOM series, the file of a multi-frame
DICOM image and HDF5 files are written under a temporary name and keep an
existing target until they are complete.) The data of a compressed file is
written without compression into a temporary file of `QDir::tempPath()`
(`TMPDIR`) first, which is removed in either case.

An output name ending with `.hdr`/`.img` writes a header/image pair. The
details are documented in `src/nifti/CNIFTIConverter.h`. Analyze 7.5 files
(`.hdr`/`.img` without NIfTI magic) are not supported. The NIfTI support was
started in the 2026 summer student project, see
[summer-student-2026](summer-student-2026/README.md).
