// ======================================================================
/*!
 * \file
 * \brief Regression tests for parsing the time series generator options
 */
// ======================================================================

#include "TimeSeriesGeneratorOptions.h"
#include "TimeSeriesGenerator.h"
#include <macgyver/DateTime.h>
#include <macgyver/LocalDateTime.h>
#include <macgyver/StringConversion.h>
#include <macgyver/TimeParser.h>
#include <macgyver/TimeZones.h>
#include <regression/tframe.h>
#include <spine/HTTP.h>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace std;
using SmartMet::TimeSeries::TimeSeriesGeneratorOptions;

namespace TimeSeriesGeneratorOptionsTest
{
// A fixed "now" so that the defaults are reproducible
const std::string now = "200808051234";

TimeSeriesGeneratorOptions parse(const std::map<std::string, std::string>& theOptions)
{
  SmartMet::Spine::HTTP::Request request;
  request.addParameter("now", now);
  for (const auto& option : theOptions)
    request.addParameter(option.first, option.second);
  return SmartMet::TimeSeries::parseTimes(request);
}

bool fails(const std::map<std::string, std::string>& theOptions)
{
  try
  {
    parse(theOptions);
    return false;
  }
  catch (...)
  {
    return true;
  }
}

Fmi::DateTime t(int day, int hour, int minute = 0)
{
  return {Fmi::Date(2008, 8, day), Fmi::Hours(hour) + Fmi::Minutes(minute)};
}

std::string str(const Fmi::DateTime& time)
{
  return Fmi::date_time::to_iso_string(time);
}

// ----------------------------------------------------------------------

void defaults()
{
  auto opt = parse({});
  if (opt.mode != TimeSeriesGeneratorOptions::TimeSteps)
    TEST_FAILED("Default mode should be TimeSteps");
  if (opt.startTime != t(5, 12, 34))
    TEST_FAILED("Default start time should be now, got " + str(opt.startTime));
  if (opt.endTime != t(6, 12, 34))
    TEST_FAILED("Default end time should be 24 hours after the start, got " + str(opt.endTime));
  if (!opt.startTimeUTC || !opt.endTimeUTC)
    TEST_FAILED("Times generated from now should be in UTC");
  TEST_PASSED();
}

// ----------------------------------------------------------------------

void timesteps()
{
  auto opt = parse({{"starttime", "200808051200"}, {"timestep", "30"}, {"timesteps", "5"}});
  if (!opt.timeStep || *opt.timeStep != 30)
    TEST_FAILED("Timestep should be 30");
  if (opt.endTime != t(5, 14, 30))
    TEST_FAILED("End time should be 5 steps of 30 minutes later, got " + str(opt.endTime));
  if (opt.startTimeUTC)
    TEST_FAILED("A start time without a zone is in local time");

  // The default timestep is one hour
  opt = parse({{"starttime", "200808051200"}, {"timesteps", "3"}});
  if (opt.endTime != t(5, 15))
    TEST_FAILED("Default timestep should be 60 minutes, got " + str(opt.endTime));

  // Duration strings
  if (*parse({{"timestep", "1d"}}).timeStep != 1440)
    TEST_FAILED("1d should be 1440 minutes");
  if (*parse({{"timestep", "3h"}}).timeStep != 180)
    TEST_FAILED("3h should be 180 minutes");

  // Special values
  if (parse({{"timestep", "data"}}).mode != TimeSeriesGeneratorOptions::DataTimes)
    TEST_FAILED("timestep=data should select DataTimes");
  if (parse({{"timestep", "all"}}).mode != TimeSeriesGeneratorOptions::DataTimes)
    TEST_FAILED("timestep=all should select DataTimes");
  if (parse({{"timestep", "graph"}}).mode != TimeSeriesGeneratorOptions::GraphTimes)
    TEST_FAILED("timestep=graph should select GraphTimes");

  // Invalid timesteps
  if (!fails({{"timestep", "7"}}))
    TEST_FAILED("Timestep 7 is not a divisor of 24 hours");
  if (!fails({{"timestep", "-60"}}))
    TEST_FAILED("Negative timesteps should be rejected");
  if (!fails({{"timesteps", "-1"}}))
    TEST_FAILED("Negative timesteps count should be rejected");
  if (!fails({{"timesteps", "5"}, {"endtime", "200808061200"}}))
    TEST_FAILED("timesteps and endtime are mutually exclusive");

  // The length of the period must not overflow
  if (!fails({{"timestep", "1440"}, {"timesteps", "3000000"}}))
    TEST_FAILED("timestep * timesteps overflowing an unsigned int should be rejected, got " +
                str(parse({{"timestep", "1440"}, {"timesteps", "3000000"}}).endTime));

  TEST_PASSED();
}

// ----------------------------------------------------------------------

void fixed_times()
{
  auto opt = parse({{"hour", "6,18"}});
  if (opt.mode != TimeSeriesGeneratorOptions::FixedTimes)
    TEST_FAILED("hour should select FixedTimes");
  if (opt.timeList != std::set<unsigned int>{600, 1800})
    TEST_FAILED("hour=6,18 should give times 0600 and 1800");

  opt = parse({{"time", "0630,1745"}});
  if (opt.timeList != std::set<unsigned int>{630, 1745})
    TEST_FAILED("time=0630,1745 should give times 0630 and 1745");

  if (!fails({{"hour", "24"}}))
    TEST_FAILED("hour=24 should be rejected");
  if (!fails({{"time", "2400"}}))
    TEST_FAILED("time=2400 should be rejected");
  if (!fails({{"time", "1275"}}))
    TEST_FAILED("time=1275 has invalid minutes and should be rejected");

  // A timestep cannot be combined with fixed times
  if (!fails({{"hour", "12"}, {"timestep", "60"}}))
    TEST_FAILED("hour and timestep are mutually exclusive");

  opt = parse({{"day", "1,15"}});
  if (opt.days != std::set<unsigned int>{1, 15})
    TEST_FAILED("day=1,15 should select days 1 and 15");
  if (!fails({{"day", "32"}}))
    TEST_FAILED("day=32 should be rejected");

  TEST_PASSED();
}

// ----------------------------------------------------------------------

void start_and_end_times()
{
  auto opt = parse({{"starttime", "data"}, {"endtime", "data"}});
  if (!opt.startTimeData || !opt.endTimeData)
    TEST_FAILED("starttime=data and endtime=data should take the times from the data");

  // starttime=now is the default start
  opt = parse({{"starttime", "now"}});
  auto def = parse({});
  if (opt.startTime != def.startTime || opt.endTime != def.endTime || !opt.startTimeUTC)
    TEST_FAILED("starttime=now should give the default times, got " + str(opt.startTime) +
                " - " + str(opt.endTime));

  opt = parse({{"starttime", "2008-08-05T12:00:00Z"}});
  if (!opt.startTimeUTC || opt.startTime != t(5, 12))
    TEST_FAILED("A Z suffix should give a UTC start time");

  opt = parse({{"starttime", "200808051200"}, {"endtime", "200808051800"}});
  if (opt.endTime != t(5, 18) || opt.endTimeUTC)
    TEST_FAILED("End time should be 18:00 local time, got " + str(opt.endTime));

  // startstep moves the start time by whole timesteps
  opt = parse({{"starttime", "200808051200"}, {"timestep", "30"}, {"startstep", "3"}});
  if (opt.startTime != t(5, 13, 30))
    TEST_FAILED("Start time should be 3 steps of 30 minutes later, got " + str(opt.startTime));
  if (!fails({{"startstep", "-1"}}))
    TEST_FAILED("Negative startstep should be rejected");

  TEST_PASSED();
}

// ----------------------------------------------------------------------

void hash_values()
{
  auto h1 = parse({{"timestep", "30"}}).hash_value();
  auto h2 = parse({{"timestep", "60"}}).hash_value();
  auto h3 = parse({{"timestep", "30"}}).hash_value();
  if (h1 == h2)
    TEST_FAILED("Different timesteps should give different hash values");
  if (h1 != h3)
    TEST_FAILED("Equal options should give equal hash values");

  // The days of the month select the times and hence must be in the hash
  auto h4 = parse({{"timestep", "30"}, {"day", "1,15"}}).hash_value();
  auto h5 = parse({{"timestep", "30"}, {"day", "1,16"}}).hash_value();
  if (h1 == h4)
    TEST_FAILED("Selecting days should change the hash value");
  if (h4 == h5)
    TEST_FAILED("Different days should give different hash values");
  TEST_PASSED();
}

// ----------------------------------------------------------------------
/*!
 * \brief The end time of a request for a number of timesteps
 *
 * The end time limits how much data is read for the request, hence it must cover all
 * the generated times also when only some times of the day or days of the month are
 * selected.
 */
// ----------------------------------------------------------------------

void timesteps_end_time()
{
  // With fixed times the steps are a day apart: 10 days, a partial first day and a spare
  // day for the start of daylight saving time
  auto opt = parse({{"starttime", "200808051200"}, {"hour", "0"}, {"timesteps", "10"}});
  if (opt.endTime != t(17, 12))
    TEST_FAILED("hour=0 with 10 timesteps should end 12 days after the start, got " +
                str(opt.endTime));

  opt = parse({{"starttime", "200808051200"}, {"hour", "0,12"}, {"timesteps", "10"}});
  if (opt.endTime != t(12, 12))
    TEST_FAILED("hour=0,12 with 10 timesteps should end 7 days after the start, got " +
                str(opt.endTime));

  // One selected day per month: 3 + 2 days needed, each within 62 days from the previous one
  opt = parse({{"starttime", "200808051200"}, {"hour", "0"}, {"day", "1"}, {"timesteps", "3"}});
  if (opt.endTime != t(5, 12) + Fmi::Hours(24 * 5 * 62))
    TEST_FAILED("hour=0 day=1 with 3 timesteps should end 310 days after the start, got " +
                str(opt.endTime));

  // The same with a timestep: two steps on each selected day
  opt = parse(
      {{"starttime", "200808051200"}, {"timestep", "720"}, {"day", "1"}, {"timesteps", "4"}});
  if (opt.endTime != t(5, 12) + Fmi::Hours(24 * 4 * 62))
    TEST_FAILED("timestep=720 day=1 with 4 timesteps should end 248 days after the start, got " +
                str(opt.endTime));

  // The times of the data have a zero timestep: the end time is the start time, which is
  // a documented way to request the observations of exactly the start time
  for (const char* step : {"data", "all", "graph", "0"})
  {
    opt = parse({{"starttime", "200808051200"}, {"timestep", step}, {"timesteps", "5"}});
    if (opt.endTime != t(5, 12) || opt.endTimeData)
      TEST_FAILED(std::string("The end time should be the start time with timestep=") + step +
                  ", got " + str(opt.endTime));
    opt = parse(
        {{"starttime", "200808051200"}, {"timestep", step}, {"timesteps", "5"}, {"day", "6"}});
    if (opt.endTime != t(5, 12) || opt.endTimeData)
      TEST_FAILED(std::string("The end time should be the start time with a day and timestep=") +
                  step + ", got " + str(opt.endTime));
  }

  // All the requested times must be generated at or before the end time
  Fmi::TimeZones timezones;
  const std::vector<std::map<std::string, std::string>> selections = {
      {{"hour", "0"}},
      {{"hour", "3"}},
      {{"time", "0330"}},
      {{"time", "2359"}},
      {{"hour", "0,6,12,18"}},
      {{"hour", "0"}, {"day", "1"}},
      {{"hour", "12"}, {"day", "31"}},
      {{"time", "0330,1530"}, {"day", "29,30,31"}},
      {{"timestep", "60"}, {"day", "31"}},
      {{"timestep", "720"}, {"day", "1"}},
      {{"timestep", "30"}, {"day", "29,30"}},
      {{"timestep", "1440"}, {"day", "1,2,3,4,5,6,7,8,9,10"}}};
  // Before and at the start and end of daylight saving time in Finland, ordinary days and
  // the ends of months, with local and UTC times
  const std::vector<std::string> starttimes = {"200803291200",
                                               "200803300330",
                                               "200810252330",
                                               "200808051200",
                                               "200801310000",
                                               "200802291201",
                                               "20080329T220000Z",
                                               "20081231T235900Z"};

  for (const auto& zone : {"UTC", "Europe/Helsinki", "America/St_Johns", "Pacific/Chatham"})
  {
    auto tz = timezones.time_zone_from_string(zone);
    for (const auto& selection : selections)
      for (const auto& starttime : starttimes)
        for (const auto& steps : {"1", "2", "5", "24", "100", "400"})
        {
          auto options = selection;
          options["starttime"] = starttime;
          options["timesteps"] = steps;
          opt = parse(options);

          const auto times = SmartMet::TimeSeries::TimeSeriesGenerator::generate(opt, tz);

          std::string name = zone;
          for (const auto& option : options)
            name += " " + option.first + "=" + option.second;

          if (times.size() != Fmi::stoul(steps))
            TEST_FAILED("Got " + Fmi::to_string(times.size()) + " times for " + name);

          const auto endtime =
              (opt.endTimeUTC ? Fmi::LocalDateTime(opt.endTime, tz)
                              : Fmi::TimeParser::make_time(
                                    opt.endTime.date(), opt.endTime.time_of_day(), tz));
          if (endtime.is_not_a_date_time())
            continue;  // the local end time does not exist
          if (times.back() > endtime)
            TEST_FAILED("The last time " + Fmi::to_iso_string(times.back().utc_time()) +
                        " is after the end time " + Fmi::to_iso_string(endtime.utc_time()) +
                        " for " + name);
        }
  }

  TEST_PASSED();
}

// ----------------------------------------------------------------------

class tests : public tframe::tests
{
  const char* error_message_prefix() const override { return "\n\t"; }
  void test() override
  {
    TEST(defaults);
    TEST(timesteps);
    TEST(fixed_times);
    TEST(timesteps_end_time);
    TEST(start_and_end_times);
    TEST(hash_values);
  }
};

}  // namespace TimeSeriesGeneratorOptionsTest

int main()
{
  cout << endl
       << "TimeSeriesGeneratorOptions tester" << endl
       << "=================================" << endl;
  TimeSeriesGeneratorOptionsTest::tests t;
  return t.run();
}
