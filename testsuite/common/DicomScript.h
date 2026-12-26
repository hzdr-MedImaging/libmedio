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


//! @file DicomScript.h
//! @brief the peer of an association as a script, for the tests of the DICOM network
//!        protocol that need no network

#ifndef DICOMSCRIPT_H
#define DICOMSCRIPT_H

#include <QtTest>

#include <cstring>

#include <QByteArray>
#include <QIODevice>
#include <QList>
#include <QStringList>

#include "CDicomPdu.h"

//---------------------------------------------------------------------------------------------
// The peer of an association without a network: a device that gives the PDUs of the
// peer of a script and checks what the association writes. The bytes "arrive" in chunks,
// each when the device is waited for, as the segments of a connection do. The tests
// of a requestor script the acceptor (acceptor(), requestor()), those of an acceptor
// the requestor (incoming(), outgoing()): the same, by other names.
class ScriptedDevice : public QIODevice
{
  public:
    //! what the device does when the requestor waits and the script has nothing for it
    enum End { Lost,      //!< the wait fails at once, as for a connection that is gone
               Silent     //!< the wait takes its time and fails: no answer
             };

    ScriptedDevice() : m_step(0), m_released(0), m_chunk(1 << 30), m_end(Lost), m_wasClosed(false), m_rest(false)
    {
      open(QIODevice::ReadWrite | QIODevice::Unbuffered);
    }

    //! the next PDU of the acceptor
    void acceptor(const QByteArray& pdu) { m_steps.append(Step(false, true, pdu)); }
    //! the next PDU of the requestor, which has to be this one
    void requestor(const QByteArray& pdu) { m_steps.append(Step(true, true, pdu)); }
    //! the next PDU of the requestor, whatever it is: see captured()
    void requestorAny() { m_steps.append(Step(true, false, QByteArray())); }

    //! all PDUs the requestor writes behind the script are taken as they are: see captured()
    void requestorRest() { m_rest = true; }

    //! the same for the tests of an acceptor: what the peer sends, what has to be answered
    void incoming(const QByteArray& pdu) { acceptor(pdu); }
    void outgoing(const QByteArray& pdu) { requestor(pdu); }
    void outgoingAny() { requestorAny(); }

    void setChunkSize(int bytes) { m_chunk = bytes; }
    void setEnd(End end) { m_end = end; }

    //! the PDUs of the steps requestorAny()
    QList<QByteArray> captured() const { return m_captured; }
    //! what was written that the script does not have
    QStringList problems() const { return m_problems; }
    //! true if all steps were done and all bytes of the acceptor were read
    bool isFinished() const { return m_step == m_steps.size() && m_stream.isEmpty() && m_written.isEmpty(); }
    bool wasClosed() const { return m_wasClosed; }

    bool isSequential() const { return true; }
    qint64 bytesAvailable() const { return m_released; }
    qint64 bytesToWrite() const { return 0; }

    bool waitForReadyRead(int msecs)
    {
      advance();
      if(m_released < m_stream.size()) {
        m_released = qMin(m_stream.size(), m_released + m_chunk);
        return true;
      }
      if(m_end == Silent)
        QTest::qSleep(msecs);
      return false;
    }

    void close()
    {
      m_wasClosed = true;
      QIODevice::close();
    }

  protected:
    qint64 readData(char* data, qint64 maxSize)
    {
      const int count = static_cast<int>(qMin<qint64>(maxSize, m_released));
      memcpy(data, m_stream.constData(), count);
      m_stream.remove(0, count);
      m_released -= count;
      return count;
    }

    qint64 writeData(const char* data, qint64 size)
    {
      m_written.append(data, static_cast<int>(size));
      // the PDUs written so far
      for(;;) {
        quint8 type = 0;
        quint32 length = 0;
        if(DicomPdu::decodeHeader(m_written, type, length) == false ||
           m_written.size() - DicomPdu::HeaderSize < static_cast<int>(length))
          break;
        const QByteArray pdu = m_written.left(DicomPdu::HeaderSize + static_cast<int>(length));
        m_written.remove(0, pdu.size());

        advance();
        if(m_step >= m_steps.size() && m_rest) {
          m_captured.append(pdu);
        } else if(m_step >= m_steps.size() || m_steps[m_step].fromRequestor == false) {
          m_problems.append(QString("unexpected %1: %2").arg(DicomPdu::typeName(type), QString(pdu.toHex())));
        } else {
          if(m_steps[m_step].compare == false)
            m_captured.append(pdu);
          else if(pdu != m_steps[m_step].pdu)
            m_problems.append(QString("step %1: %2 instead of %3").arg(m_step).arg(QString(pdu.toHex()),
                                                                              QString(m_steps[m_step].pdu.toHex())));
          m_step++;
        }
      }
      return size;
    }

  private:
    struct Step {
      Step(bool r, bool c, const QByteArray& p) : fromRequestor(r), compare(c), pdu(p) { }
      bool fromRequestor;
      bool compare;
      QByteArray pdu;
    };

    // the PDUs of the acceptor up to the next one of the requestor are on their way
    void advance()
    {
      while(m_step < m_steps.size() && m_steps[m_step].fromRequestor == false) {
        m_stream.append(m_steps[m_step].pdu);
        m_step++;
      }
    }

    QList<Step> m_steps;
    int m_step;
    QByteArray m_stream;     // bytes of the acceptor that are not read yet
    int m_released;          // ... of which this many have arrived
    QByteArray m_written;    // bytes of the requestor that are no whole PDU yet
    int m_chunk;
    End m_end;
    bool m_wasClosed;
    bool m_rest;
    QList<QByteArray> m_captured;
    QStringList m_problems;
};



#endif // DICOMSCRIPT_H
