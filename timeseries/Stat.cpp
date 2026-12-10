#include "Stat.h"
#include <boost/accumulators/accumulators.hpp>
#include <boost/accumulators/statistics/stats.hpp>
#include <boost/accumulators/statistics/weighted_variance.hpp>
#include <macgyver/Exception.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <ostream>
#include <string>
#include <utility>
#include <vector>

namespace SmartMet
{
namespace TimeSeries
{
namespace Stat
{
#define MODULO_VALUE_360 360.0
using DataIterator = DataVector::iterator;
using DataConstIterator = DataVector::const_iterator;
using Fmi::date_time::Microseconds;

using namespace boost::accumulators;
using namespace std;

namespace
{
constexpr auto not_a_date_time = Fmi::DateTime::NOT_A_DATE_TIME;

bool comp_value(const DataItem& data1, const DataItem& data2)
{
  try
  {
    return data1.value < data2.value;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

bool comp_time(const DataItem& data1, const DataItem& data2)
{
  try
  {
    return data1.time < data2.time;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

double interpolate_mod_360(double first_value,
                           double second_value,
                           double time_diff_sec,
                           double time_diff_to_timestep_sec)
{
  double value_diff = second_value - first_value;
  double slope = 0.0;
  if (value_diff > 180)  // as in 10 --> 350
    slope = (value_diff - 360) / time_diff_sec;
  else if (value_diff < -180)  // as in 350 --> 10
    slope = (value_diff + 360) / time_diff_sec;
  else
    slope = value_diff / time_diff_sec;

  double interpolated_value = first_value + slope * time_diff_to_timestep_sec;
  if (interpolated_value < 0)
    interpolated_value += 360;
  if (interpolated_value >= 360)
    interpolated_value -= 360;
  return interpolated_value;
}

double interpolate_normal(double first_value,
                          double second_value,
                          double time_diff_sec,
                          double time_diff_to_timestep_sec)
{
  double value_diff = second_value - first_value;
  double slope = value_diff / time_diff_sec;
  double interpolated_value = (first_value + (slope * time_diff_to_timestep_sec));

#ifdef MYDEBUG
  std::cout << "first_time: " << first_time << ",second_time: " << second_time
            << ", timestep: " << timestep << ", first_value: " << first_value
            << ", second_value: " << second_value << ",slope: " << slope
            << ", time_diff_to_timestep: " << time_diff_to_timestep_sec << " -> "
            << interpolated_value << '\n';
#endif
  return interpolated_value;
}

double interpolate_value(bool normal,
                         double first_value,
                         double second_value,
                         double time_diff_sec,
                         double time_diff_to_timestep_sec)
{
  if (normal)
    return interpolate_normal(first_value, second_value, time_diff_sec, time_diff_to_timestep_sec);

  return interpolate_mod_360(first_value, second_value, time_diff_sec, time_diff_to_timestep_sec);
}

Fmi::TimePeriod extract_subvector_timeperiod(const DataVector& data,
                                             const Fmi::DateTime& startTime,
                                             const Fmi::DateTime& endTime)
{
  auto firstTimestamp =
      ((startTime == not_a_date_time || startTime < data[0].time) ? data[0].time : startTime);
  auto lastTimestamp = ((endTime == not_a_date_time || endTime > data[data.size() - 1].time)
                            ? data[data.size() - 1].time
                            : endTime);

  return {firstTimestamp, lastTimestamp + Fmi::Microseconds(1)};
}

void extract_subvector_weighted_segment(DataVector& subvector,
                                        const Fmi::TimePeriod& query_period,
                                        const DataItem& item1,
                                        const DataItem& item2)
{
  // iterate through the data vector and sort out periods and corresponding weights

  // period between two timesteps
  Fmi::TimePeriod timestep_period(item1.time, item2.time + Fmi::Microseconds(1));
  // if timestep period is inside the queried period handle it

  if (query_period.intersects(timestep_period))
  {
    // first find out intersecting period
    Fmi::TimePeriod intersection_period(query_period.intersection(timestep_period));
    if (intersection_period.length().total_seconds() == 0)
      return;

    // value changes halfway of timestep, so we have to handle first half and second half of
    // separately
    Fmi::DateTime halfway_time(timestep_period.begin() +
                               Fmi::Seconds(timestep_period.length().total_seconds() / 2));
    if (intersection_period.contains(halfway_time))
    {
      Fmi::TimePeriod first_part_period(intersection_period.begin(),
                                        halfway_time + Microseconds(1));
      Fmi::TimePeriod second_part_period(halfway_time, intersection_period.end());
      subvector.emplace_back(item1.time, item1.value, first_part_period.length().total_seconds());
      subvector.emplace_back(item2.time, item2.value, second_part_period.length().total_seconds());
    }
    else
    {
      if (intersection_period.begin() > halfway_time)  // intersection_period is in the second half
        subvector.emplace_back(
            item2.time, item2.value, intersection_period.length().total_seconds());
      else  // intersection_period must be in the first half
        subvector.emplace_back(
            item1.time, item1.value, intersection_period.length().total_seconds());
    }
  }
}

bool extract_subvector(const DataVector& data,
                       DataVector& subvector,
                       const Fmi::DateTime& startTime,
                       const Fmi::DateTime& endTime,
                       double itsMissingValue,
                       bool itsWeights)
{
  try
  {
    // if startTime is later than endTime return empty vector
    if ((startTime != not_a_date_time && endTime != not_a_date_time) && startTime > endTime)
      return false;

    auto query_period = extract_subvector_timeperiod(data, startTime, endTime);

    // if there is only one element in the vector
    if (data.size() == 1)
    {
      if (query_period.contains(data[0].time))
      {
        if (data[0].value == itsMissingValue)
          return false;
        subvector.emplace_back(data[0].time, data[0].value, 1.0);
      }
      // A single value outside the period gives no data, as with longer vectors
      return !subvector.empty();
    }

#ifdef MYDEBUG
    std::cout << "query_period: " << query_period << '\n';
#endif

    for (auto iter = data.begin(); iter != data.end(); iter++)
    {
      if (iter->value == itsMissingValue)
      {
        subvector.clear();
        return false;
      }

      if (!itsWeights)
      {
        if (query_period.contains(iter->time))
          subvector.push_back(*iter);
      }
      else
      {
        if ((iter + 1) != data.end())
        {
          const auto& item1 = *iter;
          const auto& item2 = *(iter + 1);
          extract_subvector_weighted_segment(subvector, query_period, item1, item2);
        }
      }
    }

    return !subvector.empty();
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

// ----------------------------------------------------------------------
/*!
 * \brief Sorted values where each value is repeated as many times as its weight says
 *
 * The weights are durations in seconds, hence a vector with the repeated values would have
 * for example 86400 elements for one day of data, no matter how few the values are. The
 * elements of that sorted vector are found here from the cumulative counts of the sorted
 * distinct values instead.
 */
// ----------------------------------------------------------------------

class RepeatedValues
{
 public:
  RepeatedValues(const DataVector& data, bool useWeights)
  {
    itsValues.reserve(data.size());
    for (const DataItem& item : data)
    {
      const auto count = static_cast<std::size_t>(useWeights ? item.weight : 1.0);
      if (count > 0)
        itsValues.emplace_back(item.value, count);
    }
    std::sort(itsValues.begin(),
              itsValues.end(),
              [](const Value& a, const Value& b) { return a.first < b.first; });

    // Convert the counts to the number of elements up to and including each value
    for (auto& value : itsValues)
    {
      itsSize += value.second;
      value.second = itsSize;
    }
  }

  std::size_t size() const { return itsSize; }

  // The element at the given position of the sorted vector of repeated values
  double operator[](std::size_t pos) const
  {
    const auto it = std::upper_bound(itsValues.begin(),
                                     itsValues.end(),
                                     pos,
                                     [](std::size_t p, const Value& v) { return p < v.second; });
    return it->first;
  }

 private:
  using Value = std::pair<double, std::size_t>;
  std::vector<Value> itsValues;
  std::size_t itsSize = 0;
};

}  // namespace

Stat::Stat(double theMissingValue /*= numeric_limits<double>::quiet_NaN()*/)
    : itsMissingValue(theMissingValue), itsWeights(true)
{
}

Stat::Stat(DataVector theValues, double theMissingValue /*= numeric_limits<double>::quiet_NaN()*/)
    : itsData(std::move(theValues)), itsMissingValue(theMissingValue), itsWeights(true)
{
  try
  {
    calculate_weights();
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

Stat::Stat(const std::vector<double>& theValues,
           double theMissingValue /*= std::numeric_limits<double>::quiet_NaN()*/)
    : itsMissingValue(theMissingValue)
{
  try
  {
    addData(theValues);
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

Stat::Stat(const LocalTimeValueVector& theValues,
           double theMissingValue /*= std::numeric_limits<double>::quiet_NaN()*/)
    : itsMissingValue(theMissingValue), itsWeights(true)

{
  try
  {
    for (const LocalTimeValue& item : theValues)
    {
      itsData.emplace_back(item.first.utc_time(), item.second);
    }
    calculate_weights();
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

Stat::Stat(const TimeValueVector& theValues,
           double theMissingValue /*= std::numeric_limits<double>::quiet_NaN(*/)
    : itsMissingValue(theMissingValue), itsWeights(true)
{
  try
  {
    for (const TimeValue& item : theValues)
    {
      itsData.emplace_back(item.first, item.second);
    }
    calculate_weights();
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void Stat::setData(const DataVector& theValues)
{
  try
  {
    itsData = theValues;
    calculate_weights();
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void Stat::addData(double theValue)
{
  try
  {
    itsData.emplace_back(not_a_date_time, theValue);
    calculate_weights();
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void Stat::addData(const Fmi::LocalDateTime& theTime, double theValue)
{
  try
  {
    itsData.emplace_back(theTime.utc_time(), theValue);
    calculate_weights();
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void Stat::addData(const Fmi::DateTime& theTime, double theValue)
{
  try
  {
    itsData.emplace_back(theTime, theValue);
    calculate_weights();
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void Stat::addData(const vector<double>& theValues)
{
  try
  {
    for (double value : theValues)
      itsData.emplace_back(not_a_date_time, value);

    calculate_weights();
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void Stat::addData(const DataItem& theValue)
{
  try
  {
    itsData.push_back(theValue);
    calculate_weights();
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void Stat::clear()
{
  try
  {
    itsData.clear();
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}
// time in Fmi::Seconds is used as a weight
double Stat::integ(const Fmi::DateTime& startTime /*= not_a_date_time */,
                   const Fmi::DateTime& endTime /*= not_a_date_time */) const
{
  try
  {
#ifdef MYDEBUG
    std::cout << "integ(" << startTime << ", " << endTime << ")\n";
#endif
    DataVector subvector;

    if (!get_subvector(subvector, startTime, endTime))
      return itsMissingValue;

    accumulator_set<double, stats<tag::sum>, double> acc;

    for (const DataItem& item : subvector)
    {
      acc(item.value, weight = item.weight);
    }

    if (itsDegrees)
      return fmod(boost::accumulators::sum(acc), MODULO_VALUE_360) / 3600.0;

    return boost::accumulators::sum(acc) / 3600.0;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

// weight is always 1.0
double Stat::sum(const Fmi::DateTime& startTime /*= not_a_date_time */,
                 const Fmi::DateTime& endTime /*= not_a_date_time */) const
{
  try
  {
#ifdef MYDEBUG
    std::cout << "sum(" << startTime << ", " << endTime << ")\n";
#endif
    DataVector subvector;

    if (!get_subvector(subvector, startTime, endTime))
      return itsMissingValue;

    accumulator_set<double, stats<tag::sum>, double> acc;

    for (const DataItem& item : subvector)
    {
      acc(item.value, weight = 1.0);
    }

    if (itsDegrees)
      return fmod(boost::accumulators::sum(acc), MODULO_VALUE_360);

    return boost::accumulators::sum(acc);
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

double Stat::min(const Fmi::DateTime& startTime /*= not_a_date_time */,
                 const Fmi::DateTime& endTime /*= not_a_date_time */) const
{
  try
  {
#ifdef MYDEBUG
    std::cout << "min(" << startTime << ", " << endTime << ")\n";
#endif
    DataVector subvector;

    if (!get_subvector(subvector, startTime, endTime) || subvector.empty())
      return itsMissingValue;

    return std::min_element(subvector.begin(), subvector.end(), comp_value)->value;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

double Stat::mean(const Fmi::DateTime& startTime /*= not_a_date_time */,
                  const Fmi::DateTime& endTime /*= not_a_date_time */) const
{
  try
  {
#ifdef MYDEBUG
    std::cout << "mean(" << startTime << ", " << endTime << ")\n";
#endif
    DataVector subvector;

    if (!get_subvector(subvector, startTime, endTime))
      return itsMissingValue;

    if (itsDegrees)
    {
      // The directions are unwrapped and weighted as in the plain mean below
      double previousDirection = 0;
      double directionSum = 0;
      double weightSum = 0;
      for (unsigned int i = 0; i < subvector.size(); i++)
      {
        const double w = (itsWeights ? subvector[i].weight : 1.0);
        if (i == 0)
        {
          directionSum = w * subvector[i].value;
          previousDirection = subvector[i].value;
        }
        else
        {
          double diff = subvector[i].value - previousDirection;
          double direction = previousDirection + diff;

          if (diff < -MODULO_VALUE_360 / 2.0)
            direction += MODULO_VALUE_360;
          else if (diff > MODULO_VALUE_360 / 2.0)
            direction -= MODULO_VALUE_360;

          directionSum += w * direction;
          previousDirection = direction;
        }
        weightSum += w;
      }

      double mean = directionSum / weightSum;
      mean -= (MODULO_VALUE_360 * floor(mean / MODULO_VALUE_360));
      return mean;
    }

    accumulator_set<double, stats<tag::weighted_mean>, double> acc;
    for (const DataItem& item : subvector)
      acc(item.value, weight = (itsWeights ? item.weight : 1.0));

    return boost::accumulators::mean(acc);
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

double Stat::circlemean(const Fmi::DateTime& startTime /*= not_a_date_time */,
                        const Fmi::DateTime& endTime /*= not_a_date_time */) const
{
  try
  {
#ifdef MYDEBUG
    std::cout << "circlemean(" << startTime << ", " << endTime << ")\n";
#endif
    DataVector subvector;

    if (!get_subvector(subvector, startTime, endTime))
      return itsMissingValue;

    // circlemean is unreliable when the unit circle mean radius becomes small. You get radius under
    // 0.5 already when spanning about 225 degrees with uniform angle distribution, but still the
    // wind would be mostly from that side instead of the other, and hence "mean" does have a
    // meaning.

    const double bad_variance_radius_limit = 0.5;

    double xsum = 0;
    double ysum = 0;
    int n = 0;

    for (auto& i : subvector)
    {
      auto rad = i.value * M_PI / 180;
      xsum += cos(rad);
      ysum += sin(rad);
      ++n;
    }

    auto xmean = xsum / n;  // atan2 would not need this, but this is good for debugging
    auto ymean = ysum / n;

    auto cmean = atan2(ymean, xmean);
    auto r = std::sqrt(xmean * xmean + ymean * ymean);

    if (r < bad_variance_radius_limit)
      return itsMissingValue;

    auto deg = cmean * 180 / M_PI;
    if (deg < 0)
      deg += 360;
    return deg;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

double Stat::max(const Fmi::DateTime& startTime /*= not_a_date_time */,
                 const Fmi::DateTime& endTime /*= not_a_date_time */) const
{
  try
  {
#ifdef MYDEBUG
    std::cout << "max(" << startTime << ", " << endTime << ")\n";
#endif
    DataVector subvector;

    if (!get_subvector(subvector, startTime, endTime) || subvector.empty())
      return itsMissingValue;

    return std::max_element(subvector.begin(), subvector.end(), comp_value)->value;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

double Stat::change(const Fmi::DateTime& startTime /*= not_a_date_time */,
                    const Fmi::DateTime& endTime /*= not_a_date_time */) const
{
  try
  {
#ifdef MYDEBUG
    std::cout << "change(" << startTime << ", " << endTime << ")\n";
#endif
    DataVector subvector;

    // Weighted extraction would duplicate every interior sample, change needs the samples as is
    if (!get_subvector(subvector, startTime, endTime, false) || subvector.empty())
      return itsMissingValue;

    if (itsDegrees)
    {
      double previousValue = 0;
      double cumulativeChange = 0;
      for (unsigned int i = 0; i < subvector.size(); i++)
      {
        if (i > 0)
        {
          double diff = subvector[i].value - previousValue;
          if (diff < -MODULO_VALUE_360 / 2.0)
            cumulativeChange += diff + MODULO_VALUE_360;
          else if (diff > MODULO_VALUE_360 / 2.0)
            cumulativeChange += diff - MODULO_VALUE_360;
          else
            cumulativeChange += diff;
        }
        previousValue = subvector[i].value;
      }
      return cumulativeChange;
    }

    double firstValue(subvector.begin()->value);
    double lastValue((subvector.end() - 1)->value);

    return lastValue - firstValue;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

double Stat::trend(const Fmi::DateTime& startTime /*= not_a_date_time */,
                   const Fmi::DateTime& endTime /*= not_a_date_time */) const
{
  try
  {
#ifdef MYDEBUG
    std::cout << "trend(" << startTime << ", " << endTime << ")\n";
#endif
    DataVector subvector;

    // Weighted extraction would duplicate every interior sample and add zero changes between the
    // copies, limiting the trend of hourly data within +-1h to {-66.7, 0, 66.7}
    if (!get_subvector(subvector, startTime, endTime, false) || subvector.size() <= 1)
      return itsMissingValue;

    long positiveChanges(0);
    long negativeChanges(0);
    double lastValue = 0;

    for (auto iter = subvector.begin(); iter != subvector.end(); iter++)
    {
      if (iter != subvector.begin())
      {
        if (itsDegrees)
        {
          const double diff = iter->value - lastValue;
          if (diff < -MODULO_VALUE_360 / 2.0)
            ++positiveChanges;
          else if (diff > MODULO_VALUE_360 / 2.0)
            ++negativeChanges;
          else if (diff < 0)
            ++negativeChanges;
          else if (diff > 0)
            ++positiveChanges;
        }
        else
        {
          if (iter->value > lastValue)
            ++positiveChanges;
          else if (iter->value < lastValue)
            ++negativeChanges;
        }
      }
      lastValue = iter->value;
    }

    return static_cast<double>(positiveChanges - negativeChanges) /
           static_cast<double>(subvector.size() - 1) * 100.0;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

unsigned int Stat::count(double lowerLimit,
                         double upperLimit,
                         const Fmi::DateTime& startTime /*= not_a_date_time */,
                         const Fmi::DateTime& endTime /*= not_a_date_time */) const
{
  try
  {
#ifdef MYDEBUG
    std::cout << "count(" << lowerLimit << ", " << upperLimit << ", " << startTime << ", "
              << endTime << ")\n";
#endif
    DataVector subvector;

    // Casting NaN (the default missing value) to an integer would be undefined
    if (!get_subvector(subvector, startTime, endTime, false))
      return std::isnan(itsMissingValue) ? 0 : static_cast<unsigned int>(itsMissingValue);

    unsigned int occurrences = 0;

    for (const DataItem& item : subvector)
      if (item.value >= lowerLimit && item.value <= upperLimit)
        occurrences++;

    return occurrences;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

double Stat::percentage(double lowerLimit,
                        double upperLimit,
                        const Fmi::DateTime& startTime /*= not_a_date_time */,
                        const Fmi::DateTime& endTime /*= not_a_date_time */) const
{
  try
  {
#ifdef MYDEBUG
    std::cout << "percentage(" << lowerLimit << ", " << upperLimit << ", " << startTime << ", "
              << endTime << ")\n";
#endif
    DataVector subvector;

    if (!get_subvector(subvector, startTime, endTime))
      return itsMissingValue;

    double occurrences = 0;
    double total_count = 0;

    for (const DataItem& item : subvector)
    {
      if (item.value >= lowerLimit && item.value <= upperLimit)
        occurrences += (itsWeights ? item.weight : 1);
      total_count += (itsWeights ? item.weight : 1);
    }

    if (total_count == 0)
      return itsMissingValue;

    if (occurrences == 0)
      return 0.0;

    return 100.0 * occurrences / total_count;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

double Stat::median(const Fmi::DateTime& startTime /*= not_a_date_time */,
                    const Fmi::DateTime& endTime /*= not_a_date_time */) const
{
  try
  {
#ifdef MYDEBUG
    std::cout << "median(" << startTime << ", " << endTime << ")\n";
#endif
    DataVector subvector;

    if (!get_subvector(subvector, startTime, endTime) || subvector.empty())
      return itsMissingValue;

    if (subvector.size() == 1)
      return subvector[0].value;

    // Weights repeat the values
    const RepeatedValues values(subvector, itsWeights);
    const std::size_t vector_size = values.size();

    if (vector_size == 0)
      return itsMissingValue;

    if (vector_size % 2 == 0)
      return (values[(vector_size / 2) - 1] + values[vector_size / 2]) / 2.0;

    return values[vector_size / 2];
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

double Stat::percentile(double p,
                        const Fmi::DateTime& startTime /*= not_a_date_time */,
                        const Fmi::DateTime& endTime /*= not_a_date_time */) const
{
  try
  {
    DataVector subvector;

    if (!get_subvector(subvector, startTime, endTime) || subvector.empty())
      return itsMissingValue;

    // Weights repeat the values, as in median()
    const RepeatedValues values(subvector, itsWeights);

    if (values.size() == 0)
      return itsMissingValue;

    const double pos = std::clamp(p, 0.0, 100.0) / 100.0 * static_cast<double>(values.size() - 1);
    const auto lo = static_cast<std::size_t>(std::floor(pos));
    const auto hi = static_cast<std::size_t>(std::ceil(pos));
    return values[lo] + (values[hi] - values[lo]) * (pos - static_cast<double>(lo));
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

double Stat::variance(const Fmi::DateTime& startTime /*= not_a_date_time */,
                      const Fmi::DateTime& endTime /*= not_a_date_time */) const
{
  try
  {
#ifdef MYDEBUG
    std::cout << "variance(" << startTime << ", " << endTime << ")\n";
#endif
    DataVector subvector;

    if (!get_subvector(subvector, startTime, endTime) || subvector.empty())
      return itsMissingValue;

    accumulator_set<double, stats<tag::variance>, double> acc;

    for (const DataItem& item : subvector)
    {
      acc(item.value, weight = (itsWeights ? item.weight : 1.0));
    }

    auto var = boost::accumulators::variance(acc);
    auto n = subvector.size();
    if (n < 2)
      return 0;
    return var * n / (n - 1);
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

double Stat::stddev(const Fmi::DateTime& startTime /*= not_a_date_time */,
                    const Fmi::DateTime& endTime /*= not_a_date_time */) const
{
  try
  {
#ifdef MYDEBUG
    std::cout << "stddev(" << startTime << ", " << endTime << ")\n";
#endif
    if (itsDegrees)
      return stddev_dir(startTime, endTime);

    return sqrt(variance(startTime, endTime));
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

/*
 * The modular standard deviation is calculated using the Mitsuta algorithm
 * for wind direction standard deviations.
 *
 * Reference: Mori, Y., 1986.<br>
 * <em>Evaluation of Several Single-Pass Estimators of the StandardDeviation and
 *     the Standard Deviation of Wind Direction.</em><br>
 * J Climate Appl. Metro., 25, 1387-1397.
 *
 * Some information can also be found with Google (Mitsuta wind direction).
 */

double Stat::stddev_dir(const Fmi::DateTime& startTime /*= not_a_date_time */,
                        const Fmi::DateTime& endTime /*= not_a_date_time */) const
{
  try
  {
#ifdef MYDEBUG
    std::cout << "stddev_dir(" << startTime << ", " << endTime << ")\n";
#endif

    DataVector subvector;

    if (!get_subvector(subvector, startTime, endTime) || subvector.empty())
      return itsMissingValue;

    // The directions are weighted as in the plain variance
    double sum = 0;
    double squaredSum = 0;
    double weightSum = 0;
    double previousDirection = 0;
    for (unsigned int i = 0; i < subvector.size(); i++)
    {
      const double w = (itsWeights ? subvector[i].weight : 1.0);
      weightSum += w;
      if (i == 0)
      {
        sum = w * subvector[i].value;
        squaredSum = w * subvector[i].value * subvector[i].value;
        previousDirection = subvector[i].value;
      }
      else
      {
        double diff = subvector[i].value - previousDirection;
        double dir = previousDirection + diff;
        if (diff < -MODULO_VALUE_360 / 2.0)
        {
          while (dir < MODULO_VALUE_360 / 2.0)
            dir += MODULO_VALUE_360;
        }
        else if (diff > MODULO_VALUE_360 / 2.0)
        {
          while (dir > MODULO_VALUE_360 / 2.0)
            dir -= MODULO_VALUE_360;
        }
        sum += w * dir;
        squaredSum += w * dir * dir;
        previousDirection = dir;
      }
    }
    auto n = subvector.size();
    double tmp = squaredSum / weightSum - (sum / weightSum) * (sum / weightSum);  // population
    if (tmp < 0 || n < 2)
      return 0.0;

    return sqrt(tmp * n / (n - 1));  // sample standard deviation
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

double Stat::nearest(const Fmi::DateTime& timestep,
                     const Fmi::DateTime& startTime /*= not_a_date_time */,
                     const Fmi::DateTime& endTime /*= not_a_date_time */) const
{
  try
  {
#ifdef MYDEBUG
    std::cout << "nearest(" << timestep << ", " << startTime << ", " << endTime << ")\n";
#endif

    if (timestep == not_a_date_time)
      return itsMissingValue;

    DataVector subvector;

    if (!get_subvector(subvector, startTime, endTime, false) || subvector.empty())
      return itsMissingValue;

    if (subvector.size() == 1)
      return subvector[0].value;

    double nearest_value = itsMissingValue;
    long nearest_seconds = -1;

    for (unsigned int i = 0; i < subvector.size(); i++)
    {
      if (i == 0 || abs((subvector[i].time - timestep).total_seconds()) < nearest_seconds)
      {
        nearest_value = subvector[i].value;
        nearest_seconds = abs((subvector[i].time - timestep).total_seconds());
      }
    }

    return nearest_value;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

// Do linear inter-/extrapolation
double Stat::interpolate(const Fmi::DateTime& timestep,
                         const Fmi::DateTime& startTime /*= not_a_date_time */,
                         const Fmi::DateTime& endTime /*= not_a_date_time */) const
{
  try
  {
#ifdef MYDEBUG
    std::cout << "interpolate(" << timestep << ", " << startTime << ", " << endTime << ")\n";
#endif

    if (timestep == not_a_date_time)
      return itsMissingValue;

    DataVector subvector;

    if (!get_subvector(subvector, startTime, endTime, false))
      return itsMissingValue;

    // If there is only one timestep in the data and it is the same as requested we return the value
    if (subvector.size() == 1 && subvector.at(0).time == timestep)
      return subvector.at(0).value;

    // There must be at least two timesteps with valid values in order to interpolate
    if (subvector.size() == 2 &&
        (subvector.at(0).value == itsMissingValue || subvector.at(1).value == itsMissingValue))
      return itsMissingValue;

    std::vector<int> indicator_vector;  // -1 indicates earliter, + 1 later than requested timestep

    for (const auto& val : subvector)
    {
      if (val.value == itsMissingValue)
        continue;
      if (val.time < timestep)
        indicator_vector.push_back(-1);
      else if (val.time > timestep)
        indicator_vector.push_back(1);
      else if (val.time == timestep)
        return val.value;  // Exact timestep found
    }

    if (indicator_vector.size() < 2)
      return itsMissingValue;

    Fmi::DateTime first_time = Fmi::DateTime::NOT_A_DATE_TIME;
    Fmi::DateTime second_time = Fmi::DateTime::NOT_A_DATE_TIME;
    double first_value = itsMissingValue;
    double second_value = itsMissingValue;
    double time_diff_to_timestep_sec = 0.0;
    if (indicator_vector.back() == -1)
    {
      // All timesteps are earlier -> extrapolate to the future
      int last_index = indicator_vector.size() - 1;
      first_time = subvector.at(last_index - 1).time;
      second_time = subvector.at(last_index).time;
      first_value = subvector.at(last_index - 1).value;
      second_value = subvector.at(last_index).value;
      time_diff_to_timestep_sec = (timestep - first_time).total_seconds();
    }
    else if (indicator_vector.front() == 1)
    {
      // All timesteps are later -> extrapolate to the past
      first_time = subvector.at(0).time;
      second_time = subvector.at(1).time;
      first_value = subvector.at(0).value;
      second_value = subvector.at(1).value;
      time_diff_to_timestep_sec = (timestep - first_time).total_seconds();
    }
    else
    {
      // Interpolate between timesteps
      for (unsigned int i = 1; i < indicator_vector.size(); i++)
      {
        if (indicator_vector.at(i - 1) == -1 && indicator_vector.at(i) == 1)
        {
          first_time = subvector.at(i - 1).time;
          second_time = subvector.at(i).time;
          first_value = subvector.at(i - 1).value;
          second_value = subvector.at(i).value;
          time_diff_to_timestep_sec = (timestep - first_time).total_seconds();
          break;
        }
      }
    }

    double time_diff_sec = (second_time - first_time).total_seconds();
    bool normal = !itsDegrees;
    return interpolate_value(
        normal, first_value, second_value, time_diff_sec, time_diff_to_timestep_sec);
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

bool Stat::get_subvector(DataVector& subvector,
                         const Fmi::DateTime& startTime /*= not_a_date_time*/,
                         const Fmi::DateTime& endTime /*= not_a_date_time*/,
                         bool useWeights /*= true*/) const
{
  try
  {
    // No data, the result is the missing value
    if (itsData.empty())
      return false;

    if (invalid_timestamps())
    {
      if (startTime != not_a_date_time || endTime != not_a_date_time)
      {
        throw Fmi::Exception(
            BCP, "Error: startTime or endTime defined, but data contains invalid timestamps!");
      }

      for (const auto& val : itsData)
      {
        if (val.value == itsMissingValue)
          return false;
        subvector.push_back(val);
      }
      return true;
    }
    bool applyWeights = (useWeights ? itsWeights : false);
    return extract_subvector(itsData, subvector, startTime, endTime, itsMissingValue, applyWeights);
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void Stat::calculate_weights()
{
  try
  {
    if (itsData.size() == 1)
    {
      itsData[0].weight = 1.0;
      return;
    }

    bool invalidTimestampsFound = invalid_timestamps();

    if (!invalidTimestampsFound)
      sort(itsData.begin(), itsData.end(), comp_time);

    for (unsigned int i = 0; i < itsData.size(); i++)
    {
      if (invalidTimestampsFound)
      {
        itsData[i].weight = 1.0;
      }
      else
      {
        if (i == 0)
        {
          Fmi::TimeDuration dur(itsData[i + 1].time - itsData[i].time);
          itsData[i].weight = dur.total_seconds() * 0.5;
        }
        else if (i == itsData.size() - 1)
        {
          Fmi::TimeDuration dur(itsData[i].time - itsData[i - 1].time);
          itsData[i].weight = dur.total_seconds() * 0.5;
        }
        else
        {
          Fmi::TimeDuration dur_prev(itsData[i].time - itsData[i - 1].time);
          Fmi::TimeDuration dur_next(itsData[i + 1].time - itsData[i].time);
          itsData[i].weight = (dur_prev.total_seconds() * 0.5) + (dur_next.total_seconds() * 0.5);
        }
      }
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

bool Stat::invalid_timestamps() const
{
  try
  {
    for (const DataItem& item : itsData)
    {
      if (item.time == not_a_date_time)
      {
        return true;
      }
    }

    return false;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

std::ostream& operator<<(std::ostream& os, const DataItem& item)
{
  try
  {
    os << "timestamp = " << item.time << "\nvalue = " << item.value << "ņweight = " << item.weight
       << '\n';

    return os;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

}  // namespace Stat
}  // namespace TimeSeries
}  // namespace SmartMet
