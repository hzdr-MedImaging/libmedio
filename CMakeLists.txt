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

cmake_minimum_required(VERSION 3.17.0)

# Default configuration values. These must be before the project command or
# they won't work in Windows.
# If no build type is specified, default to "Release"
if (NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING
      "None Debug Release RelWithDebInfo MinSizeRel"
      FORCE)
endif()

# define the project and the version number
set(PKG_VERSION 4.3.1)
project(libmedio VERSION ${PKG_VERSION})
set(PROJECT_LONGNAME "libmedio")

# change output directory to top-level 'bin' dir.
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

# Global CMake options
set(CMAKE_INCLUDE_CURRENT_DIR ON)
set(CMAKE_AUTOMOC ON)

# set the cmake modules path
set(CMAKE_MODULE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cmake ${CMAKE_MODULE_PATH})

# links without version to the installed command line tools (see cmake/MedioToolLink.cmake)
include(MedioToolLink)

# In case we are cross compiling we have to setup
# everything for different search paths
if(CMAKE_CROSS_COMPILING)
  set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE BOTH)
  set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY BOTH)
endif()

# set the search+install prefix
if(NOT PREFIX_PATH)
  if(MSYS)
    set(PREFIX_PATH "C:/MinGW/msys/1.0/local/petlib")
  else()
    set(PREFIX_PATH "/usr/local/petlib")
  endif()
endif()

if(EXISTS ${PREFIX_PATH})
  set(CMAKE_PREFIX_PATH ${PREFIX_PATH})
  set(CMAKE_INSTALL_PREFIX ${PREFIX_PATH})
else()
  message("WARNING: selected PREFIX path '${PREFIX_PATH}' does not exist")
endif()

message("Using Search Path: ${CMAKE_PREFIX_PATH}")
message("Using Install Prefix: ${CMAKE_INSTALL_PREFIX}")

# Configure third party packages
find_package(Qt5 REQUIRED COMPONENTS Core Gui Test)
find_package(Threads REQUIRED)
find_package(RTDEBUG REQUIRED)

find_package(ZLIB REQUIRED)

# HDF5 support (CHDF5File) is optional, as it needs the HDF5 library (C API,
# serial build, version 1.10 or newer):
#   AUTO  with HDF5 support if the library is found (not when cross-compiling)
#   ON    with HDF5 support, the configuration fails without the library
#   OFF   without HDF5 support
# The class and the format exist in every build, see src/hdf5/CHDF5File.h.
set(MEDIO_WITH_HDF5 "AUTO" CACHE STRING "HDF5 support: AUTO, ON or OFF")
set_property(CACHE MEDIO_WITH_HDF5 PROPERTY STRINGS AUTO ON OFF)
string(TOUPPER "${MEDIO_WITH_HDF5}" MEDIO_WITH_HDF5_MODE)
if(MEDIO_WITH_HDF5_MODE MATCHES "^(ON|TRUE|YES|1)$")
  set(MEDIO_WITH_HDF5_MODE ON)
elseif(MEDIO_WITH_HDF5_MODE MATCHES "^(OFF|FALSE|NO|0)$")
  set(MEDIO_WITH_HDF5_MODE OFF)
elseif(NOT MEDIO_WITH_HDF5_MODE STREQUAL "AUTO")
  message(FATAL_ERROR "MEDIO_WITH_HDF5 has to be AUTO, ON or OFF (not '${MEDIO_WITH_HDF5}')")
endif()

set(MEDIO_HAVE_HDF5 FALSE)
set(MEDIO_HDF5_REASON "disabled with MEDIO_WITH_HDF5=OFF")
if(MEDIO_WITH_HDF5_MODE STREQUAL "AUTO" AND CMAKE_CROSSCOMPILING)
  set(MEDIO_HDF5_REASON "not enabled automatically when cross-compiling (MEDIO_WITH_HDF5=ON)")
elseif(NOT MEDIO_WITH_HDF5_MODE STREQUAL "OFF")
  find_package(HDF5 COMPONENTS C)
  if(NOT HDF5_FOUND)
    set(MEDIO_HDF5_REASON "the HDF5 library was not found")
  elseif(HDF5_IS_PARALLEL)
    set(MEDIO_HDF5_REASON "the HDF5 library found is a parallel (MPI) build, the serial one is needed")
  elseif(HDF5_VERSION VERSION_LESS "1.10")
    set(MEDIO_HDF5_REASON "HDF5 ${HDF5_VERSION} was found, 1.10 or newer is needed")
  else()
    set(MEDIO_HAVE_HDF5 TRUE)
  endif()
  if(NOT MEDIO_HAVE_HDF5 AND MEDIO_WITH_HDF5_MODE STREQUAL "ON")
    message(FATAL_ERROR "MEDIO_WITH_HDF5=ON: ${MEDIO_HDF5_REASON}")
  endif()
