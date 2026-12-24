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


//! @file CDicomMessage.cpp
//! @brief private: contains the implementation of the class CDicomMessage

#include "CDicomMessage.h"

#include <QtEndian>

namespace DicomSopClass {
  const char* const Verification = "1.2.840.10008.1.1";
  const char* const StudyRootFind = "1.2.840.10008.5.1.4.1.2.2.1";
  const char* const StudyRootMove = "1.2.840.10008.5.1.4.1.2.2.2";
  const char* const StudyRootGet = "1.2.840.10008.5.1.4.1.2.2.3";
}

CDicomMessage::CDicomMessage()
  : contextId(0)
{
}

CDicomMessage CDicomMessage::echoRequest(quint8 context, quint16 messageId)
{
  CDicomMessage message;
  message.contextId = context;
  message.command.insert(CDicomDataSet::Element(DicomCommand::AffectedSOPClassUID, "UI", DicomSopClass::Verification));
  message.command.setUnsigned(DicomCommand::CommandField, DicomCommand::CEchoRQ);
  message.command.setUnsigned(DicomCommand::MessageID, messageId);
  message.command.setUnsigned(DicomCommand::CommandDataSetType, DicomCommand::NoDataSet);
  return message;
}

CDicomMessage CDicomMessage::storeRequest(quint8 context, quint16 messageId, const QByteArray& sopClassUID,
                                          const QByteArray& sopInstanceUID)
{
  CDicomMessage message;
  message.contextId = context;
  message.command.insert(CDicomDataSet::Element(DicomCommand::AffectedSOPClassUID, "UI", sopClassUID));
  message.command.setUnsigned(DicomCommand::CommandField, DicomCommand::CStoreRQ);
  message.command.setUnsigned(DicomCommand::MessageID, messageId);
  message.command.setUnsigned(DicomCommand::Priority, DicomCommand::PriorityMedium);
  message.command.setUnsigned(DicomCommand::CommandDataSetType, DicomCommand::WithDataSet);
  message.command.insert(CDicomDataSet::Element(DicomCommand::AffectedSOPInstanceUID, "UI", sopInstanceUID));
  return message;
}

CDicomMessage CDicomMessage::echoResponse(quint8 context, quint16 messageId, quint16 status)
{
  CDicomMessage message;
  message.contextId = context;
  message.command.insert(CDicomDataSet::Element(DicomCommand::AffectedSOPClassUID, "UI", DicomSopClass::Verification));
  message.command.setUnsigned(DicomCommand::CommandField, DicomCommand::CEchoRSP);
  message.command.setUnsigned(DicomCommand::MessageIDBeingRespondedTo, messageId);
  message.command.setUnsigned(DicomCommand::CommandDataSetType, DicomCommand::NoDataSet);
  message.command.setUnsigned(DicomCommand::Status, status);
  return message;
}

CDicomMessage CDicomMessage::storeResponse(quint8 context, quint16 messageId, const QByteArray& sopClassUID,
                                           const QByteArray& sopInstanceUID, quint16 status)
{
  CDicomMessage message;
  message.contextId = context;
  message.command.insert(CDicomDataSet::Element(DicomCommand::AffectedSOPClassUID, "UI", sopClassUID));
  message.command.setUnsigned(DicomCommand::CommandField, DicomCommand::CStoreRSP);
  message.command.setUnsigned(DicomCommand::MessageIDBeingRespondedTo, messageId);
  message.command.setUnsigned(DicomCommand::CommandDataSetType, DicomCommand::NoDataSet);
  message.command.setUnsigned(DicomCommand::Status, status);
  message.command.insert(CDicomDataSet::Element(DicomCommand::AffectedSOPInstanceUID, "UI", sopInstanceUID));
  return message;
}

