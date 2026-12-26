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


//! @file DicomPeer.h
//! @brief the acceptor of an association for the tests of the DICOM network protocol

#ifndef DICOMPEER_H
#define DICOMPEER_H

#ifdef MEDIO_HAVE_NETWORK

#include <QByteArray>
#include <QList>
#include <QSemaphore>
#include <QStringList>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>

#include "CDicomPdu.h"

//---------------------------------------------------------------------------------------------
// The acceptor of an association at a port of the loopback interface, in a thread: it
// reads the PDUs of the requestor and answers with those of a script.
class Peer : public QThread
{
  public:
    Peer() : m_port(0), m_closeAtOnce(false), m_chunk(1 << 20) { }
    ~Peer() { wait(); }

    //! the next PDU is one of the requestor, of this type
    void expect(DicomPdu::Type type) { m_steps.append(Step(true, type, QByteArray())); }
    //! the next PDU is this one of the acceptor
    void answer(const QByteArray& pdu) { m_steps.append(Step(false, DicomPdu::Abort, pdu)); }
    //! go on when something else has happened: when the semaphore can be acquired
    void waitFor(QSemaphore* semaphore)
    {
      Step step(false, DicomPdu::Abort, QByteArray());
      step.semaphore = semaphore;
      m_steps.append(step);
    }
    //! close the connection as soon as it is made
    void closeAtOnce() { m_closeAtOnce = true; }
    //! send the answers in pieces of this size
    void setChunkSize(int bytes) { m_chunk = bytes; }

    //! start to listen; returns the port, 0 if that failed
    quint16 listen()
    {
      start();
      m_ready.acquire();
      return m_port;
    }

    //! the PDUs read, those behind the script included (after the thread has ended)
    QList<QByteArray> received() const { return m_received; }
    QStringList problems() const { return m_problems; }

  protected:
    void run()
    {
      QTcpServer server;
      if(server.listen(QHostAddress::LocalHost, 0) == false) {
        m_problems.append(QString("cannot listen: %1").arg(server.errorString()));
        m_ready.release();
        return;
      }
      m_port = server.serverPort();
      m_ready.release();

      if(server.waitForNewConnection(20000) == false) {
        m_problems.append("no connection was made");
        return;
      }
      QTcpSocket* socket = server.nextPendingConnection();
      if(m_closeAtOnce) {
        socket->close();
        return;
      }

      foreach(const Step& step, m_steps) {
        if(step.semaphore != NULL) {
          if(step.semaphore->tryAcquire(1, 60000) == false) {
            m_problems.append("what the script waits for did not happen");
            break;
          }
        } else if(step.fromRequestor) {
          QByteArray pdu;
          if(readPdu(socket, pdu, 20000) == false) {
            m_problems.append(QString("no %1 was read").arg(DicomPdu::typeName(step.type)));
            break;
          }
          m_received.append(pdu);
          if(static_cast<quint8>(pdu[0]) != step.type) {
            m_problems.append(QString("%1 instead of %2").arg(DicomPdu::typeName(static_cast<quint8>(pdu[0])),
                                                             DicomPdu::typeName(step.type)));
            break;
          }
        } else {
          for(int pos=0; pos < step.pdu.size(); pos += m_chunk) {
            socket->write(step.pdu.mid(pos, m_chunk));
            socket->waitForBytesWritten(20000);
            if(m_chunk < step.pdu.size())
              msleep(1);
          }
        }
      }

      // what the requestor sends until it closes the connection
      QByteArray pdu;
      while(readPdu(socket, pdu, 20000))
        m_received.append(pdu);
      socket->close();
    }

  private:
    struct Step {
      Step(bool r, DicomPdu::Type t, const QByteArray& p) : fromRequestor(r), type(t), pdu(p), semaphore(NULL) { }
      bool fromRequestor;
      DicomPdu::Type type;
      QByteArray pdu;
      QSemaphore* semaphore;
    };

    static bool readBytes(QTcpSocket* socket, int count, QByteArray& data, int msecs)
    {
      data.clear();
      while(data.size() < count) {
        if(socket->bytesAvailable() <= 0 && socket->waitForReadyRead(msecs) == false)
          return false;
        data.append(socket->read(count - data.size()));
      }
      return true;
    }

    static bool readPdu(QTcpSocket* socket, QByteArray& pdu, int msecs)
    {
      QByteArray header;
      QByteArray body;
      quint8 type = 0;
      quint32 length = 0;
      if(readBytes(socket, DicomPdu::HeaderSize, header, msecs) == false ||
         DicomPdu::decodeHeader(header, type, length) == false || length > 1000000 ||
         readBytes(socket, static_cast<int>(length), body, msecs) == false)
        return false;
      pdu = header + body;
      return true;
    }

    QList<Step> m_steps;
    quint16 m_port;
    QSemaphore m_ready;
    bool m_closeAtOnce;
    int m_chunk;
    QList<QByteArray> m_received;
    QStringList m_problems;
};

#endif // MEDIO_HAVE_NETWORK

#endif // DICOMPEER_H
