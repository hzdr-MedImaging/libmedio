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




//! @file CDicomClassic.cpp
//! @brief private: makes the elements of single CT and MR images of those of the Enhanced objects

#include "CDicomClassic.h"

#include <QStringList>

#include <cmath>

namespace {

namespace Tag {
  // the elements of single images
  const quint32 ImageType = 0x00080008;                               // CS
  const quint32 ScanningSequence = 0x00180020;                        // CS
  const quint32 SequenceVariant = 0x00180021;                         // CS
  const quint32 ScanOptions = 0x00180022;                             // CS
  const quint32 SequenceName = 0x00180024;                            // SH
  const quint32 EchoTime = 0x00180081;                                // DS
  const quint32 InversionTime = 0x00180082;                           // DS
  const quint32 ImagingFrequency = 0x00180084;                        // DS
  const quint32 ImagedNucleus = 0x00180085;                           // SH
  const quint32 NumberOfPhaseEncodingSteps = 0x00180089;              // IS
  const quint32 TriggerTime = 0x00181060;                             // DS
  const quint32 NominalInterval = 0x00181062;                         // IS
  const quint32 DistanceSourceToPatient = 0x00181111;                 // DS
  const quint32 ExposureTime = 0x00181150;                            // IS
  const quint32 XRayTubeCurrent = 0x00181151;                         // IS
  const quint32 Exposure = 0x00181152;                                // IS
  const quint32 ExposureInuAs = 0x00181153;                           // IS
  const quint32 InPlanePhaseEncodingDirection = 0x00181312;           // CS
  const quint32 SAR = 0x00181316;                                     // DS
  const quint32 dBdt = 0x00181318;                                    // DS