CDicomMessage CDicomMessage::queryRequest(quint16 commandField, quint8 context, quint16 messageId, const QByteArray& sopClassUID,
                                          const QByteArray& moveDestination)
{
  CDicomMessage message;
  message.contextId = context;
  message.command.insert(CDicomDataSet::Element(DicomCommand::AffectedSOPClassUID, "UI", sopClassUID));
  message.command.setUnsigned(DicomCommand::CommandField, commandField);
  message.command.setUnsigned(DicomCommand::MessageID, messageId);
  if(moveDestination.isEmpty() == false)
    message.command.insert(CDicomDataSet::Element(DicomCommand::MoveDestination, "AE", moveDestination));
  message.command.setUnsigned(DicomCommand::Priority, DicomCommand::PriorityMedium);
  message.command.setUnsigned(DicomCommand::CommandDataSetType, DicomCommand::WithDataSet);
  return message;
}

CDicomMessage CDicomMessage::cancelRequest(quint8 context, quint16 messageId)
{
  CDicomMessage message;
  message.contextId = context;
  message.command.setUnsigned(DicomCommand::CommandField, DicomCommand::CCancelRQ);
  message.command.setUnsigned(DicomCommand::MessageIDBeingRespondedTo, messageId);
  message.command.setUnsigned(DicomCommand::CommandDataSetType, DicomCommand::NoDataSet);
  return message;
}

QByteArray CDicomMessage::uid(quint32 tag) const
{
  const CDicomDataSet::Element* element = command.find(tag);
  QByteArray value = element != NULL ? element->value : QByteArray();
  while(value.endsWith('\0') || value.endsWith(' '))
    value.chop(1);
  return value;
}

bool CDicomMessage::number(quint32 tag, quint16& value) const
{
  const CDicomDataSet::Element* element = command.find(tag);
  if(element == NULL || element->value.size() != 2)
    return false;
  value = qFromLittleEndian<quint16>(reinterpret_cast<const uchar*>(element->value.constData()));
  return true;
}

quint16 CDicomMessage::commandField() const
{
  quint16 field = 0;
  number(DicomCommand::CommandField, field);
  return field;
}

bool CDicomMessage::hasDataSet() const
{
  quint16 type = DicomCommand::NoDataSet;
  number(DicomCommand::CommandDataSetType, type);
  return type != DicomCommand::NoDataSet;
}

QByteArray CDicomMessage::encodeCommand() const
{
  CDicomDataSet elements = command;
  elements.remove(DicomCommand::GroupLength);
  const QByteArray group = elements.encodeImplicit();

  uchar length[4];
  qToLittleEndian(static_cast<quint32>(group.size()), length);
  return CDicomDataSet::encodeImplicitElement(DicomCommand::GroupLength, "UL",
                                              QByteArray(reinterpret_cast<const char*>(length), 4)) + group;
}

bool CDicomMessage::decodeCommand(const QByteArray& data, QString& error)
{
  command.clear();

  CDicomDataSet::DecodeOptions options;
  options.vr = CDicomDataSet::ImplicitVR;
  options.maxDepth = 1;
  CDicomDataSet::DecodeResult result;
  CDicomDataSet decoded;
  if(decoded.decode(data, options, &result) == false || result.end != data.size()) {
    error = QString("the command set of a message cannot be decoded");
    return false;
  }
  foreach(const CDicomDataSet::Element& element, decoded.elements()) {
    if((element.tag >> 16) != 0) {
      error = QString("the command set of a message has the element (%1,%2), which is no command element")
              .arg(element.tag >> 16, 4, 16, QChar('0')).arg(element.tag & 0xFFFF, 4, 16, QChar('0'));
      return false;
    }
  }
  // the group length tells whether the command set is complete
  const CDicomDataSet::Element* length = decoded.find(DicomCommand::GroupLength);
  if(length == NULL || length->value.size() != 4 ||
     qFromLittleEndian<quint32>(reinterpret_cast<const uchar*>(length->value.constData())) + 12 !=
     static_cast<quint32>(data.size())) {
    error = QString("the command set of a message has no Command Group Length, or one that is not its length");
    return false;
  }
  decoded.remove(DicomCommand::GroupLength);
  command = decoded;

  quint16 value = 0;
  if(number(DicomCommand::CommandField, value) == false) {
    error = QString("the command set of a message has no Command Field");
    return false;
  }
  if(number(DicomCommand::CommandDataSetType, value) == false) {
    error = QString("the command set of a message has no Command Data Set Type");
    return false;
  }
  return true;
}

