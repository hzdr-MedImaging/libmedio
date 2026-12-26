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


//! @file CDicomNode.cpp
//! @brief contains the implementation of the class CDicomNode

#include "CDicomNode.h"
#include "CDicomAssociation.h"

const quint16 CDicomNode::DefaultPort;
const quint16 CDicomNode::DefaultTlsPort;

class CDicomNodePrivate
{
  public:
    CDicomNodePrivate() : port(CDicomNode::DefaultPort), tls(false) { }

    QString aeTitle;
    QString host;
    quint16 port;
    bool tls;
};

CDicomNode::CDicomNode()
  : m_pData(new CDicomNodePrivate)
{
}

CDicomNode::CDicomNode(const QString& aeTitle, const QString& host, quint16 port)
  : m_pData(new CDicomNodePrivate)
{
  setAETitle(aeTitle);
  setHost(host);
  setPort(port);
}

CDicomNode::CDicomNode(const CDicomNode& other)
  : m_pData(new CDicomNodePrivate(*other.m_pData))
{
}

CDicomNode& CDicomNode::operator=(const CDicomNode& other)
{
  if(this != &other)
    *m_pData = *other.m_pData;
  return *this;
}

CDicomNode::~CDicomNode()
{
  delete m_pData;
}

QString CDicomNode::aeTitle() const
{
  return m_pData->aeTitle;
}

void CDicomNode::setAETitle(const QString& aeTitle)
{
  // (spaces at the ends of an AE title are no part of it; other white space is not
  // valid and stays, so that isValid() tells)
  int start = 0;
  int end = aeTitle.size();
  while(end > 0 && aeTitle[end - 1] == QChar(' '))
    end--;
  while(start < end && aeTitle[start] == QChar(' '))
    start++;
  m_pData->aeTitle = aeTitle.mid(start, end - start);
}

QString CDicomNode::host() const
{
  return m_pData->host;
}

void CDicomNode::setHost(const QString& host)
{
  m_pData->host = host.trimmed();
}

quint16 CDicomNode::port() const
{
  return m_pData->port;
}

void CDicomNode::setPort(quint16 port)
{
  m_pData->port = port;
}

bool CDicomNode::usesTls() const
{
  return m_pData->tls;
}

void CDicomNode::setTls(bool tls)
{
  m_pData->tls = tls;
}

bool CDicomNode::isValid(QString* error) const
{
  QString problem;
  if(isValidAETitle(m_pData->aeTitle, &problem))
    problem = QString();
  else
    problem = QString("'%1' cannot be an AE title: %2").arg(m_pData->aeTitle, problem);

  if(problem.isEmpty() && m_pData->host.isEmpty())
    problem = QString("the node has no host");
  if(problem.isEmpty() && m_pData->port == 0)
    problem = QString("the node has no port");

  if(problem.isEmpty())
    return true;
  if(error != NULL)
    *error = problem;
  return false;
}

bool CDicomNode::isValidAETitle(const QString& aeTitle, QString* error)
{
  return CDicomAssociation::isValidAETitle(aeTitle, error);
}

QString CDicomNode::toString() const
{
  const QString host = m_pData->host.contains(QChar(':')) ? QString("[%1]").arg(m_pData->host) : m_pData->host;
  return QString("%1%2@%3:%4").arg(m_pData->tls ? "dicoms://" : "", m_pData->aeTitle, host).arg(m_pData->port);
}

CDicomNode CDicomNode::fromString(const QString& location, bool* ok)
{
  CDicomNode node;
  bool valid = false;

  // the scheme of a location, which tells whether the node speaks TLS
  QString text = location;
  if(text.startsWith(QLatin1String("dicoms://"), Qt::CaseInsensitive)) {
    text = text.mid(9);
    node.setTls(true);
    node.setPort(DefaultTlsPort);
  } else if(text.startsWith(QLatin1String("dicom://"), Qt::CaseInsensitive)) {
    text = text.mid(8);
  }

  // the host is behind the last '@' (which no host has); a text with another scheme
  // is no node
  const int at = text.lastIndexOf(QChar('@'));
  if(at > 0 && at < text.size() - 1 && text.contains(QLatin1String("://")) == false) {
    QString host = text.mid(at + 1).trimmed();
    QString port;
    if(host.startsWith(QChar('['))) {
      // an IPv6 address in brackets
      const int end = host.indexOf(QChar(']'));
      if(end > 1 && (end == host.size() - 1 || host[end + 1] == QChar(':'))) {
        port = host.mid(end + 2);
        valid = (end == host.size() - 1 || port.isEmpty() == false);
        host = host.mid(1, end - 1);
      }
    } else if(host.count(QChar(':')) == 1) {
      port = host.section(QChar(':'), 1);
      host = host.section(QChar(':'), 0, 0);
      valid = (host.isEmpty() == false && port.isEmpty() == false);
    } else {
      // a name or an IPv4 address, or an IPv6 address without port
      valid = true;
    }

    if(valid && port.isEmpty() == false) {
      bool isNumber = false;
      const uint number = port.toUInt(&isNumber);
      valid = isNumber && number >= 1 && number <= 65535;
      if(valid)
        node.setPort(static_cast<quint16>(number));
    }
    if(valid) {
      node.setAETitle(text.left(at));
      node.setHost(host);
      valid = node.isValid();
    }
  }

  if(valid == false)
    node = CDicomNode();
  if(ok != NULL)
    *ok = valid;
  return node;
}