  // the elements of the Enhanced objects
  const quint32 FrameType = 0x00089007;                               // CS
  const quint32 PulseSequenceName = 0x00189005;                       // SH
  const quint32 EchoPulseSequence = 0x00189008;                       // CS
  const quint32 InversionRecovery = 0x00189009;                       // CS
  const quint32 FlowCompensation = 0x00189010;                        // CS
  const quint32 Spoiling = 0x00189016;                                // CS
  const quint32 SteadyStatePulseSequence = 0x00189017;                // CS
  const quint32 EchoPlanarPulseSequence = 0x00189018;                 // CS
  const quint32 MagnetizationTransfer = 0x00189020;                   // CS
  const quint32 SpectrallySelectedSuppression = 0x00189025;           // CS
  const quint32 SpatialPresaturation = 0x00189027;                    // CS
  const quint32 OversamplingPhase = 0x00189029;                       // CS
  const quint32 SegmentedKSpaceTraversal = 0x00189033;                // CS
  const quint32 RectilinearPhaseEncodeReordering = 0x00189034;        // CS
  const quint32 PartialFourierDirection = 0x00189036;                 // CS
  const quint32 CardiacSynchronizationTechnique = 0x00189037;         // CS
  const quint32 DiffusionGradientDirectionSequence = 0x00189076;      // SQ
  const quint32 InversionTimes = 0x00189079;                          // FD
  const quint32 PartialFourier = 0x00189081;                          // CS
  const quint32 EffectiveEchoTime = 0x00189082;                       // FD
  const quint32 CardiacSignalSource = 0x00189085;                     // CS
  const quint32 TransmitterFrequency = 0x00189098;                    // FD
  const quint32 ResonantNucleus = 0x00189100;                         // CS
  const quint32 RespiratoryMotionCompensationTechnique = 0x00189170;  // CS
  const quint32 SpecificAbsorptionRateDefinition = 0x00189179;        // CS
  const quint32 GradientOutputType = 0x00189180;                      // CS
  const quint32 SpecificAbsorptionRateValue = 0x00189181;             // FD
  const quint32 GradientOutput = 0x00189182;                          // FD
  const quint32 MRAcquisitionPhaseEncodingStepsInPlane = 0x00189231;  // US
  const quint32 SpecificAbsorptionRateSequence = 0x00189239;          // SQ
  const quint32 ExposureTimeInms = 0x00189328;                        // FD
  const quint32 XRayTubeCurrentInmA = 0x00189330;                     // FD
  const quint32 ExposureInmAs = 0x00189332;                           // FD
  const quint32 DistanceSourceToDataCollectionCenter = 0x00189335;    // FD
  const quint32 NominalCardiacTriggerDelayTime = 0x00209153;          // FD
  const quint32 RRIntervalTimeNominal = 0x00209251;                   // FD
}

// the functional groups of the acquisition of a frame that are taken apart (PS3.3
// C.8.13.5, C.8.15.3, C.7.6.16.2.7), with their items as the standard has them
const quint32 commonGroups[] = {
  0x00189118    // Cardiac Synchronization Sequence
};
const quint32 mrGroups[] = {
  0x00189006,   // MR Imaging Modifier Sequence
  0x00189042,   // MR Receive Coil Sequence (an item per coil: taken apart if it is one)
  0x00189049,   // MR Transmit Coil Sequence
  0x00189112,   // MR Timing and Related Parameters Sequence
  0x00189114,   // MR Echo Sequence
  0x00189115,   // MR Modifier Sequence
  0x00189117,   // MR Diffusion Sequence
  0x00189119,   // MR Averages Sequence
  0x00189125,   // MR FOV/Geometry Sequence
  0x00189226    // MR Image Frame Type Sequence
};
const quint32 ctGroups[] = {
  0x00189301,   // CT Acquisition Type Sequence
  0x00189304,   // CT Acquisition Details Sequence (multi-energy CT: an item per path)
  0x00189308,   // CT Table Dynamics Sequence
  0x00189312,   // CT Geometry Sequence (multi-energy CT: an item per path)
  0x00189314,   // CT Reconstruction Sequence
  0x00189321,   // CT Exposure Sequence (multi-energy CT: an item per source)
  0x00189325,   // CT X-Ray Details Sequence (multi-energy CT: an item per path)
  0x00189326,   // CT Position Sequence
  0x00189329    // CT Image Frame Type Sequence
};

const quint32 SpecificCharacterSet = 0x00080005;

bool isPrivate(quint32 tag)
{
  return ((tag >> 16) & 1) != 0;
}

bool hasValue(const CDicomDataSet& d, quint32 tag)
{
  const CDicomDataSet::Element* e = d.find(tag);
  return e != NULL && (e->value.isEmpty() == false || e->items.isEmpty() == false);
}

// Replaces a sequence with one item by the elements of that item; elements of the image
// with the same tag are replaced, as the group tells them for the frame. Private elements
// stay in their item, with the private creators they belong to.
bool takeApart(CDicomDataSet& image, quint32 sequence)
{
  const CDicomDataSet::Element* e = image.find(sequence);
  if(e == NULL || e->vr != "SQ" || e->items.size() != 1)
    return false;

  CDicomDataSet::Element rest(e->tag, e->vr, QByteArray());
  CDicomDataSet kept;
  const CDicomDataSet item = e->items.first();
  bool taken = false;
  foreach(const CDicomDataSet::Element& nested, item.elements()) {
    if(isPrivate(nested.tag)) {
      kept.insert(nested);
    } else if(nested.tag != SpecificCharacterSet) {
      image.insert(nested);
      taken = true;
    }
  }
  if(kept.isEmpty()) {
    image.remove(sequence);
  } else if(taken) {
    kept.inheritCharacterSet(item.characterSet());
    rest.items << kept;
    image.insert(rest);
  }
  return taken || kept.isEmpty();
}

// the one number of an element, if it has exactly one
bool oneNumber(const CDicomDataSet& d, quint32 tag, double& value)
{
  QList<double> values;
  if(d.numbers(tag, values) == false || values.size() != 1)
    return false;
  value = values.first();
  return true;
}

// the number of an element as the value of an element of single images that has none yet
bool moveDecimal(CDicomDataSet& image, quint32 from, quint32 to)
{
  double value = 0.0;
  if(hasValue(image, to) || oneNumber(image, from, value) == false)
    return false;
  image.setDecimals(to, QList<double>() << value);
  image.remove(from);
  return true;
}

// ... the text of an element with one value
bool moveText(CDicomDataSet& image, quint32 from, quint32 to, const char* vr)
{
  const QStringList values = image.texts(from);
  if(hasValue(image, to) || values.size() != 1 || values.first().isEmpty())
    return false;
  image.setText(to, vr, values.first());
  image.remove(from);
  return true;
}

// ... a number as whole number (IS), multiplied by a factor. The element with the number
// stays if the whole number is another value.
bool setInteger(CDicomDataSet& image, quint32 from, quint32 to, double factor, bool move)
{
  double value = 0.0;
  if(hasValue(image, to) || oneNumber(image, from, value) == false)
    return false;
  const double scaled = value * factor;
  if(std::fabs(scaled) > 2147483647.0)
    return false;
  const qint64 rounded = qRound64(scaled);
  image.insert(CDicomDataSet::Element(to, "IS", QByteArray::number(rounded)));
  if(move && static_cast<double>(rounded) == scaled)
    image.remove(from);
  return true;
}

// the terms of an element with several values that has none yet
bool setTerms(CDicomDataSet& image, quint32 tag, const QStringList& terms)
{
  if(hasValue(image, tag) || terms.isEmpty())
    return false;
  image.insert(CDicomDataSet::Element(tag, "CS", terms.join("\\").toLatin1()));
  return true;
}

// true if an element says that something was used: it has a term other than NONE and NO
bool isUsed(const CDicomDataSet& image, quint32 tag)
{
  const QString term = image.text(tag);
  return term.isEmpty() == false && term != "NONE" && term != "NO";
}

// Scanning Sequence, Sequence Variant and Scan Options of an MR image for what the
// elements of the MR Pulse Sequence Module and of the functional groups say (C.8.3.1,
// C.8.13.4, C.8.13.5.5, C.8.13.5.6, C.7.6.18)
bool setSequenceTerms(CDicomDataSet& image)
{
  bool changed = false;

  QStringList sequence;
  const QString echo = image.text(Tag::EchoPulseSequence);
  if(echo == "SPIN")
    sequence << "SE";
  else if(echo == "GRADIENT")
    sequence << "GR";
  if(image.text(Tag::InversionRecovery) == "YES")
    sequence << "IR";
  if(image.text(Tag::EchoPlanarPulseSequence) == "YES")
    sequence << "EP";
  changed = setTerms(image, Tag::ScanningSequence, sequence) || changed;

  const quint32 variantElements[] = { Tag::SegmentedKSpaceTraversal, Tag::MagnetizationTransfer, Tag::SteadyStatePulseSequence,
                                      Tag::Spoiling, Tag::OversamplingPhase };
  bool known = false;
  for(unsigned i=0; i < sizeof(variantElements) / sizeof(variantElements[0]); i++)
    known = known || image.text(variantElements[i]).isEmpty() == false;
  if(known) {
    QStringList variant;
    if(image.text(Tag::SegmentedKSpaceTraversal) == "PARTIAL")
      variant << "SK";
    if(isUsed(image, Tag::MagnetizationTransfer))
      variant << "MTC";
    if(image.text(Tag::SteadyStatePulseSequence) == "TIME_REVERSED")
      variant << "TRSS";
    else if(isUsed(image, Tag::SteadyStatePulseSequence))
      variant << "SS";
    if(isUsed(image, Tag::Spoiling))
      variant << "SP";
    if(isUsed(image, Tag::OversamplingPhase))
      variant << "OSP";
    if(variant.isEmpty())
      variant << "NONE";
    changed = setTerms(image, Tag::SequenceVariant, variant) || changed;
  }

  QStringList options;
  const QString reordering = image.text(Tag::RectilinearPhaseEncodeReordering);
  if(reordering.isEmpty() == false && reordering != "LINEAR")
    options << "PER";
  const QString respiratory = image.text(Tag::RespiratoryMotionCompensationTechnique);
  if(respiratory == "GATING" || respiratory == "RETROSPECTIVE")
    options << "RG";
  const QString cardiac = image.text(Tag::CardiacSynchronizationTechnique);
  if(cardiac == "PROSPECTIVE" || cardiac == "RETROSPECTIVE" || cardiac == "PACED")
    options << (image.text(Tag::CardiacSignalSource) == "PP" ? "PPG" : "CG");
  if(isUsed(image, Tag::FlowCompensation))
    options << "FC";
  if(image.text(Tag::PartialFourier) == "YES" && image.text(Tag::PartialFourierDirection) == "FREQUENCY")
    options << "PFF";
  if(image.text(Tag::PartialFourier) == "YES" && image.text(Tag::PartialFourierDirection) == "PHASE")
    options << "PFP";
  if(image.text(Tag::SpatialPresaturation) == "SLAB")
    options << "SP";
  const QString suppression = image.text(Tag::SpectrallySelectedSuppression);
  if(suppression == "FAT" || suppression == "FAT_AND_WATER")
    options << "FS";
  changed = setTerms(image, Tag::ScanOptions, options) || changed;

  return changed;
}

} // namespace

