#!/bin/sh
#
# libmedio - C++ I/O Library for loading/saving medical data formats
#            https://github.com/hzdr-MedImaging/libmedio
#
# Copyright (C) 2004-2026 hzdr.de and contributors
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#   http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
#
# Sets or checks the version of libmedio, pmedio and Rmedio, which is the same in
# CMakeLists.txt (PKG_VERSION), the conda recipes, python/pyproject.toml and
# r/DESCRIPTION. Run it in the root directory of the repository.
#
#   scripts/set_version.sh <version>   set the version (e.g. 4.1.0)
#   scripts/set_version.sh --check     print the version, fail if the files differ
#
# The workflow .github/workflows/release.yml uses it to prepare and check a release.
#

set -eu

RECIPES="conda.recipe/recipe.yaml python/conda.recipe/recipe.yaml r/conda.recipe/recipe.yaml"

# prints the version of every file as "<file> <version>"
versions()
{
  echo "CMakeLists.txt $(sed -n 's/^set(PKG_VERSION \(.*\))$/\1/p' CMakeLists.txt)"
  for recipe in ${RECIPES}; do
    echo "${recipe} $(sed -n 's/^  version: "\(.*\)"$/\1/p' "${recipe}")"
  done
  echo "python/pyproject.toml $(sed -n 's/^version = "\(.*\)"$/\1/p' python/pyproject.toml)"
  echo "r/DESCRIPTION $(sed -n 's/^Version: //p' r/DESCRIPTION)"
}

# fails unless every file has the version $1
check()
{
  fail=0
  versions > "${TMP}"
  while read -r file found; do
    if [ "${found}" != "$1" ]; then
      echo "error: ${file} has the version '${found}' instead of '$1'" >&2
      fail=1
    fi
  done < "${TMP}"
  return ${fail}
}

# replaces the sed expression $1 in the file $2 (without sed -i, which differs on macOS)
replace()
{
  sed "$1" "$2" > "${TMP}"
  cat "${TMP}" > "$2"
}

if [ $# -ne 1 ] || [ ! -f CMakeLists.txt ] || [ ! -f r/DESCRIPTION ]; then
  echo "usage: scripts/set_version.sh <version>|--check (in the root directory of the repository)" >&2
  exit 2
fi

TMP=$(mktemp)
trap 'rm -f "${TMP}"' EXIT

if [ "$1" = "--check" ]; then
  version=$(sed -n 's/^set(PKG_VERSION \(.*\))$/\1/p' CMakeLists.txt)
  if [ -z "${version}" ]; then
    echo "error: no PKG_VERSION in CMakeLists.txt" >&2
    exit 1
  fi
  check "${version}"
  echo "${version}"
  exit 0
fi

# <major>.<minor>.<patch> without leading zeros, as the tags of the releases
if ! echo "$1" | grep -Eq '^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$'; then
  echo "error: '$1' is not a version <major>.<minor>.<patch>" >&2
  exit 2
fi

replace "s/^set(PKG_VERSION .*)\$/set(PKG_VERSION $1)/" CMakeLists.txt
for recipe in ${RECIPES}; do
  replace "s/^  version: \".*\"\$/  version: \"$1\"/" "${recipe}"
done
replace "s/^version = \".*\"\$/version = \"$1\"/" python/pyproject.toml
replace "s/^Version: .*\$/Version: $1/" r/DESCRIPTION

# every file had a line with the version
check "$1"
