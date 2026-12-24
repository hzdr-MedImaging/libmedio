# libmedio documentation

- [Format independent access to the image data](format-independent-access.md):
  reading and writing the frames of every format in C++ (`CMedIOData`,
  `CMedIOVolume`), new files of any writable format
- [Format independent header attributes](header-attributes.md): the attributes
  of every header as JSON object with DICOM keywords
- [Conversion to and from NIfTI](nifti.md): the command line tools, the metadata
  in JSON and DICOM header extensions, writing NIfTI files from applications
- [Converting between all formats](medioConvert.md): the command line tool
  `medioConvert` and its names `<source>2<target>`
- [Interfile support (design)](interfile.md): the Interfile variants (3.3,
  the PET proposal/STIR, Siemens, PMOD) and the phases of their support
- [HDF5 support](hdf5.md): the specification of the layout for PET images in
  HDF5 files (version 1.0), its metadata and how libmedio reads and writes it
- [DICOM](dicom.md): reading image series and writing PET, CT and MR series
  and multi-frame images, the attributes of a series, limits and open points
- [DICOM network](dicom-network.md): the network protocol of DICOM (PS3.8,
  PS3.7), verifying a node (C-ECHO), sending files to it and receiving files
  from nodes (C-STORE), querying an archive and retrieving images from it
  (C-FIND, C-GET, C-MOVE), series of nodes in place of files (`dicom://...`),
  connections secured with TLS, the command line tool `medioDicom`, what is
  sent and what is understood
- [Python: pmedio](python.md): `load()`/`save()`, `open()`/`create()`, nibabel
  images, the legacy ECAT7 interface, installation
- [R: Rmedio](../r/README.md)
- [2026 summer student project](summer-student-2026/README.md): the start of
  the NIfTI support

The public headers in `src/` document the C++ API in detail.
