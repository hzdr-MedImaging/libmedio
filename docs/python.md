# Python: pmedio
The Python module `pmedio` (`python/`, nanobind) offers the format
independent access with numpy arrays.

## Whole images: load() and save()
`pmedio.load()` and `pmedio.save()` read and write all frames of an image at once:
```python
import pmedio

image = pmedio.load("image.v", orientation="RAS")    # ECAT7, NIfTI, Philips, Interfile, microPET, DICOM
image.data                                            # physical values (nx, ny, nz, frames), float32
image.affine                                          # 3 x 4, voxel -> LPS (mm)
image.frame_start, image.frame_duration               # s, one per frame
image.attributes["PatientWeight"]                     # header attributes (dict)
image.data = image.data * 2.0
image.save("image.nii.gz")                            # or pmedio.save(path, image)
```
- `pmedio.load(path, frames=[...], orientation=...)` selects frames by their
  numbers and reorders the voxels (default: the voxel order of the file). All
  frames need the same geometry; files with other frames are read with
  `pmedio.open()`.
- `pmedio.Image(data, affine=..., frame_start=..., frame_duration=...,
  attributes=...)` makes an image from a 3D or 4D array; `pmedio.save(path,
  array)` writes an array with identity affine. `save()` writes like
  `pmedio.create()` (see below), with `like=`, `format=` and `overwrite=`: the
  main header is made from the image or converted from `like`, the attributes
  of the image are set in it. The attributes of the frames (`"Frames"`, one
  entry per frame as `load()` returns them, e.g. `"DecayFactor"`) are stored
  with the frames as far as the format has a place for them. Invalid images
  create no file, and no file is left behind if writing fails.
