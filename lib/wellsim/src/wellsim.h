// Synthetic well for host tests only (never built for the board).
// A bladder tank follows Boyle's law, a pump follows a simple head curve, a
// pressure switch turns it on at cut-in and off at cut-out, and a household
// draws water at random. It is a test fixture, not a validated well model:
// it exists so the detector and rules can be replayed against known truth.
#pragma once

#include <cmath>
#include <cstdint>
#include <functional>

#include "device_storage.h"
#include "monitor.h"
#include "record_log.h"
#include "tp_core.h"

namespace wellsim {

// Deterministic RNG (std:: distributions differ between standard libraries).
struct Rng {
  uint64_t s;
  explicit Rng(uint64_t seed) : s(seed ? seed : 0x9E3779B97F4A7C15ull) {}
  uint64_t next() {
    s ^= s >> 12;
    s ^= s << 25;
    s ^= s >> 27;
    return s * 0x2545F4914F6CDD1Dull;
  }
  double uniform() { return (next() >> 11) * (1.0 / 9007199254740992.0); }
  double normal() {
    const double u1 = std::max(1e-12, uniform()), u2 = uniform();
    return std::sqrt(-2.0 * std::log(u1)) * std::cos(6.283185307179586 * u2);
  }
};

struct WellParams {
  double tank_gal = 44.0;       // total tank volume
  double precharge_psi = 38.0;  // 2 psi below a 40 psi cut-in
  double cut_in = 40.0;
  double cut_out = 60.0;
  double pump_gpm = 8.0;        // flow at 0 psi
  double shutoff_psi = 150.0;   // pump curve: Q = gpm * (1 - (P/shutoff)^2)
  double pump_factor = 1.0;     // 1.0 = new pump; lower = worn pump or falling water level
  double pipe_gal_per_psi = 0.01;
  bool pump_dead = false;       // never starts
  bool switch_stuck = false;    // never cuts out
  // Pressure relief valve on the tank tee: above this it lets water out, so tank
  // pressure cannot exceed it (0 = no relief valve). 100 psi is a common setting.
  double relief_psi = 100.0;
  // Constant-pressure (VFD) mode
  bool vfd = false;
  double vfd_setpoint = 50.0;
  double vfd_wake_drop = 3.0;
};

class Well {
 public:
  explicit Well(const WellParams& p) : p_(p) { v_ = volume_at(p_.cut_out - 1.0); }
  WellParams& params() { return p_; }
  double pressure() const { return pressure_at(v_); }
  bool pump_on() const { return on_; }
  long starts() const { return starts_; }

  void step(double dt, double demand_gpm) {
    const double P = pressure();
    const double draw = P > 2.0 ? demand_gpm : demand_gpm * std::max(0.0, P) / 2.0;
    double q = 0;
    if (p_.vfd) {
      if (on_) {
        if (demand_gpm <= 0.0 && P >= p_.vfd_setpoint - 0.3) {
          idle_s_ += dt;
          if (idle_s_ > 20.0) on_ = false;
        } else {
          idle_s_ = 0;
        }
      } else if (P < p_.vfd_setpoint - p_.vfd_wake_drop) {
        on_ = true;
        ++starts_;
        idle_s_ = 0;
      }
      if (on_) {
        integ_ += (p_.vfd_setpoint - P) * dt * 0.05;
        integ_ = std::max(-5.0, std::min(10.0, integ_));
        const double want = draw + 0.6 * (p_.vfd_setpoint - P) + integ_;
        // Speed changes take time: first-order lag of 2 s.
        vfd_q_ += (want - vfd_q_) * std::min(1.0, dt / 2.0);
        q = std::max(0.0, std::min(vfd_q_, p_.pump_gpm * 1.5));
      } else {
        vfd_q_ = 0;
      }
    } else {
      if (!on_ && P <= p_.cut_in && !p_.pump_dead) {
        on_ = true;
        ++starts_;
      } else if (on_ && P >= p_.cut_out && !p_.switch_stuck) {
        on_ = false;
      }
      if (on_) q = p_.pump_factor * p_.pump_gpm * std::max(0.0, 1.0 - (P / p_.shutoff_psi) * (P / p_.shutoff_psi));
    }
    v_ += (q - draw) / 60.0 * dt;
    const double vmin = -std::max(0.0, p_.precharge_psi) * p_.pipe_gal_per_psi;
    if (v_ < vmin) v_ = vmin;
    if (v_ > 0.97 * p_.tank_gal) v_ = 0.97 * p_.tank_gal;
    relieving_ = false;
    if (p_.relief_psi > 0 && pressure() > p_.relief_psi) {
      v_ = volume_at(p_.relief_psi);  // the relief valve discharges the excess
      relieving_ = true;
    }
  }
  bool relieving() const { return relieving_; }

  double pressure_at(double v) const {
    if (v >= 0) {
      const double pabs = (p_.precharge_psi + 14.7) * p_.tank_gal / (p_.tank_gal - v);
      return pabs - 14.7;
    }
    return std::max(0.0, p_.precharge_psi + v / p_.pipe_gal_per_psi);
  }
  double volume_at(double P) const {
    if (P <= p_.precharge_psi) return (P - p_.precharge_psi) * p_.pipe_gal_per_psi;
    return p_.tank_gal * (1.0 - (p_.precharge_psi + 14.7) / (P + 14.7));
  }
  // Change the air charge while keeping the current pressure (a tank losing air).
  void set_precharge(double pc) {
    const double P = pressure();
    p_.precharge_psi = pc;
    v_ = volume_at(P);
  }

