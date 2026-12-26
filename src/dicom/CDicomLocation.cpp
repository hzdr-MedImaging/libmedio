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


//! @file CDicomLocation.cpp
//! @brief contains the implementation of the class CDicomLocation

#include "CDicomLocation.h"
#include "CDicomStorageProvider.h"

#include <QStringList>

class CDicomLocationPrivate
{
  public:
    CDicomNode node;
    QStringList uids;    // of the study, the series and the instance, as far as given
    QString error;
};

namespace {

const char* const Form = "dicom://<AE title>@<host>[:<port>][/<study UID>[/<series UID>[/<instance UID>]]]";

} // namespace

CDicomLocation::CDicomLocation()
  : m_pData(new CDicomLocationPrivate)
{
  m_pData->error = QString("no location is given");
}

CDicomLocation::CDicomLocation(const QString& text)
  : m_pData(new CDicomLocationPrivate)
{
  // the node ends at the first '/' behind its host, which is behind the last '@'
  const QString location = text.trimmed();
  const int scheme = location.indexOf(QLatin1String("://"));
  const int at = location.lastIndexOf(QChar('@'));
  const int slash = (at < 0) ? -1 : location.indexOf(QChar('/'), at);

  bool ok = false;
  if(isLocation(location) && at > scheme + 2)
    m_pData->node = CDicomNode::fromString(slash < 0 ? location : location.left(slash), &ok);
  if(ok == false) {
    m_pData->node = CDicomNode();
    m_pData->error = QString("'%1' is no location of a DICOM node: give it as %2").arg(text, QLatin1String(Form));
    return;
  }

  QStringList parts = (slash < 0) ? QStringList() : location.mid(slash + 1).split(QChar('/'));
  // (a '/' at the end is no part)
  if(parts.isEmpty() == false && parts.last().isEmpty())
    parts.removeLast();
  static const char* const names[] = { "Study Instance UID", "Series Instance UID", "SOP Instance UID" };
  if(parts.size() > 3) {
    m_pData->error = QString("'%1' names more than a study, a series and an instance").arg(text);
  } else {
    for(int i=0; i < parts.size() && m_pData->error.isEmpty(); i++) {
      if(CDicomStorageProvider::isValidUID(parts[i].toLatin1()) == false || parts[i].toLatin1() != parts[i].toUtf8())
        m_pData->error = QString("'%1' is no %2").arg(parts[i], QLatin1String(names[i]));
    }
  }
  if(m_pData->error.isEmpty())
    m_pData->uids = parts;
  else
    m_pData->node = CDicomNode();
}

CDicomLocation::CDicomLocation(const CDicomLocation& other)
  : m_pData(new CDicomLocationPrivate(*other.m_pData))
{
}

CDicomLocation& CDicomLocation::operator=(const CDicomLocation& other)
{
  if(this != &other)
    *m_pData = *other.m_pData;
  return *this;
}

CDicomLocation::~CDicomLocation()
{
  delete m_pData;
}

bool CDicomLocation::isLocation(const QString& text)
{
  const QString location = text.trimmed();
  return location.startsWith(QLatin1String("dicom://"), Qt::CaseInsensitive) ||
         location.startsWith(QLatin1String("dicoms://"), Qt::CaseInsensitive);
}

bool CDicomLocation::isValid() const
{
  return m_pData->error.isEmpty();
}

QString CDicomLocation::error() const
{
  return m_pData->error;
}

CDicomNode CDicomLocation::node() const
{
  return m_pData->node;
}

QString CDicomLocation::studyInstanceUID() const
{
  return m_pData->uids.value(0);
}

QString CDicomLocation::seriesInstanceUID() const
{
  return m_pData->uids.value(1);
}

QString CDicomLocation::sopInstanceUID() const
{
  return m_pData->uids.value(2);
}

bool CDicomLocation::hasStudy() const
{
  return m_pData->uids.isEmpty() == false;
}

QJsonObject CDicomLocation::match() const
{
  static const char* const keywords[] = { "StudyInstanceUID", "SeriesInstanceUID", "SOPInstanceUID" };
  QJsonObject match;
  for(int i=0; i < m_pData->uids.size() && i < 3; i++)
    match[QLatin1String(keywords[i])] = m_pData->uids[i];
  return match;
}

QString CDicomLocation::toString() const
{
  if(isValid() == false)
    return QString();
  // (the text of a node with TLS has its scheme)
  QString text = m_pData->node.usesTls() ? m_pData->node.toString() : QString("dicom://") + m_pData->node.toString();
  foreach(const QString& uid, m_pData->uids)
    text += QChar('/') + uid;
  return text;
}
