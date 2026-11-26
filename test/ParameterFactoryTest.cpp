#include "DataFunction.h"
#include "ParameterFactory.h"
#include <boost/test/included/unit_test.hpp>
#include <macgyver/Exception.h>
#include <spine/Parameter.h>
#include <cstring>
#include <limits>
#include <string>

using namespace SmartMet;
using namespace boost::unit_test;

namespace TS = TimeSeries;

test_suite* init_unit_test_suite(int argc, char* argv[])
{
  const char* name = "ParameterFactory tester";
  unit_test_log.set_threshold_level(log_messages);
  framework::master_test_suite().p_name.value = name;
  BOOST_TEST_MESSAGE("");
  BOOST_TEST_MESSAGE(name);
  BOOST_TEST_MESSAGE(std::string(std::strlen(name), '='));
  return NULL;
}

BOOST_AUTO_TEST_SUITE(Test_ParameterFactory)

BOOST_AUTO_TEST_CASE(nested_functions)
{
  const auto& factory = TS::ParameterFactory::instance();

  // One time function and one area function in either order
  auto pf = factory.parseNameAndFunctions("mean_t(max(temperature/3h))");
  BOOST_CHECK(pf.functions.innerFunction.type() == TS::FunctionType::AreaFunction);
  BOOST_CHECK(pf.functions.outerFunction.type() == TS::FunctionType::TimeFunction);

  pf = factory.parseNameAndFunctions("max(mean_t(temperature/3h))");
  BOOST_CHECK(pf.functions.innerFunction.type() == TS::FunctionType::TimeFunction);
  BOOST_CHECK(pf.functions.outerFunction.type() == TS::FunctionType::AreaFunction);

  // Two functions of the same kind cannot both be applied
  BOOST_CHECK_THROW(factory.parseNameAndFunctions("max_t(mean_t(temperature/3h))"),
                    Fmi::Exception);
  BOOST_CHECK_THROW(factory.parseNameAndFunctions("max(mean(temperature))"), Fmi::Exception);
}

BOOST_AUTO_TEST_CASE(percentiles)
{
  const auto& factory = TS::ParameterFactory::instance();

  auto pf = factory.parseNameAndFunctions("percentile_a[90](temperature)");
  BOOST_CHECK(pf.functions.innerFunction.id() == TS::FunctionId::Percentile);
  BOOST_CHECK(pf.functions.innerFunction.type() == TS::FunctionType::AreaFunction);
  BOOST_CHECK_EQUAL(pf.functions.innerFunction.lowerLimit(), 90);

  pf = factory.parseNameAndFunctions("nanpercentile_t[2.5](temperature/24h)");
  BOOST_CHECK(pf.functions.innerFunction.id() == TS::FunctionId::Percentile);
  BOOST_CHECK(pf.functions.innerFunction.type() == TS::FunctionType::TimeFunction);
  BOOST_CHECK(pf.functions.innerFunction.isNanFunction());
  BOOST_CHECK_EQUAL(pf.functions.innerFunction.lowerLimit(), 2.5);

  // Both kinds nested
  pf = factory.parseNameAndFunctions("percentile_a[10](mean_t(temperature/3h))");
  BOOST_CHECK(pf.functions.outerFunction.id() == TS::FunctionId::Percentile);
  BOOST_CHECK_EQUAL(pf.functions.outerFunction.lowerLimit(), 10);

  // The percentile is required, from 0 to 100, and other functions still take ranges only
  BOOST_CHECK_THROW(factory.parseNameAndFunctions("percentile_a(temperature)"), Fmi::Exception);
  BOOST_CHECK_THROW(factory.parseNameAndFunctions("percentile_a[0:10](temperature)"),
                    Fmi::Exception);
  BOOST_CHECK_THROW(factory.parseNameAndFunctions("percentile_a[101](temperature)"),
                    Fmi::Exception);
  BOOST_CHECK_THROW(factory.parseNameAndFunctions("percentile_a[x](temperature)"), Fmi::Exception);
  BOOST_CHECK_THROW(factory.parseNameAndFunctions("percentage_a[5](temperature)"), Fmi::Exception);
}

BOOST_AUTO_TEST_CASE(text_after_function_modifier)
{
  const auto& factory = TS::ParameterFactory::instance();

  BOOST_CHECK_NO_THROW(factory.parseNameAndFunctions("mean_t[0:10](temperature/1h)"));
  BOOST_CHECK_NO_THROW(factory.parseNameAndFunctions("mean_t[0:10] (temperature/1h)"));
  BOOST_CHECK_THROW(factory.parseNameAndFunctions("mean_t[0:10]x(temperature/1h)"),
                    Fmi::Exception);
  BOOST_CHECK_THROW(factory.parseNameAndFunctions("percentage_t[0:60][1:2](temperature)"),
                    Fmi::Exception);
  BOOST_CHECK_THROW(factory.parseNameAndFunctions("mean_t[0:10(temperature/1h)"),
                    Fmi::Exception);
}

