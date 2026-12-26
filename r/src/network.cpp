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

// The DICOM network for R (see R/dicom.R and docs/dicom-network.md of libmedio):
// verifying a node, sending files to it, querying it, retrieving images from it and
// receiving what nodes send. The arguments are checked by the functions of R.

#include <Rcpp.h>

#include <QElapsedTimer>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

#include <CDicomClient>
#include <CDicomNode>
#include <CDicomServer>
#include <CDicomTls>

#include "medio.h"
#include "network.h"

namespace {

[[noreturn]] void fail(const QString& message)
{
  Rcpp::stop("%s", message.toUtf8().constData());
}

QString stringOf(SEXP value)
{
  return QString::fromUtf8(Rcpp::as<std::string>(value).c_str());
}

Rcpp::CharacterVector stringsOf(const QStringList& texts)
{
  Rcpp::CharacterVector vector(texts.size());
  for(int i=0; i < texts.size(); i++)
    vector[i] = Rcpp::String(texts[i].toUtf8().constData(), CE_UTF8);
  return vector;
}

QStringList textsOf(SEXP value)
{
  QStringList texts;
  if(Rf_isNull(value) == false) {
    const Rcpp::CharacterVector vector(value);
    for(R_xlen_t i=0; i < vector.size(); i++)
      texts << QString::fromUtf8(Rf_translateCharUTF8(vector[i]));
  }
  return texts;
}

// the element of a list of settings, R_NilValue if it is not there
SEXP elementOf(SEXP list, const char* name)
{
  if(Rf_isNull(list))
    return R_NilValue;
  const Rcpp::List settings(list);
  return settings.containsElementNamed(name) ? static_cast<SEXP>(settings[name]) : R_NilValue;
}

CDicomNode nodeOf(SEXP value)
{
  bool ok = false;
  const QString text = stringOf(value);
  const CDicomNode node = CDicomNode::fromString(text, &ok);
  if(ok == false)
    fail("'" + text + "' is no node: give it as <AE title>@<host>[:<port>], e.g. PACS@pacs.example.org:104 "
         "(dicoms://... for a node with TLS)");
  return node;
}

// the settings of TLS of a list (certificate, key, authorities, verify), on top of those given
CDicomTls tlsOf(SEXP list, CDicomTls tls)
{
  const SEXP certificate = elementOf(list, "certificate");
  const SEXP key = elementOf(list, "key");
  const SEXP authorities = elementOf(list, "authorities");
  const SEXP verify = elementOf(list, "verify");
  if(Rf_isNull(certificate) == false && Rf_isNull(key) == false)
    tls.setCertificate(stringOf(certificate), stringOf(key));
  if(Rf_isNull(authorities) == false)
    tls.setAuthoritiesFile(stringOf(authorities));
  if(Rf_isNull(verify) == false) {
    const QString mode = stringOf(verify);
    tls.setPeerVerification(mode == "peer" ? CDicomTls::VerifyPeer : mode == "none" ? CDicomTls::VerifyNone : CDicomTls::AutoVerifyPeer);
  }
  QString problem;
  if(tls.isValid(&problem) == false)
    fail(problem);
  return tls;
}

// a client with the settings of the environment and, on top of them, those of the list
// (medioDicomClient() of R)
void configure(CDicomClient& client, SEXP settings)
{
  QString problem;
  if(client.setFromEnvironment(&problem) == false)
    fail(problem);
  const SEXP aetitle = elementOf(settings, "aetitle");
  const SEXP timeout = elementOf(settings, "timeout");
  const SEXP retrieve = elementOf(settings, "retrieve");
  const SEXP movePort = elementOf(settings, "move_port");
  if(Rf_isNull(aetitle) == false) {
    if(CDicomNode::isValidAETitle(stringOf(aetitle), &problem) == false)
      fail(QString("'%1' cannot be an AE title: %2").arg(stringOf(aetitle), problem));
    client.setAETitle(stringOf(aetitle));
  }
  if(Rf_isNull(timeout) == false)
    client.setTimeout(static_cast<int>(Rcpp::as<double>(timeout) * 1000.0 + 0.5));
  if(Rf_isNull(retrieve) == false) {
    const QString method = stringOf(retrieve);
    client.setRetrieveMethod(method == "get" ? CDicomClient::Get : method == "move" ? CDicomClient::Move : CDicomClient::Automatic);
  }
  if(Rf_isNull(movePort) == false)
    client.setMovePort(static_cast<quint16>(Rcpp::as<int>(movePort)));
  client.setTls(tlsOf(settings, client.tls()));
}

} // namespace

SEXP medioNetwork()
{
  BEGIN_RCPP

  return Rcpp::LogicalVector::create(Rcpp::Named("network") = CDicomClient::hasSupport(),
                                     Rcpp::Named("tls") = CDicomTls::hasSupport());

  END_RCPP
}

SEXP medioDicomEcho(SEXP node, SEXP settings)
{
  BEGIN_RCPP

  CDicomClient client;
  configure(client, settings);
  if(client.echo(nodeOf(node)) == false)
    fail(client.error());
  return Rcpp::LogicalVector::create(true);

  END_RCPP
}

