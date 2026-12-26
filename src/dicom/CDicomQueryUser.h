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


//! @file CDicomQueryUser.h
//! @brief private: contains the definition of the class CDicomQueryUser

#ifndef CDICOMQUERYUSER_H
#define CDICOMQUERYUSER_H

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QString>

#include "CDicomStorageProvider.h"

class CDicomAssociation;
class CDicomMessage;

//! @class CDicomQueryUser
//! @brief the user of the Query/Retrieve service class (SCU, PS3.4 annex C) with the
//!        Study Root information model: queries a node for studies, series and images
//!        (C-FIND) and retrieves them (C-GET, C-MOVE), over an association
//!
//! The keys of a query and its matches are JSON objects as CDicomDataSet::toJson()
//! gives the elements of a data set: the keywords of the elements with their values as
//! DICOM has them (see docs/dicom.md, the section "DICOM" of the attributes). A key
//! with a value has to match (with the wildcards and ranges of DICOM, e.g.
//! "PatientName": "DOE*", "StudyDate": "20261201-"), a key without value (null or "")
//! is returned with the matches.
//!
//! What is retrieved is named by its UIDs: a study by its Study Instance UID, a series
//! by that and its Series Instance UID, an image by these and its SOP Instance UID.
//! With C-GET the node sends the instances over the same association, which therefore
//! proposes the storage SOP classes of storageClasses() with the requestor as their
//! provider; they are stored as a CDicomStorageProvider stores them. With C-MOVE the
//! node sends them over an association of its own to the application entity that is
//! named as destination, which has to listen for it meanwhile (Listener).
class CDicomQueryUser
{
  public:
    //! the levels of the Study Root information model
    enum Level { Study = 0, Series, Image };

    //! what waits for the associations of a node while a C-MOVE is going on
    class Listener
    {
      public:
        virtual ~Listener() { }
        //! @brief wait at most @p msecs for a node to connect, and serve its association
        //! @return true if an association was served (whatever became of it)
        virtual bool serve(int msecs) = 0;
    };

    CDicomQueryUser();

    //! @brief the value of Query/Retrieve Level (0008,0052) of a level: "STUDY", ...
    static QByteArray levelName(Level level);
    //! @brief the storage SOP classes proposed for C-GET: those of the images and of
    //!        the other objects of studies with PET, CT and MR (PS3.6 annex A)
    static QList<QByteArray> storageClasses();
    //! @brief the transfer syntaxes proposed for them: explicit and implicit VR little
    //!        endian, then the compressions libmedio reads
    static QList<QByteArray> storageSyntaxes();

    //! @brief propose the presentation contexts of a query, or of a retrieval, for an
    //!        association that is not requested yet
    static void addFindContext(CDicomAssociation& association);
    //! @param get C-GET: the context of the service and those of the storage SOP classes,
    //!        with their roles
    //! @param move C-MOVE: the context of the service
    static void addRetrieveContexts(CDicomAssociation& association, bool get, bool move);

    //! @brief the identifier of a request: the data set with the level and the keys
    //! @param implicitVR in implicit VR little endian (otherwise explicit)
    //! @return false if a key is no element or its value cannot be encoded; @p error says which
    static bool identifier(Level level, const QJsonObject& keys, bool implicitVR, QByteArray& encoded, QString& error);
    //! @brief the keys that name what a retrieval gets: the UIDs of @p match (the keys of
    //!        a match of a query, or these UIDs alone), and its level
    //! @return false if @p match has no Study Instance UID, or a UID that is none
    static bool retrieveKeys(const QJsonObject& match, Level& level, QJsonObject& keys, QString& error);

    //! @brief query the node of an established association that accepted the context of
    //!        addFindContext()
    //! @param limit the most matches to take, 0: all. When it is reached, the query is
    //!        cancelled (C-CANCEL).
    //! @return false if the node does not offer the service, the keys are not valid, the
    //!         node answers with a failure or the association ends; @p error says why.
    //!         The association is not released.
    bool find(CDicomAssociation& association, Level level, const QJsonObject& keys, int limit, QList<QJsonObject>& matches,
              QString& error);

    //! @brief retrieve with C-GET over an established association with the contexts of
    //!        addRetrieveContexts(): the instances are stored in @p directory
    //! @param source the AE title of the node, for the file meta information of the files
    //! @return false if the node does not offer the service, answers with a failure (also
    //!         if only some instances could not be sent or stored) or the association
    //!         ends; stored() gives what was stored in both cases
    bool get(CDicomAssociation& association, const QJsonObject& match, const QString& directory, const QByteArray& source,
             QString& error);

    //! @brief retrieve with C-MOVE: the node sends the instances to the application
    //!        entity @p destination, whose associations @p listener serves meanwhile
    //! @param timeout how long nothing may happen (no response, no association), in
    //!        milliseconds
    bool move(CDicomAssociation& association, const QJsonObject& match, const QByteArray& destination, Listener& listener,
              int timeout, QString& error);

    //! @brief true if an established association has an accepted context of the service
    static bool canFind(const CDicomAssociation& association);
    static bool canGet(const CDicomAssociation& association);
    static bool canMove(const CDicomAssociation& association);

    //! @brief the instances C-GET stored
    QList<CDicomStorageProvider::Stored> stored() const;
    //! @brief the numbers of sub-operations the last response of C-GET or C-MOVE gave:
    //!        completed, failed, with a warning; -1 if it gave none
    int completed() const;
    int failed() const;
    int warnings() const;

  private:
    // reads the numbers of sub-operations of a response
    void readCounts(const CDicomMessage& response);
    // the request of a retrieval with its identifier, sent; 0 if that failed
    quint16 sendRetrieve(CDicomAssociation& association, quint16 commandField, const char* sopClassUID, const QJsonObject& match,
                         const QByteArray& destination, QString& error);
    // what the last response of a retrieval says; false with the error if it is no success
    bool finished(quint16 status, const char* service, QString& error) const;

    CDicomStorageProvider m_storage;
    quint16 m_messageId;
    int m_completed;
    int m_failed;
    int m_warnings;
};

#endif // CDICOMQUERYUSER_H
