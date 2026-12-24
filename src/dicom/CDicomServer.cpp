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


//! @file CDicomServer.cpp
//! @brief contains the implementation of the class CDicomServer

#include "CDicomServer.h"
#include "CDicomNode.h"
#include "CDicomStorageProvider.h"

#include <QDir>

#ifdef MEDIO_HAVE_NETWORK
#include <QHostAddress>
#include <QScopedPointer>
#include <QTcpServer>
#include <QTcpSocket>

#include "CDicomSocket.h"
#endif

#include <rtdebug.h>

const quint16 CDicomServer::DefaultPort;
const int CDicomServer::DefaultTimeout;

class CDicomServerPrivate
{
  public:
    CDicomServerPrivate() : timeout(CDicomServer::DefaultTimeout), calledRequired(false), encrypted(false) { }

    QString aeTitle;
    QString directory;
    int timeout;
    bool calledRequired;
    QStringList callers;
    QString error;
    QString callingAETitle;
    QStringList files;
    QStringList series;
    bool encrypted;
    CDicomTls tls;
#ifdef MEDIO_HAVE_NETWORK
    DicomSocket::Server server;
#endif
};

CDicomServer::CDicomServer(const QString& aeTitle)
  : m_pData(new CDicomServerPrivate)
{
  setAETitle(aeTitle);
}

CDicomServer::~CDicomServer()
{
  close();
  delete m_pData;
}

bool CDicomServer::hasSupport()
{
#ifdef MEDIO_HAVE_NETWORK
  return true;
#else
  return false;
#endif
}

QString CDicomServer::aeTitle() const
{
  return m_pData->aeTitle;
}

void CDicomServer::setAETitle(const QString& aeTitle)
{
  // (as CDicomNode keeps an AE title)
  m_pData->aeTitle = CDicomNode(aeTitle, QString()).aeTitle();
}

QString CDicomServer::directory() const
{
  return m_pData->directory;
}

void CDicomServer::setDirectory(const QString& directory)
{
  m_pData->directory = directory;
}

int CDicomServer::timeout() const
{
  return m_pData->timeout;
}

void CDicomServer::setTimeout(int msecs)
{
  m_pData->timeout = msecs > 0 ? msecs : DefaultTimeout;
}

bool CDicomServer::isCalledAETitleRequired() const
{
  return m_pData->calledRequired;
}

void CDicomServer::setCalledAETitleRequired(bool required)
{
  m_pData->calledRequired = required;
}

QStringList CDicomServer::callers() const
{
  return m_pData->callers;
}

void CDicomServer::setCallers(const QStringList& aeTitles)
{
  m_pData->callers.clear();
  foreach(const QString& title, aeTitles)
    m_pData->callers.append(CDicomNode(title, QString()).aeTitle());
}

bool CDicomServer::isEncrypted() const
{
  return m_pData->encrypted;
}

void CDicomServer::setEncrypted(bool encrypted)
{
  m_pData->encrypted = encrypted;
}

CDicomTls CDicomServer::tls() const
{
  return m_pData->tls;
}

void CDicomServer::setTls(const CDicomTls& tls)
{
  m_pData->tls = tls;
}

QString CDicomServer::callingAETitle() const
{
  return m_pData->callingAETitle;
}

QStringList CDicomServer::receivedFiles() const
{
  return m_pData->files;
}

QStringList CDicomServer::receivedSeries() const
{
  return m_pData->series;
}

QString CDicomServer::error() const
{
  return m_pData->error;
}

