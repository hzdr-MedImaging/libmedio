// temporary diagnosis of the time zone handling of the C runtime and of Qt on Windows
#include <QDateTime>
#include <QByteArray>
#include <cstdio>
#include <ctime>

int main()
{
  const char* zones[] = { "CET-1CEST", "CET-1CES", "MET-1MES", "CET-1CEST,M3.5.0,M10.5.0/3", "PST8PDT", "JST-9", "Europe/Berlin" };
  for(const char* zone : zones)
  {
    qputenv("TZ", zone);
    tzset();
    struct tm t = {};
    t.tm_year = 126; t.tm_mon = 5; t.tm_mday = 3; t.tm_hour = 19; t.tm_min = 4; t.tm_sec = 56; t.tm_isdst = -1;
    const time_t summer = mktime(&t);
    struct tm w = {};
    w.tm_year = 124; w.tm_mon = 1; w.tm_mday = 26; w.tm_hour = 23; w.tm_min = 53; w.tm_sec = 44; w.tm_isdst = -1;
    const time_t winter = mktime(&w);
    const QDateTime qs(QDate(2026, 6, 3), QTime(19, 4, 56), Qt::LocalTime);
    const QDateTime qw(QDate(2024, 2, 26), QTime(23, 53, 44), Qt::LocalTime);
    std::printf("TZ=%-28s daylight=%d timezone=%ld tzname=%s/%s mktime: summer isdst=%d utc=%s",
                zone, _daylight, static_cast<long>(_timezone), _tzname[0], _tzname[1], t.tm_isdst,
                std::asctime(std::gmtime(&summer)));
    std::printf("   winter isdst=%d utc=%s", w.tm_isdst, std::asctime(std::gmtime(&winter)));
    std::printf("   Qt: summer %s (dst %d) winter %s (dst %d)\n", qs.toUTC().toString(Qt::ISODate).toLatin1().constData(),
                int(qs.isDaylightTime()), qw.toUTC().toString(Qt::ISODate).toLatin1().constData(), int(qw.isDaylightTime()));
  }
  return 0;
}
