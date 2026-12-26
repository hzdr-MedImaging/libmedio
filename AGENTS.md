# AGENTS.md – libmedio

Guidance for AI coding agents (and humans) working on **libmedio**. Read this
before changing code. Human contributors should start with
[README.md](README.md).

## Project overview

libmedio is a portable C++/Qt5 library to read and write medical imaging data
formats, primarily from nuclear medicine (PET): ECAT 6/7, NIfTI-1/NIfTI-2
(single files and header/image pairs, also gzip compressed), Philips PET
(image, Syntegra, sinograms, list mode), Interfile (incl. Siemens
reconstructions; written as STIR writes images), Siemens Concorde microPET and
DICOM image series (written: PET, CT and MR images, as single images or as one
multi-frame image, also compressed with RLE Lossless, see docs/dicom.md). It also
converts complete images between ECAT7/Philips and NIfTI (`CNIFTIConverter`), and
talks the network protocol of DICOM (verifying a node, sending files to it,
receiving files from nodes, querying an archive and retrieving images from it, see
docs/dicom-network.md).

- Licensed under Apache-2.0. Python bindings (`pmedio`, nanobind) live in `python/`,
  the R package (`Rmedio`, Rcpp) in `r/`.
- C++11 with Qt5 (Core; optionally Network); depends on zlib and
  [librtdebug](https://github.com/hzdr-MedImaging/librtdebug).
- Applications and pipelines use the library on real patient data.
  **Correct voxel values, geometry and metadata, and backward compatibility of
  the public API and of the written files, matter more than elegance.**

Do not hard-code versions in documentation or instructions. The library
version is `PKG_VERSION` in `CMakeLists.txt`, the librtdebug and Python
package versions used by the CI are in `.github/workflows/ci.yml`.

## Repository layout

```text
CMakeLists.txt, Makefile   # CMake build; the Makefile wraps it (build-$(OS) dirs, PREFIX)
src/                       # the library
  CMedIO*.{h,cpp}          # base classes (CMedIOData, CMedIOHeader) and the format factory
  ecat/, ecat/ecat6/, ecat/ecat7/   # ECAT 6/7
  nifti/, nifti/nifti1/, nifti/nifti2/  # NIfTI and CNIFTIConverter (ECAT7/Philips <-> NIfTI)
  interfile/               # Interfile (see docs/interfile.md)
  hdf5/                    # HDF5 (optional, CMake option MEDIO_WITH_HDF5; reading and writing the layout of docs/hdf5.md)
  dicom/                   # DICOM: image series (CDicomFile, see docs/dicom.md); private: data dictionary, data sets and
                           # Part 10 files, the codecs of compressed pixel data (CDicomCodec: reading RLE and JPEG
                           # lossless, writing RLE), the series reader (CDicomSeries, also of the files of a DICOMDIR)
                           # and writer (CDicomSeriesWriter, PET, CT and MR images: a file per slice or one multi-frame
                           # image, also with RLE Lossless; CDicomClassic: the elements of single CT and MR images
                           # for those of the Enhanced objects); also used by the DICOM extension of NIfTI
                           # network (see docs/dicom-network.md): nodes, the client and the server (CDicomNode,
                           # CDicomClient, CDicomServer: C-ECHO, C-STORE, C-FIND, C-GET, C-MOVE; CDicomTls: the
                           # settings of connections secured with TLS; CDicomSocket.h, private: the sockets;
                           # CDicomLocation: "dicom://..." in place of a file name, which CDicomFile retrieves
                           # when it is opened and sends when a new series is complete); private: the PDUs of
                           # the Upper Layer protocol (CDicomPdu.h), associations of a requestor and an acceptor
                           # (CDicomAssociation, on any QIODevice), messages (CDicomMessage), sending files
                           # (CDicomStorageUser, CDicomStorageFile), receiving them (CDicomStorageProvider), queries
                           # and retrievals (CDicomQueryUser); the sockets need the optional module Qt5Network
                           # (CMake option MEDIO_WITH_NETWORK)
  philips/                 # Philips PET formats
  micropet/                # Siemens Concorde microPET
  helpers/                 # shared utilities
  include/                 # bswap.h, config.h.in and the extension-less public stubs (stubs/)
examples/                  # command line tools (medioConvert with the names ecat2nifti, ecat2hdf5, ...; medioDicom: the
                           # DICOM network client and server; img2ecat, ecatutil, ...)
testsuite/                 # QtTest/CTest test suite
  data/                    # test datasets in several formats + expected values (see data/README.md)
  common/MedIOTestData.h   # enumerates the test data for data-driven tests (DicomPeer.h, DicomScript.h: the peers of
                           # the network tests, at a port of the loopback interface and without a network)
  ecat/, nifti/, philips/  # tests per format; nifti/data holds synthetic NIfTI fixtures
  matrix/, attributes/     # format independent matrix access and attributes (CMedIOVolume, CMedIOHeaderDictionary),
                           # conversions between all writable formats (testConversions), the access rights of
                           # written files and directories (testFileModes)
  tools/                   # the command line tools (medioConvert and its names <source>2<target>, e.g. ecat2nifti;
                           # medioDicom, also against nodes of pynetdicom: medioDicomInterop.py)
  interfile/               # Interfile header syntax, image layout, reading the test datasets and writing,
                           # sinograms (data/: planes of a compressed sinogram and their values)
  hdf5/                    # identification, reading and writing of HDF5 files, with and without HDF5 support
                           # (data/: fixtures made with h5py, data/itk/: images of ITK, data/minc/: MINC 2 files);
                           # tools/: prototype and checker of the HDF5 layout (docs/hdf5.md), Python
  dicom/                   # DICOM data sets and files: dictionary, transfer syntaxes, character sets, compressed
                           # pixel data; reading and writing series
                           # (data/: synthetic files and series made with pydicom; dicom_section.py: the elements of
                           # a series as JSON with pydicom, the reference of the section "DICOM" of the attributes);
                           # the network protocol from both sides, with and without network support (network/:
                           # the PDUs of conversations of two application entities of pynetdicom; network/tls/:
                           # the certificates and keys of the TLS tests)
python/                    # Python bindings and their tests
r/                         # R package Rmedio (bundles src/ via r/tools/vendor.sh, see r/README.md)
conda.recipe/              # conda recipes for conda-forge (libmedio; pmedio, r-rmedio in python/, r/conda.recipe), build-local.sh
docs/                      # documentation (C++ API, header attributes, NIfTI, Python) and the 2026 summer student report
.github/workflows/ci.yml   # CI: build/test matrix (Linux, macOS, Windows with MSYS2), install + Python bindings, R package, test data check
.github/workflows/conda-packages.yml  # conda packages of the recipes, attached to the GitHub releases
.github/workflows/r-package.yml       # R source package Rmedio_<version>.tar.gz, attached to the GitHub releases
.github/workflows/release.yml         # releases: pull request with the version (scripts/set_version.sh), then tag, GitHub release and packages
```

## Build and test

```bash
# dependencies on Ubuntu/Debian
sudo apt-get install cmake g++ qtbase5-dev zlib1g-dev pkg-config

# librtdebug, installed into the search/install prefix of libmedio
git clone --branch <version> https://github.com/hzdr-MedImaging/librtdebug.git
cmake -S librtdebug -B build-rtdebug -DPREFIX_PATH=/usr/local/petlib
cmake --build build-rtdebug -j && cmake --install build-rtdebug

# libmedio
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DPREFIX_PATH=/usr/local/petlib
cmake --build build -j
ctest --test-dir build --output-on-failure
```

`PREFIX_PATH` (default `/usr/local/petlib`, must exist) is the search and
install prefix. The example `image2ecat` needs the non-public COREG library and
is only built if it is found. The test data directory can be changed with
`-DMEDIO_TEST_DATA_DIR=...`. HDF5 support is optional (`-DMEDIO_WITH_HDF5=AUTO|ON|OFF`,
default `AUTO`: with the serial HDF5 library if it is found, `libhdf5-dev`);
the sources have to compile and the tests have to pass with and without it.
Network support is optional as well (`-DMEDIO_WITH_NETWORK=AUTO|ON|OFF`, default
`AUTO`: with the module Qt5Network if it is found, which `qtbase5-dev` has), with
the same rule.

The `Makefile` wraps CMake with build directories named `build-$(OS)` (e.g.
`build-l64`): `make`, `make install`, `make DEBUG=1`, `make PREFIX=...`.
Windows builds are cross-compiled with MXE toolchains (`OS=w64`/`OS=w32`).

Python bindings (`python/`, module `pmedio`): install the library into
`PREFIX_PATH` first, then `pip install -e ./python` (scikit-build-core; the
environment variable `BUILD_PREFIX` selects another prefix) and run
`pytest python/tests` (the CI builds them with CMake, see `ci.yml`).

R package (`r/`, `Rmedio`): it does not use CMake or an installed libmedio but
compiles the libmedio sources with the compiler of R. `r/tools/vendor.sh`
copies `src/` and some test data into the package (not tracked in git), then
`R CMD build r` and `R CMD check --as-cran Rmedio_*.tar.gz`. `R CMD INSTALL r`
installs it from the checkout. Needs R with `Rcpp` and `jsonlite`.

## Architecture

- `CMedIODataFactory::identify()`/`create()` identify the format of a file and
  return a heap-allocated `CMedIOData` subclass (`CECATFile`, `CNIFTIFile`,
  `CPhilipsFile`, `CConcordeFile`, `CInterfileFile`, `CHDF5File`, `CDicomFile`). `CMedIOData` extends `QFile`.
- Call `open(mode)`, then the format-specific methods (`readMainHeader()`,
  `readSubHeader()`, `readMatrix()`, `write...()`). Matrices are addressed by
  their (frame, plane, gate, bed, data) index (Philips: frame, slice); `-1`
  selects the default.
- Headers derive from `CMedIOHeader` and convert into each other with
  `convertFrom()`. Conversions between formats use the ECAT7 headers as common
  representation (see `src/nifti/CNIFTIConverter.h`).
- A static (`libmedio.a`) and a shared (`libmedio.so`) library are built from
  the same sources.

## Validate before you push

Run the checks that match the files you touched:

| Changed files | Check |
| --- | --- |
| Library, examples, tests (C++) | build in Release **and** Debug (`-DCMAKE_BUILD_TYPE=Debug` compiles the `D()` debug output) and run `ctest --test-dir build --output-on-failure` |
| `src/hdf5/`, the HDF5 build option | additionally build and test with `-DMEDIO_WITH_HDF5=ON` and with `-DMEDIO_WITH_HDF5=OFF` |
| The network protocol and its services (`CDicomPdu`, `CDicomAssociation`, `CDicomMessage`, `CDicomStorage*`, `CDicomQueryUser`, `CDicomSocket`, `CDicomTls`, `CDicomLocation`, `CDicomClient`, `CDicomServer`), series of nodes in `CDicomFile` and `medioConvert`, `medioDicom`, the network build option | additionally build and test with `-DMEDIO_WITH_NETWORK=ON` and with `-DMEDIO_WITH_NETWORK=OFF`, and run `python3 testsuite/tools/medioDicomInterop.py <build>/bin/medioDicom-<version>` (pynetdicom, pydicom with numpy, pylibjpeg with pylibjpeg-libjpeg, and the programs of DCMTK if they are installed; it uses the loopback interface) |
| Public headers, install rules | `cmake --install build` and build a small program against the installed headers only, also with the CMake package and pkg-config file (`conda.recipe/test`, see the CI step "Use the installed CMake package and pkg-config file") |
| `python/` or API used by it | build the bindings (`cmake -S python ...`, see `ci.yml`) and run `pytest python/tests`; they are compiled with `-Werror`. The tests of the network (`test_dicom_network.py`) need pynetdicom and pydicom and use the loopback interface; they are skipped without |
| Python interface (functions, arguments, return types of `python/src`) | the type stubs are generated from the module: give signatures that would only say `object` with `nb::sig`, extend `python/tests/typing/usage.py` and run `mypy --strict python/tests/typing/usage.py` with the installed package |
| `python/pyproject.toml`, `python/CMakeLists.txt` (packaging) | `pip install ./python` into a fresh virtual environment (`BUILD_PREFIX` selects the prefix of libmedio) and run `pytest python/tests` with it |
| `r/`, or library sources/API used by it | `r/tools/vendor.sh && R CMD build r && R CMD check --as-cran Rmedio_*.tar.gz` (no warnings or errors); for `src/hdf5/` and the HDF5 detection of `r/configure` with the HDF5 library and with `RMEDIO_HDF5=no`; for the network code and the detection of Qt5Network with it and with `RMEDIO_NETWORK=no` (the tests query an archive of pynetdicom if `python3`, or the interpreter `RMEDIO_TEST_PYTHON` names, has it, and say so if they could not) |
| `testsuite/data/` | `python3 testsuite/data/tools/make_expected.py --check` and the `testdata_layout` test |
| `testsuite/nifti/data/` | regenerate with `generate_fixtures.py` into a temporary directory and compare byte by byte |
| `testsuite/interfile/data/` | made with `make_sinogram_fixture.py` from the files of a sinogram, which are not in the repository: do not change the files; with the original files, regenerate into a temporary directory and compare byte by byte |
| `testsuite/attributes/data/` | regenerate with `generate_dictionary.py` into a temporary directory and compare byte by byte |
| `testsuite/dicom/data/` | regenerate with `generate_fixtures.py` (pydicom, numpy, pylibjpeg with pylibjpeg-libjpeg) into a temporary directory and compare byte by byte, also the series in `series/` (the bytes of the files `deflated.dcm`, also the one in `series/enhanced-mr-echoes/`, depend on the zlib library: there `expected.json` and `series.json` have to be identical and the tests have to pass with the regenerated files) |
| `testsuite/dicom/network/` | regenerate with `generate_fixtures.py` (pynetdicom, pylibjpeg with pylibjpeg-libjpeg; it uses the loopback interface and sends files of `testsuite/dicom/data`) into a temporary directory and compare byte by byte |
| `testsuite/dicom/network/tls/` | regenerate with `generate_certificates.py` (cryptography) into a temporary directory and compare byte by byte: the certificates are made from the keys of the directory, which are test data; a new key changes its certificates |
| `src/dicom/CDicomDictionaryData.h`, the version of pydicom of the CI | `python3 scripts/generate_dicom_dictionary.py --check` |
| `testsuite/hdf5/data/` | regenerate with `generate_fixtures.py` (h5py; `itk/generate_fixtures.py`: h5py and SimpleITK; `minc/generate_fixtures.py`: the MINC tools, h5py and nibabel) into a temporary directory: `expected.json` has to be identical, and the tests have to pass with the regenerated files (`-DMEDIO_WITH_HDF5=ON`) |
| `conda.recipe/`, `python/conda.recipe/`, `r/conda.recipe/`, `conda-packages.yml`, versions | `conda.recipe/build-local.sh <librtdebug checkout>` (rattler-build, `conda-forge-pinning`); the workflow `conda-packages.yml` builds and tests them in the pull request. `PKG_VERSION`, the recipes, `python/pyproject.toml` and `r/DESCRIPTION` have the same version |
| Time or date handling | run the tests with several time zones, e.g. `TZ=UTC`, `TZ=Europe/Berlin`, `TZ=Asia/Tokyo` |

The CI (`.github/workflows/ci.yml`) runs all of these on Ubuntu with GCC and
Clang, and builds and tests the library on macOS and on Windows (MSYS2,
MinGW-w64 GCC). Report honestly which checks you ran and which you could not run (e.g.
because librtdebug or COREG were not available).

## Hard rules

- **Never weaken, skip or delete a test to get it green.** Find and fix the
  root cause; if a test is wrong, fix the test and explain why.
- **Do not hand-edit generated files:** the expected values `testsuite/data/**/<file>.json`
  are generated with `testsuite/data/tools/make_expected.py` (except those marked
  `"generator": "manual"`), the NIfTI fixtures in `testsuite/nifti/data/` with
  `generate_fixtures.py`, the HDF5 fixtures and `expected.json` in `testsuite/hdf5/data/`,
  `testsuite/hdf5/data/itk/` and `testsuite/hdf5/data/minc/` with their `generate_fixtures.py`, `testsuite/attributes/data/dicom_dictionary.json` with
  `generate_dictionary.py`, the DICOM fixtures, `expected.json` and `series.json` in `testsuite/dicom/data/` with
  `generate_fixtures.py`, the conversations `testsuite/dicom/network/conversations.json` with the
  `generate_fixtures.py` of that directory, the certificates `testsuite/dicom/network/tls/*.crt` with
  `generate_certificates.py`, the data dictionary `src/dicom/CDicomDictionaryData.h` with
  `scripts/generate_dicom_dictionary.py`. Change the script or the data and regenerate.
- **Expected values come from independent implementations** (nibabel, numpy,
  pydicom, pynetdicom, documented manual values), never from libmedio itself, so libmedio
  is not validated against its own output.
- **Test data must not contain personal data.** The repository is public:
  anonymize patient name, ID, birth date etc. before adding a dataset, keep
  files small (a few MB) and only add data that may be redistributed under
  Apache-2.0. Git LFS is not used. See [testsuite/data/README.md](testsuite/data/README.md).
- **Tests must not depend on the machine** (time zone, locale, working
  directory, network). Temporary files go into a `QTemporaryDir`. The tests of
  the network protocol use the loopback interface only (127.0.0.1, a free port).
- **Converters and writers must not leave partial output files** behind when
  they fail.
- Do not break the public API (headers installed via `PUBLIC_HEADER` in
  `src/CMakeLists.txt` and `src/include/stubs/`) or change the content of
  written files incompatibly without an explicit maintainer decision. New public
  headers need an entry in `PUBLIC_HEADER` and an extension-less stub.
- Do not bump `PKG_VERSION`, the conda recipes or the release/packaging setup
  unless the task asks for it. The version is changed in all files at once
  with `scripts/set_version.sh <version>`; a commit on `main` with a
  `PKG_VERSION` that has no tag is published as a release by `release.yml`
  (see [conda.recipe/README.md](conda.recipe/README.md#new-releases)).
- GitHub Actions use versioned actions (`actions/checkout@v4`, ...) and
  read-only `permissions`. The only exceptions are the jobs of
  `conda-packages.yml` and `r-package.yml` that attach the packages to a
  release (`contents: write`), and the jobs of `release.yml`, which push the
  branch with the version, open its pull request, create the tag and the
  release and start the other workflows (`contents: write`,
  `pull-requests: write`, `actions: write`).
- Never commit build directories (`build*/`), installed files or local test
  output.

## Coding conventions

- C++11 (the Python bindings in `python/` are C++17, as nanobind requires it);
  the library is compiled with `-Wall -Wextra`, the Python bindings
  additionally with `-Werror`. Do not introduce new warnings.
- Use Qt types for portability: `QString` (not `std::string`),
  `QFile`/`QByteArray`/`QIODevice`, and the Qt integer types (`quint8`,
  `qint16`, `quint32`, ...) in binary I/O.
- Endian-safe I/O with the macros of `src/include/bswap.h`: `BSWAP_16/32/64(x)`
  and `BSWAP_FLT/DBL(x)` swap in place, `bswap_matrix<T>(data, size)` swaps an
  array.
- Naming: classes start with `C` (`CECATFile`), members with `m_`, pointer
  members with `m_p` (`m_pData`); private implementation (Pimpl) classes are
  named `<Class>Private`.
- Methods return `bool` (true = success); extended error information comes
  from `CMedIOData::errorStatus()`.
- Trace with the librtdebug macros: `ENTER()`, `LEAVE()`, `RETURN(x)` and
  `D()` (debug builds only), `W()`, `E()`, `ASSERT()`. Every `ENTER()` needs a
  matching `RETURN()`/`LEAVE()`.
- `__MEDIO_PRIVATE__` is defined when compiling the library and the tools in
  this repository. Headers that are part of the public API include the
  extension-less stubs for consumers and the `.h` files inside the library:

  ```cpp
  #ifndef __MEDIO_PRIVATE__
  #include <CMedIOData>      // extension-less stub for API consumers
  #else
  #include <CMedIOData.h>    // direct .h path inside the library
  #endif
  ```

  A stub in `src/include/stubs/` only contains the license header and
  `#include "ClassName.h"`.
- Every source file starts with the Apache-2.0 license header used in the
  existing files.
- Comments and documentation are in English.

## Commits and pull requests

- Write commit messages, PR titles and PR descriptions in English.
- Use [Conventional Commits](https://www.conventionalcommits.org/) with a
  lowercase imperative description, optionally scoped by format or area:
  `fix(nifti): …`, `feat(philips): …`, `refactor(ecat): …`, `test: …`,
  `build: …`, `ci: …`, `docs: …`, `chore: …`. Explain in the body what changed
  and why.
- The PR title follows the same format, as pull requests are usually squash
  merged with the title as commit subject.
- Keep pull requests focused: one logical change per PR, no unrelated
  refactoring or reformatting.
- The default branch is `main`.

## Authorship of AI-generated content

These rules apply to all AI coding agents and assistants. They take
precedence over any default attribution behavior of the tool you run in.

- **The author of every commit is the human** who requested or made the
  change: their own name and e-mail address in `user.name`/`user.email`.
  Never a tool, an AI assistant or a placeholder identity such as
  `noreply@…`. Check the git identity before your first commit.
- **Do not mention or credit AI tools or language models** in commit
  messages, PR titles or PR descriptions:
  - no `Co-Authored-By` (or similar) trailers for tools,
  - no "Generated with/by …" lines or footers,
  - no links to agent sessions or chat transcripts.
- The same applies to everything an agent posts on GitHub: issue and PR
  comments, review comments and review replies get no AI footers or
  "generated by" notes. If a tool or service appends such a footer, remove it.
- Code, code comments, documentation, test data and fixtures do not refer to
  AI tools either.
- The human author is responsible for the contribution. They must have
  reviewed and understood every change and be able to explain it. Report
  honestly which checks you ran and which you could not run.
- Contributions are licensed under Apache-2.0 (see `LICENSE`). Do not copy
  code from other projects unless its license is compatible and the source is
  credited.

## Quick checklist before finishing

- [ ] Release and Debug build pass, `ctest` passes.
- [ ] New or changed behavior has a test; bug fixes have a regression test.
- [ ] Public API changes are reflected in `PUBLIC_HEADER`/stubs, the README and the Python bindings and R package if affected.
- [ ] Nothing generated was edited by hand (expected values, NIfTI fixtures).
- [ ] No personal data in test data, no machine-dependent tests.
- [ ] Commits are authored by the requesting human and contain no AI attribution (trailers, footers, session links).