endif()
if(MEDIO_HAVE_HDF5)
  message("HDF5 support: yes (HDF5 ${HDF5_VERSION})")
else()
  message("HDF5 support: no (${MEDIO_HDF5_REASON})")
endif()

# Network support (CDicomClient: the DICOM network protocol) is optional, as it needs
# the module Qt5Network:
#   AUTO  with network support if Qt5Network is found (not when cross-compiling)
#   ON    with network support, the configuration fails without Qt5Network
#   OFF   without network support
# The classes exist in every build, see src/dicom/CDicomClient.h.
set(MEDIO_WITH_NETWORK "AUTO" CACHE STRING "Network support: AUTO, ON or OFF")
set_property(CACHE MEDIO_WITH_NETWORK PROPERTY STRINGS AUTO ON OFF)
string(TOUPPER "${MEDIO_WITH_NETWORK}" MEDIO_WITH_NETWORK_MODE)
if(MEDIO_WITH_NETWORK_MODE MATCHES "^(ON|TRUE|YES|1)$")
  set(MEDIO_WITH_NETWORK_MODE ON)
elseif(MEDIO_WITH_NETWORK_MODE MATCHES "^(OFF|FALSE|NO|0)$")
  set(MEDIO_WITH_NETWORK_MODE OFF)
elseif(NOT MEDIO_WITH_NETWORK_MODE STREQUAL "AUTO")
  message(FATAL_ERROR "MEDIO_WITH_NETWORK has to be AUTO, ON or OFF (not '${MEDIO_WITH_NETWORK}')")
endif()

set(MEDIO_HAVE_NETWORK FALSE)
set(MEDIO_NETWORK_REASON "disabled with MEDIO_WITH_NETWORK=OFF")
if(MEDIO_WITH_NETWORK_MODE STREQUAL "AUTO" AND CMAKE_CROSSCOMPILING)
  set(MEDIO_NETWORK_REASON "not enabled automatically when cross-compiling (MEDIO_WITH_NETWORK=ON)")
elseif(NOT MEDIO_WITH_NETWORK_MODE STREQUAL "OFF")
  find_package(Qt5 QUIET COMPONENTS Network)
  if(Qt5Network_FOUND)
    set(MEDIO_HAVE_NETWORK TRUE)
  else()
    set(MEDIO_NETWORK_REASON "the module Qt5Network was not found")
    if(MEDIO_WITH_NETWORK_MODE STREQUAL "ON")
      message(FATAL_ERROR "MEDIO_WITH_NETWORK=ON: ${MEDIO_NETWORK_REASON}")
    endif()
  endif()
endif()
if(MEDIO_HAVE_NETWORK)
  message("Network support: yes (Qt5Network ${Qt5Network_VERSION})")
else()
  message("Network support: no (${MEDIO_NETWORK_REASON})")
endif()

# add some special libraries in case we are build for windows
# WARNING: This seems to be a workaround because Qt5 itself should
# include them?!?!
if(WIN32 AND CMAKE_CROSS_COMPILING)
  if(${CMAKE_C_COMPILER} MATCHES "static-gcc")
    set(DEPEND_STATIC_LIB ${Qt5_STATIC_LIB_DEPENDENCIES})
    set(RTDEBUG_SHARED_LIB ${RTDEBUG_STATIC_LIB})
  endif()
endif()

# Set some better optimization options
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -mtune=generic -std=c++11 -Wall -Wextra")
# Append to CMake's per-configuration defaults so that Release keeps -O3 -DNDEBUG,
# RelWithDebInfo keeps -O2 -g -DNDEBUG and Debug keeps -g (plus -DDEBUG from
# FindRTDEBUG, where used).
set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} -fomit-frame-pointer")
set(CMAKE_CXX_FLAGS_RELWITHDEBINFO "${CMAKE_CXX_FLAGS_RELWITHDEBINFO} -fomit-frame-pointer")
set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -O0")

# enable @rpath in the install name for any shared library being built
# note: it is planned that a future version of CMake will enable this by default
set(CMAKE_MACOSX_RPATH 1)

add_subdirectory(src)
add_subdirectory(examples/img2ecat)
add_subdirectory(examples/image2ecat)
add_subdirectory(examples/mp2ecat)
add_subdirectory(examples/medioConvert)
add_subdirectory(examples/medioDicom)
add_subdirectory(examples/bin2txt)
add_subdirectory(examples/ecat/anonymize)
add_subdirectory(examples/ecat/assembleBeds)
add_subdirectory(examples/ecat/ecatCheck)
add_subdirectory(examples/ecat/ecatcmp)
add_subdirectory(examples/ecat/ecatutil)
add_subdirectory(examples/ecat/showheader)
add_subdirectory(examples/ecat/sumSino)
add_subdirectory(examples/nifti/showheader)

# Enable CTest support and add the test suite
enable_testing()
add_subdirectory(testsuite)