//=============================================================================================

bool DicomClassic::fromEnhanced(CDicomDataSet& image, Modality modality)
{
  bool changed = false;

  // the functional groups of the acquisition as the elements of their item
  for(unsigned i=0; i < sizeof(commonGroups) / sizeof(commonGroups[0]); i++)
    changed = takeApart(image, commonGroups[i]) || changed;
  const quint32* groups = (modality == MR) ? mrGroups : ctGroups;
  const unsigned count = (modality == MR) ? sizeof(mrGroups) / sizeof(mrGroups[0]) : sizeof(ctGroups) / sizeof(ctGroups[0]);
  for(unsigned i=0; i < count; i++)
    changed = takeApart(image, groups[i]) || changed;
  if(modality == MR)
    changed = takeApart(image, Tag::DiffusionGradientDirectionSequence) || changed;

  // the kind of the frame is the kind of its image
  const QStringList type = image.texts(Tag::FrameType);
  if(type.size() >= 2 && type.at(0).isEmpty() == false && type.at(1).isEmpty() == false) {
    image.insert(CDicomDataSet::Element(Tag::ImageType, "CS", type.join("\\").toLatin1()));
    image.remove(Tag::FrameType);
    changed = true;
  }

  // the elements that have another tag in single images
  changed = moveDecimal(image, Tag::NominalCardiacTriggerDelayTime, Tag::TriggerTime) || changed;
  changed = setInteger(image, Tag::RRIntervalTimeNominal, Tag::NominalInterval, 1.0, false) || changed;
  if(modality == MR) {
    changed = moveDecimal(image, Tag::EffectiveEchoTime, Tag::EchoTime) || changed;
    changed = moveDecimal(image, Tag::InversionTimes, Tag::InversionTime) || changed;
    changed = moveDecimal(image, Tag::TransmitterFrequency, Tag::ImagingFrequency) || changed;
    changed = moveText(image, Tag::ResonantNucleus, Tag::ImagedNucleus, "SH") || changed;
    changed = moveText(image, Tag::PulseSequenceName, Tag::SequenceName, "SH") || changed;
    changed = setInteger(image, Tag::MRAcquisitionPhaseEncodingStepsInPlane, Tag::NumberOfPhaseEncodingSteps, 1.0, true) ||
              changed;

    // (single images have the terms ROW and COL)
    const QString direction = image.text(Tag::InPlanePhaseEncodingDirection);
    if(direction == "COLUMN") {
      image.insert(CDicomDataSet::Element(Tag::InPlanePhaseEncodingDirection, "CS", "COL"));
      changed = true;
    } else if(direction == "OTHER") {
      image.remove(Tag::InPlanePhaseEncodingDirection);
      changed = true;
    }

    // the whole body value of the specific absorption rate, and a gradient output in T/s
    const CDicomDataSet::Element* rates = image.find(Tag::SpecificAbsorptionRateSequence);
    if(rates != NULL && hasValue(image, Tag::SAR) == false) {
      foreach(const CDicomDataSet& rate, rates->items) {
        double value = 0.0;
        if(rate.text(Tag::SpecificAbsorptionRateDefinition) == "IEC_WHOLE_BODY" &&
           oneNumber(rate, Tag::SpecificAbsorptionRateValue, value)) {
          image.setDecimals(Tag::SAR, QList<double>() << value);
          changed = true;
          break;
        }
      }
    }
    double output = 0.0;
    if(image.text(Tag::GradientOutputType) == "DB_DT" && hasValue(image, Tag::dBdt) == false &&
       oneNumber(image, Tag::GradientOutput, output)) {
      image.setDecimals(Tag::dBdt, QList<double>() << output);
      changed = true;
    }

    changed = setSequenceTerms(image) || changed;
  } else {
    changed = moveDecimal(image, Tag::DistanceSourceToDataCollectionCenter, Tag::DistanceSourceToPatient) || changed;
    changed = setInteger(image, Tag::ExposureTimeInms, Tag::ExposureTime, 1.0, false) || changed;
    changed = setInteger(image, Tag::XRayTubeCurrentInmA, Tag::XRayTubeCurrent, 1.0, false) || changed;
    changed = setInteger(image, Tag::ExposureInmAs, Tag::ExposureInuAs, 1000.0, false) || changed;
    changed = setInteger(image, Tag::ExposureInmAs, Tag::Exposure, 1.0, false) || changed;
  }

  return changed;
}
