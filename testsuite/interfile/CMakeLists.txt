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

# the syntax of Interfile headers
add_executable(testInterfileKeys testInterfileKeys.cpp)
target_link_libraries(testInterfileKeys Qt5::Core
                                        Qt5::Test
                                        ZLIB::ZLIB
                                        ${CMAKE_PROJECT_NAME}-static
                                        ${RTDEBUG_STATIC_LIB}
)
add_test(NAME interfile_keys
         COMMAND testInterfileKeys
         WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
)

# the image data described by Interfile headers, with the Interfile test datasets
add_executable(testInterfileLayout testInterfileLayout.cpp)
target_include_directories(testInterfileLayout PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common)
target_compile_definitions(testInterfileLayout PRIVATE MEDIO_TEST_DATA_DIR="${MEDIO_TEST_DATA_DIR}")
target_link_libraries(testInterfileLayout Qt5::Core
                                          Qt5::Test
                                          ZLIB::ZLIB
                                          ${CMAKE_PROJECT_NAME}-static
                                          ${RTDEBUG_STATIC_LIB}
)
add_test(NAME interfile_layout
         COMMAND testInterfileLayout
         WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
)

# reading Interfile files, with the Interfile test datasets and the files of the same
# datasets in other formats
add_executable(testInterfileFile testInterfileFile.cpp)
target_include_directories(testInterfileFile PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common)
target_compile_definitions(testInterfileFile PRIVATE MEDIO_TEST_DATA_DIR="${MEDIO_TEST_DATA_DIR}")
target_link_libraries(testInterfileFile Qt5::Core
                                        Qt5::Test
                                        ZLIB::ZLIB
                                        ${CMAKE_PROJECT_NAME}-static
                                        ${RTDEBUG_STATIC_LIB}
)
add_test(NAME interfile_file
         COMMAND testInterfileFile
         WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
)

# the compressed sinograms, with planes of an ECAT8 sinogram (see
# data/make_sinogram_fixture.py)
add_executable(testInterfileSinogram testInterfileSinogram.cpp)
target_compile_definitions(testInterfileSinogram PRIVATE INTERFILE_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
target_link_libraries(testInterfileSinogram Qt5::Core
                                            Qt5::Test
                                            ZLIB::ZLIB
                                            ${CMAKE_PROJECT_NAME}-static
                                            ${RTDEBUG_STATIC_LIB}
)
add_test(NAME interfile_sinogram
         COMMAND testInterfileSinogram
         WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
)
