// JSON for the local web page and CSV downloads. Missing values are JSON null
// and empty CSV fields, never 0, so a missing number cannot look like a reading.
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "monitor.h"

namespace tp {

std::string json_escape(const std::string& s);
std::string json_num(double v, int decimals);  // "null" for NAN/inf
std::string csv_num(double v, int decimals);   // "" for NAN/inf
std::string iso_utc(uint32_t epoch);           // "" when 0 (clock not set)
std::string cycle_flag_names(uint16_t flags);

std::string status_json(const Monitor& m, double t);
// The last n stored day records (oldest first) plus today's partial day.
std::string days_json(const Monitor& m, double t, int n);

using LineSink = std::function<void(const std::string&)>;
void cycles_csv(const Monitor& m, const LineSink& sink);
void days_csv(const Monitor& m, double t, const LineSink& sink);

}  // namespace tp
