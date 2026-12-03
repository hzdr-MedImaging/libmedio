# conda recipes

The conda packages of libmedio are built with recipes for conda-forge, in the
recipe format of [rattler-build](https://rattler.build) (`recipe.yaml`), each
next to the part of the repository it packages. They need the package
`librtdebug` (a build dependency of libmedio), whose recipe is in the
librtdebug repository
([conda.recipe/recipe.yaml](https://github.com/hzdr-MedImaging/librtdebug/tree/main/conda.recipe)):

| Recipe | Package | Source |
| --- | --- | --- |
| [conda.recipe](recipe.yaml) | `libmedio`: the shared library, its headers and the command line tools | release archive of libmedio |
| [python/conda.recipe](../python/conda.recipe/recipe.yaml) | `pmedio`: the Python bindings (`python/`), with the version of libmedio | release archive of libmedio |
| [r/conda.recipe](../r/conda.recipe/recipe.yaml) | `r-rmedio`: the R package `Rmedio` (`r/`), with the version of libmedio, compiled against the libmedio package (`LIBMEDIO_PREFIX`) | release archive of libmedio |

They are the source for the submission to
[conda-forge/staged-recipes](https://github.com/conda-forge/staged-recipes);
after it, every package has its own feedstock repository
(`conda-forge/<package>-feedstock`) holding its recipe. The recipes here stay
as reference and build packages from the checkout for local tests and local
channels (`build-local.sh`). The R package is named `r-rmedio` as conda-forge
names the packages of R packages (`r-` and the name in lower case); in R it is
still `library(Rmedio)`.

Differences to the build of the repository:

- Only shared libraries are packaged (conda-forge policy); `libmedio.a` and
  `librtdebug.a` are removed after the installation. pmedio then links
  `libmedio.so`, and libmedio uses `librtdebug.so` while it is built (see
  `cmake/FindRTDEBUG.cmake`, `python/cmake/FindMEDIO.cmake`).
- Release builds of libmedio do not depend on librtdebug at run time, so the
  libmedio package does not require it.
- The command line tools are installed with their version in the name only
  (`ecat2nifti-<version>`), without the links of `make install`
  (`MEDIO_INSTALL_TOOL_LINKS=OFF`): links with general names such as
  `anonymize` or `showheader` could clash with other packages of an
  environment.
- Windows is skipped: the Windows builds of libmedio are cross-compiled with
  MXE, not built with MSVC.
- The libmedio build runs the test suite without the `large` and
  `performance` tests; the pmedio package is tested with `pytest python/tests`,
  the r-rmedio package with the tests of `r/tests`.
- The libmedio package is tested by building a program against it with its
  CMake package (`find_package(libmedio)`) and with pkg-config (`medio.pc`),
  see [test/](test/).
- The R package is linked against the libmedio package instead of compiling
  the libmedio sources it bundles for CRAN (conda-forge does not accept
  bundled copies of libraries it ships).

## Pre-built packages of the GitHub releases

As long as the packages are not available from conda-forge, the workflow
[conda-packages.yml](../.github/workflows/conda-packages.yml) builds them with
these recipes and the variants of conda-forge for every published release and
attaches them to the release as the archive of a local conda channel per
platform: `libmedio-<version>-conda-linux-64.tar.gz` and
`libmedio-<version>-conda-osx-arm64.tar.gz`. Each holds `libmedio`, `pmedio`
(for the Python versions of conda-forge), `r-rmedio` (for its R versions) and
the `librtdebug` used for building. They are installed with the dependencies
from conda-forge:

```bash
tar -xzf libmedio-<version>-conda-linux-64.tar.gz
conda install -c "file://$PWD/libmedio-<version>-conda-linux-64" -c conda-forge libmedio pmedio r-rmedio
```

(only the packages needed, e.g. `pmedio` alone; it requires `libmedio`).

The workflow takes librtdebug from the archive attached to the librtdebug
release `RTDEBUG_VERSION` of [ci.yml](../.github/workflows/ci.yml), so that
release needs its conda packages first (workflow `conda-packages.yml` of
librtdebug). Pull requests that change the recipes or the workflow build and
test the packages without attaching them. For a release published before the
workflow existed, it is started by hand with the tag (Actions,
"conda packages", "Run workflow"; or
`gh workflow run conda-packages.yml -f tag=<version>`), which builds the
source of the tag with the recipes of the selected branch.

## Build the packages locally

With rattler-build, the variant configuration of conda-forge
(`conda install -c conda-forge rattler-build conda-forge-pinning`) and
checkouts of libmedio and librtdebug:

```bash
conda.recipe/build-local.sh /path/to/librtdebug    # or: make conda RTDEBUG=/path/to/librtdebug
```

The script builds the three recipes and the recipe of librtdebug
(`conda.recipe/recipe.yaml` of its checkout) with the checkouts as source
instead of the release archives, into `build-conda/`, which is then a local
conda channel. Instead of the checkout, it also takes a conda channel with the
librtdebug package, e.g. the extracted archive of a librtdebug release, and
then builds only the three recipes of libmedio:

```bash
conda install -c "file://$PWD/build-conda" -c conda-forge libmedio pmedio r-rmedio
```

## Submit to conda-forge (first release)

1. Create the releases whose archives the recipes use: librtdebug with the tag
   of its version (e.g. `3.0.0`), libmedio with the tag `PKG_VERSION` of
   `CMakeLists.txt` (e.g. `4.0.0`, without `v` like the earlier tags).
   pmedio and Rmedio have the same version (`version` of
   `python/pyproject.toml`, `Version` of `r/DESCRIPTION`).
2. Set the checksums of the archives in the recipes (`sha256`):
   ```bash
   curl -sL https://github.com/hzdr-MedImaging/libmedio/archive/refs/tags/<version>.tar.gz | sha256sum
   ```
3. Fork [conda-forge/staged-recipes](https://github.com/conda-forge/staged-recipes),
   copy the recipes into a new branch as `recipes/libmedio/recipe.yaml`
   (`conda.recipe/recipe.yaml`, with the files of its test in
   `recipes/libmedio/test/`), `recipes/pmedio/recipe.yaml`
   (`python/conda.recipe/recipe.yaml`), `recipes/r-rmedio/recipe.yaml`
   (`r/conda.recipe/recipe.yaml`) and `recipes/librtdebug/recipe.yaml`
   (`conda.recipe/recipe.yaml` of librtdebug), and open a pull request. The recipes
   depend on each other and are built together in it.
4. Follow the checks of the linter and the build of the pull request, and
   answer the reviewers. Every maintainer listed in `extra.recipe-maintainers`
   confirms in the pull request that they want to maintain the package.
5. After the merge, conda-forge creates the feedstocks; the packages are
   installed with `conda install -c conda-forge libmedio pmedio r-rmedio`.

## New releases

A release of libmedio, pmedio and Rmedio is made with the workflow
[release](../.github/workflows/release.yml):

1. The librtdebug release `RTDEBUG_VERSION` of `.github/workflows/ci.yml` is
   published with its conda packages.
2. Start the workflow `release` on `main` with the new version (Actions >
   release > Run workflow, or `gh workflow run release.yml -f version=<version>`).
   It sets the version in `CMakeLists.txt`, the recipes,
   `python/pyproject.toml` and `r/DESCRIPTION` (`scripts/set_version.sh`),
   opens the pull request `build: bump the version to <version>` and starts
   the CI and the builds of the packages for it.
3. Merge the pull request when its checks have passed. The workflow then
   creates the tag `<version>` and the GitHub release with generated notes
   from the merged commit and starts the workflows `conda packages` and
   `R package`, which attach the packages to the release. The notes of the
   release can be edited afterwards.

The same happens for every commit on `main` whose `PKG_VERSION` has no tag,
also if the version was changed by hand with `scripts/set_version.sh
<version>` in a pull request. If `main` has the requested version already,
step 2 publishes the release at once. The repository setting "Allow GitHub
Actions to create and approve pull requests" (Settings > Actions > General)
is needed for step 2.

A release can still be created by hand on GitHub; its tag has to be the
version of the tagged commit, otherwise the workflows of the packages fail in
their check of the versions. If the build of a package fails, start its
workflow again with the tag (`Run workflow`, input `tag`) after the fix.

The bot of conda-forge (`regro-cf-autotick-bot`) finds new releases of
libmedio and librtdebug on GitHub and opens a pull request with the new
version and checksum in each feedstock; it is merged by a maintainer. Changed
dependencies or build steps are made in the feedstocks (and here or in the
librtdebug repository).