 private:
  WellParams p_;
  double v_ = 0;
  bool on_ = false;
  long starts_ = 0;
  bool relieving_ = false;
  double idle_s_ = 0;
  double integ_ = 0;
  double vfd_q_ = 0;
};

// Random household use: more in the morning and evening, none at night.
class Household {
 public:
  explicit Household(uint64_t seed, double scale = 1.0) : rng_(seed), scale_(scale) {}
  double demand(double t, double dt) {
    if (t < busy_until_) return flow_;
    flow_ = 0;
    const double hour = std::fmod(t / 3600.0, 24.0);
    double per_hour = 0.0;
    if (hour >= 6 && hour < 9) per_hour = 10;
    else if (hour >= 9 && hour < 17) per_hour = 4;
    else if (hour >= 17 && hour < 22) per_hour = 9;
    else if (hour >= 22 || hour < 1) per_hour = 2;
    per_hour *= scale_;
    if (rng_.uniform() < per_hour * dt / 3600.0) {
      flow_ = 1.0 + 3.0 * rng_.uniform();               // 1-4 gpm
      const double dur = 15.0 * std::exp(2.6 * rng_.uniform());  // 15 s to ~3.4 min
      busy_until_ = t + dur;
    }
    return flow_;
  }

 private:
  Rng rng_;
  double scale_;
  double busy_until_ = -1;
  double flow_ = 0;
};

// The device's storage layout (lib/tankpulse/src/device_storage.h): two rings on raw NOR flash.
constexpr size_t kCycleSectors = tp::kCycleSectors;
constexpr size_t kDaySectors = tp::kDaySectors;

// Worst-case datasheet timings for 4 KB-sector SPI NOR flash (Winbond W25Q128JV
// Rev F, 9.6 AC Electrical Characteristics: tSE 45 ms typ / 400 ms max, tPP
// 0.4 ms typ / 3 ms max). The firmware writes from loop(), so no sample is taken
// while a write is in progress.
struct FlashTiming {
  double erase_s = 0.400;
  double page_program_s = 0.003;
};

// Steps a well, a household and a Monitor together at 10 Hz.
struct Runner {
  WellParams wp;
  Well well;
  Household house;
  Rng noise;
  tp::RamStore cstore;
  tp::RamStore dstore;
  // Optional device storage model: simulated NOR flash, and samples are dropped
  // while a write would block the firmware loop.
  bool nor_storage;
  FlashTiming timing;
  tp::SimNorFlash nor;
  tp::SectorStore ncstore;
  tp::SectorStore ndstore;
  tp::RecordLog clog;
  tp::RecordLog dlog;
  tp::Monitor mon;
  double max_block_s = 0;  // longest single blocking flash write seen
  double blocked_until = -1;
  double t = 0;
  double noise_psi = 0.1;
  double supply_v = 5.15;
  double demand_scale = 1.0;
  long ticks = 0;
  // Optional fault injection: may replace the raw sample.
  std::function<tp::RawSample(double t, double p, const tp::RawSample& raw)> fault;

  explicit Runner(const WellParams& p, uint64_t seed = 1, size_t cycle_slots = 8192, size_t day_slots = 512,
                  bool nor_flash = false)
      : wp(p),
        well(p),
        house(seed * 7 + 3),
        noise(seed * 13 + 5),
        cstore(nor_flash ? 0 : cycle_slots * 48),
        dstore(nor_flash ? 0 : day_slots * 64),
        nor_storage(nor_flash),
        nor(nor_flash ? (kCycleSectors + kDaySectors) * 4096 : 4096),
        ncstore(&nor, 0, kCycleSectors * 4096),
        ndstore(&nor, kCycleSectors * 4096, kDaySectors * 4096),
        clog(nor_flash ? static_cast<tp::BlockStore*>(&ncstore) : &cstore, sizeof(tp::CycleRecord)),
        dlog(nor_flash ? static_cast<tp::BlockStore*>(&ndstore) : &dstore, sizeof(tp::DayRecord)),
        mon(&clog, &dlog) {
    clog.begin();
    dlog.begin();
  }

  double boot_t = 0;  // sim time of the last (re)boot: the Monitor sees uptime = t - boot_t
  bool feeding = true;  // false = the logger has frozen (no samples at all)

  void begin(const tp::Settings& s = tp::Settings(), uint16_t boot = 1, const tp::Baseline& b = tp::Baseline()) {
    mon.begin(boot, s, b);
  }
  // Power cycle: logs are re-scanned from storage, RAM state is lost, uptime restarts.
  void reboot(uint16_t boot, const tp::Settings& s, const tp::Baseline& b) {
    clog.begin();
    dlog.begin();
    mon = tp::Monitor(&clog, &dlog);
    boot_t = t;
    mon.begin(boot, s, b);
  }
  double uptime() const { return t - boot_t; }

  void run(double seconds) {
    const double end = t + seconds;
    while (t < end - 1e-9) {
      t += 0.1;
      ++ticks;
      const double d = house.demand(t, 0.1) * demand_scale;
      well.step(0.1, d);
      const double p = well.pressure() + noise_psi * noise.normal();
      tp::RawSample raw = tp::counts_for(p, supply_v + 0.003 * noise.normal(), mon.settings().cal);
      if (fault) raw = fault(t, p, raw);
      if (!feeding || t < blocked_until) continue;
      const uint64_t e0 = nor.erases, p0 = nor.program_pages;
      mon.on_sample(t - boot_t, raw);
      if (nor_storage && (nor.erases != e0 || nor.program_pages != p0)) {
        const double block = (nor.erases - e0) * timing.erase_s + (nor.program_pages - p0) * timing.page_program_s;
        max_block_s = std::max(max_block_s, block);
        blocked_until = t + block;
      }
    }
  }
  tp::Assessment assess() const { return mon.assess(t - boot_t); }
};

}  // namespace wellsim
