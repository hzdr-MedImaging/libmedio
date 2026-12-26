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


//! @file CDicomStorageUser.cpp
//! @brief private: contains the implementation of the class CDicomStorageUser

#include "CDicomStorageUser.h"
#include "CDicomAssociation.h"
#include "CDicomMessage.h"
#include "CDicomStorageFile.h"

#include <rtdebug.h>

CDicomStorageUser::CDicomStorageUser()
{
}

QStringList CDicomStorageUser::sent() const
{
  return m_sent;
}

QStringList CDicomStorageUser::warnings() const
{
  return m_warnings;
}

bool CDicomStorageUser::setFiles(const QStringList& fileNames, QString& error)
{
  ENTER();

  m_items.clear();
  m_abstractSyntaxes.clear();
  m_transferSyntaxes.clear();
  m_sent.clear();
  m_warnings.clear();

  QString problem;
  foreach(const QString& fileName, fileNames) {
    CDicomStorageFile file;
    if(file.read(fileName, problem) == false) {
      problem = QString("%1: %2").arg(fileName, problem);
      break;
    }
    if(file.sopClassUID() == CDicomStorageFile::MediaStorageDirectory) {
      problem = QString("%1: a DICOMDIR is not sent").arg(fileName);
      break;
    }
    Item item;
    item.fileName = fileName;
    item.sopClassUID = file.sopClassUID();
    item.syntax = file.transferSyntax();
    item.convertible = file.isConvertible();
    m_items.append(item);

    // its presentation contexts, each once
    foreach(const QList<QByteArray>& proposal, file.proposals()) {
      bool known = false;
      for(int i=0; i < m_abstractSyntaxes.size() && known == false; i++)
        known = (m_abstractSyntaxes[i] == item.sopClassUID && m_transferSyntaxes[i] == proposal);
      if(known == false) {
        m_abstractSyntaxes.append(item.sopClassUID);
        m_transferSyntaxes.append(proposal);
      }
    }
  }
  if(problem.isEmpty() && m_items.isEmpty())
    problem = QString("there is no file to send");
  if(problem.isEmpty() && m_abstractSyntaxes.size() > DicomPdu::MaxContexts)
    problem = QString("the files need %1 presentation contexts, an association has at most %2: send them in several parts")
              .arg(m_abstractSyntaxes.size()).arg(DicomPdu::MaxContexts + 0);

  const bool result = problem.isEmpty();
  if(result == false) {
    error = problem;
    m_items.clear();
    m_abstractSyntaxes.clear();
    m_transferSyntaxes.clear();
  }

  RETURN(result);
  return result;
}

void CDicomStorageUser::addContexts(CDicomAssociation& association) const
{
  for(int i=0; i < m_abstractSyntaxes.size(); i++)
    association.addContext(m_abstractSyntaxes[i], m_transferSyntaxes[i]);
}

bool CDicomStorageUser::send(CDicomAssociation& association, QString& error)
{
  ENTER();
  bool result = false;

  m_sent.clear();
  m_warnings.clear();

  QString problem;
  if(association.isEstablished() == false)
    problem = QString("the association is not established");
  else if(m_items.isEmpty())
    problem = QString("there is no file to send");

  // every file needs a presentation context: no file is sent if one has none
  for(int i=0; i < m_items.size() && problem.isEmpty(); i++) {
    const Item& item = m_items[i];
    if(CDicomStorageFile::chooseContext(association, item.sopClassUID, item.syntax, item.convertible) != 0)
      continue;
    // why: the answer to the first context proposed for the SOP class
    quint8 answer = DicomPdu::PresentationContext::NoReason;
    bool accepted = false;
    bool first = true;
    foreach(const CDicomAssociation::Context& context, association.contexts()) {
      if(context.abstractSyntax == item.sopClassUID) {
        accepted = accepted || context.accepted;
        if(first)
          answer = context.result;
        first = false;
      }
    }
    if(accepted)
      problem = QString("the node does not accept the SOP class %1 in a transfer syntax %2 (%3) can be sent in")
                .arg(QString::fromLatin1(item.sopClassUID), item.fileName, item.syntax.name);
    else
      problem = QString("the node does not accept the SOP class %1 of %2 (%3)")
                .arg(QString::fromLatin1(item.sopClassUID), item.fileName, DicomPdu::PresentationContext::resultText(answer));
  }

  if(association.isEstablished() && problem.isEmpty()) {
    quint16 id = 0;
    foreach(const Item& item, m_items) {
      // (the file is read again: only what the contexts need was kept of it)
      CDicomStorageFile file;
      QString reason;
      if(file.read(item.fileName, reason) == false) {
        problem = QString("%1: %2").arg(item.fileName, reason);
        break;
      }
      const quint8 context = file.chooseContext(association);
      if(context == 0) {
        problem = QString("%1: the file has changed while the files were sent").arg(item.fileName);
        break;
      }

      id = static_cast<quint16>(id == 0xFFFF ? 1 : id + 1);
      CDicomMessage response;
      quint16 value = 0;
      if(association.sendCommand(CDicomMessage::storeRequest(context, id, file.sopClassUID(), file.sopInstanceUID())) == false) {
        problem = association.error();
      } else if(file.sendDataSet(association, association.context(context)->transferSyntax, reason) == false) {
        problem = QString("%1: %2").arg(item.fileName, reason);
      } else if(association.receive(response) == false) {
        problem = association.error();
      } else if(response.commandField() != DicomCommand::CStoreRSP ||
                response.number(DicomCommand::MessageIDBeingRespondedTo, value) == false || value != id) {
        problem = QString("the node answered the C-STORE request of %1 with another message (Command Field 0x%2)")
                  .arg(item.fileName).arg(response.commandField(), 4, 16, QChar('0'));
        association.abort();
      } else if(response.number(DicomCommand::Status, value) == false) {
        problem = QString("the response of the node to the C-STORE request of %1 has no status").arg(item.fileName);
        association.abort();
      } else if(value == DicomCommand::StatusSuccess) {
        m_sent.append(item.fileName);
      } else if(CDicomMessage::isStoreWarning(value)) {
        m_sent.append(item.fileName);
        m_warnings.append(QString("%1: %2").arg(item.fileName, CDicomMessage::storeStatusText(value)));
      } else {
        problem = QString("the node did not store %1: %2").arg(item.fileName, CDicomMessage::storeStatusText(value));
      }
      if(problem.isEmpty() == false)
        break;
    }
    // (what the node has stored stays there)
    if(problem.isEmpty() == false && m_items.size() > 1)
      problem += QString("; %1 of %2 files were stored before").arg(m_sent.size()).arg(m_items.size());
  }

  if(problem.isEmpty() == false) {
    if(association.isEstablished())
      association.release();
    error = problem;
  } else if(association.release() == false) {
    // (the node confirmed every file: only the end of the association failed)
    W("the association was not released: %s", qPrintable(association.error()));
    result = true;
  } else {
    result = true;
  }

  RETURN(result);
  return result;
}
