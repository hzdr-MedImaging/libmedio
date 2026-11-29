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

#ifndef MEDIOTESTTIMEZONE_H
#define MEDIOTESTTIMEZONE_H

// Dates and times without time zone are local time (see CMedIOHeaderMapping.h).
// Tests of them set a time zone of their own, so that they do not depend on
// the time zone of the machine: MedIOTestTimeZone sets TZ while it exists.

#include <QByteArray>
#include <QtGlobal>

#include <time.h>

class MedIOTestTimeZone
{
  public:
    explicit MedIOTestTimeZone(const char* zone)
      : m_set(qEnvironmentVariableIsSet("TZ")), m_previous(qgetenv("TZ"))
    {
      qputenv("TZ", systemName(zone));
      update();
    }

    // the value of TZ for a time zone given by its name of the IANA time zone database
    // (e.g. "Europe/Berlin"). The C runtime of Windows does not know these names: it
    // takes TZ as <name><hours west of UTC>[<name of the daylight saving time>] and
    // switches to daylight saving time by the rules of the United States, whatever the
    // zone is. The tests therefore only use dates at which these rules and those of the
    // zone agree (not the weeks around the changes in March and October/November).
    static QByteArray systemName(const char* zone)
    {
#ifdef Q_OS_WIN
      static const char* const names[][2] = { { "UTC", "UTC0" }, { "Europe/Berlin", "CET-1CEST" },
                                              { "Asia/Tokyo", "JST-9" }, { "America/Los_Angeles", "PST8PDT" } };
      for(unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++)
      {
        if(qstrcmp(zone, names[i][0]) == 0)
          return names[i][1];
      }
#endif
      return zone;
    }

    ~MedIOTestTimeZone()
    {
      if(m_set)
        qputenv("TZ", m_previous);
      else
        qunsetenv("TZ");
      update();
    }

  private:
    // make the C runtime use the new value of TZ
    static void update()
    {
      tzset();
#ifdef Q_OS_WIN
      // The C runtime of Windows keeps the dates of the changes to and from daylight
      // saving time of the year it converted last, also after tzset(): a date of that
      // year would still be converted by the rules of the former time zone. Converting a
      // date of another year makes it compute them anew.
      static int year = 71;
      year = (year == 71) ? 72 : 71;
      struct tm other = tm();
      other.tm_year = year;
      other.tm_mon = 6;
      other.tm_mday = 1;
      other.tm_hour = 12;
      other.tm_isdst = -1;
      mktime(&other);
#endif
    }

    Q_DISABLE_COPY(MedIOTestTimeZone)
    bool m_set;
    QByteArray m_previous;
};

#endif // MEDIOTESTTIMEZONE_H
