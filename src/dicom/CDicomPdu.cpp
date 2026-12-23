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


//! @file CDicomPdu.cpp
//! @brief private: the protocol data units of the DICOM Upper Layer protocol

#include "CDicomPdu.h"

#include <QtEndian>

#include <algorithm>

namespace {

// types of the items of the A-ASSOCIATE PDUs (PS3.8 9.3.2 and 9.3.3, PS3.7 annex D)
const quint8 ItemApplicationContext = 0x10;
const quint8 ItemPresentationContextRQ = 0x20;
const quint8 ItemPresentationContextAC = 0x21;
const quint8 ItemAbstractSyntax = 0x30;
const quint8 ItemTransferSyntax = 0x40;
const quint8 ItemUserInformation = 0x50;
const quint8 ItemMaximumLength = 0x51;
const quint8 ItemImplementationClassUID = 0x52;
const quint8 ItemRoleSelection = 0x54;
const quint8 ItemImplementationVersionName = 0x55;

// the fixed fields of the A-ASSOCIATE PDUs behind the header: protocol version, reserved,
// called and calling AE title, reserved
const int AssociateFixedSize = 2 + 2 + 16 + 16 + 32;

const int MaxUIDLength = 64;
const int MaxAETitleLength = 16;
const int MaxVersionNameLength = 16;

void append16(QByteArray& out, quint16 v)
{
  uchar b[2];
  qToBigEndian(v, b);
  out.append(reinterpret_cast<const char*>(b), 2);
}

void append32(QByteArray& out, quint32 v)
{
  uchar b[4];
  qToBigEndian(v, b);
  out.append(reinterpret_cast<const char*>(b), 4);
}

quint16 read16(const QByteArray& data, int pos)
{
  return qFromBigEndian<quint16>(reinterpret_cast<const uchar*>(data.constData() + pos));
}

quint32 read32(const QByteArray& data, int pos)
{
  return qFromBigEndian<quint32>(reinterpret_cast<const uchar*>(data.constData() + pos));
}

// a PDU: the header in front of its variable part
QByteArray pdu(DicomPdu::Type type, const QByteArray& body)
{
  QByteArray out;
  out.reserve(DicomPdu::HeaderSize + body.size());
  out.append(static_cast<char>(type));
  out.append('\0');
  append32(out, static_cast<quint32>(body.size()));
  out.append(body);
  return out;
}

// an item or sub-item of an A-ASSOCIATE PDU: type, reserved, length (16 bit), value;
// false if the value is too long
bool appendItem(QByteArray& out, quint8 type, const QByteArray& value)
{
  if(value.size() > 0xFFFF)
    return false;
  out.append(static_cast<char>(type));
  out.append('\0');
  append16(out, static_cast<quint16>(value.size()));
  out.append(value);
  return true;
}

bool isUID(const QByteArray& uid)
{
  return uid.isEmpty() == false && uid.size() <= MaxUIDLength;
}

// an AE title as the 16 bytes of its field
bool appendAETitle(QByteArray& out, const QByteArray& title)
{
  if(title.isEmpty() || title.size() > MaxAETitleLength)
    return false;
  out.append(title.leftJustified(MaxAETitleLength, ' '));
  return true;
}

// the text of a field without the spaces around it; the zero bytes some implementations
// pad UIDs with are no part of it either
QByteArray trimmed(const QByteArray& field)
{
  int end = field.size();
  while(end > 0 && (field[end - 1] == ' ' || field[end - 1] == '\0'))
    end--;
  int start = 0;
  while(start < end && field[start] == ' ')
    start++;
  return field.mid(start, end - start);
}

// the items of a part of an A-ASSOCIATE PDU
struct Item
{
  quint8 type;
  QByteArray value;
};

bool readItems(const QByteArray& data, QList<Item>& items)
{
  int pos = 0;
  while(pos < data.size()) {
    if(data.size() - pos < 4)
      return false;
    Item item;
    item.type = static_cast<quint8>(data[pos]);
    const int length = read16(data, pos + 2);
    pos += 4;
    if(data.size() - pos < length)
      return false;
    item.value = data.mid(pos, length);
    pos += length;
    items.append(item);
  }
  return true;
}

// checks the header of a PDU of a type and gives its variable part
bool bodyOf(const QByteArray& data, quint8 type, QByteArray& body, QString& error)
{
  quint8 found = 0;
  quint32 length = 0;
  if(DicomPdu::decodeHeader(data, found, length) == false) {
    error = QString("the PDU has only %1 bytes").arg(data.size());
    return false;
  }
  if(found != type) {
    error = QString("%1 instead of %2").arg(DicomPdu::typeName(found), DicomPdu::typeName(type));
    return false;
  }
  if(static_cast<qint64>(length) != static_cast<qint64>(data.size()) - DicomPdu::HeaderSize) {
    error = QString("the %1 has %2 bytes behind its header, which gives a length of %3 bytes")
            .arg(DicomPdu::typeName(type)).arg(data.size() - DicomPdu::HeaderSize).arg(length);
    return false;
  }
  body = data.mid(DicomPdu::HeaderSize);
  return true;
}

bool userItemLess(const DicomPdu::UserItem& a, const DicomPdu::UserItem& b)
{
  return a.type < b.type;
}

} // namespace