bool CDicomServer::listen(quint16 port, const QString& address)
{
  ENTER();
  bool result = false;

  m_pData->error = QString();
  QString problem;
  if(CDicomNode::isValidAETitle(m_pData->aeTitle, &problem) == false) {
    m_pData->error = QString("'%1' cannot be the AE title of the server: %2").arg(m_pData->aeTitle, problem);
  } else {
    foreach(const QString& title, m_pData->callers) {
      if(m_pData->error.isEmpty() && CDicomNode::isValidAETitle(title, &problem) == false)
        m_pData->error = QString("'%1' cannot be the AE title of a node: %2").arg(title, problem);
    }
  }
  if(m_pData->error.isEmpty() && m_pData->directory.isEmpty() == false && QDir().mkpath(m_pData->directory) == false)
    m_pData->error = QString("the directory %1 cannot be created").arg(m_pData->directory);

  if(m_pData->error.isEmpty()) {
#ifdef MEDIO_HAVE_NETWORK
    QHostAddress host(QHostAddress::Any);
    if(m_pData->server.isListening()) {
      m_pData->error = QString("the server listens already, at the port %1").arg(m_pData->server.serverPort());
    } else if(address.trimmed().isEmpty() == false && host.setAddress(address.trimmed()) == false) {
      m_pData->error = QString("'%1' is no address to listen at").arg(address);
    } else if(m_pData->encrypted && m_pData->server.setEncryption(m_pData->tls, problem) == false) {
      m_pData->error = problem;
    } else if(m_pData->server.listen(host, port) == false) {
      m_pData->error = QString("cannot listen at the port %1: %2").arg(port).arg(m_pData->server.errorString());
    } else {
      if(m_pData->encrypted == false)
        m_pData->server.clearEncryption();
      result = true;
    }
#else
    Q_UNUSED(port);
    Q_UNUSED(address);
    m_pData->error = QString("this build of libmedio has no network support");
#endif
  }

  RETURN(result);
  return result;
}

bool CDicomServer::isListening() const
{
#ifdef MEDIO_HAVE_NETWORK
  return m_pData->server.isListening();
#else
  return false;
#endif
}

quint16 CDicomServer::port() const
{
#ifdef MEDIO_HAVE_NETWORK
  return m_pData->server.isListening() ? m_pData->server.serverPort() : 0;
#else
  return 0;
#endif
}

void CDicomServer::close()
{
#ifdef MEDIO_HAVE_NETWORK
  m_pData->server.close();
#endif
}

bool CDicomServer::waitForAssociation(int msecs)
{
#ifdef MEDIO_HAVE_NETWORK
  if(m_pData->server.isListening() == false)
    return false;
  return m_pData->server.hasPendingConnections() || m_pData->server.waitForNewConnection(msecs);
#else
  Q_UNUSED(msecs);
  return false;
#endif
}

bool CDicomServer::serve()
{
  ENTER();
  bool result = false;

  m_pData->error = QString();
  m_pData->callingAETitle = QString();
  m_pData->files.clear();
  m_pData->series.clear();

#ifdef MEDIO_HAVE_NETWORK
  if(m_pData->server.isListening() == false) {
    m_pData->error = QString("the server does not listen");
  } else if(m_pData->server.hasPendingConnections() == false && m_pData->server.waitForNewConnection(-1) == false) {
    m_pData->error = QString("no node has connected: %1").arg(m_pData->server.errorString());
  } else {
    QString problem;
    QScopedPointer<QTcpSocket> socket(m_pData->server.next(m_pData->timeout, problem));
    if(socket.isNull()) {
      m_pData->error = problem;
    } else {

      QList<QByteArray> callers;
      foreach(const QString& title, m_pData->callers)
        callers.append(title.toLatin1());
      CDicomStorageProvider provider;
      provider.setAETitle(m_pData->aeTitle.toLatin1());
      provider.setCalledAETitleRequired(m_pData->calledRequired);
      provider.setCallers(callers);
      provider.setDirectory(m_pData->directory);
      provider.setTimeout(m_pData->timeout);
      result = provider.serve(socket.data());

      m_pData->callingAETitle = QString::fromLatin1(provider.callingAETitle());
      foreach(const CDicomStorageProvider::Stored& stored, provider.stored()) {
        m_pData->files.append(stored.fileName);
        if(m_pData->series.contains(stored.seriesDirectory) == false)
          m_pData->series.append(stored.seriesDirectory);
      }
      if(result == false)
        m_pData->error = provider.error();
      socket->abort();
    }
  }
#else
  m_pData->error = QString("this build of libmedio has no network support");
#endif

  RETURN(result);
  return result;
}