BOOST_AUTO_TEST_CASE(colons_in_parameter_names)
{
  const auto& factory = TS::ParameterFactory::instance();
  // Intervals not given in the request are left at the maximum value
  const auto unset = std::numeric_limits<unsigned int>::max();

  // Grid parameter names contain colons, which must not be taken for intervals. Like the
  // plugins, accept parameter names unknown to the factory.
  auto pf = factory.parseNameAndFunctions("nanmean_t(T-K:MEPS:1093:6:2:4:0)", true);
  BOOST_CHECK_EQUAL(pf.parameter.name(), "t-k:meps:1093:6:2:4:0");
  BOOST_CHECK(pf.functions.innerFunction.type() == TS::FunctionType::TimeFunction);
  BOOST_CHECK_EQUAL(pf.functions.innerFunction.getAggregationIntervalBehind(), unset);
  BOOST_CHECK_EQUAL(pf.functions.innerFunction.getAggregationIntervalAhead(), unset);

  pf = factory.parseNameAndFunctions("nanmean_t(nanmean(T-K:MEPS:1093:6:2:4:0))", true);
  BOOST_CHECK_EQUAL(pf.parameter.name(), "t-k:meps:1093:6:2:4:0");
  BOOST_CHECK(pf.functions.outerFunction.type() == TS::FunctionType::TimeFunction);
  BOOST_CHECK_EQUAL(pf.functions.outerFunction.getAggregationIntervalBehind(), unset);

  // Intervals given with slashes
  pf = factory.parseNameAndFunctions("nanmean_t(T-K:MEPS:1093:6:2:4:0/1h)", true);
  BOOST_CHECK_EQUAL(pf.parameter.name(), "t-k:meps:1093:6:2:4:0");
  BOOST_CHECK_EQUAL(pf.functions.innerFunction.getAggregationIntervalBehind(), 60U);

  pf = factory.parseNameAndFunctions("nanmean_t(nanmean(T-K:MEPS:1093:6:2:4:0/0m/60m))", true);
  BOOST_CHECK_EQUAL(pf.parameter.name(), "t-k:meps:1093:6:2:4:0");
  BOOST_CHECK(pf.functions.innerFunction.type() == TS::FunctionType::AreaFunction);
  BOOST_CHECK_EQUAL(pf.functions.outerFunction.getAggregationIntervalBehind(), 0U);
  BOOST_CHECK_EQUAL(pf.functions.outerFunction.getAggregationIntervalAhead(), 60U);

  // The interval of an outer time function can be given in its own parentheses
  pf = factory.parseNameAndFunctions("nanmean_t(nanmean(T-K:MEPS:1093:6:2:4:0)/0m/60m)", true);
  BOOST_CHECK_EQUAL(pf.parameter.name(), "t-k:meps:1093:6:2:4:0");
  BOOST_CHECK(pf.functions.innerFunction.type() == TS::FunctionType::AreaFunction);
  BOOST_CHECK(pf.functions.outerFunction.type() == TS::FunctionType::TimeFunction);
  BOOST_CHECK_EQUAL(pf.functions.outerFunction.getAggregationIntervalBehind(), 0U);
  BOOST_CHECK_EQUAL(pf.functions.outerFunction.getAggregationIntervalAhead(), 60U);

  pf = factory.parseNameAndFunctions("max_t(mean(temperature)/3h)");
  BOOST_CHECK_EQUAL(pf.parameter.name(), "Temperature");
  BOOST_CHECK(pf.functions.outerFunction.type() == TS::FunctionType::TimeFunction);
  BOOST_CHECK_EQUAL(pf.functions.outerFunction.getAggregationIntervalBehind(), 180U);

  pf = factory.parseNameAndFunctions("max_t(mean(temperature);1h;2h)");
  BOOST_CHECK_EQUAL(pf.functions.outerFunction.getAggregationIntervalBehind(), 60U);
  BOOST_CHECK_EQUAL(pf.functions.outerFunction.getAggregationIntervalAhead(), 120U);

  // The interval cannot be given twice, and an area function takes no interval
  BOOST_CHECK_THROW(
      factory.parseNameAndFunctions("nanmean_t(nanmean(T-K:MEPS:1093:6:2:4:0/1h)/0m/60m)", true),
      Fmi::Exception);
  BOOST_CHECK_THROW(factory.parseNameAndFunctions("max_t(mean(temperature:1h)/3h)"),
                    Fmi::Exception);
  BOOST_CHECK_THROW(factory.parseNameAndFunctions("mean(mean_t(temperature)/1h)"),
                    Fmi::Exception);

  // The legacy colon syntax for intervals still works
  pf = factory.parseNameAndFunctions("mean_t(Temperature:1h)");
  BOOST_CHECK_EQUAL(pf.parameter.name(), "Temperature");
  BOOST_CHECK_EQUAL(pf.functions.innerFunction.getAggregationIntervalBehind(), 60U);
  BOOST_CHECK_EQUAL(pf.functions.innerFunction.getAggregationIntervalAhead(), unset);

  pf = factory.parseNameAndFunctions("mean_t(Temperature:30m:1h)");
  BOOST_CHECK_EQUAL(pf.functions.innerFunction.getAggregationIntervalBehind(), 30U);
  BOOST_CHECK_EQUAL(pf.functions.innerFunction.getAggregationIntervalAhead(), 60U);

  BOOST_CHECK_THROW(factory.parseNameAndFunctions("mean_t(Temperature:-1h)"), Fmi::Exception);
}

BOOST_AUTO_TEST_SUITE_END()
