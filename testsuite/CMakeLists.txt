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

# directory holding the test datasets (see testsuite/data/README.md)
set(MEDIO_TEST_DATA_DIR "${CMAKE_CURRENT_SOURCE_DIR}/data" CACHE PATH
    "Directory holding the test datasets (see testsuite/data/README.md)")

add_subdirectory(common)
add_subdirectory(helpers)
add_subdirectory(ecat)
add_subdirectory(philips)
add_subdirectory(nifti)
add_subdirectory(micropet)
add_subdirectory(matrix)
add_subdirectory(attributes)
add_subdirectory(interfile)
add_subdirectory(hdf5)
add_subdirectory(dicom)
add_subdirectory(tools)
