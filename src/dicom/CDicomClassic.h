/*
  libmedio - C++ I/O Library for loading/saving medical data formats
             https://github.com/hzdr-MedImaging/libmedio

  Copyright (C) 2004-2026 hzdr.de and contributors

  Licensed under the Apache License, Version 2.0 (the "License");
  you may not use this file except in compliance with the License.
  You may obtain a copy of the License at

    http://www.apache.org/licenses/LICENSE-2.0

  Unless required by applicable law or agreed to in writing, software
  distributed under the License is distributed on an "AS IS" BASIS,
  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
  See the License for the specific language governing permissions and
  limitations under the License.
*/




//! @file CDicomClassic.h
//! @brief private: the elements of single CT and MR images for those of the Enhanced objects

#ifndef CDICOMCLASSIC_H
#define CDICOMCLASSIC_H

#include "CDicomDataSet.h"

//! @brief The elements of an image of a series of single CT or MR images (CT Image and MR
//!        Image Storage, PS3.3 C.8.2.1 and C.8.3.1) for the elements of a frame of an
//!        Enhanced CT or Enhanced MR image (C.8.15, C.8.13)
//!
//! The Enhanced objects tell the acquisition of a frame with functional groups (MR Echo,
//! CT Exposure, ...) and with elements of their own, where the single images have elements
//! of the image. CDicomSeries gives the elements of a frame with these functional groups
//! as the sequences they are; fromEnhanced() makes of them the elements a single image
//! has:
//!
//! - **Functional groups** of the acquisition are taken apart into the elements of their
//!   item, many of which are elements of the single images as well (Repetition Time, Flip
//!   Angle, Number of Averages, KVP, Convolution Kernel, Gantry/Detector Tilt, ...): of MR
//!   images MR Timing and Related Parameters, MR FOV/Geometry, MR Echo, MR Modifier, MR
//!   Imaging Modifier, MR Receive Coil, MR Transmit Coil, MR Diffusion (with its Diffusion
//!   Gradient Direction Sequence), MR Averages and MR Image Frame Type; of CT images CT
//!   Acquisition Type, CT Acquisition Details, CT Table Dynamics, CT Position, CT
//!   Geometry, CT Reconstruction, CT Exposure, CT X-Ray Details and CT Image Frame Type;
//!   of both Cardiac Synchronization. A group with several items (the coils of an MR
//!   image, the sources of a multi-energy CT image) stays the sequence it is, and so do
//!   the private elements of an item, in what is left of their group.
//! - **Elements with another tag** in single images get it, if the image has no value of
//!   that element yet. Their value moves as it is: Effective Echo Time to Echo Time,
//!   Inversion Times to Inversion Time, Transmitter Frequency to Imaging Frequency,
//!   Resonant Nucleus to Imaged Nucleus (each if it has one value), Pulse Sequence Name to
//!   Sequence Name, Nominal Cardiac Trigger Delay Time to Trigger Time, MR Acquisition
//!   Phase Encoding Steps in-plane to Number of Phase Encoding Steps, Distance Source to
//!   Data Collection Center to Distance Source to Patient. Frame Type is the Image Type
//!   of the image.
//! - **Values that are rounded or chosen** leave their elements as they are: whole
//!   numbers of Exposure Time in ms, X-Ray Tube Current in mA and Exposure in mAs as
//!   Exposure Time, X-Ray Tube Current and Exposure (with Exposure in uAs), of R-R Interval
//!   Time Nominal as Nominal Interval; the whole body value of the Specific Absorption Rate
//!   Sequence as SAR, and a Gradient Output in T/s as dB/dt.
//! - **In-plane Phase Encoding Direction** has the term COL for COLUMN; OTHER, which
//!   single images have no term for, is left out.
//! - **Scanning Sequence, Sequence Variant and Scan Options** of MR images, if the image
//!   has no value of them, are the terms for what the elements of the MR Pulse Sequence
//!   Module and of the functional groups say:
//!   - Scanning Sequence: SE or GR for Echo Pulse Sequence SPIN or GRADIENT (none for
//!     BOTH, as the two terms are no valid combination), IR for Inversion Recovery YES,
//!     EP for Echo Planar Pulse Sequence YES. No value if none of them applies.
//!   - Sequence Variant: SK for Segmented k-Space Traversal PARTIAL, MTC for a
//!     Magnetization Transfer, SS for a Steady State Pulse Sequence and TRSS for
//!     TIME_REVERSED, SP for a Spoiling, OSP for an Oversampling Phase; NONE if the image
//!     has one of these elements and none applies.
//!   - Scan Options: PER for a Rectilinear Phase Encode Reordering other than LINEAR, RG
//!     for the Respiratory Motion Compensation Technique GATING or RETROSPECTIVE, CG for
//!     the Cardiac Synchronization Technique PROSPECTIVE, RETROSPECTIVE or PACED (PPG if
//!     the Cardiac Signal Source is PP), FC for a Flow Compensation, PFF and PFP for a
//!     Partial Fourier in the direction FREQUENCY or PHASE, SP for the Spatial
//!     Pre-saturation SLAB, FS for the Spectrally Selected Suppression FAT or
//!     FAT_AND_WATER.
//!
//! Not made: the Acquisition Matrix (the standard does not say which of its four values
//! the steps of a phase encoding direction are), the term MP of Sequence Variant, and the
//! elements of the other functional groups (Frame Anatomy, Contrast/Bolus Usage,
//! Respiratory Synchronization, MR Spatial Saturation, MR Metabolite Map, MR Velocity
//! Encoding, MR Arterial Spin Labeling, the multi-energy CT groups), which stay the
//! sequences they are.
namespace DicomClassic
{
  //! the kind of the single images
  enum Modality { CT = 0, MR };

  //! @brief replace the elements of an Enhanced CT or MR image in the elements of a
  //!        frame by those of a single image (see above)
  //! @param image the elements of the frame as CDicomSeries::imageDataSet() gives them;
  //!        an image without elements of the Enhanced objects stays as it is
  //! @return true if the elements were changed
  bool fromEnhanced(CDicomDataSet& image, Modality modality);
}

#endif // CDICOMCLASSIC_H