SEXP medioDicomSend(SEXP node, SEXP paths, SEXP settings)
{
  BEGIN_RCPP

  CDicomClient client;
  configure(client, settings);
  // a file or directory, or several files
  const QStringList files = textsOf(paths);
  const bool sent = (files.size() == 1) ? client.send(nodeOf(node), files.first()) : client.send(nodeOf(node), files);
  if(sent == false) {
    const int stored = client.sentFiles().size();
    fail(client.error() + (stored > 0 ? QString(" (the node has stored %1 %2)").arg(stored).arg(stored == 1 ? "file" : "files")
                                      : QString()));
  }
  Rcpp::CharacterVector stored = stringsOf(client.sentFiles());
  stored.attr("warnings") = stringsOf(client.warnings());
  return stored;

  END_RCPP
}

SEXP medioDicomFind(SEXP node, SEXP level, SEXP keys, SEXP limit, SEXP settings)
{
  BEGIN_RCPP

  CDicomClient client;
  configure(client, settings);
  const QString name = stringOf(level);
  const CDicomClient::Level queryLevel = (name == "series") ? CDicomClient::Series
                                       : (name == "image") ? CDicomClient::Image : CDicomClient::Study;
  QList<QJsonObject> matches;
  if(client.find(nodeOf(node), queryLevel, medioJsonFromList(keys), matches, Rcpp::as<int>(limit)) == false)
    fail(client.error());
  Rcpp::List list(matches.size());
  for(int i=0; i < matches.size(); i++)
    list[i] = medioListFromJson(matches[i]);
  return list;

  END_RCPP
}

SEXP medioDicomRetrieve(SEXP node, SEXP uids, SEXP directory, SEXP settings)
{
  BEGIN_RCPP

  CDicomClient client;
  configure(client, settings);
  // the UIDs of the study, the series and the image, as far as given
  static const char* const keywords[] = { "StudyInstanceUID", "SeriesInstanceUID", "SOPInstanceUID" };
  const QStringList given = textsOf(uids);
  QJsonObject match;
  for(int i=0; i < given.size() && i < 3; i++)
    match[keywords[i]] = given[i];
  if(client.retrieve(nodeOf(node), match, stringOf(directory)) == false) {
    const int files = client.retrievedFiles().size();
    fail(client.error() + (files > 0 ? QString(" (%1 %2 retrieved)").arg(files).arg(files == 1 ? "file was" : "files were")
                                     : QString()));
  }
  Rcpp::CharacterVector series = stringsOf(client.retrievedSeries());
  series.attr("files") = stringsOf(client.retrievedFiles());
  return series;

  END_RCPP
}

SEXP medioDicomReceive(SEXP directory, SEXP port, SEXP address, SEXP aetitle, SEXP associations, SEXP wait, SEXP settings)
{
  BEGIN_RCPP

  QString problem;
  const QString title = stringOf(aetitle);
  if(CDicomNode::isValidAETitle(title, &problem) == false)
    fail(QString("'%1' cannot be an AE title: %2").arg(title, problem));
  CDicomServer server(title);
  server.setDirectory(stringOf(directory));
  const SEXP timeout = elementOf(settings, "timeout");
  if(Rf_isNull(timeout) == false)
    server.setTimeout(static_cast<int>(Rcpp::as<double>(timeout) * 1000.0 + 0.5));
  server.setCallers(textsOf(elementOf(settings, "callers")));
  const SEXP called = elementOf(settings, "called_required");
  server.setCalledAETitleRequired(Rf_isNull(called) == false && Rcpp::as<bool>(called));
  const SEXP tls = elementOf(settings, "tls");
  server.setTls(tlsOf(settings, CDicomTls()));
  server.setEncrypted(Rf_isNull(tls) == false && Rcpp::as<bool>(tls));
  if(server.listen(static_cast<quint16>(Rcpp::as<int>(port)), Rf_isNull(address) ? QString() : stringOf(address)) == false)
    fail(server.error());

  // the associations one after the other; the wait for a node ends after the time
  // given, and with an interrupt of the user
  const int count = Rcpp::as<int>(associations);
  const double seconds = Rf_isNull(wait) ? -1.0 : Rcpp::as<double>(wait);
  Rcpp::List results;
  for(int n=0; n < count; n++) {
    QElapsedTimer timer;
    timer.start();
    bool waiting = false;
    while(waiting == false) {
      waiting = server.waitForAssociation(200);
      if(waiting == false) {
        Rcpp::checkUserInterrupt();
        if(seconds >= 0.0 && timer.elapsed() >= static_cast<qint64>(seconds * 1000.0))
          break;
      }
    }
    if(waiting == false)
      break;
    const bool served = server.serve();
    results.push_back(Rcpp::List::create(Rcpp::Named("aetitle") = Rcpp::String(server.callingAETitle().toUtf8().constData(), CE_UTF8),
                                         Rcpp::Named("files") = stringsOf(server.receivedFiles()),
                                         Rcpp::Named("series") = stringsOf(server.receivedSeries()),
                                         Rcpp::Named("error") = served ? Rcpp::CharacterVector::create(NA_STRING)
                                                                       : stringsOf(QStringList() << server.error())));
  }
  server.close();
  return results;

  END_RCPP
}
