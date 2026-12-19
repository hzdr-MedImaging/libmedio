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

set(CMAKE_EXPORT_COMPILE_COMMANDS 1)

# set __MEDIO_PRIVATE__ to flag that we compile the library and
# are no users of medio
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -D__MEDIO_PRIVATE__")

# specify include directories
include_directories(${RTDEBUG_INCLUDES}
                    ${MEDIO_CONFIG}
                    ${MEDIO_INCLUDES}
)

# tests of CMedIOVolume
add_executable(testMedIOVolume testMedIOVolume.cpp)

target_link_libraries(testMedIOVolume Qt5::Core
                                      Qt5::Test
                                      ZLIB::ZLIB
                                      ${CMAKE_PROJECT_NAME}-static
                                      ${RTDEBUG_STATIC_LIB}
)

add_test(NAME medio_volume
         COMMAND testMedIOVolume
         WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
)

# tests of the format independent matrix access (CMedIOData::readMatrix() ...)
add_executable(testMedIOMatrix testMedIOMatrix.cpp)

target_include_directories(testMedIOMatrix PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common)
target_compile_definitions(testMedIOMatrix PRIVATE
                           MEDIO_TEST_DATA_DIR="${MEDIO_TEST_DATA_DIR}"
                           NIFTI_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../nifti/data")

target_link_libraries(testMedIOMatrix Qt5::Core
                                      Qt5::Test
                                      ZLIB::ZLIB
                                      ${CMAKE_PROJECT_NAME}-static
                                      ${RTDEBUG_STATIC_LIB}
)

add_test(NAME medio_matrix
         COMMAND testMedIOMatrix
         WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
)

# single matrices of 2 to 4 GB: needs about 2.3 GB of memory and 2.2 GB of
# temporary disk space (ctest -LE large skips it)
add_executable(testLargeMatrices testLargeMatrices.cpp)

target_link_libraries(testLargeMatrices Qt5::Core
                                        Qt5::Test
                                        ZLIB::ZLIB
                                        ${CMAKE_PROJECT_NAME}-static
                                        ${RTDEBUG_STATIC_LIB}
)

add_test(NAME large_matrices
         COMMAND testLargeMatrices
         WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
)
set_tests_properties(large_matrices PROPERTIES LABELS large)

# conversions between all writable formats, with the test datasets
add_executable(testConversions testConversions.cpp)
target_include_directories(testConversions PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common)
target_compile_definitions(testConversions PRIVATE MEDIO_TEST_DATA_DIR="${MEDIO_TEST_DATA_DIR}")
target_link_libraries(testConversions Qt5::Core
                                      Qt5::Test
                                      ZLIB::ZLIB
                                      ${CMAKE_PROJECT_NAME}-static
                                      ${RTDEBUG_STATIC_LIB}
)
add_test(NAME conversions
         COMMAND testConversions
         WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
)

# access rights of the files and directories written (those of the umask), for all formats
add_executable(testFileModes testFileModes.cpp)
target_link_libraries(testFileModes Qt5::Core
                                    Qt5::Test
                                    ZLIB::ZLIB
                                    ${CMAKE_PROJECT_NAME}-static
                                    ${RTDEBUG_STATIC_LIB}
)
add_test(NAME file_modes
         COMMAND testFileModes
         WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
)
