// temporary diagnosis of the time zone handling of the C runtime and of Qt on Windows
#include <QDateTime>
#include <QByteArray>
#include <cstdio>
#include <ctime>

static void show(const char* what)
{
  struct tm t = {};
  t.tm_year = 126; t.tm_mon = 5; t.tm_mday = 3; t.tm_hour = 19; t.tm_min = 4; t.tm_sec = 56; t.tm_isdst = -1;
  const time_t summer = mktime(&t);
  const QDateTime qs(QDate(2026, 6, 3), QTime(19, 4, 56), Qt::LocalTime);
  std::printf("%-44s TZ=%-10s isdst=%d Qt %s utc=%s", what, qgetenv("TZ").constData(), t.tm_isdst,
              qs.toUTC().toString(Qt::ISODate).toLatin1().constData(), std::asctime(std::gmtime(&summer)));
}

static void otherYear(int year)
{
  struct tm other = {};
  other.tm_year = year; other.tm_mon = 6; other.tm_mday = 1; other.tm_hour = 12; other.tm_isdst = -1;
  mktime(&other);
}

int main()
{
  qunsetenv("TZ"); tzset();
  show("system zone, first conversion of 2026");
  qputenv("TZ", "CET-1CEST"); tzset();
  show("after tzset() only (expected 17:04:56)");
  otherYear(71);
  show("after a conversion of another year");
  qputenv("TZ", "JST-9"); tzset(); otherYear(72);
  show("JST (expected 10:04:56)");
  qputenv("TZ", "CET-1CEST"); tzset(); otherYear(71);
  show("CET again (expected 17:04:56)");
  qunsetenv("TZ"); tzset(); otherYear(72);
  show("system zone again");
  return 0;
}
