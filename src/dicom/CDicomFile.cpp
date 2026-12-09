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


//! @file CDicomFile.cpp
//! @brief contains the implementation of the class CDicomFile

#include "CDicomFile.h"
#include "CDicomFrameHeader.h"
#include "CDicomInstance.h"
#include "CDicomMainHeader.h"
#include "CDicomSeries.h"
#include "CMedIOHeaderMapping.h"

#include <QDir>
#include <QFileInfo>

#include <rtdebug.h>

class CDicomFilePrivate
{
  public:
    QString seriesInstanceUID;   // the series chosen
    QString error;
    CDicomSeries series;
};

namespace {

// a DICOM file, or a directory with one
bool holdsDicom(const QString& fileName, bool prefixOnly)
{
  const QFileInfo info(fileName);
  bool prefix = false;

  if(info.isFile())
    return CDicomInstance::isDicomFile(fileName, &prefix) && (prefix || prefixOnly == false);

  if(info.isDir()) {
    foreach(const QFileInfo& file, QDir(fileName).entryInfoList(QDir::Files, QDir::Name)) {
      if(CDicomInstance::isDicomFile(file.filePath(), &prefix) && (prefix || prefixOnly == false))
        return true;
    }
  }
  return false;
}

} // namespace

CDicomFile::CDicomFile(const QString& fileName)
  : CMedIOData(fileName), m_pData(new CDicomFilePrivate())
{
}

CDicomFile::~CDicomFile()
{
  close();
  delete m_pData;
}

bool CDicomFile::isOfType(const QString& fileName)
{
  ENTER();

  const bool result = holdsDicom(fileName, false);

  RETURN(result);
  return result;
}

bool CDicomFile::hasDicomPrefix(const QString& fileName)
{
  ENTER();

  const bool result = holdsDicom(fileName, true);

  RETURN(result);
  return result;
}

CMedIOData* CDicomFile::createFromFile(const QString& fileName)
{
  ENTER();

  CMedIOData* result = isOfType(fileName) ? new CDicomFile(fileName) : NULL;

  RETURN(result);
  return result;
}

QList<CDicomFile::Series> CDicomFile::seriesOf(const QString& fileName)
{
  ENTER();

  QList<Series> result;
  QList<CDicomSeries::Info> found;
  QString error;
  if(CDicomSeries::list(fileName, found, error)) {
    foreach(const CDicomSeries::Info& info, found) {
      Series series;
      series.instanceUID = info.instanceUID;
      series.modality = info.modality;
      series.description = info.description;
      series.number = info.number;
      series.images = info.images;
      result.append(series);
    }
  }

  LEAVE();
  return result;
}

void CDicomFile::setSeriesInstanceUID(const QString& uid)
{
  m_pData->seriesInstanceUID = uid;
}

QString CDicomFile::seriesInstanceUID() const
{
  return m_pData->series.isEmpty() ? m_pData->seriesInstanceUID : m_pData->series.seriesInstanceUID();
}

bool CDicomFile::open(QIODevice::OpenModeFlag mode)
{
  ENTER();

  close();
  m_pData->error.clear();
  bool result = false;

  if(mode != QIODevice::ReadOnly) {
    m_pData->error = QString("DICOM series can only be read");
  } else if(m_pData->series.load(fileName(), m_pData->seriesInstanceUID, m_pData->error)) {
    // The series is read from its files by their names. The QFile of this object, whose
    // name can be a directory, is not opened: only its open state is set, unbuffered and
    // after exists() has made its file engine, so that its own read methods fail.
    exists();
    result = QIODevice::open(QIODevice::ReadOnly | QIODevice::Unbuffered);
    if(result == false) {
      m_pData->series.clear();
      m_pData->error = QString("cannot open the series");
    }
  }

  m_iErrStatus = result ? MERR_Ok : MERR_Unspecified;
  if(result == false)
    E("%s: %s", qPrintable(fileName()), qPrintable(m_pData->error));

  RETURN(result);
  return result;
}

void CDicomFile::close()
{
  ENTER();

  m_pData->series.clear();
  // only the open state of the QFile is set (see open())
  if(isOpen())
    QIODevice::close();

  LEAVE();
}

CMedIOData::Format CDicomFile::dataFormat() const
{
  return CMedIOData::DICOM;
}

QString CDicomFile::openError() const
{
  return m_pData->error;
}

int CDicomFile::numFrames() const
{
  return m_pData->series.numVolumes();
}

QStringList CDicomFile::seriesFileNames() const
{
  return m_pData->series.fileNames();
}

bool CDicomFile::readMainHeader(CDicomMainHeader*& mainHeader)
{
  ENTER();
  mainHeader = NULL;

  if(isOpen() == false || m_pData->series.isEmpty()) {
    E("the series %s is not open for reading", qPrintable(fileName()));
    m_iErrStatus = MERR_Unspecified;
    RETURN(false);
    return false;
  }

  mainHeader = new CDicomMainHeader(this);
  mainHeader->setNumFrames(m_pData->series.numVolumes());
  mainHeader->setNumSlices(m_pData->series.dimension(2));
  mainHeader->setModality(m_pData->series.modality());
  mainHeader->setSopClassUID(m_pData->series.sopClassUID());
  MedIOHeaderMapping::transfer(m_pData->series.attributes(), *mainHeader);

  m_iErrStatus = MERR_Ok;
  RETURN(true);
  return true;
}

bool CDicomFile::readSubHeader(CDicomFrameHeader*& frameHeader, short frame)
{
  ENTER();
  frameHeader = NULL;

  const int index = (frame == -1) ? 0 : frame - 1;
  if(isOpen() == false || index < 0 || index >= m_pData->series.numVolumes()) {
    E("no frame %d in the series %s", frame, qPrintable(fileName()));
    m_iErrStatus = MERR_Unspecified;
    RETURN(false);
    return false;
  }

  const CDicomSeries::Volume& volume = m_pData->series.volume(index);
  frameHeader = new CDicomFrameHeader(this, static_cast<short>(index + 1));
  frameHeader->setDimensions(m_pData->series.dimension(0), m_pData->series.dimension(1), m_pData->series.dimension(2));
  frameHeader->setDataType(volume.dataType);
  for(int k=0; k < volume.scaleFactors.size(); k++)
    frameHeader->setScaleFactor(k, volume.scaleFactors[k]);
  frameHeader->setIntercept(volume.intercept);
  frameHeader->setAffine(volume.affine);
  frameHeader->setTiming(volume.start, volume.duration);
  MedIOHeaderMapping::transfer(volume.attributes, *frameHeader);

  m_iErrStatus = MERR_Ok;
  RETURN(true);
  return true;
}

bool CDicomFile::readMatrix(QByteArray*& data, CDicomFrameHeader*& frameHeader, short frame)
{
  ENTER();
  data = NULL;

  bool result = readSubHeader(frameHeader, frame);
  if(result) {
    QString error;
    data = new QByteArray();
    result = m_pData->series.readVolume(frameHeader->frame() - 1, *data, error);
    if(result == false) {
      E("cannot read frame %d of the series %s: %s", frame, qPrintable(fileName()), qPrintable(error));
      delete data;
      delete frameHeader;
      data = NULL;
      frameHeader = NULL;
    }
  }

  m_iErrStatus = result ? MERR_Ok : MERR_Unspecified;
  RETURN(result);
  return result;
}