namespace DicomPdu {

const char* const ApplicationContext = "1.2.840.10008.3.1.1.1";

QString PresentationContext::resultText(quint8 result)
{
  switch(result) {
    case Accepted:                     return QString("accepted");
    case UserRejection:                return QString("rejected by the user");
    case NoReason:                     return QString("rejected without a reason");
    case AbstractSyntaxNotSupported:   return QString("abstract syntax not supported");
    case TransferSyntaxesNotSupported: return QString("transfer syntaxes not supported");
  }
  return QString("rejected with the result %1").arg(result);
}

QString Reject::text() const
{
  QString why;
  if(source == 1) {
    switch(reason) {
      case 1: why = "no reason given"; break;
      case 2: why = "application context name not supported"; break;
      case 3: why = "calling AE title not recognized"; break;
      case 7: why = "called AE title not recognized"; break;
    }
  } else if(source == 2) {
    switch(reason) {
      case 1: why = "no reason given"; break;
      case 2: why = "protocol version not supported"; break;
    }
  } else if(source == 3) {
    switch(reason) {
      case 1: why = "temporary congestion"; break;
      case 2: why = "local limit exceeded"; break;
    }
  }
  if(why.isEmpty())
    why = QString("source %1, reason %2").arg(source).arg(reason);

  QString how;
  if(result == 1)
    how = "rejected permanently";
  else if(result == 2)
    how = "rejected transiently";
  else
    how = QString("rejected with the result %1").arg(result);
  return how + ": " + why;
}

QString AbortInfo::text() const
{
  if(source == 0)
    return QString("aborted by the service user");
  if(source != 2)
    return QString("aborted (source %1, reason %2)").arg(source).arg(reason);

  QString why;
  switch(reason) {
    case NotSpecified:             why = "reason not specified"; break;
    case UnrecognizedPdu:          why = "unrecognized PDU"; break;
    case UnexpectedPdu:            why = "unexpected PDU"; break;
    case UnrecognizedPduParameter: why = "unrecognized PDU parameter"; break;
    case UnexpectedPduParameter:   why = "unexpected PDU parameter"; break;
    case InvalidPduParameter:      why = "invalid PDU parameter value"; break;
    default:                       why = QString("reason %1").arg(reason); break;
  }
  return QString("aborted by the service provider: ") + why;
}

QString typeName(quint8 type)
{
  switch(type) {
    case AssociateRQ: return QString("A-ASSOCIATE-RQ");
    case AssociateAC: return QString("A-ASSOCIATE-AC");
    case AssociateRJ: return QString("A-ASSOCIATE-RJ");
    case DataTF:      return QString("P-DATA-TF");
    case ReleaseRQ:   return QString("A-RELEASE-RQ");
    case ReleaseRP:   return QString("A-RELEASE-RP");
    case Abort:       return QString("A-ABORT");
  }
  return QString("PDU of type 0x%1").arg(type, 2, 16, QChar('0'));
}

bool decodeHeader(const QByteArray& header, quint8& type, quint32& length)
{
  if(header.size() < HeaderSize)
    return false;
  type = static_cast<quint8>(header[0]);
  length = read32(header, 2);
  return true;
}

//---------------------------------------------------------------------------------------------
// A-ASSOCIATE-RQ and A-ASSOCIATE-AC

QByteArray encodeAssociate(Type type, const Associate& associate)
{
  if(type != AssociateRQ && type != AssociateAC)
    return QByteArray();
  const bool request = (type == AssociateRQ);

  QByteArray body;
  append16(body, associate.protocolVersion);
  append16(body, 0);
  if(appendAETitle(body, associate.calledAETitle) == false || appendAETitle(body, associate.callingAETitle) == false)
    return QByteArray();
  body.append(QByteArray(32, '\0'));

  if(isUID(associate.applicationContext) == false)
    return QByteArray();
  appendItem(body, ItemApplicationContext, associate.applicationContext);

  if(associate.contexts.size() > MaxContexts)
    return QByteArray();
  foreach(const PresentationContext& context, associate.contexts) {
    if(context.id % 2 == 0)
      return QByteArray();

    QByteArray item;
    item.append(static_cast<char>(context.id));
    item.append('\0');
    item.append(request ? '\0' : static_cast<char>(context.result));
    item.append('\0');
    if(request) {
      if(isUID(context.abstractSyntax) == false || context.transferSyntaxes.isEmpty())
        return QByteArray();
      appendItem(item, ItemAbstractSyntax, context.abstractSyntax);
    }
    foreach(const QByteArray& syntax, context.transferSyntaxes) {
      if(isUID(syntax) == false)
        return QByteArray();
      appendItem(item, ItemTransferSyntax, syntax);
    }
    if(appendItem(body, request ? ItemPresentationContextRQ : ItemPresentationContextAC, item) == false)
      return QByteArray();
  }

  // the user information: its sub-items in the order of their types
  QList<UserItem> items = associate.otherItems;
  if(associate.hasMaxLength) {
    UserItem item;
    item.type = ItemMaximumLength;
    append32(item.data, associate.maxLength);
    items.append(item);
  }
  if(isUID(associate.implementationClassUID) == false)
    return QByteArray();
  {
    UserItem item;
    item.type = ItemImplementationClassUID;
    item.data = associate.implementationClassUID;
    items.append(item);
  }
  foreach(const RoleSelection& role, associate.roles) {
    if(isUID(role.sopClassUID) == false)
      return QByteArray();
    UserItem item;
    item.type = ItemRoleSelection;
    append16(item.data, static_cast<quint16>(role.sopClassUID.size()));
    item.data.append(role.sopClassUID);
    item.data.append(role.scu ? '\1' : '\0');
    item.data.append(role.scp ? '\1' : '\0');
    items.append(item);
  }
  if(associate.implementationVersionName.isEmpty() == false) {
    if(associate.implementationVersionName.size() > MaxVersionNameLength)
      return QByteArray();
    UserItem item;
    item.type = ItemImplementationVersionName;
    item.data = associate.implementationVersionName;
    items.append(item);
  }
  std::stable_sort(items.begin(), items.end(), userItemLess);

  QByteArray user;
  foreach(const UserItem& item, items) {
    if(appendItem(user, item.type, item.data) == false)
      return QByteArray();
  }
  if(appendItem(body, ItemUserInformation, user) == false)
    return QByteArray();

  return pdu(type, body);
}

bool decodeAssociate(const QByteArray& data, Associate& associate, QString& error)
{
  associate = Associate();

  quint8 type = 0;
  quint32 length = 0;
  if(decodeHeader(data, type, length) == false || (type != AssociateRQ && type != AssociateAC)) {
    error = QString("no A-ASSOCIATE-RQ or A-ASSOCIATE-AC");
    return false;
  }
  const bool request = (type == AssociateRQ);
  const QString name = typeName(type);

  QByteArray body;
  if(bodyOf(data, type, body, error) == false)
    return false;
  if(body.size() < AssociateFixedSize) {
    error = QString("the %1 has only %2 bytes").arg(name).arg(data.size());
    return false;
  }

  associate.protocolVersion = read16(body, 0);
  associate.calledAETitle = trimmed(body.mid(4, MaxAETitleLength));
  associate.callingAETitle = trimmed(body.mid(4 + MaxAETitleLength, MaxAETitleLength));

  QList<Item> items;
  if(readItems(body.mid(AssociateFixedSize), items) == false) {
    error = QString("the items of the %1 do not fit its length").arg(name);
    return false;
  }

  bool hasApplicationContext = false;
  bool hasUserInformation = false;
  foreach(const Item& item, items) {
    if(item.type == ItemApplicationContext) {
      if(hasApplicationContext == false)
        associate.applicationContext = trimmed(item.value);
      hasApplicationContext = true;

    } else if(item.type == (request ? ItemPresentationContextRQ : ItemPresentationContextAC)) {
      if(item.value.size() < 4) {
        error = QString("a presentation context of the %1 has only %2 bytes").arg(name).arg(item.value.size());
        return false;
      }
      PresentationContext context;
      context.id = static_cast<quint8>(item.value[0]);
      if(request == false)
        context.result = static_cast<quint8>(item.value[2]);
      if(context.id % 2 == 0) {
        error = QString("the %1 has a presentation context with the ID %2, which is not odd").arg(name).arg(context.id);
        return false;
      }
      foreach(const PresentationContext& other, associate.contexts) {
        if(other.id == context.id) {
          error = QString("the %1 has two presentation contexts with the ID %2").arg(name).arg(context.id);
          return false;
        }
      }

      QList<Item> subItems;
      if(readItems(item.value.mid(4), subItems) == false) {
        error = QString("the sub-items of the presentation context %1 of the %2 do not fit its length")
                .arg(context.id).arg(name);
        return false;
      }
      foreach(const Item& subItem, subItems) {
        if(subItem.type == ItemAbstractSyntax && request && context.abstractSyntax.isEmpty())
          context.abstractSyntax = trimmed(subItem.value);
        else if(subItem.type == ItemTransferSyntax)
          context.transferSyntaxes.append(trimmed(subItem.value));
      }
      if(request && (context.abstractSyntax.isEmpty() || context.transferSyntaxes.isEmpty())) {
        error = QString("the presentation context %1 of the %2 has no abstract syntax or no transfer syntax")
                .arg(context.id).arg(name);
        return false;
      }
      // (the transfer syntax of a context that is not accepted has no meaning)
      if(request == false && context.result == PresentationContext::Accepted &&
         (context.transferSyntaxes.size() != 1 || context.transferSyntaxes.first().isEmpty())) {
        error = QString("the presentation context %1 of the %2 is accepted with %3 transfer syntaxes instead of one")
                .arg(context.id).arg(name).arg(context.transferSyntaxes.size());
        return false;
      }
      associate.contexts.append(context);

    } else if(item.type == ItemUserInformation && hasUserInformation == false) {
      hasUserInformation = true;
      QList<Item> subItems;
      if(readItems(item.value, subItems) == false) {
        error = QString("the sub-items of the user information of the %1 do not fit its length").arg(name);
        return false;
      }
      foreach(const Item& subItem, subItems) {
        if(subItem.type == ItemMaximumLength) {
          if(subItem.value.size() != 4) {
            error = QString("the maximum length of the %1 has %2 bytes instead of 4").arg(name).arg(subItem.value.size());
            return false;
          }
          associate.hasMaxLength = true;
          associate.maxLength = read32(subItem.value, 0);
        } else if(subItem.type == ItemImplementationClassUID) {
          associate.implementationClassUID = trimmed(subItem.value);
        } else if(subItem.type == ItemImplementationVersionName) {
          associate.implementationVersionName = trimmed(subItem.value);
        } else if(subItem.type == ItemRoleSelection) {
          const int uidLength = subItem.value.size() >= 2 ? read16(subItem.value, 0) : -1;
          if(uidLength < 0 || subItem.value.size() != 2 + uidLength + 2) {
            error = QString("a role selection of the %1 has a wrong length").arg(name);
            return false;
          }
          RoleSelection role;
          role.sopClassUID = trimmed(subItem.value.mid(2, uidLength));
          role.scu = (subItem.value[2 + uidLength] == 1);
          role.scp = (subItem.value[2 + uidLength + 1] == 1);
          associate.roles.append(role);
        } else {
          UserItem other;
          other.type = subItem.type;
          other.data = subItem.value;
          associate.otherItems.append(other);
        }
      }
    }
    // (items of other types are ignored)
  }

  if(hasApplicationContext == false || associate.applicationContext.isEmpty()) {
    error = QString("the %1 has no application context").arg(name);
    return false;
  }
  if(associate.contexts.isEmpty()) {
    error = QString("the %1 has no presentation context").arg(name);
    return false;
  }
  if(hasUserInformation == false) {
    error = QString("the %1 has no user information").arg(name);
    return false;
  }
  return true;
}

//---------------------------------------------------------------------------------------------
// A-ASSOCIATE-RJ, A-RELEASE-RQ, A-RELEASE-RP, A-ABORT

QByteArray encodeReject(const Reject& reject)
{
  QByteArray body;
  body.append('\0');
  body.append(static_cast<char>(reject.result));
  body.append(static_cast<char>(reject.source));
  body.append(static_cast<char>(reject.reason));
  return pdu(AssociateRJ, body);
}

bool decodeReject(const QByteArray& data, Reject& reject, QString& error)
{
  QByteArray body;
  if(bodyOf(data, AssociateRJ, body, error) == false)
    return false;
  if(body.size() != 4) {
    error = QString("the A-ASSOCIATE-RJ has a length of %1 bytes instead of 4").arg(body.size());
    return false;
  }
  reject.result = static_cast<quint8>(body[1]);
  reject.source = static_cast<quint8>(body[2]);
  reject.reason = static_cast<quint8>(body[3]);
  return true;
}

QByteArray encodeReleaseRQ()
{
  return pdu(ReleaseRQ, QByteArray(4, '\0'));
}

QByteArray encodeReleaseRP()
{
  return pdu(ReleaseRP, QByteArray(4, '\0'));
}

QByteArray encodeAbort(const AbortInfo& abort)
{
  QByteArray body(2, '\0');
  body.append(static_cast<char>(abort.source));
  body.append(static_cast<char>(abort.reason));
  return pdu(Abort, body);
}

bool decodeAbort(const QByteArray& data, AbortInfo& abort, QString& error)
{
  QByteArray body;
  if(bodyOf(data, Abort, body, error) == false)
    return false;
  if(body.size() != 4) {
    error = QString("the A-ABORT has a length of %1 bytes instead of 4").arg(body.size());
    return false;
  }
  abort.source = static_cast<quint8>(body[2]);
  abort.reason = static_cast<quint8>(body[3]);
  return true;
}

//---------------------------------------------------------------------------------------------
// P-DATA-TF

QByteArray encodeData(const QList<Value>& values)
{
  QByteArray body;
  foreach(const Value& value, values) {
    append32(body, static_cast<quint32>(value.data.size() + 2));
    body.append(static_cast<char>(value.contextId));
    body.append(static_cast<char>((value.command ? 0x01 : 0x00) | (value.last ? 0x02 : 0x00)));
    body.append(value.data);
  }
  return pdu(DataTF, body);
}

bool decodeData(const QByteArray& data, QList<Value>& values, QString& error)
{
  values.clear();

  QByteArray body;
  if(bodyOf(data, DataTF, body, error) == false)
    return false;

  int pos = 0;
  while(pos < body.size()) {
    if(body.size() - pos < ValueHeaderSize) {
      error = QString("a presentation data value of the P-DATA-TF is cut off");
      return false;
    }
    const quint32 length = read32(body, pos);
    if(length < 2 || length > static_cast<quint32>(body.size() - pos - 4)) {
      error = QString("a presentation data value of the P-DATA-TF has a length of %1 bytes, with %2 bytes left")
              .arg(length).arg(body.size() - pos - 4);
      return false;
    }
    Value value;
    value.contextId = static_cast<quint8>(body[pos + 4]);
    const quint8 header = static_cast<quint8>(body[pos + 5]);
    value.command = (header & 0x01) != 0;
    value.last = (header & 0x02) != 0;
    value.data = body.mid(pos + ValueHeaderSize, static_cast<int>(length) - 2);
    if(value.contextId % 2 == 0) {
      error = QString("a presentation data value of the P-DATA-TF has the presentation context ID %1, which is not odd")
              .arg(value.contextId);
      return false;
    }
    values.append(value);
    pos += 4 + static_cast<int>(length);
  }
  if(values.isEmpty()) {
    error = QString("the P-DATA-TF has no presentation data value");
    return false;
  }
  return true;
}

} // namespace DicomPdu
