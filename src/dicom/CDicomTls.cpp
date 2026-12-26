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


//! @file CDicomTls.cpp
//! @brief contains the implementation of the class CDicomTls

#include "CDicomTls.h"

#ifdef MEDIO_HAVE_NETWORK
#include "CDicomSocket.h"
#endif

#include <QFile>
#include <QStringList>

class CDicomTlsPrivate
{
  public:
    CDicomTlsPrivate() : verification(CDicomTls::AutoVerifyPeer) { }

    QString certificateFile;
    QString keyFile;
    QByteArray passphrase;
    QString authoritiesFile;
    CDicomTls::PeerVerification verification;
};

CDicomTls::CDicomTls()
  : m_pData(new CDicomTlsPrivate)
{
}

CDicomTls::CDicomTls(const CDicomTls& other)
  : m_pData(new CDicomTlsPrivate(*other.m_pData))
{
}

CDicomTls& CDicomTls::operator=(const CDicomTls& other)
{
  if(this != &other)
    *m_pData = *other.m_pData;
  return *this;
}

CDicomTls::~CDicomTls()
{
  delete m_pData;
}

bool CDicomTls::hasSupport()
{
#ifdef MEDIO_HAVE_NETWORK
  return DicomSocket::hasTls();
#else
  return false;
#endif
}

void CDicomTls::setCertificate(const QString& certificateFile, const QString& keyFile, const QByteArray& passphrase)
{
  m_pData->certificateFile = certificateFile;
  m_pData->keyFile = keyFile;
  m_pData->passphrase = passphrase;
}

QString CDicomTls::certificateFile() const
{
  return m_pData->certificateFile;
}

QString CDicomTls::keyFile() const
{
  return m_pData->keyFile;
}

QByteArray CDicomTls::keyPassphrase() const
{
  return m_pData->passphrase;
}

bool CDicomTls::hasCertificate() const
{
  return m_pData->certificateFile.isEmpty() == false || m_pData->keyFile.isEmpty() == false;
}

void CDicomTls::setAuthoritiesFile(const QString& fileName)
{
  m_pData->authoritiesFile = fileName;
}

QString CDicomTls::authoritiesFile() const
{
  return m_pData->authoritiesFile;
}

void CDicomTls::setPeerVerification(PeerVerification verification)
{
  m_pData->verification = verification;
}

CDicomTls::PeerVerification CDicomTls::peerVerification() const
{
  return m_pData->verification;
}

bool CDicomTls::isValid(QString* error) const
{
  QString problem;
  if(m_pData->certificateFile.isEmpty() != m_pData->keyFile.isEmpty()) {
    problem = m_pData->keyFile.isEmpty() ? QString("the certificate %1 needs its private key").arg(m_pData->certificateFile)
                                         : QString("the private key %1 needs its certificate").arg(m_pData->keyFile);
  } else {
    // (the files are there; what they hold is checked where TLS is)
    QStringList files;
    files << m_pData->certificateFile << m_pData->keyFile << m_pData->authoritiesFile;
    foreach(const QString& fileName, files) {
      if(problem.isEmpty() && fileName.isEmpty() == false && QFile(fileName).open(QIODevice::ReadOnly) == false)
        problem = QString("the file %1 cannot be read").arg(fileName);
    }
#ifdef MEDIO_HAVE_NETWORK
    if(problem.isEmpty() && DicomSocket::hasTls())
      DicomSocket::checkTls(*this, problem);
#endif
  }

  if(problem.isEmpty())
    return true;
  if(error != NULL)
    *error = problem;
  return false;
}