QString CDicomMessage::statusText(quint16 status)
{
  QString text;
  switch(status) {
    case 0x0000: text = "success"; break;
    case 0x0105: text = "no such attribute"; break;
    case 0x0106: text = "invalid attribute value"; break;
    case 0x0107: text = "attribute list error"; break;
    case 0x0110: text = "processing failure"; break;
    case 0x0111: text = "duplicate SOP instance"; break;
    case 0x0112: text = "no such SOP instance"; break;
    case 0x0114: text = "no such argument"; break;
    case 0x0115: text = "invalid argument value"; break;
    case 0x0117: text = "invalid SOP instance"; break;
    case 0x0118: text = "no such SOP class"; break;
    case 0x0119: text = "class-instance conflict"; break;
    case 0x0120: text = "missing attribute"; break;
    case 0x0121: text = "missing attribute value"; break;
    case 0x0122: text = "refused: SOP class not supported"; break;
    case 0x0123: text = "no such action"; break;
    case 0x0124: text = "refused: not authorized"; break;
    case 0x0210: text = "duplicate invocation"; break;
    case 0x0211: text = "unrecognized operation"; break;
    case 0x0212: text = "mistyped argument"; break;
    case 0x0213: text = "resource limitation"; break;
    case 0xFE00: text = "cancelled"; break;
    case 0xFF00:
    case 0xFF01: text = "pending"; break;
    default:     text = "status"; break;
  }
  return QString("%1 (0x%2)").arg(text).arg(status, 4, 16, QChar('0'));
}

QString CDicomMessage::storeStatusText(quint16 status)
{
  QString text;
  if((status & 0xFF00) == 0xA700)
    text = "refused: out of resources";
  else if((status & 0xFF00) == 0xA900)
    text = "error: the data set does not match the SOP class";
  else if((status & 0xF000) == 0xC000)
    text = "error: cannot understand";
  else if(status == 0xB000)
    text = "warning: coercion of data elements";
  else if(status == 0xB007)
    text = "warning: the data set does not match the SOP class";
  else if(status == 0xB006)
    text = "warning: elements discarded";
  else
    return statusText(status);
  return QString("%1 (0x%2)").arg(text).arg(status, 4, 16, QChar('0'));
}

bool CDicomMessage::isStoreWarning(quint16 status)
{
  return status == 0xB000 || status == 0xB007 || status == 0xB006;
}

QString CDicomMessage::queryStatusText(quint16 status)
{
  QString text;
  if(status == 0xA700)
    text = "refused: out of resources";
  else if(status == 0xA701)
    text = "refused: out of resources, unable to calculate the number of matches";
  else if(status == 0xA702)
    text = "refused: out of resources, unable to perform sub-operations";
  else if(status == 0xA801)
    text = "refused: move destination unknown";
  else if(status == 0xA900)
    text = "error: the identifier does not match the SOP class";
  else if((status & 0xF000) == 0xC000)
    text = "error: unable to process";
  else if(status == 0xB000)
    text = "warning: sub-operations complete, one or more failures";
  else if(status == 0xFF01)
    text = "pending, optional keys are not supported";
  else
    return statusText(status);
  return QString("%1 (0x%2)").arg(text).arg(status, 4, 16, QChar('0'));
}

bool CDicomMessage::isPending(quint16 status)
{
  return status == DicomCommand::StatusPending || status == DicomCommand::StatusPendingWarning;
}
