
#include "DataFilter.h"
#include <boost/algorithm/string.hpp>
#include <macgyver/Exception.h>
#include <macgyver/StringConversion.h>
#include <cmath>
#include <cstdio>
#include <list>
#include <map>
#include <utility>
#include <vector>

namespace SmartMet
{
namespace TimeSeries
{
namespace
{
enum class ComparisonType
{
  LT,
  LE,
  EQ,
  GE,
  GT
};

enum class JoinType
{
  AND,
  OR
};

std::vector<const char*> comparison_str{"lt", "le", "eq", "ge", "gt"};
std::vector<const char*> comparison_sql{" < ", " <= ", " = ", " >= ", " > "};

struct Comparison
{
  int value;
  ComparisonType cmp;
  JoinType join;
};

// A filter is a list of alternatives, each of which is a list of comparisons that must all
// hold. We keep the alternatives with several comparisons (AND) at the front.
using Comparisons = std::list<std::list<Comparison>>;

ComparisonType parse_comparison(const std::string& str)
{
  if (str == "lt")
    return ComparisonType::LT;
  if (str == "le")
    return ComparisonType::LE;
  if (str == "eq")
    return ComparisonType::EQ;
  if (str == "ge")
    return ComparisonType::GE;
  if (str == "gt")
    return ComparisonType::GT;
  throw Fmi::Exception(BCP, "Invalid data comparison operator '" + str + "'");
}

JoinType parse_join(const std::string& str)
{
  if (str == "OR")
    return JoinType::OR;
  if (str == "AND")
    return JoinType::AND;
  throw Fmi::Exception(BCP, "Invalid logical expression '" + str + "'");
}

int str2number(const std::string& numstr)
{
  try
  {
    return Fmi::stoi(numstr);
  }
  catch (...)
  {
    return floor(Fmi::stod(numstr));
  }
}

}  // namespace

class DataFilter::Impl
{
 public:
  void addDataFilter(const std::string& name, const std::string& filter_str)
  {
    try
    {
      std::vector<std::string> parts;
      boost::algorithm::split(parts, filter_str, boost::algorithm::is_any_of(" "));

      if (parts.size() == 1)
        filtermap[name].push_back(
            {Comparison{str2number(parts[0]), ComparisonType::EQ, JoinType::OR}});
      else if (parts.size() == 2)
        filtermap[name].push_back(
            {Comparison{str2number(parts[1]), parse_comparison(parts[0]), JoinType::OR}});
      else if (parts.size() == 5)
      {
        // "lt X OR gt X" etc
        auto cmp1 = parse_comparison(parts[0]);
        auto val1 = str2number(parts[1]);
        auto join = parse_join(parts[2]);
        auto cmp2 = parse_comparison(parts[3]);
        auto val2 = str2number(parts[4]);
        // An AND pair is a single alternative, the parts of an OR are alternatives of their own
        if (join == JoinType::AND)
        {
          filtermap[name].push_front({Comparison{val2, cmp2, join}, Comparison{val1, cmp1, join}});
        }
        else
        {
          filtermap[name].push_back({Comparison{val1, cmp1, join}});
          filtermap[name].push_back({Comparison{val2, cmp2, join}});
        }
      }
      else
        throw Fmi::Exception(BCP, "Incorrect number of elements in data comparison expression")
            .addParameter("size", Fmi::to_string(parts.size()));
    }
    catch (...)
    {
      throw Fmi::Exception::Trace(BCP, "Invalid data comparison expression '" + filter_str + "'");
    }
  }

  bool exist(const std::string& name) const { return filtermap.find(name) != filtermap.end(); }

  bool empty() const { return filtermap.empty(); }

  bool valueOK(const std::string& name, int val) const
  {
    const auto pos = filtermap.find(name);

    // Value is ok if there is no filter for the parameter
    if (pos == filtermap.end())
      return true;

    // The value is ok if all comparisons of any alternative are true

    for (const auto& alternative : pos->second)
    {
      bool result = true;

      for (const auto& comp : alternative)
      {
        bool flag = true;

        if (comp.cmp == ComparisonType::LT)
          flag = (val < comp.value);
        else if (comp.cmp == ComparisonType::LE)
          flag = (val <= comp.value);
        else if (comp.cmp == ComparisonType::EQ)
          flag = (val == comp.value);
        else if (comp.cmp == ComparisonType::GE)
          flag = (val >= comp.value);
        else
          flag = (val > comp.value);

        result &= flag;
      }

      if (result)
        return true;
    }

    return false;
  }

  void print() const
  {
    for (const auto& name_filters : filtermap)
    {
      printf("NAME = %s\n", name_filters.first.c_str());
      for (const auto& alternative : name_filters.second)
        for (const auto& filter : alternative)
        {
          printf("\t%s %d (%d)\n",
                 comparison_str[static_cast<int>(filter.cmp)],
                 filter.value,
                 int(filter.join));
        }
    }
  }

  std::string getSqlClause(const std::string& name, const std::string& dbfield) const
  {
    std::string ret;

    const auto pos = filtermap.find(name);
    if (pos == filtermap.end())
      return ret;

    // AND binds tighter than OR in SQL, hence the alternatives need no parentheses

    ret += '(';
    for (const auto& alternative : pos->second)
    {
      if (ret != "(")
        ret += " OR ";

      bool first = true;
      for (const auto& filter : alternative)
      {
        if (!first)
          ret += " AND ";
        first = false;
        ret += dbfield;
        ret += comparison_sql[static_cast<int>(filter.cmp)];
        ret += Fmi::to_string(filter.value);
      }
    }
    ret += ')';
    return ret;
  }

 private:
  using FilterMap = std::map<std::string, Comparisons>;
  FilterMap filtermap;
};

DataFilter::~DataFilter() = default;

DataFilter::DataFilter() : impl(new Impl()) {}

void DataFilter::setDataFilter(const std::string& name, const std::string& value)
{
  std::vector<std::string> parts;
  boost::algorithm::split(parts, value, boost::algorithm::is_any_of(","));

  for (const auto& filter : parts)
    impl->addDataFilter(name, filter);
}

bool DataFilter::exist(const std::string& name) const
{
  return impl->exist(name);
}

bool DataFilter::empty() const
{
  return impl->empty();
}

bool DataFilter::valueOK(const std::string& name, int val) const
{
  return impl->valueOK(name, val);
}

std::string DataFilter::getSqlClause(const std::string& name, const std::string& dbfield) const
{
  return impl->getSqlClause(name, dbfield);
}

void DataFilter::print() const
{
  impl->print();
}

}  // namespace TimeSeries
}  // namespace SmartMet