- An image with oblique voxel axes (an affine with a rotation, `image.oblique`)
  is loaded as it is in the file and keeps its affine in NIfTI and HDF5 files.
  ECAT7, Philips and Interfile files cannot store a rotation: `save()`
  resamples the image onto axes parallel to the patient axes for them, which
  changes its values and usually its shape. `load()` and `save()` (and
  `open()`/`create()`) take the settings of
  [Format independent access](format-independent-access.md#images-with-oblique-voxel-axes):
  ```python
  image = pmedio.load("oblique.nii.gz")                   # image.oblique: True
  image.save("image.v")                                   # resampled, linear interpolation
  image.save("image.v", overwrite=True, interpolation="nearest", oblique_tolerance=0.05)
  image.save("image.v", overwrite=True, oblique="error")  # ValueError instead
  aligned = pmedio.load("oblique.nii.gz", oblique="always")   # resampled when read
  ```
  `oblique` is `"resample"` (default: where the format needs it), `"always"`
  (also when reading, and for NIfTI and HDF5 files), `"closest"` (never: the
  closest axes, the voxels get other positions) or `"error"`;
  `interpolation` is `"linear"` or `"nearest"`; `oblique_tolerance` is the
  deviation in voxels (default 0.1, `Volume.oblique_deviation`) up to which
  the closest patient axes are taken without interpolation. Files have them
  as properties (`File.oblique`, `File.interpolation`,
  `File.oblique_tolerance`, and `File.resampled` for the last volume read or
  written). `image.resample(interpolation)` and `Volume.resample()` resample
  in memory.
- `image.to_nibabel()` returns the image as `nibabel.Nifti1Image` (the affine
  in the RAS coordinates of nibabel, 3D for one frame), and
  `pmedio.Image.from_nibabel(nibabel_image, frame_start=..., frame_duration=...,
  attributes=...)` makes an image from any 3D or 4D nibabel image (its scaled
  values, the affine converted into LPS). Both need nibabel
  (`pip install nibabel`), which is no requirement of pmedio otherwise.

## Single frames: open() and create()
`pmedio.open()` and `pmedio.create()` read and write single volumes
(`pmedio.Volume`):
```python
import numpy as np
import pmedio

with pmedio.open("image.nii.gz") as f:              # ECAT7, NIfTI, Philips, Interfile, microPET, DICOM
    for frame in f.frame_numbers():
        v = f.read_volume(frame)                      # pmedio.Volume, voxel order of the file
        values = v.values()                           # physical values, shape (nx, ny, nz)
        v.affine                                      # 3 x 4, voxel -> LPS (mm)
        v.reorient("RAS")                             # e.g. the nibabel convention
        v.frame_start, v.frame_duration               # s

    # a file in another format with the main header of the source
    with pmedio.create("image.v", like=f) as out:
        for k, frame in enumerate(f.frame_numbers()):
            out.write_volume(f.read_volume(frame), k + 1)

# a file made from volumes alone, with header attributes
v = pmedio.Volume(np.zeros((64, 64, 32), dtype=np.float32), affine=np.eye(3, 4))
with pmedio.create("new.nii.gz", frames=2, attributes={"PatientWeight": 72.5}) as out:
    out.write_volume(v, 1)
    out.write_volume(v, 2)
```
- `pmedio.Volume` corresponds to `CMedIOVolume`: `stored()` and `values()`
  return copies of the voxels (x running fastest), `scale_factors`,
  `intercept`, `affine`, `position()`, `voxel_size`, `orientation`,
  `reorient()` and the frame timing. `attributes` holds the header
  attributes of the frame as dict (e.g. `"DecayFactor"`): `read_volume()`
  sets them, `write_volume()` stores those the format has a place for.
- `pmedio.create(path, like=source)` takes the format from the file name
  (`.v`, `.nii`/`.nii.gz`/`.hdr`, `.img`/`.syn`, `.hv`, and with HDF5 support `.h5`/`.hdf5`/`.hdf` and `.mnc`) or from `format=pmedio.Format...`,
  and replaces an existing file only with `overwrite=True`. The volumes
  written are converted into the representation of the file (e.g. the
  datatype and scaling of a NIfTI main header).
- Without `like`, the main header is made from the first volume written
  (`CMedIOData::mainHeaderFromVolume()`). `frames=n` gives the number of
  frames, which a NIfTI file needs in advance; a NIfTI file of several frames
  stores the physical values as float32. A file closed without a volume, and
  a NIfTI file without all of its frames (with `like`: the frames of the
  source), is removed.
- **An exception in the `with` block aborts the file**: it is not completed,
  whatever was written and also if all frames were written, and the exception
  goes on. A file with a part of its frames would otherwise be a complete ECAT,
  HDF5 or MINC file that nothing tells from the one it was to become.
  `File.abort()` does the same without a block; call `close()` before the
  exception to keep the file.
  - A DICOM series or multi-frame image, an HDF5 and a MINC file are written
    under another name until they are complete: nothing of the new file is
    left, and an existing target (`overwrite=True`) stays as it is.
  - ECAT, NIfTI, Philips and Interfile files are written under their own
    name, and an existing target is removed when the new file is created:
    there is no file of the name after the block.

  A block that ends without an exception completes the file with the frames
  that were written: ECAT, Philips, HDF5 and MINC files take any number of
  them, NIfTI and Interfile files and DICOM series need all frames of their
  main header (`ValueError`, and no new file).
- `attributes={...}` sets header attributes (DICOM keywords such as
  `"PatientWeight"`, or native fields in the section of the format, as
  returned by `File.attributes()`); invalid values raise an error before the
  file is created. `File.attributes()` of a file created for writing returns
  the attributes of its main header as written.
- NIfTI files keep the frame timing of the volumes written as JSON header
  extension (`FrameTimesStart`, `FrameDuration`, as written by
  `CNIFTIConverter`), see `CMedIOData::writeMatrix()` and [NIfTI](nifti.md).

## Legacy interface (ECAT7 only)
`pmedio.MedIOImage`, `pmedio.read()` and `pmedio.write()` are the older
interface for ECAT7 files only. They are kept unchanged for existing scripts;
new code uses `load()`/`save()`, which also read and write ECAT7 files:

| ECAT7 only (legacy) | All formats |
| --- | --- |
| `img = pmedio.read(path)`, `np.asarray(img)` or `img.toarray()` | `image = pmedio.load(path, orientation="RAS")`, `image.data`: the same values in the same voxel order |
| `pmedio.read(path, volumes=[3, 1])` | `pmedio.load(path, frames=[3, 1], orientation="RAS")` |
| `cols=`, `rows=`, `planes=` (numbered from 1) | slices of `image.data`, e.g. `image.data[1:3]` for `cols=[2, 3]` |
| `img.mhead`, `img.shead` (native ECAT7 fields) | `image.attributes` (DICOM keywords, native fields in the section `"ECAT7"`), `image.frame_start`, `image.frame_duration` (s) |
| `pmedio.write(img, path)` | `image.save(path)` or `pmedio.save(path, image)`, format from the file name |
| `dataType="short"` etc. | the data type of `image.data`: integer arrays are stored as they are, float arrays as float |

## Header attributes
`File.attributes()` and `Image.attributes` hold the attributes of a file as
dict (DICOM keywords, native fields in the section of the format, frame
attributes in `Frames`), and `pmedio.dictionary_entry("(0010,1030)")` returns
an entry of the dictionary, see [Format independent header attributes](header-attributes.md).

## DICOM
A DICOM series is loaded and opened with its directory or with one of its
files (`pmedio.Format.DICOM`), see [dicom.md](dicom.md):
```python
image = pmedio.load("study/pet")                     # all frames of the series
with pmedio.open("study/pet/IM0001.dcm") as f:       # the series of the file
    v = f.read_volume(1)
    v.scale_factors                                   # the Rescale Slope of every slice
```
A directory with several series is opened with a file of the series to read;
a series that cannot be read (missing slices, pixel data compressed with a
method that is not decoded) raises a `ValueError` with the reason. Pixel data
compressed with RLE Lossless or JPEG Lossless is read like pixel data without
compression. The frames of multi-frame images (Enhanced PET,
MR and CT, tomographic NM images, RT Dose) are slices like the images of
single files.
A medium is opened with its `DICOMDIR` or with the directory that holds it
(`pmedio.open("/media/cdrom/DICOMDIR")`), if it has one series; a series of a
medium with several series with one of its files. PET images of Philips in
counts are read in Bq/ml (or as SUV) with their private scale factors, the
time slots of a gated series are the frames of the file.

A series is written with `format=pmedio.Format.DICOM` (or `format="dicom"`)
into the directory of the given name, which tells no format by itself:
```python
pmedio.save("study/new-series", image, format=pmedio.Format.DICOM)
with pmedio.create("study/copy", like=f, format=pmedio.Format.DICOM) as out:   # frames of the source
    for n in f.frame_numbers():
        out.write_volume(f.read_volume(n), n)
```
- Written are PET images (modality PT), one file per slice with 16 bit
  integers and a scale factor per slice. An image whose attributes say `CT` or
  `MR` (`attributes["DICOM"]["Modality"]`, as a CT or MR series that was
  loaded has it) is written as CT or MR images, with its slices and its stored
  values; another modality raises a `ValueError`.
- The directory gets its name when the file is closed and all of its frames
  (`frames=n`, with `like` those of the source) were written: a series without
  all of them raises a `ValueError` on `close()` and leaves nothing behind.
- `overwrite=True` replaces a directory that is empty or holds nothing but the
  images of one DICOM series, also one that is not writable (the new directory
  gets its access rights, the old one is removed completely); other
  directories, files and links raise an `OSError`, as does a directory whose
  images cannot be removed or which cannot be read (see
  [dicom.md](dicom.md#the-directory)).
- Values that are decay corrected to a time DICOM has no term for
  (`attributes["DecayCorrectionDateTime"]` without `"DecayCorrection"`, e.g. of
  a Siemens Interfile image with a reference time of its own) are written
  corrected to the start of the series, multiplied by the factor of the decay
  in between; set `attributes["DecayCorrection"] = "START"` to write them as
  they are. See [dicom.md](dicom.md#the-images).
- A name with the extension `.dcm` is one file with all slices and frames
  instead of a directory, a DICOM multi-frame image; the extension tells the
  format: `pmedio.save("pet.dcm", image)`, `pmedio.create("pet.dcm", like=f)`.
  `overwrite=True` replaces a file that is a multi-frame image. See
  [dicom.md](dicom.md#one-file-a-multi-frame-image).
- `compression="rle"` writes the pixel data of the images of a series or of
  the frames of a multi-frame image with the lossless compression RLE
  Lossless: `pmedio.save("pet.dcm", image, compression="rle")`,
  `image.save(path, format="dicom", compression="rle")`, `pmedio.create(path,
  like=f, format="dicom", compression="rle")`. The values stay the same, the
  files usually get smaller, and a multi-frame image can hold more than the 4 GiB of
  pixel data a file has room for without compression; see
  [dicom.md](dicom.md#compression). `"none"` and `None` (the default) write no
  compression; another name and a compression for a file of another format
  raise a `ValueError`.
- The series and its images get new UIDs; `StudyInstanceUID` and
  `FrameOfReferenceUID` of the attributes are kept, and the section `"DICOM"`
  of the attributes is written with its elements, see
  [dicom.md](dicom.md#writing-series).

## DICOM network
With a libmedio built with network support (`pmedio.has_network()`), a
series at a DICOM node, e.g. a PACS, can stand in place of a file, and the
services of nodes are used with `pmedio.DicomClient` and `pmedio.DicomServer`,
see [dicom-network.md](dicom-network.md):

```python
# a series of a node in place of a file: retrieved when it is loaded
image = pmedio.load("dicom://PACS@pacs.example.org:104/1.2.3/1.2.3.4")
image.save("result.nii.gz")
image.save("dicom://PACS@pacs.example.org:104")      # a new series, sent when it is complete

# the services of a node
pacs = pmedio.DicomNode("PACS@pacs.example.org:104")
client = pmedio.DicomClient("WORKSTATION", timeout=30)
client.echo(pacs)                                     # raises pmedio.DicomError if it fails
series = client.find(pacs, "series", StudyInstanceUID="1.2.3", Modality="PT",
                     SeriesInstanceUID=None, SeriesDescription=None)
for directory in client.retrieve(pacs, series[0], "/data/in"):
    image = pmedio.load(directory)                    # the directory of a series
client.send(pacs, "/data/out/series")

# receiving what nodes send
with pmedio.DicomServer("WORKSTATION", "/data/in") as server:
    server.listen(11112)
    for association in server:                        # one node after the other
        for directory in association.series:
            pmedio.load(directory).save(directory + ".nii.gz")
```

- **Locations:** `pmedio.load()` and `pmedio.open()` take
  `dicom://<AE title>@<host>[:<port>]/<study UID>/<series UID>` (`dicoms://`
  for a node with TLS) and retrieve the series; `pmedio.save()`,
  `Image.save()` and `pmedio.create()` take the location of a node,
  `dicom://<AE title>@<host>[:<port>]`, and send the new DICOM series when it
  is complete: when the file is closed, not if a `with` block ends with an
  exception or the file is aborted. What a node has stored stays there. The AE
  title of the program and the other settings of these transfers come from
  the environment variables `MEDIO_DICOM_AETITLE`, `MEDIO_DICOM_TIMEOUT`,
  `MEDIO_DICOM_RETRIEVE`, `MEDIO_DICOM_MOVE_PORT`, `MEDIO_DICOM_TLS_CERT`,
  `MEDIO_DICOM_TLS_KEY`, `MEDIO_DICOM_TLS_CA` and `MEDIO_DICOM_TLS_VERIFY`, see
  [Series of nodes in place of files](dicom-network.md#series-of-nodes-in-place-of-files).
  A transfer that fails raises `OSError` with the reason.
- **`DicomNode`** is a node: `DicomNode("PACS@host:104")`,
  `DicomNode("dicoms://PACS@host")` (TLS, port 2762) or `DicomNode("PACS",
  "host", 104, tls=False)`, with `aetitle`, `host`, `port` and `tls`. The
  functions that take a node also take its text.
- **`DicomClient(aetitle="LIBMEDIO", *, timeout=30.0, retrieve_method="auto",
  move_port=11112, certificate=None, key=None, key_password=None,
  authorities=None, verify="auto")`** uses the services of nodes;
  `DicomClient.from_environment()` is a client with the settings of the
  environment variables above.
  - `echo(node)` verifies the communication with a node.
  - `send(node, path)` sends a DICOM file, the files of a directory or a list
    of files and returns the files the node has stored; `warnings` gives those
    it stored with a warning.
  - `find(node, level="study", keys=None, limit=0, **more)` queries the
    studies of a node, the series of a study (`"series"`) or the images of a
    series (`"image"`). The keys are DICOM keywords, as a dict or as keyword
    arguments: a key with a value has to match (`PatientName="DOE*"`,
    `StudyDate="20261201-"`), a key with `None` is returned with every match.
    It returns the matches as dicts, with values as `image.attributes["DICOM"]`
    has them.
  - `retrieve(node, what, directory)` gets a study, a series or an image into
    a directory and returns the directories of the series; `what` is a match
    of `find()`, the UID of a study, or the UIDs of a study, a series and an
    image as a tuple. `retrieve_method` chooses between C-GET and C-MOVE; for
    C-MOVE the node has to know the client with its AE title, the address of
    its host and `move_port`.
  - An operation that fails raises `pmedio.DicomError`, an `OSError`, with the
    reason; wrong arguments raise `ValueError` or `TypeError`.
- **`DicomServer(aetitle="LIBMEDIO", directory=None, *, timeout=30.0,
  callers=None, called_required=False, tls=False, certificate=None, key=None,
  key_password=None, authorities=None, verify="auto")`** receives what nodes
  send and stores it as `<directory>/<Study Instance UID>/<Series Instance
  UID>/<SOP Instance UID>.dcm`. `listen(port=11112, address=None)` returns the
  port (0: a free one); `serve(timeout=None)` waits for a node and serves its
  association until it ends, and returns a `DicomAssociation` (`aetitle`,
  `files`, `series`, and `error`, which is `None` if the association ended as
  it should), or `None` if no node connected in time. Iterating over the
  server gives one association after the other until it is closed.
- **TLS** (`pmedio.has_tls()`): `certificate` and `key` are the PEM files of
  the certificate of the application entity and its private key, `authorities`
  a PEM file with the certificates that are trusted (default: those of the
  system), `verify` is `"auto"`, `"peer"` or `"none"`, see
  [Secured connections](dicom-network.md#secured-connections-tls).
- The operations block until they are done. They release the interpreter
  while they wait for the network, so that other threads run, e.g. a server
  in a thread next to a client; `serve()` without timeout ends with Ctrl-C.

## HDF5
HDF5 files (`.h5`, `.hdf5`, `.hdf`, see [hdf5.md](hdf5.md)) are read and
written like the other formats if libmedio was built with the HDF5 library;
the images ITK and SimpleITK write into HDF5 files and MINC 2 files (`.mnc`)
are read as well, and
`create()` and `save()` write them with `layout="itk"` and `layout="minc"`; a
file named `.mnc` is a MINC 2 file without it (`File.layout` tells the
layout of an HDF5 file: `"medio"`, `"itk"` or `"minc"`):
`pmedio.hdf5_version()` returns the version of that library, or `None` without
HDF5 support, where `open()` and `create()` fail for HDF5 files with an error
saying so. A new HDF5 file gets its name when it is closed; `close()` raises
`OSError` if it cannot be completed.

## Installation and build
Install libmedio into `PREFIX_PATH` first, then install the package
from the checkout with pip, which builds it with scikit-build-core:
```bash
pip install ./python                              # libmedio in /usr/local/petlib
BUILD_PREFIX=/path/to/prefix pip install ./python # libmedio in another prefix
```
`pip install -e ./python` installs it for development, `pip wheel ./python`
builds a wheel, and `CMAKE_ARGS` passes further options to CMake. With Python
3.12 or newer the module is built for the stable ABI of Python: the wheel
(`cp312-abi3`) can be installed with all newer Python versions as well; Python
3.10 and 3.11 get a wheel for their version. The package comes with type stubs
(`pmedio-stubs`) for editors and type checkers like mypy and pyright, generated
from the module when it is built. The module
can also be built with CMake alone (see `.github/workflows/ci.yml`); run the
tests with `pytest python/tests`. The bindings need Python 3.10 or newer and a
C++17 compiler; pip provides the build requirements (scikit-build-core,
nanobind, CMake), a plain CMake build needs `pip install nanobind` (and builds
for the stable ABI with `-DPMEDIO_STABLE_ABI=ON`). The library
itself stays C++11. The conda package `pmedio` is built with `python/conda.recipe` (see
[conda.recipe](../conda.recipe/README.md)).
