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
#include "CDicomSeriesWriter.h"
#include "CMedIOHeaderMapping.h"
#include "MedIOLimits.h"

#include <QDir>
#include <QFileInfo>

#include <rtdebug.h>

class CDicomFilePrivate
{
  public:
    CDicomFilePrivate() : writing(false), failed(false) { }

    QString seriesInstanceUID;   // the series chosen
    QString error;
    CDicomSeries series;

    // a new series
    bool writing;
    bool failed;                 // a write failed: the series is not completed
    CDicomSeriesWriter writer;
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

void CDicomFile::setCompression(Compression compression)
{
  m_pData->writer.setCompressed(compression == RLELossless);
}

CDicomFile::Compression CDicomFile::compression() const
{
  return m_pData->writer.isCompressed() ? RLELossless : NoCompression;
}

void CDicomFile::setSeriesInstanceUID(const QString& uid)
{
  m_pData->seriesInstanceUID = uid;
}

QString CDicomFile::seriesInstanceUID() const
{
  // the series read; otherwise the new series, while it is written and when it is finished
  if(m_pData->series.isEmpty() == false)
    return m_pData->series.seriesInstanceUID();
  const QString written = m_pData->writer.seriesInstanceUID();
  return written.isEmpty() ? m_pData->seriesInstanceUID : written;
}

bool CDicomFile::open(QIODevice::OpenModeFlag mode)
{
  ENTER();

  close();
  m_pData->error.clear();
  bool result = false;

  // The series is read from and written into its files by their names. The QFile of this
  // object, whose name is a directory or a file of the series, is not opened: only its
  // open state is set, unbuffered and after exists() has made its file engine, so that
  // its own read and write methods fail.
  if(mode == QIODevice::WriteOnly) {
    if(m_pData->writer.begin(fileName(), m_pData->error)) {
      exists();
      result = QIODevice::open(QIODevice::WriteOnly | QIODevice::Unbuffered);
      if(result) {
        m_pData->writing = true;
      } else {
        m_pData->writer.abort();
        m_pData->error = QString("cannot open the series");
      }
    }
  } else if(mode != QIODevice::ReadOnly) {
    m_pData->error = QString("DICOM series are opened for reading or as new series for writing");
  } else if(m_pData->series.load(fileName(), m_pData->seriesInstanceUID, m_pData->error)) {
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

  finish();

  LEAVE();
}

void CDicomFile::abort()
{
  ENTER();

  // A new series is not completed, also if all of its frames were written: nothing of it
  // is left, and an existing series or multi-frame image of its name stays as it is.
  // That is no error.
  if(m_pData->writing) {
    m_pData->writer.abort();
    m_pData->writing = false;
    m_pData->failed = false;
    m_pData->error = QString("writing the series was aborted");
  }
  finish();

  LEAVE();
}

bool CDicomFile::finish()
{
  ENTER();
  bool result = true;

  if(m_pData->writing) {
    // a new series is complete with its main header and all of its frames
    QString error = m_pData->error;
    if(m_pData->failed) {
      m_pData->writer.abort();
      result = false;
      if(error.isEmpty())
        error = QString("writing the series failed");
    } else {
      result = m_pData->writer.finish(error);
    }
    m_pData->error = result ? QString() : error;
    if(result == false)
      E("%s: %s", qPrintable(fileName()), qPrintable(m_pData->error));
    m_pData->writing = false;
    m_pData->failed = false;
    m_iErrStatus = result ? MERR_Ok : MERR_Unspecified;
  }

  m_pData->series.clear();
  // only the open state of the QFile is set (see open())
  if(isOpen())
    QIODevice::close();

  RETURN(result);
  return result;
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
  return m_pData->writing ? m_pData->writer.numFrames() : m_pData->series.numVolumes();
}

QStringList CDicomFile::seriesFileNames() const
{
  return m_pData->series.isEmpty() ? m_pData->writer.fileNames() : m_pData->series.fileNames();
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

bool CDicomFile::writeMainHeader(const CDicomMainHeader& mainHeader)
{
  ENTER();
  bool result = false;

  if(isOpen() == false || m_pData->writing == false) {
    E("the series %s is not open for writing", qPrintable(fileName()));
  } else {
    // the modality of the header is the one of the series (the writer takes it from the
    // elements of the source, where a header that was read has it as well)
    QJsonObject attributes = mainHeader.attributes();
    if(mainHeader.modality().isEmpty() == false) {
      QJsonObject section = attributes.value(QLatin1String(DicomSection)).toObject();
      section["Modality"] = mainHeader.modality();
      attributes[QLatin1String(DicomSection)] = section;
    }
    QString error;
    result = m_pData->writer.setSeries(qMax(mainHeader.numFrames(), 1), attributes, error);
    if(result == false) {
      m_pData->error = error;
      E("%s: %s", qPrintable(fileName()), qPrintable(error));
    }
  }

  m_iErrStatus = result ? MERR_Ok : MERR_Unspecified;
  RETURN(result);
  return result;
}

bool CDicomFile::writeMatrix(const QByteArray& data, const CDicomFrameHeader& frameHeader, short frame)
{
  ENTER();
  bool result = false;

  const CMedIOVolume::DataType type = frameHeader.dataType();
  const int nx = frameHeader.dimension(0), ny = frameHeader.dimension(1), nz = frameHeader.dimension(2);
  const qint64 bytes = static_cast<qint64>(nx) * ny * nz * CMedIOVolume::bytesPerVoxel(type);
  if(frame == -1)
    frame = frameHeader.frame() > 0 ? frameHeader.frame() : short(1);

  CMedIOVolume volume;
  if(isOpen() == false || m_pData->writing == false || m_pData->writer.hasSeries() == false) {
    E("the series %s is not open for writing, or its main header was not written", qPrintable(fileName()));
  } else if(m_pData->failed) {
    E("writing the series %s failed before", qPrintable(fileName()));
  } else if(type == CMedIOVolume::UnknownDataType || nx < 1 || ny < 1 || nz < 1 ||
            MedIOLimits::fitsByteArray(bytes) == false || data.size() != bytes ||
            volume.setData(nx, ny, nz, type, data) == false) {
    m_pData->error = QString("the matrix (%1 bytes) is no volume of %2 x %3 x %4 values").arg(data.size()).arg(nx).arg(ny).arg(nz);
    m_pData->failed = true;
    E("%s: %s", qPrintable(fileName()), qPrintable(m_pData->error));
  } else {
    for(int k=0; k < nz; k++)
      volume.setScaleFactor(k, frameHeader.scaleFactor(k));
    volume.setIntercept(frameHeader.intercept());
    double m[3][4];
    frameHeader.affine(m);
    volume.setAffine(m);
    volume.setFrameStart(frameHeader.frameStart());
    volume.setFrameDuration(frameHeader.frameDuration());

    QString error;
    result = m_pData->writer.writeVolume(frame, volume, frameHeader.attributes(), error);
    if(result == false) {
      // (a series with a frame that could not be written is not completed)
      m_pData->error = error;
      m_pData->failed = true;
      E("cannot write frame %d of the series %s: %s", frame, qPrintable(fileName()), qPrintable(error));
    }
  }

  m_iErrStatus = result ? MERR_Ok : MERR_Unspecified;
  RETURN(result);
  return result;
}
