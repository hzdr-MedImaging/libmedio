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


//! @file CDicomStorageProvider.h
//! @brief private: contains the definition of the class CDicomStorageProvider

#ifndef CDICOMSTORAGEPROVIDER_H
#define CDICOMSTORAGEPROVIDER_H

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

class CDicomAssociation;
class CDicomMessage;
class QIODevice;

//! @class CDicomStorageProvider
//! @brief the provider of the Storage and of the Verification service class (SCP, PS3.4
//!        annexes B and A): accepts an association a node requests and stores the SOP
//!        instances the node sends with C-STORE requests as DICOM files
//!
//! serve() reads the request of an association from a connection, answers it and serves
//! the association until the node releases it:
//!
//! - The association is rejected if the node is not one of the callers that are set,
//!   or does not call the AE title of the provider where that is required.
//! - Accepted are presentation contexts of the Verification SOP class and of the
//!   storage SOP classes of the standard (isStorageClass()), with the first transfer
//!   syntax proposed that libmedio reads (chooseSyntax()). Without a directory only
//!   the Verification SOP class is accepted.
//! - A C-ECHO request is answered with the status success.
//! - The data set of a C-STORE request is written as it arrives, behind the file meta
//!   information, into a file with a temporary name in the directory. When it is
//!   complete, the file is read: it has to be a data set with the SOP class and
//!   instance of the request and with a Study and a Series Instance UID. Then it gets
//!   its name, <directory>/<Study Instance UID>/<Series Instance UID>/<SOP Instance
//!   UID>.dcm, where it replaces a file of that instance, and the request is answered
//!   with success. Otherwise the file is removed and the answer is a failure status:
//!   out of resources (the file cannot be written), cannot understand (it cannot be
//!   read, or lacks the UIDs), data set does not match the SOP class.
//! - Other requests are answered with "unrecognized operation".
//!
//! So the directory of a series holds complete files only, and is a series as
//! CDicomFile reads it. The UIDs that make the names of directories and files are
//! checked to be UIDs: digits and dots.
class CDicomStorageProvider
{
  public:
    //! a SOP instance that was stored
    struct Stored {
      QString fileName;
      QString seriesDirectory;
      QByteArray sopClassUID;
      QByteArray sopInstanceUID;
      QByteArray transferSyntaxUID;
    };

    CDicomStorageProvider();

    void setAETitle(const QByteArray& title);
    //! @brief true: only associations that call the AE title of the provider are accepted
    void setCalledAETitleRequired(bool required);
    //! @brief the AE titles of the nodes whose associations are accepted; empty: all
    void setCallers(const QList<QByteArray>& titles);
    //! @brief the directory the instances are stored in; empty: nothing is stored
    void setDirectory(const QString& directory);
    void setTimeout(int msecs);
    //! @brief the implementation class UID and version name told to the nodes; those of
    //!        libmedio unless set (see CDicomAssociation::setImplementation())
    void setImplementation(const QByteArray& classUID, const QByteArray& versionName);

    //! @brief serve the association a node requests on a connection, until it ends
    //! @return true if the association was established and the node released it; false
    //!         if it was rejected, aborted or lost: error() says why. stored() gives what
    //!         was stored in both cases.
    bool serve(QIODevice* device);

    //! @brief of the association served last: the AE title of the node, the instances
    //!        stored and the number of C-ECHO requests answered
    QByteArray callingAETitle() const;
    QList<Stored> stored() const;
    int echoes() const;
    QString error() const;

    //! @brief true for the UIDs of the storage SOP classes of the standard
    //!        (1.2.840.10008.5.1.4.1.1.*, PS3.6 annex A)
    static bool isStorageClass(const QByteArray& uid);
    //! @brief true for the transfer syntaxes whose files libmedio reads: those without
    //!        compression and the compressions of CDicomCodec.h
    static bool isAcceptedSyntax(const QByteArray& uid);
    //! @brief the first of the transfer syntaxes proposed that is accepted; empty if none is
    static QByteArray chooseSyntax(const QList<QByteArray>& proposed);
    //! @brief true if a text is a UID that can be the name of a file: 1 to 64 digits and
    //!        dots, components that are not empty
    static bool isValidUID(const QByteArray& uid);

    //! @brief Answer a C-STORE request whose command set was read from an association:
    //!        read its data set, store it as serve() does and send the response. For
    //!        the instances a node sends over an association the application requested
    //!        (C-GET); stored() counts them, until clear().
    //! @param source the AE title of the node, for the file meta information
    //! @return false if the association ended
    bool store(CDicomAssociation& association, const CDicomMessage& request, const QByteArray& source);
    void clear();

  private:
    // answers a C-STORE request whose command was read; false if the association ended
    bool store(CDicomAssociation& association, const CDicomMessage& request);

    QByteArray m_aeTitle;
    bool m_bCalledRequired;
    QList<QByteArray> m_callers;
    QString m_directory;
    int m_timeout;
    QByteArray m_implementationClassUID;
    QByteArray m_implementationVersionName;
    QByteArray m_callingAETitle;
    QList<Stored> m_stored;
    int m_echoes;
    QString m_error;
};

#endif // CDICOMSTORAGEPROVIDER_H
