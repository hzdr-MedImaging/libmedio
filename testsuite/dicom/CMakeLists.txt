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

# DICOM data sets and files: the data dictionary, decoding and encoding of data sets,
# reading DICOM files (data/: synthetic files made with pydicom, see generate_fixtures.py)
add_executable(testDicomDataSet testDicomDataSet.cpp)
target_compile_definitions(testDicomDataSet PRIVATE MEDIO_DICOM_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
target_link_libraries(testDicomDataSet Qt5::Core
                                       Qt5::Test
                                       ZLIB::ZLIB
                                       ${CMAKE_PROJECT_NAME}-static
                                       ${RTDEBUG_STATIC_LIB}
)
add_test(NAME dicom_dataset
         COMMAND testDicomDataSet
         WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
)

# DICOM series: the series of the test data and the synthetic series of data/series
# (data/series.json, see generate_fixtures.py)
add_executable(testDicomFile testDicomFile.cpp)
target_include_directories(testDicomFile PRIVATE ${CMAKE_SOURCE_DIR}/testsuite/common)
target_compile_definitions(testDicomFile PRIVATE MEDIO_DICOM_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data"
                                                 MEDIO_TEST_DATA_DIR="${MEDIO_TEST_DATA_DIR}")
target_link_libraries(testDicomFile Qt5::Core
                                    Qt5::Test
                                    ZLIB::ZLIB
                                    ${CMAKE_PROJECT_NAME}-static
                                    ${RTDEBUG_STATIC_LIB}
)
add_test(NAME dicom_file
         COMMAND testDicomFile
         WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
)

# writing DICOM series: the files of a new series and their elements, the directory of
# a series, what is not written
add_executable(testDicomWriter testDicomWriter.cpp)
target_compile_definitions(testDicomWriter PRIVATE MEDIO_DICOM_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
target_link_libraries(testDicomWriter Qt5::Core
                                      Qt5::Test
                                      ZLIB::ZLIB
                                      ${CMAKE_PROJECT_NAME}-static
                                      ${RTDEBUG_STATIC_LIB}
)
add_test(NAME dicom_writer
         COMMAND testDicomWriter
         WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
)

# the network protocol: PDUs, messages and associations in every build, the client over
# the loopback interface in builds with network support
add_executable(testDicomNetwork testDicomNetwork.cpp)
target_include_directories(testDicomNetwork PRIVATE ${CMAKE_SOURCE_DIR}/testsuite/common)
target_compile_definitions(testDicomNetwork PRIVATE MEDIO_DICOM_NETWORK_DIR="${CMAKE_CURRENT_SOURCE_DIR}/network"
                                                    MEDIO_DICOM_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
target_link_libraries(testDicomNetwork Qt5::Core
                                       Qt5::Test
                                       ZLIB::ZLIB
                                       ${CMAKE_PROJECT_NAME}-static
                                       ${RTDEBUG_STATIC_LIB}
)
if(MEDIO_HAVE_NETWORK)
  target_compile_definitions(testDicomNetwork PRIVATE MEDIO_HAVE_NETWORK)
  target_link_libraries(testDicomNetwork Qt5::Network)
endif()
add_test(NAME dicom_network
         COMMAND testDicomNetwork
         WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
)

# the acceptor of the network protocol: the provider of the services in every build,
# the server over the loopback interface in builds with network support
add_executable(testDicomServer testDicomServer.cpp)
target_include_directories(testDicomServer PRIVATE ${CMAKE_SOURCE_DIR}/testsuite/common)
target_compile_definitions(testDicomServer PRIVATE MEDIO_DICOM_NETWORK_DIR="${CMAKE_CURRENT_SOURCE_DIR}/network"
                                                   MEDIO_DICOM_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
target_link_libraries(testDicomServer Qt5::Core
                                      Qt5::Test
                                      ZLIB::ZLIB
                                      ${CMAKE_PROJECT_NAME}-static
                                      ${RTDEBUG_STATIC_LIB}
)
if(MEDIO_HAVE_NETWORK)
  target_compile_definitions(testDicomServer PRIVATE MEDIO_HAVE_NETWORK)
  target_link_libraries(testDicomServer Qt5::Network)
endif()
add_test(NAME dicom_server
         COMMAND testDicomServer
         WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
)

# queries and retrievals: the user of the service in every build, the client over the
# loopback interface in builds with network support
add_executable(testDicomQuery testDicomQuery.cpp)
target_include_directories(testDicomQuery PRIVATE ${CMAKE_SOURCE_DIR}/testsuite/common)
target_compile_definitions(testDicomQuery PRIVATE MEDIO_DICOM_NETWORK_DIR="${CMAKE_CURRENT_SOURCE_DIR}/network"
                                                  MEDIO_DICOM_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
target_link_libraries(testDicomQuery Qt5::Core
                                     Qt5::Test
                                     ZLIB::ZLIB
                                     ${CMAKE_PROJECT_NAME}-static
                                     ${RTDEBUG_STATIC_LIB}
)
if(MEDIO_HAVE_NETWORK)
  target_compile_definitions(testDicomQuery PRIVATE MEDIO_HAVE_NETWORK)
  target_link_libraries(testDicomQuery Qt5::Network)
endif()
add_test(NAME dicom_query
         COMMAND testDicomQuery
         WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
)

# DICOM over TLS: the settings in every build, a client and a server over the loopback
# interface where the network support has TLS
add_executable(testDicomTls testDicomTls.cpp)
target_compile_definitions(testDicomTls PRIVATE MEDIO_DICOM_NETWORK_DIR="${CMAKE_CURRENT_SOURCE_DIR}/network"
                                                MEDIO_DICOM_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
target_link_libraries(testDicomTls Qt5::Core
                                   Qt5::Test
                                   ZLIB::ZLIB
                                   ${CMAKE_PROJECT_NAME}-static
                                   ${RTDEBUG_STATIC_LIB}
)
if(MEDIO_HAVE_NETWORK)
  target_compile_definitions(testDicomTls PRIVATE MEDIO_HAVE_NETWORK)
  target_link_libraries(testDicomTls Qt5::Network)
endif()
add_test(NAME dicom_tls
         COMMAND testDicomTls
         WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
)

# series at nodes of the network: locations and the settings of the environment in every
# build, reading and writing them over the loopback interface with network support
add_executable(testDicomLocation testDicomLocation.cpp)
target_include_directories(testDicomLocation PRIVATE ${CMAKE_SOURCE_DIR}/testsuite/common)
target_compile_definitions(testDicomLocation PRIVATE MEDIO_DICOM_NETWORK_DIR="${CMAKE_CURRENT_SOURCE_DIR}/network"
                                                     MEDIO_DICOM_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
target_link_libraries(testDicomLocation Qt5::Core
                                        Qt5::Test
                                        ZLIB::ZLIB
                                        ${CMAKE_PROJECT_NAME}-static
                                        ${RTDEBUG_STATIC_LIB}
)
if(MEDIO_HAVE_NETWORK)
  target_compile_definitions(testDicomLocation PRIVATE MEDIO_HAVE_NETWORK)
  target_link_libraries(testDicomLocation Qt5::Network)
endif()
add_test(NAME dicom_location
         COMMAND testDicomLocation
         WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
)
