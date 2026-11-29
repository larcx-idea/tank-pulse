#include "report.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace tp {

std::string json_escape(const std::string& s) {
  std::string o;
  o.reserve(s.size() + 8);
  for (char ch : s) {
    const unsigned char c = static_cast<unsigned char>(ch);
    switch (c) {
      case '"': o += "\\\""; break;
      case '\\': o += "\\\\"; break;
      case '\n': o += "\\n"; break;
      case '\r': o += "\\r"; break;
      case '\t': o += "\\t"; break;
      default:
        if (c < 0x20) {
          char b[8];
          snprintf(b, sizeof b, "\\u%04x", c);
          o += b;
        } else {
          o += static_cast<char>(c);
        }
    }
  }
  return o;
}

std::string json_num(double v, int decimals) {
  if (!std::isfinite(v)) return "null";
  char b[48];
  snprintf(b, sizeof b, "%.*f", decimals, v);
  return b;
}

std::string csv_num(double v, int decimals) {
  if (!std::isfinite(v)) return "";
  char b[48];
  snprintf(b, sizeof b, "%.*f", decimals, v);
  return b;
}

// Days since 1970-01-01 -> civil date (Howard Hinnant's algorithm).
static void civil_from_days(int64_t z, int* y, unsigned* m, unsigned* d) {
  z += 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = static_cast<unsigned>(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int64_t yy = static_cast<int64_t>(yoe) + era * 400;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  *d = doy - (153 * mp + 2) / 5 + 1;
  *m = mp < 10 ? mp + 3 : mp - 9;
  *y = static_cast<int>(yy + (*m <= 2));
}

std::string iso_utc(uint32_t epoch) {
  if (epoch == 0) return "";
  const int64_t days = epoch / 86400;
  const unsigned secs = epoch % 86400;
  int y;
  unsigned mo, d;
  civil_from_days(days, &y, &mo, &d);
  char b[32];
  snprintf(b, sizeof b, "%04d-%02u-%02uT%02u:%02u:%02uZ", y, mo, d, secs / 3600, (secs / 60) % 60, secs % 60);
  return b;
}

std::string cycle_flag_names(uint16_t f) {
  static const char* names[] = {"clean",       "long_run",    "stalled",      "ambiguous",
                                "no_plateau",  "interrupted", "fast_restart", "continuation"};
  static_assert(sizeof(names) / sizeof(names[0]) == 8, "one name per CycleFlags bit");
  std::string o;
  for (int i = 0; i < 8; ++i) {
    if (f & (1u << i)) {
      if (!o.empty()) o += "|";
      o += names[i];
    }
  }
  return o;
}

static std::string finding_names(uint32_t mask) {
  std::string o;
  for (int i = 0; i < static_cast<int>(Code::kCount); ++i) {
    if (mask & (1u << i)) {
      if (!o.empty()) o += "|";
      o += finding_code(static_cast<Code>(i));
    }
  }
  return o;
}

static std::string day_json(const DayRecord& d, uint32_t seq, bool partial) {
  std::string o = "{";
  o += "\"seq\":" + (partial ? std::string("null") : std::to_string(seq));
  o += ",\"partial\":" + std::string(partial ? "true" : "false");
  o += ",\"boot_id\":" + std::to_string(d.boot_id);
  o += ",\"day_index\":" + std::to_string(d.day_index);
  o += ",\"start_uptime_s\":" + std::to_string(d.t_start_s);
  o += ",\"start_utc\":" + (d.epoch_start ? "\"" + iso_utc(d.epoch_start) + "\"" : std::string("null"));
  o += ",\"starts\":" + std::to_string(d.starts);
  o += ",\"clean_refills\":" + std::to_string(d.clean);
  o += ",\"median_run_s\":" + json_num(d.med_run_s, 1);
  o += ",\"median_refill_psi_per_s\":" + json_num(d.med_refill, 4);
  o += ",\"median_cut_in_psi\":" + json_num(d.med_cut_in, 1);
  o += ",\"median_cut_out_psi\":" + json_num(d.med_cut_out, 1);
  o += ",\"min_psi\":" + json_num(d.min_psi, 1);
  o += ",\"max_psi\":" + json_num(d.max_psi, 1);
  o += ",\"valid_pct\":" + json_num(100.0 * d.valid_frac, 1);
  o += ",\"state\":\"" + std::string(overall_code(static_cast<Overall>(d.overall))) + "\"";
  o += ",\"findings\":\"" + finding_names(d.finding_mask) + "\"";
  o += "}";
  return o;
}

std::string status_json(const Monitor& m, double t) {
  const Assessment a = m.assess(t);
  const Monitor::Window w = m.window(t);
  const Monitor::Recent r = m.recent(t);
  const Settings& s = m.settings();
  const Baseline& b = m.baseline();
  const StartLimit lim = start_limit(s.motor, s.custom_max_starts, s.custom_min_run_s);
  const bool fresh = m.last_sample_t() >= 0 && t - m.last_sample_t() <= kStaleAfterS;
  const bool live_ok = fresh && m.live_status() == SampleStatus::Ok;

  std::string o = "{";
  o += "\"device\":\"tank-pulse\",\"fw\":\"" + std::string(kFirmwareVersion) + "\"";
  o += ",\"untested_design\":true";
  o += ",\"disclaimer\":\"Untested design. Not engineering advice; a licensed pump contractor diagnoses.\"";
  o += ",\"uptime_s\":" + json_num(t, 1);
  o += ",\"boot_id\":" + std::to_string(m.boot_id());
  o += ",\"clock_set\":" + std::string(m.clock_set() ? "true" : "false");
  o += ",\"now_utc\":" + (m.clock_set() ? "\"" + iso_utc(m.epoch_at(t)) + "\"" : std::string("null"));
  o += ",\"state\":\"" + std::string(overall_code(a.overall)) + "\"";
  o += ",\"headline\":\"" + json_escape(a.headline) + "\"";
  o += ",\"no_change_days\":" + std::to_string(a.no_change_days);
  o += ",\"findings\":[";
  for (size_t i = 0; i < a.findings.size(); ++i) {
    const Finding& f = a.findings[i];
    if (i) o += ",";
    o += "{\"level\":\"" + std::string(level_code(f.level)) + "\",\"code\":\"" + finding_code(f.code) +
         "\",\"msg\":\"" + json_escape(f.msg) + "\",\"source\":\"" + json_escape(f.source ? f.source : "") + "\"}";
  }
  o += "]";
  o += ",\"live\":{";
  o += "\"reading_usable\":" + std::string(live_ok ? "true" : "false");
  o += ",\"sensor_status\":\"" + std::string(fresh ? sample_status_code(m.live_status()) : "stale") + "\"";
  o += ",\"pressure_psi\":" + (live_ok ? json_num(m.live_pressure(), 1) : std::string("null"));
  o += ",\"supply_v\":" + (fresh ? json_num(m.live_supply_v(), 2) : std::string("null"));
  o += ",\"sample_age_s\":" + (m.last_sample_t() >= 0 ? json_num(t - m.last_sample_t(), 1) : std::string("null"));
  o += ",\"pump_running\":" + std::string(live_ok ? (m.detector().pump_running() ? "true" : "false") : "null");
  o += "}";
  o += ",\"setpoints\":{\"learned\":" + std::string(m.detector().learned() ? "true" : "false");
  o += ",\"cut_in_psi\":" + json_num(m.detector().learned_cut_in(), 1);
  o += ",\"cut_out_psi\":" + json_num(m.detector().learned_cut_out(), 1) + "}";
  o += ",\"window_24h\":{";
  o += "\"coverage_h\":" + json_num(w.coverage_s / 3600.0, 2);
  o += ",\"starts\":" + std::to_string(w.starts);
  o += ",\"max_starts\":" + std::to_string(lim.max_starts_per_24h);
  o += ",\"min_run_s\":" + std::to_string(lim.min_run_s);
  o += ",\"limit_basis\":\"" + json_escape(lim.label) + "\"";
  o += ",\"limit_source\":\"" + json_escape(lim.source) + "\"";
  o += ",\"median_run_s\":" + json_num(w.median_run_s, 1);
  o += "}";
  o += ",\"baseline\":";
  if (b.established) {
    o += "{\"refill_psi_per_s\":" + json_num(b.refill, 4) + ",\"run_s\":" + json_num(b.run, 1) +
         ",\"cut_in_psi\":" + json_num(b.cut_in, 1) + ",\"cut_out_psi\":" + json_num(b.cut_out, 1) +
         ",\"clean_refills\":" + std::to_string(b.n) + ",\"set_utc\":" +
         (b.established_epoch ? "\"" + iso_utc(b.established_epoch) + "\"" : std::string("null")) + "}";
  } else {
    o += "null";
  }
  o += ",\"learning\":{\"clean_refills\":" + std::to_string(m.learn_clean()) + ",\"days\":" +
       std::to_string(m.learn_days()) + "}";
  o += ",\"recent\":{\"clean_refills_3d\":" + std::to_string(r.n) + ",\"refill_psi_per_s\":" + json_num(r.refill, 4) +
       ",\"run_s\":" + json_num(r.run, 1) + ",\"cut_in_psi\":" + json_num(r.cut_in, 1) +
       ",\"cut_out_psi\":" + json_num(r.cut_out, 1) + "}";
  o += ",\"settings\":{\"motor\":\"" + std::string(motor_class_code(s.motor)) + "\"";
  o += ",\"custom_max_starts\":" + std::to_string(s.custom_max_starts);
  o += ",\"custom_min_run_s\":" + std::to_string(s.custom_min_run_s);
  o += ",\"refill_decline_pct\":" + json_num(s.refill_decline_pct, 0);
  o += ",\"full_scale_psi\":" + json_num(s.cal.full_scale_psi, 2);
  o += ",\"ratiometric\":" + std::string(s.cal.ratiometric ? "true" : "false");
  o += ",\"zeroed\":" + std::string(s.cal.zeroed ? "true" : "false");
  o += ",\"spanned\":" + std::string(s.cal.spanned ? "true" : "false");
  o += ",\"zero_ratio\":" + json_num(s.cal.zero_ratio, 5);
  o += ",\"span\":" + json_num(s.cal.span, 4) + "}";
  const RecordLog* cl = m.cycle_log();
  const RecordLog* dl = m.day_log();
  o += ",\"log\":{\"cycles_stored\":" + std::to_string(cl ? cl->stored() : 0) +
       ",\"cycles_capacity\":" + std::to_string(cl ? cl->capacity() : 0) +
       ",\"cycles_overwritten\":" + std::to_string(cl ? cl->overwritten() : 0) +
       ",\"days_stored\":" + std::to_string(dl ? dl->stored() : 0) +
       ",\"days_overwritten\":" + std::to_string(dl ? dl->overwritten() : 0) +
       ",\"corrupt_slots\":" + std::to_string((cl ? cl->corrupt() : 0) + (dl ? dl->corrupt() : 0)) +
       ",\"skipped_slots\":" + std::to_string((cl ? cl->skipped() : 0) + (dl ? dl->skipped() : 0)) +
       ",\"write_failures\":" + std::to_string((cl ? cl->failed_appends() : 0) + (dl ? dl->failed_appends() : 0)) +
       ",\"formatted_at_boot\":" + std::string(m.log_formatted() ? "true" : "false") + "}";
  o += "}";
  return o;
}

std::string days_json(const Monitor& m, double t, int n) {
  std::string o = "{\"days\":[";
  bool first = true;
  const RecordLog* dl = m.day_log();
  if (dl && dl->last_seq() > 0 && n > 0) {
    const uint32_t last = dl->last_seq();
    uint32_t lo = last >= static_cast<uint32_t>(n) ? last - n + 1 : 1;
    if (lo < dl->first_seq()) lo = dl->first_seq();
    DayRecord d;
    for (uint32_t q = lo; q <= last; ++q) {
      if (!dl->read_seq(q, &d)) continue;
      if (!first) o += ",";
      o += day_json(d, q, false);
      first = false;
    }
  }
  if (!first) o += ",";
  o += day_json(m.today(t), 0, true);
  o += "]}";
  return o;
}

void cycles_csv(const Monitor& m, const LineSink& sink) {
  sink("seq,boot_id,start_uptime_s,start_utc,cut_in_psi,cut_out_psi,pump_on_s,refill_psi_per_s,draw_s,clean,flags\n");
  const RecordLog* cl = m.cycle_log();
  if (!cl || cl->last_seq() == 0) return;
  CycleRecord r;
  for (uint32_t q = cl->first_seq(); q <= cl->last_seq(); ++q) {
    if (!cl->read_seq(q, &r)) continue;
    std::string line = std::to_string(q) + "," + std::to_string(r.boot_id) + "," + std::to_string(r.t_start_s) + "," +
                       iso_utc(r.epoch_start) + "," + csv_num(r.cut_in, 2) + "," + csv_num(r.cut_out, 2) + "," +
                       csv_num(r.pump_on_s, 1) + "," + csv_num(r.refill_psi_s, 4) + "," + csv_num(r.draw_s, 1) + "," +
                       ((r.flags & kCycleClean) ? "1" : "0") + "," + cycle_flag_names(r.flags) + "\n";
    sink(line);
  }
}

static std::string day_csv_line(const DayRecord& d, const std::string& seq, bool partial) {
  return seq + "," + (partial ? "1" : "0") + "," + std::to_string(d.boot_id) + "," + std::to_string(d.day_index) + "," +
         std::to_string(d.t_start_s) + "," + iso_utc(d.epoch_start) + "," + std::to_string(d.starts) + "," +
         std::to_string(d.clean) + "," + csv_num(d.med_run_s, 1) + "," + csv_num(d.med_refill, 4) + "," +
         csv_num(d.med_cut_in, 1) + "," + csv_num(d.med_cut_out, 1) + "," + csv_num(d.min_psi, 1) + "," +
         csv_num(d.max_psi, 1) + "," + csv_num(100.0 * d.valid_frac, 1) + "," +
         overall_code(static_cast<Overall>(d.overall)) + "," + finding_names(d.finding_mask) + "\n";
}

void days_csv(const Monitor& m, double t, const LineSink& sink) {
  sink("seq,partial,boot_id,day_index,start_uptime_s,start_utc,starts,clean_refills,median_run_s,"
       "median_refill_psi_per_s,median_cut_in_psi,median_cut_out_psi,min_psi,max_psi,valid_pct,state,findings\n");
  const RecordLog* dl = m.day_log();
  if (dl && dl->last_seq() > 0) {
    DayRecord d;
    for (uint32_t q = dl->first_seq(); q <= dl->last_seq(); ++q)
      if (dl->read_seq(q, &d)) sink(day_csv_line(d, std::to_string(q), false));
  }
  sink(day_csv_line(m.today(t), "", true));
}

}  // namespace tp
